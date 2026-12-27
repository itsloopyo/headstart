// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/camera/lean_clamp.h>

#include "once_log.h"
#include "pose_applier.h"
#include "profile.h"
#include "runtime.h"
#include "unity_engine.h"
#include "unity_math.h"

// Where the head pose meets the game's world: the sweep that keeps a lean out
// of walls ([collision]), and the game's crosshair moved onto where the clean
// aim lands in the tracked view ([aim], [reticle]). Physics.SphereCast and
// Physics.Raycast report the nearest hit only, so the mask keeps the player's
// own colliders out; a profile's skip is refused at load. The aim ray is cast
// for [reticle] and for the free look marker ([ads]).
namespace uht::unity {

class Aim {
public:
    Aim(Runtime& rt, Engine& engine, const profile::Profile& profile, const Runtime::Roots& roots);

    // The masks from the profile's paths; read again every second, since the game may build its own late.
    void ReadMasks();

    // The lean sweep for PoseApplier, in the shared frame.
    view::LeanQuery Query() { return Query(static_cast<float>(profile_.collision.radiusCm / 100.0)); }
    // The same with a head of another size, in the game's units.
    view::LeanQuery Query(float radius) {
        leanRadius_ = radius;
        return {&Aim::Sweep, this};
    }

    // Where the clean aim lands in the tracked view, NDC x right and y up; false
    // when it is behind the eye. The crosshair and the free look marker both
    // take this one projection. `ahead` is how far in front of the eye it is.
    bool Project(il::Object* cam, const Vector3& eye, const Quaternion& rotation, const Matrix4x4& trackedView, float& ndcX, float& ndcY,
                 float& ahead);
    // The point of the world that lands on, for [reticle] or [ads].
    Vector3 PointOn(const Vector3& eye, const Quaternion& rotation, float vrReach = 0);
    // Project in a game whose profile asks for no aim: looks up what it needs. Throws where the build stripped it.
    void FindProjection();
    // GameFov: the projection is the game's own until the camera renders, so a point is put
    // through it with x and y scaled by tan(game/2)/tan(drawn/2), the view drawn at GameFov.
    // 1 draws at the game's own FOV.
    void SetFovScale(float scale) { fovScale_ = scale; }
    // A world point through the tracked view, to NDC; false behind the eye.
    bool ProjectPoint(il::Object* cam, const Vector3& point, const Matrix4x4& trackedView, float& ndcX, float& ndcY, float& ahead);
    // The clean aim (eye and facing), and the views a crosshair on a world-space canvas drawn by
    // the player's camera is placed through (worldToCameraMatrix values): the game's own camera,
    // which it lays the crosshair out for, and the tracked view the camera draws.
    struct View {
        Vector3 eye;
        Quaternion rotation;
        Matrix4x4 clean;
        Matrix4x4 tracked;
    };
    // The cameras the head pose moves this frame, and whether it moves their transforms (else
    // their view matrix alone): a world-space canvas they carry moves with them.
    void SetPosed(std::function<bool(il::Object*)> posed, bool posesTransform) {
        posed_ = std::move(posed);
        posesTransform_ = posesTransform;
    }
    // The crosshair onto a projected aim. NDC spans `cam`'s viewport, which in a
    // split screen is a part of the canvas the crosshair is on.
    void Place(il::Object* cam, const View& view, float ndcX, float ndcY);
    // Out of the picture, where something else shows the aim.
    void PlaceAway(il::Object* cam, const View& view) {
        pointerOn_ = false;
        Place(cam, view, kAway, kAway);
    }
    // The last Place found a crosshair it could not move, and holds the head pose for it.
    bool Stuck() const { return stuck_; }
    // [players] reticle: player `player`'s own crosshair, read on its item, onto that
    // player's projected aim; `where` names it in the log.
    void PlaceOwn(int player, il::Object* cam, const View& view, const Value& reticle, const std::string& where, float ndcX, float ndcY);
    void PlaceOwnAway(int player, il::Object* cam, const View& view, const Value& reticle, const std::string& where) {
        PlaceOwn(player, cam, view, reticle, where, kAway, kAway);
    }
    // That player's crosshair back where the game put it.
    void RestoreOwn(int player);
    // That player's crosshair back where the game put it unless it is still `reticle`: run for
    // every player before any is placed, so one handed to another player is first put back.
    void RestoreOwnUnless(int player, const Value& reticle);
    // [reticle] pointer: where the game draws its own pointer this frame. On the
    // projected aim when it is in front of the eye, else at the view's edge on the
    // side the aim is; `aimInView` is the clean aim's direction in the tracked view.
    void Point(il::Object* cam, bool seen, float ndcX, float ndcY, const Vector3& aimInView);
    // In screen pixels from the bottom left; false when the game's own position stands.
    bool PointerAt(float& x, float& y) const;
    // [reticle]'s crosshair and pointer back where the game put them.
    void Restore();
    // That and every player's own crosshair.
    void RestoreAll();

private:
    // Off every screen, in NDC.
    static constexpr float kAway = 8;
    struct Element {
        il::Object* rect = nullptr;
        il::Object* canvas = nullptr;
        il::Object* canvasRect = nullptr;
        float originalX = 0, originalY = 0;
        float writtenX = 0, writtenY = 0;
        bool offset = false;
        // On a world-space canvas: the camera that draws it, looked for again when the number of
        // cameras changes, it goes, or every kRepickFrames frames while none is found.
        il::Object* drawnBy = nullptr;
        bool drawerPosed = false;
        int camerasAtPick = -1;
        int pickedAt = 0;
        bool hiddenSaid = false;
    };
    struct Vector2 {
        float x, y;
    };
    struct Rect {
        float x, y, width, height;
    };

