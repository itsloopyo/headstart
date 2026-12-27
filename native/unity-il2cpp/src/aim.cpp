// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim.h"

#include <cmath>
#include <cstddef>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "vector3.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

constexpr const char* kPhysics = "UnityEngine.PhysicsModule.dll";
// Physics.DefaultRaycastLayers: every layer but Ignore Raycast.
constexpr int kDefaultMask = ~(1 << 2);
// QueryTriggerInteraction.
constexpr int kIgnoreTriggers = 1;
constexpr int kHitTriggers = 2;
// UnityEngine.RenderMode.
constexpr int kScreenSpaceOverlay = 0;
constexpr int kWorldSpace = 2;
// Room for the UnityEngine.RaycastHit a cast writes.
constexpr std::size_t kHitRoom = 256;
// While no camera is found drawing a world-space canvas, how often it is looked for again.
constexpr int kRepickFrames = 30;

struct Ray {
    Vector3 origin, direction;
};
struct Bounds {
    Vector3 center, extents;
};

}  // namespace

Aim::Aim(Runtime& rt, Engine& engine, const profile::Profile& profile, const Runtime::Roots& roots)
    : rt_(rt), engine_(engine), profile_(profile), roots_(roots) {
    const bool ownReticles = profile.players && profile.players->reticle;
    const bool aimRay = profile.reticle || profile.ads || ownReticles;
    FindCasts(aimRay);
    // The V Rising module's aim point is projected onto the drawn view too.
    if (aimRay || profile.vrisingCamera) projection_ = rt.RequireMethod(engine.CameraClass(), "get_projectionMatrix", {}, false);
    if (profile.aim.target && raycast_) FindTarget();
    if (profile.reticle || ownReticles) FindReticlePlacement();
    FindLayerNames();
}

void Aim::FindCasts(bool aimRay) {
    il::Class* physics = rt_.Require(kPhysics, "UnityEngine", "Physics");
    il::Class* hit = rt_.Require(kPhysics, "UnityEngine", "RaycastHit");
    il::Field* distance = rt_.FieldOf(hit, "m_Distance", false);
    if (!distance) throw std::runtime_error("this game's UnityEngine.RaycastHit has no m_Distance");
    hitDistance_ = rt_.Api().field_get_offset(distance) - il::ObjectHeader();
    if (profile_.collision.enabled) {
        sphereCast_ = rt_.RequireMethod(physics, "SphereCast",
                                        {"UnityEngine.Vector3", "System.Single", "UnityEngine.Vector3", "UnityEngine.RaycastHit",
                                         "System.Single", "System.Int32", "UnityEngine.QueryTriggerInteraction"},
                                        true);
    }
    if (aimRay) {
        raycast_ = rt_.RequireMethod(physics, "Raycast",
                                     {"UnityEngine.Vector3", "UnityEngine.Vector3", "UnityEngine.RaycastHit", "System.Single",
                                      "System.Int32", "UnityEngine.QueryTriggerInteraction"},
                                     true);
    }
}

void Aim::FindTarget() {
    // Either may be stripped from a game's build; the pick needs one of them.
    collider_ = rt_.Require(kPhysics, "UnityEngine", "Collider");
    colliderRaycast_ = rt_.MethodOf(collider_, "Raycast", {"UnityEngine.Ray", "UnityEngine.RaycastHit", "System.Single"}, false);
    colliderBounds_ = rt_.MethodOf(collider_, "get_bounds", {}, false);
    if (!colliderRaycast_ && !colliderBounds_)
        throw std::runtime_error("[aim] target needs UnityEngine.Collider.Raycast or Collider.bounds, and this game has neither");
    if (!colliderRaycast_) log::Line("aim: this game has no Collider.Raycast, so the aim ends level with the target's middle");
    if (!colliderBounds_) log::Line("aim: this game has no Collider.bounds, so a target off the aim line leaves the trace's depth");
}

void Aim::FindReticlePlacement() {
    const il::Api& api = rt_.Api();
    rectTransform_ = rt_.Require(kCoreModule, "UnityEngine", "RectTransform");
    anchoredGet_ = rt_.RequireMethod(rectTransform_, "get_anchoredPosition", {}, false);
    anchoredSet_ = rt_.RequireMethod(rectTransform_, "set_anchoredPosition", {"UnityEngine.Vector2"}, false);
    rect_ = rt_.RequireMethod(rectTransform_, "get_rect", {}, false);
    il::Class* canvas = rt_.Require("UnityEngine.UIModule.dll", "UnityEngine", "Canvas");
    // Canvas.pixelRect is stripped in some builds (Who's Your Daddy); scaleFactor and renderMode are not.
    canvasScale_ = rt_.RequireMethod(canvas, "get_scaleFactor", {}, false);
    canvasMode_ = rt_.RequireMethod(canvas, "get_renderMode", {}, false);
    canvasType_ = api.type_get_object(api.class_get_type(canvas));
    getComponent_ = rt_.RequireMethod(rt_.Require(kCoreModule, "UnityEngine", "Component"), "GetComponent", {"System.Type"}, false);
    parent_ = rt_.RequireMethod(engine_.TransformClass(), "get_parent", {}, false);
    lossyScale_ = rt_.MethodOf(engine_.TransformClass(), "get_lossyScale", {}, false);
    if (!lossyScale_)
        log::Line("reticle: this game has no Transform.lossyScale, so a crosshair is moved in its canvas's units whatever the scale of "
                  "the objects between them");
    gameObject_ = rt_.MethodOf(rt_.Require(kCoreModule, "UnityEngine", "Component"), "get_gameObject", std::vector<std::string>{}, false);
    il::Class* gameObject = rt_.Require(kCoreModule, "UnityEngine", "GameObject");
    activeInHierarchy_ = rt_.MethodOf(gameObject, "get_activeInHierarchy", std::vector<std::string>{}, false);
    layer_ = rt_.MethodOf(gameObject, "get_layer", std::vector<std::string>{}, false);
    if (!gameObject_ || !activeInHierarchy_)
        log::Line("reticle: this game has no Component.gameObject or GameObject.activeInHierarchy, so a crosshair that is not drawn is "
                  "moved without saying so");
    if (profile_.reticle) elements_.resize(profile_.reticle->elements.size());
    pixelWidth_ = rt_.RequireMethod(engine_.CameraClass(), "get_pixelWidth", {}, false);
    pixelHeight_ = rt_.RequireMethod(engine_.CameraClass(), "get_pixelHeight", {}, false);
    // The pointer is placed in screen pixels, and a camera may draw only a part of the screen.
    if (profile_.reticle && profile_.reticle->pointer) {
        pixelRect_ = rt_.MethodOf(engine_.CameraClass(), "get_pixelRect", {}, false);
        if (pixelRect_ && !pixelRect_->pointer) pixelRect_ = nullptr;
        if (!pixelRect_)
            log::Line("reticle: this game's build has no compiled UnityEngine.Camera.get_pixelRect, so the pointer is left where the game puts it");
    }
    // A camera drawing into a render texture counts its pixels in the texture, not the window.
    targetTexture_ = rt_.MethodOf(engine_.CameraClass(), "get_targetTexture", {}, false);
    if (targetTexture_) {
        il::Class* renderTexture = rt_.Require(kCoreModule, "UnityEngine", "RenderTexture");
        textureWidth_ = rt_.RequireMethod(renderTexture, "get_width", {}, false);
        textureHeight_ = rt_.RequireMethod(renderTexture, "get_height", {}, false);
    } else {
        log::Line("reticle: this game has no Camera.targetTexture, so a camera drawing into a texture is taken as drawing the window");
    }
}

void Aim::FindLayerNames() {
    const profile::Collision& c = profile_.collision;
    const profile::Aim& a = profile_.aim;
    if (!c.layers.empty() || !c.excludeLayers.empty() || !a.layers.empty() || !a.excludeLayers.empty())
        nameToLayer_ = rt_.RequireMethod(rt_.Require(kCoreModule, "UnityEngine", "LayerMask"), "NameToLayer", {"System.String"}, true);
}

void Aim::ReadMasks() {
    if (sphereCast_) leanMask_ = Mask(profile_.collision.mask, profile_.collision.layers, profile_.collision.excludeLayers, "collision");
    if (raycast_) aimMask_ = Mask(profile_.aim.mask, profile_.aim.layers, profile_.aim.excludeLayers, "aim");
}