    // The lean sweep where [collision] is on, and the aim ray where `aimRay` asks for it.
    void FindCasts(bool aimRay);
    void FindTarget();
    void FindReticlePlacement();
    void FindLayerNames();
    static cameraunlock::camera::LeanObstruction Sweep(void* self, const cameraunlock::math::Vec3& start,
                                                       const cameraunlock::math::Vec3& direction, float maxDistance);
    int Mask(const std::vector<MemberPath>& paths, const std::vector<std::string>& layers,
             const std::vector<std::string>& exclude, const char* what);
    int LayerBit(const std::string& name, const char* what);
    bool Trace(const il::Method* m, bool sphere, const Vector3& origin, float radius, const Vector3& direction, float maxDistance,
               int mask, int triggers, float& distance);
    // [aim] target: how far down the clean aim the game's own pick lies; false when
    // the game has picked nothing, or the pick is not in front of the eye.
    bool TargetDistance(const Vector3& eye, const Vector3& forward, float min, float reach, float& distance);
    // Each says why a crosshair that is there could not be moved, "" when it was moved or
    // there is none this frame.
    std::string PlaceElement(Element& e, il::Object* cam, const View& view, const MemberPath& path, float ndcX, float ndcY);
    std::string PlaceValue(Element& e, il::Object* cam, const View& view, const Value& v, const std::string& where, float ndcX, float ndcY);
    // The move in the parent's units from where the camera that draws `e`'s world-space canvas
    // shows the view's centre on its plane to where it shows the aim. "" when it moves, else why not.
    // `lasting` is false for a reason that comes and goes with the view.
    std::string WorldOffset(Element& e, il::Object* cam, const View& view, float ndcX, float ndcY, float& x, float& y, bool& lasting);
    // The camera that draws `e`'s world-space canvas over `cam`'s view, or null.
    il::Object* DrawingCamera(Element& e, il::Object* cam);
    // The methods a world-space canvas needs; "" when the game has them all, else what it lacks.
    const std::string& FindWorldPlacement();
    // `cam`'s projection as it is drawn, at GameFov's scale.
    Matrix4x4 DrawnProjection(il::Object* cam);
    // Says once that the path reaches `e`, and once if what it reaches is not drawn.
    void SayPlaced(Element& e, const std::string& where);
    // The root Canvas above `e.rect`, into `e`; none leaves `e.canvasRect` null.
    void FindCanvas(Element& e);
    // `cam`'s share of the canvas `e` is on, across and up; false when the canvas or the
    // camera's texture has no pixels. `area` is the canvas's rect.
    bool CameraShare(const Element& e, il::Object* cam, const Rect& area, Vector2& share);
    // `e` to `offsetX`, `offsetY` from where the game put it, in the canvas's units.
    void MoveElement(Element& e, float offsetX, float offsetY);
    void RestoreElement(Element& e);