int Aim::Mask(const std::vector<MemberPath>& paths, const std::vector<std::string>& layers, const std::vector<std::string>& exclude,
              const char* what) {
    int mask = paths.empty() ? kDefaultMask : 0;
    for (const MemberPath& path : paths) {
        const PathValue v = rt_.Evaluate(path, roots_);
        if (!v.Ok() || v.value.Null()) {
            once_.Line(std::string(what) + "|" + v.detail,
                       std::string(what) + ": mask " + path.text + " unreadable, using Unity's default: " + v.detail);
            mask = kDefaultMask;
            break;
        }
        if (rt_.FullName(v.value.klass) == "UnityEngine.LayerMask") {
            il::Field* f = rt_.FieldOf(v.value.klass, "m_Mask", false);
            mask |= *reinterpret_cast<const int*>(reinterpret_cast<const char*>(v.value.object) + rt_.Api().field_get_offset(f));
        } else {
            mask |= static_cast<int>(rt_.Number(v.value));
        }
    }
    if (paths.empty() && !layers.empty()) {
        mask = 0;
        for (const std::string& l : layers) mask |= LayerBit(l, what);
    }
    for (const std::string& l : exclude) mask &= ~LayerBit(l, what);
    return mask;
}

int Aim::LayerBit(const std::string& name, const char* what) {
    const int layer = Call<int>(nameToLayer_, rt_.Api().string_new(name.c_str()));
    if (layer < 0) {
        once_.Line(std::string(what) + "|layer|" + name, std::string(what) + ": this game has no layer named " + name);
        return 0;
    }
    return 1 << layer;
}

bool Aim::Trace(const il::Method* m, bool sphere, const Vector3& origin, float radius, const Vector3& direction, float maxDistance,
                int mask, int triggers, float& distance) {
    alignas(16) unsigned char hit[kHitRoom]{};
    const bool found =
        sphere ? Call<bool>(m, origin, radius, direction, static_cast<void*>(hit), maxDistance, mask, triggers)
               : Call<bool>(m, origin, direction, static_cast<void*>(hit), maxDistance, mask, triggers);
    if (found) distance = *reinterpret_cast<const float*>(hit + hitDistance_);
    return found;
}

cameraunlock::camera::LeanObstruction Aim::Sweep(void* self, const cameraunlock::math::Vec3& start,
                                                 const cameraunlock::math::Vec3& direction, float maxDistance) {
    auto* aim = static_cast<Aim*>(self);
    const Vector3 origin = FromShared(Vec3{start.x, start.y, start.z});
    Vector3 dir = FromShared(Vec3{direction.x, direction.y, direction.z});
    const float length = std::sqrt(Dot(dir, dir));
    dir = {dir.x / length, dir.y / length, dir.z / length};
    float metres = 0;
    cameraunlock::camera::LeanObstruction out;
    out.queried = true;
    out.blocked = aim->Trace(aim->sphereCast_, true, origin, aim->leanRadius_, dir, maxDistance / 100.f, aim->leanMask_, kIgnoreTriggers, metres);
    out.distance = metres * 100.f;
    return out;
}

bool Aim::TargetDistance(const Vector3& eye, const Vector3& forward, float min, float reach, float& distance) {
    const profile::Aim& a = profile_.aim;
    const PathValue v = rt_.Evaluate(*a.target, roots_);
    // Null is the game picking nothing; anything else unreadable is said once.
    if (!v.Ok()) {
        if (v.status != PathStatus::Null) once_.Line("target|" + v.detail, "aim: target " + a.target->text + " unreadable: " + v.detail);
        return false;
    }
    if (v.value.Null() || rt_.Destroyed(v.value.object)) return false;
    if (!rt_.Api().class_is_assignable_from(collider_, v.value.klass)) {
        // A profile naming the wrong member: said once, and the target is not read again.
        log::Line("aim: target %s is a %s, not a Collider, so [aim] target is off and the trace alone places the aim", a.target->text.c_str(),
                  rt_.FullName(v.value.klass).c_str());
        targetOff_ = true;
        return false;
    }
    if (colliderRaycast_) {
        alignas(16) unsigned char hit[kHitRoom]{};
        if (Call<bool>(colliderRaycast_, v.value.object, Ray{eye, forward}, static_cast<void*>(hit), reach)) {
            distance = *reinterpret_cast<const float*>(hit + hitDistance_);
            return distance > min;
        }
    }
    // The game's pick may be a sphere cast that took the collider beside the
    // line: the aim ends level with its middle. A disabled collider's bounds are
    // empty at the world's origin, and say nothing.
    if (!colliderBounds_) return false;
    const Bounds b = Call<Bounds>(colliderBounds_, v.value.object);
    if (b.extents.x == 0 && b.extents.y == 0 && b.extents.z == 0) return false;
    distance = Dot(Difference(b.center, eye), forward);
    return distance > min && distance < reach;
}

void Aim::FindProjection() {
    if (raycast_ && projection_) return;
    FindCasts(true);
    projection_ = rt_.RequireMethod(engine_.CameraClass(), "get_projectionMatrix", {}, false);
    ReadMasks();
}

Vector3 Aim::PointOn(const Vector3& eye, const Quaternion& rotation, float vrReach) {
    const profile::Aim& a = profile_.aim;
    const Vector3 forward = Rotate(rotation, {0, 0, 1});
    const float min = vrReach > 0 ? 0 : static_cast<float>(a.minDistanceM);
    const float reach = vrReach > 0 ? vrReach : static_cast<float>(a.maxDistanceM);
    const Vector3 origin = Along(eye, forward, min);
    float distance = 0;
    if (!(a.target && !targetOff_ && TargetDistance(eye, forward, min, reach, distance))) {
        float hitAt = 0;
        const float length = vrReach > 0 ? vrReach : static_cast<float>(a.maxDistanceM - a.minDistanceM);
        const bool hit = Trace(raycast_, false, origin, 0, forward, length, aimMask_,
                               a.triggers ? kHitTriggers : kIgnoreTriggers, hitAt);
        const float miss = vrReach > 0 || !profile_.reticle ? reach : static_cast<float>(profile_.reticle->distanceM);
        distance = hit ? min + hitAt : miss;
    }
    return Along(eye, forward, distance);
}

bool Aim::Project(il::Object* cam, const Vector3& eye, const Quaternion& rotation, const Matrix4x4& trackedView, float& ndcX,
                  float& ndcY, float& ahead) {
    return ProjectPoint(cam, PointOn(eye, rotation), trackedView, ndcX, ndcY, ahead);
}

Matrix4x4 Aim::DrawnProjection(il::Object* cam) {
    if (!projection_) throw std::logic_error("Aim::DrawnProjection: the profile asked for no projection (no [reticle], [ads] or aim module)");
    Matrix4x4 projection = Call<Matrix4x4>(projection_, cam);
    for (int column = 0; column < 4; ++column) {
        projection.At(0, column) *= fovScale_;
        projection.At(1, column) *= fovScale_;
    }
    return projection;
}

bool Aim::ProjectPoint(il::Object* cam, const Vector3& point, const Matrix4x4& trackedView, float& ndcX, float& ndcY, float& ahead) {
    const float p[4] = {point.x, point.y, point.z, 1};
    const Matrix4x4 vp = Mul(DrawnProjection(cam), trackedView);
    float clip[4];
    for (int row = 0; row < 4; ++row) clip[row] = vp.At(row, 0) * p[0] + vp.At(row, 1) * p[1] + vp.At(row, 2) * p[2] + vp.At(row, 3) * p[3];
    if (clip[3] <= 1e-4f) return false;
    ndcX = clip[0] / clip[3];
    ndcY = clip[1] / clip[3];
    ahead = clip[3];
    return true;
}

void Aim::Place(il::Object* cam, const View& view, float ndcX, float ndcY) {
    std::string stuck;
    for (std::size_t i = 0; i < elements_.size(); ++i) {
        const std::string why = PlaceElement(elements_[i], cam, view, profile_.reticle->elements[i], ndcX, ndcY);
        if (stuck.empty()) stuck = why;
    }
    stuck_ = !stuck.empty();
    if (stuck.empty()) uht::hold::Ready("crosshair");
    else uht::hold::Missing("crosshair", stuck);
}

std::string Aim::PlaceElement(Element& e, il::Object* cam, const View& view, const MemberPath& path, float ndcX, float ndcY) {
    const PathValue v = rt_.Evaluate(path, roots_);
    if (!v.Ok()) {
        once_.Line("reticle|" + path.text + "|" + v.detail, "reticle: " + path.text + " unreadable: " + v.detail);
        return v.status == PathStatus::Missing ? path.text + " names what the game does not have: " + v.detail : std::string();
    }
    return PlaceValue(e, cam, view, v.value, path.text, ndcX, ndcY);
}