    Runtime& rt_;
    Engine& engine_;
    const profile::Profile& profile_;
    const Runtime::Roots& roots_;

    // The lean sweep, the aim ray and where a RaycastHit keeps its distance.
    const il::Method* sphereCast_ = nullptr;
    const il::Method* raycast_ = nullptr;
    std::size_t hitDistance_ = 0;
    const il::Method* nameToLayer_ = nullptr;
    int leanMask_ = 0;
    float leanRadius_ = 0;
    int aimMask_ = 0;

    // [aim] target.
    il::Class* collider_ = nullptr;
    const il::Method* colliderRaycast_ = nullptr;
    const il::Method* colliderBounds_ = nullptr;
    bool targetOff_ = false;

    // The projection onto the drawn view.
    const il::Method* projection_ = nullptr;
    float fovScale_ = 1.0f;

    // The crosshairs moved onto the aim: [reticle]'s elements and each player's own.
    il::Class* rectTransform_ = nullptr;
    const il::Method* anchoredGet_ = nullptr;
    const il::Method* anchoredSet_ = nullptr;
    const il::Method* rect_ = nullptr;
    il::Object* canvasType_ = nullptr;
    const il::Method* canvasScale_ = nullptr;
    const il::Method* canvasMode_ = nullptr;
    const il::Method* getComponent_ = nullptr;
    const il::Method* parent_ = nullptr;
    const il::Method* lossyScale_ = nullptr;
    const il::Method* pixelWidth_ = nullptr;
    const il::Method* pixelHeight_ = nullptr;
    const il::Method* pixelRect_ = nullptr;
    const il::Method* targetTexture_ = nullptr;
    const il::Method* textureWidth_ = nullptr;
    const il::Method* textureHeight_ = nullptr;
    // World-space canvases, looked up the first time one is met.
    bool worldLooked_ = false;
    std::string worldMissing_;
    const il::Method* worldToCamera_ = nullptr;
    const il::Method* camerasCount_ = nullptr;
    const il::Method* cullingMask_ = nullptr;
    const il::Method* cameraRect_ = nullptr;
    const il::Method* depth_ = nullptr;
    const il::Method* nearClip_ = nullptr;
    const il::Method* farClip_ = nullptr;
    const il::Method* activeAndEnabled_ = nullptr;
    const il::Method* gameObject_ = nullptr;
    const il::Method* layer_ = nullptr;
    const il::Method* position_ = nullptr;
    const il::Method* forward_ = nullptr;
    const il::Method* inverseTransformPoint_ = nullptr;
    const il::Method* isChildOf_ = nullptr;
    const il::Method* activeInHierarchy_ = nullptr;
    std::function<bool(il::Object*)> posed_;
    bool posesTransform_ = false;
    std::vector<Element> elements_;
    std::unordered_map<int, Element> own_;
    bool stuck_ = false;

    // [reticle] pointer.
    bool pointerOn_ = false;
    float pointerX_ = 0, pointerY_ = 0;

    OnceLog once_;
};

}  // namespace uht::unity