void Aim::PlaceOwn(int player, il::Object* cam, const View& view, const Value& reticle, const std::string& where, float ndcX, float ndcY) {
    PlaceValue(own_[player], cam, view, reticle, where, ndcX, ndcY);
}

std::string Aim::PlaceValue(Element& e, il::Object* cam, const View& view, const Value& v, const std::string& where, float ndcX,
                            float ndcY) {
    il::Object* t = engine_.TransformOfValue(v);
    if (!t || !rt_.Api().class_is_assignable_from(rectTransform_, t->klass)) {
        once_.Line("reticle|" + where + "|rect", "reticle: " + where + " is not on a RectTransform");
        return where + " is not on a RectTransform";
    }
    if (t != e.rect) {
        // Another object now: the one the game swapped out keeps where it was put.
        RestoreElement(e);
        e = Element{};
        e.rect = t;
        FindCanvas(e);
        if (!e.canvasRect) once_.Line("reticle|" + where + "|canvas", "reticle: " + where + " is under no Canvas");
    }
    if (!e.canvasRect) return where + " is under no Canvas";
    if (rt_.Destroyed(e.canvas) || rt_.Destroyed(e.canvasRect)) {
        // The canvas went (a scene change) and the element stayed: put it back and find its canvas again next frame.
        RestoreElement(e);
        e = Element{};
        return {};
    }
    if (Call<int>(canvasMode_, e.canvas) == kWorldSpace) {
        float x = 0, y = 0;
        bool lasting = false;
        const std::string why = WorldOffset(e, cam, view, ndcX, ndcY, x, y, lasting);
        if (!why.empty()) {
            once_.Line("reticle|" + where + "|world|" + why, "reticle: " + where + " " + why + ", so the game's position stands");
            RestoreElement(e);
            // Only what lasts holds the crosshair part out of place: no drawing camera or an edge-on
            // canvas comes and goes with the game's view and the head.
            return lasting ? where + " " + why : std::string();
        }
        MoveElement(e, x, y);
        SayPlaced(e, where);
        return {};
    }
    const Rect area = Call<Rect>(rect_, e.canvasRect);
    Vector2 share{};
    if (!CameraShare(e, cam, area, share)) {
        once_.Line("reticle|" + where + "|pixels", "reticle: " + where + "'s canvas or camera texture has no pixels, so the game's position stands");
        RestoreElement(e);
        return where + "'s canvas or camera texture has no pixels";
    }
    float offsetX = ndcX * share.x * area.width * 0.5f, offsetY = ndcY * share.y * area.height * 0.5f;
    if (lossyScale_) {
        il::Object* parent = Call<il::Object*>(parent_, e.rect);
        const Vector3 canvasScale = Call<Vector3>(lossyScale_, e.canvasRect);
        const Vector3 parentScale = parent ? Call<Vector3>(lossyScale_, parent) : canvasScale;
        if (!CanvasOffsetInParent(canvasScale, parentScale, offsetX, offsetY)) {
            once_.Line("reticle|" + where + "|scale", "reticle: " + where + "'s parent is scaled to nothing, so the game's position stands");
            RestoreElement(e);
            return where + "'s parent is scaled to nothing";
        }
    }
    MoveElement(e, offsetX, offsetY);
    SayPlaced(e, where);
    return {};
}

void Aim::SayPlaced(Element& e, const std::string& where) {
    // A role whose crosshair is inactive reads null and says so once; this says the path does reach one.
    const std::string placed = "reticle|" + where + "|placed";
    if (!once_.Said(placed)) once_.Line(placed, "reticle: " + where + " is " + engine_.Name(e.rect) + ", moved onto the aim");
    // A path that reaches an inactive object (a hidden panel's copy, found with includeInactive)
    // moves what is not drawn while the crosshair on screen stays where the game put it.
    if (e.hiddenSaid || !gameObject_ || !activeInHierarchy_) return;
    if (!Call<bool>(activeInHierarchy_, Call<il::Object*>(gameObject_, e.rect))) {
        e.hiddenSaid = true;
        log::Line("reticle: %s is %s, which is inactive and so not drawn: a crosshair seen on screen while it stays so is another object",
                  where.c_str(), engine_.Name(e.rect).c_str());
    }
}

const std::string& Aim::FindWorldPlacement() {
    if (worldLooked_) return worldMissing_;
    worldLooked_ = true;
    il::Class* camera = engine_.CameraClass();
    il::Class* transform = engine_.TransformClass();
    const std::vector<std::string> none;
    const struct {
        const il::Method*& slot;
        il::Class* klass;
        const char* name;
        std::vector<std::string> params;
        bool isStatic;
    } wanted[] = {
        {worldToCamera_, camera, "get_worldToCameraMatrix", none, false},
        {camerasCount_, camera, "get_allCamerasCount", none, true},
        {cullingMask_, camera, "get_cullingMask", none, false},
        {cameraRect_, camera, "get_rect", none, false},
        {depth_, camera, "get_depth", none, false},
        {nearClip_, camera, "get_nearClipPlane", none, false},
        {farClip_, camera, "get_farClipPlane", none, false},
        {activeAndEnabled_, rt_.Require(kCoreModule, "UnityEngine", "Behaviour"), "get_isActiveAndEnabled", none, false},
        {position_, transform, "get_position", none, false},
        {forward_, transform, "get_forward", none, false},
        {inverseTransformPoint_, transform, "InverseTransformPoint", {"UnityEngine.Vector3"}, false},
        {isChildOf_, transform, "IsChildOf", {"UnityEngine.Transform"}, false},
    };
    for (const auto& w : wanted) {
        w.slot = rt_.MethodOf(w.klass, w.name, w.params, w.isStatic);
        if (!w.slot) worldMissing_ += std::string(worldMissing_.empty() ? "" : ", ") + rt_.FullName(w.klass) + "." + w.name;
    }
    if (!engine_.FindAllCameras()) worldMissing_ += std::string(worldMissing_.empty() ? "" : ", ") + "UnityEngine.Camera.allCameras";
    if (!gameObject_) worldMissing_ += std::string(worldMissing_.empty() ? "" : ", ") + "UnityEngine.Component.get_gameObject";
    if (!layer_) worldMissing_ += std::string(worldMissing_.empty() ? "" : ", ") + "UnityEngine.GameObject.get_layer";
    return worldMissing_;
}

// The move in the parent's units from where the drawing camera shows the view's centre on the
// element's plane to where it shows the aim. That camera is the player's own, or one the head
// pose does not move that draws over the same part of the screen (a HUD camera), whose picture
// is taken to be shown over the player's picture edge to edge.
std::string Aim::WorldOffset(Element& e, il::Object* cam, const View& view, float ndcX, float ndcY, float& x, float& y, bool& lasting) {
    lasting = true;
    const std::string& missing = FindWorldPlacement();
    if (!missing.empty()) return "is on a world-space canvas, and this game has no " + missing + " to place it with";
    il::Object* plane = Call<il::Object*>(parent_, e.rect);
    if (!plane) return "is a world-space canvas itself, with no parent to move it in";
    il::Object* drawer = DrawingCamera(e, cam);
    if (!drawer) {
        lasting = false;
        return "is on a world-space canvas that no camera drawing over the player's view shows";
    }
    Matrix4x4 laidOut, drawn;
    if (drawer == cam) {
        const Matrix4x4 projection = DrawnProjection(cam);
        il::Object* camTransform = engine_.TransformOf(cam);
        if (posesTransform_ && Call<bool>(isChildOf_, e.canvasRect, camTransform)) {
            // The canvas is carried with the camera's transform when the pose moves it, so it is
            // drawn where the unmoved camera sees it now.
            laidOut = Mul(projection, WorldToCamera(engine_.Position(camTransform), engine_.Rotation(camTransform)));
            drawn = laidOut;
        } else {
            laidOut = Mul(projection, view.clean);
            drawn = Mul(projection, view.tracked);
        }
    } else {
        if (e.drawerPosed) return "is on a world-space canvas drawn by camera " + engine_.Name(drawer) + ", which the head pose moves as well";
        laidOut = Mul(Call<Matrix4x4>(projection_, drawer), Call<Matrix4x4>(worldToCamera_, drawer));
        drawn = laidOut;
    }
    const Vector3 point = Call<Vector3>(position_, e.rect);
    const Vector3 normal = Call<Vector3>(forward_, plane);
    Vector3 from{}, to{};
    if (!CanvasMove(laidOut, drawn, ndcX, ndcY, point, normal, from, to)) {
        lasting = false;
        return "is on a world-space canvas seen edge on or behind camera " + engine_.Name(drawer);
    }
    const Vector3 a = Call<Vector3>(inverseTransformPoint_, plane, from);
    const Vector3 b = Call<Vector3>(inverseTransformPoint_, plane, to);
    x = b.x - a.x;
    y = b.y - a.y;
    return {};
}

// Of the enabled cameras whose culling mask holds the canvas's layer, that cover the same part of
// the screen as the player's camera and have the element in view, the one drawn last (highest
// depth), on top. Looked for again when the number of enabled cameras changes, the one found is
// destroyed, disabled or stops drawing the layer, and every kRepickFrames frames while none is found.
il::Object* Aim::DrawingCamera(Element& e, il::Object* cam) {
    const int bit = 1 << Call<int>(layer_, Call<il::Object*>(gameObject_, e.canvas));
    const int count = Call<int>(camerasCount_);
    const int frame = engine_.FrameCount();
    const bool keep = e.drawnBy ? count == e.camerasAtPick && !rt_.Destroyed(e.drawnBy) && Call<bool>(activeAndEnabled_, e.drawnBy) &&
                                      (Call<int>(cullingMask_, e.drawnBy) & bit) != 0
                                : count == e.camerasAtPick && frame - e.pickedAt < kRepickFrames;
    if (keep) {
        // The cameras the pose moves can change from frame to frame (a mirror path).
        if (e.drawnBy) e.drawerPosed = e.drawnBy != cam && posed_ && posed_(e.drawnBy);
        return e.drawnBy;
    }
    // Where the game has it: the aim may have it out of every camera's view.
    RestoreElement(e);
    e.camerasAtPick = count;
    e.pickedAt = frame;
    il::Object* was = e.drawnBy;
    e.drawnBy = nullptr;
    float best = 0;
    const Vector3 at = Call<Vector3>(position_, e.rect);
    const Rect view = Call<Rect>(cameraRect_, cam);
    auto* const all = reinterpret_cast<il::Object*>(engine_.AllCameras());
    for (const Value& item : rt_.Items(Value{all, all->klass})) {
        il::Object* c = item.object;
        if (!c || rt_.Destroyed(c) || (Call<int>(cullingMask_, c) & bit) == 0) continue;
        const Rect r = Call<Rect>(cameraRect_, c);
        if (r.x != view.x || r.y != view.y || r.width != view.width || r.height != view.height) continue;
        // In view: in front between the clip planes and inside the viewport.
        const Vector3 v = MultiplyPoint(Call<Matrix4x4>(worldToCamera_, c), at);
        const float distance = -v.z;
        if (distance < Call<float>(nearClip_, c) || distance > Call<float>(farClip_, c)) continue;
        const Matrix4x4 projection = Call<Matrix4x4>(projection_, c);
        float clip[4];
        for (int row = 0; row < 4; ++row)
            clip[row] = projection.At(row, 0) * v.x + projection.At(row, 1) * v.y + projection.At(row, 2) * v.z + projection.At(row, 3);
        if (!(clip[3] > 0) || std::abs(clip[0]) > clip[3] || std::abs(clip[1]) > clip[3]) continue;
        const float d = Call<float>(depth_, c);
        if (!e.drawnBy || d > best) {
            e.drawnBy = c;
            best = d;
        }
    }
    if (!e.drawnBy) return nullptr;
    e.drawerPosed = e.drawnBy != cam && posed_ && posed_(e.drawnBy);
    if (e.drawnBy != was)
        log::Line("reticle: %s is on world-space canvas %s, drawn by camera %s, so it moves on that canvas through that camera's view",
                  engine_.Name(e.rect).c_str(), engine_.Name(e.canvasRect).c_str(), engine_.Name(e.drawnBy).c_str());
    return e.drawnBy;
}

// The root canvas, the topmost: a nested canvas's rect is a part of the screen, and it
// takes its render mode and scale factor from the root.
void Aim::FindCanvas(Element& e) {
    for (il::Object* up = e.rect; up && !rt_.Destroyed(up); up = Call<il::Object*>(parent_, up)) {
        il::Object* canvas = Call<il::Object*>(getComponent_, up, canvasType_);
        if (canvas && !rt_.Destroyed(canvas)) {
            e.canvas = canvas;
            e.canvasRect = up;
        }
    }
}

// NDC spans the camera's viewport. A split screen gives each player's camera a part of the
// window while the canvas covers it all (an overlay canvas), so the offset is scaled by the
// camera's share of the canvas in pixels (its rect times its scale factor). A canvas drawn by
// that camera has the same pixels. A camera drawing into a texture under an overlay canvas:
// its share of the texture, the texture shown over the canvas.
bool Aim::CameraShare(const Element& e, il::Object* cam, const Rect& area, Vector2& share) {
    float fullW = 0, fullH = 0;
    il::Object* texture = targetTexture_ ? Call<il::Object*>(targetTexture_, cam) : nullptr;
    if (texture && !rt_.Destroyed(texture) && Call<int>(canvasMode_, e.canvas) == kScreenSpaceOverlay) {
        fullW = static_cast<float>(Call<int>(textureWidth_, texture));
        fullH = static_cast<float>(Call<int>(textureHeight_, texture));
    } else {
        const float scale = Call<float>(canvasScale_, e.canvas);
        fullW = area.width * scale;
        fullH = area.height * scale;
    }
    if (!(fullW > 0 && fullH > 0)) return false;
    share.x = static_cast<float>(Call<int>(pixelWidth_, cam)) / fullW;
    share.y = static_cast<float>(Call<int>(pixelHeight_, cam)) / fullH;
    return true;
}

void Aim::MoveElement(Element& e, float offsetX, float offsetY) {
    // Where the game keeps it now: a value other than the one written last is the game's own move.
    const Vector2 live = Call<Vector2>(anchoredGet_, e.rect);
    if (!e.offset || live.x != e.writtenX || live.y != e.writtenY) {
        e.originalX = live.x;
        e.originalY = live.y;
    }
    e.writtenX = e.originalX + offsetX;
    e.writtenY = e.originalY + offsetY;
    Call<void>(anchoredSet_, e.rect, Vector2{e.writtenX, e.writtenY});
    e.offset = true;
}

void Aim::RestoreElement(Element& e) {
    if (!e.offset) return;
    e.offset = false;
    if (!e.rect || rt_.Destroyed(e.rect)) return;
    // Put back only what is still ours; a value the game wrote since stands.
    const Vector2 live = Call<Vector2>(anchoredGet_, e.rect);
    if (live.x == e.writtenX && live.y == e.writtenY) Call<void>(anchoredSet_, e.rect, Vector2{e.originalX, e.originalY});
}

void Aim::RestoreOwnUnless(int player, const Value& reticle) {
    auto it = own_.find(player);
    if (it == own_.end() || !it->second.offset) return;
    if (!reticle.Null() && engine_.TransformOfValue(reticle) == it->second.rect) return;
    RestoreElement(it->second);
}

void Aim::RestoreOwn(int player) {
    auto it = own_.find(player);
    if (it != own_.end()) RestoreElement(it->second);
}

void Aim::Point(il::Object* cam, bool seen, float ndcX, float ndcY, const Vector3& aimInView) {
    if (!pixelRect_) return;
    const Rect drawn = Call<Rect>(pixelRect_, cam);
    // Kept this far inside the view, as blue-prince-headtracking's AimReticle.cs:12,82-83 does.
    constexpr float kEdgeMargin = 24.f;
    pointerOn_ = PointerPixels(seen, ndcX, ndcY, aimInView, drawn.x, drawn.y, drawn.width, drawn.height, kEdgeMargin, pointerX_, pointerY_);
    if (!pointerOn_) once_.Line("pointer|small", "reticle: the view is too small to place the pointer in, so the game's own position stands");
}

bool Aim::PointerAt(float& x, float& y) const {
    if (!pointerOn_) return false;
    x = pointerX_;
    y = pointerY_;
    return true;
}

void Aim::Restore() {
    pointerOn_ = false;
    for (Element& e : elements_) RestoreElement(e);
}

void Aim::RestoreAll() {
    Restore();
    for (auto& [player, e] : own_) RestoreElement(e);
}

}  // namespace uht::unity
