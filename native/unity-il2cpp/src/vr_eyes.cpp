// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr_eyes.h"

#include <algorithm>
#include <cstring>

#include "vector3.h"
#include "vr_lens.h"

namespace uht::unity {
namespace {

constexpr Rect kWhole{0, 0, 1, 1};

bool Same(const Matrix4x4& a, const Matrix4x4& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }
bool Same(const Rect& a, const Rect& b) { return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height; }

}  // namespace

VrEyes::Own& VrEyes::Remember(il::Object* cam) {
    const auto at = std::find_if(own_.begin(), own_.end(), [cam](const Own& o) { return o.cam == cam; });
    if (at != own_.end()) return *at;
    Own o{cam, GcHold(rt_.Api(), cam)};
    o.part = calls_.Rect(cam);
    own_.push_back(std::move(o));
    return own_.back();
}

void VrEyes::RememberLens(Own& o) const {
    il::Object* const cam = o.cam;
    o.sees = true;
    o.nearPlane = engine_.NearClip(cam);
    o.field = engine_.FieldOfView(cam);
    o.view = calls_.View(cam);
    o.projection = calls_.Projection(cam);
    o.nonJittered = vr_.NonJittered(cam);
    o.culling = vr_.Culling(cam);
    vr_.ResetView(cam);
    o.looks = !Same(calls_.View(cam), o.view);
    if (o.looks) calls_.SetView(cam, o.view);
    vr_.ResetProjection(cam);
    o.projects = !Same(calls_.Projection(cam), o.projection);
    if (o.projects) vr_.SetProjection(cam, o.projection);
    // From here on what is drawn follows from the eye's place and lens. With a matrix of its own for that a camera
    // leaves out the shadows of what it does not see itself (Sons of the Forest's trees).
    vr_.ResetCulling(cam);
    o.culls = !Same(vr_.Culling(cam), o.culling);
}

// `cam` and what hangs under it, unless it went along with another already.
void VrEyes::Follow(il::Object* cam) {
    const auto stand = [this](il::Object* t, bool goes) {
        GcHold hold(rt_.Api(), t);
        stood_.push_back({t, calls_.LocalPosition(t), vr_.LocalRotation(t), {engine_.Position(t), engine_.Rotation(t)}, goes, std::move(hold)});
    };
    il::Object* top = engine_.TransformOf(cam);
    if (std::any_of(stood_.begin(), stood_.end(), [top](const Stood& s) { return s.transform == top; })) return;
    stand(top, true);
    std::vector<il::Object*> riders;
    // Each before anything else is asked for: that may allocate, and nothing else keeps them.
    const std::vector<il::Object*> cameras = engine_.ComponentsInChildren(cam, engine_.CameraClass(), true);
    std::vector<GcHold> holds;
    for (il::Object* c : cameras) holds.emplace_back(rt_.Api(), c);
    for (il::Object* c : cameras) {
        Own& o = Remember(c);
        // One that is followed itself may hang under another that is, and its culling matrix is reset by then.
        if (!o.sees && !engine_.Orthographic(c)) RememberLens(o);
        if (c == cam) continue;
        riders.push_back(engine_.TransformOf(c));
        holds.emplace_back(rt_.Api(), riders.back());
    }
    EachUnder(
        top, riders,
        [this](il::Object* parent, auto&& each) {
            for (int i = 0, n = calls_.ChildCount(parent); i < n; ++i) each(calls_.Child(parent, i));
        },
        stand);
}

void VrEyes::Begin(const std::vector<il::Object*>& follow, const std::vector<il::Object*>& views, const std::vector<bool>& toScreen, const Near& nearest) {
    End();
    for (il::Object* c : follow) Follow(c);
    // Black bars are for the shape of a monitor.
    const Rect bars = calls_.Rect(follow.front());
    for (std::size_t i = 0; i < views.size(); ++i) {
        Own& o = Remember(views[i]);
        o.toScreen = toScreen[i];
        if (o.toScreen && Same(o.part, bars)) calls_.SetRect(o.cam, kWhole);
    }
    for (Own& o : own_) o.eyeNear = std::min(o.cam == follow.front() ? nearest.first : o.nearPlane, nearest.most);
}

void VrEyes::LookFrom(const Eye& eye) {
    eye_ = eye;
    atEye_ = true;
    for (const Own& o : own_)
        if (o.toScreen && !rt_.Destroyed(o.cam)) vr_.SetTarget(o.cam, eye.target);
    const Placed from = stood_.front().at;
    const Quaternion turn = Mul(eye.at.rotation, Inverse(from.rotation));
    for (const Stood& s : stood_) {
        if (rt_.Destroyed(s.transform)) continue;
        engine_.SetPosition(s.transform, s.goes ? Sum(eye.at.position, Rotate(turn, Difference(s.at.position, from.position))) : s.at.position);
        engine_.SetRotation(s.transform, s.goes ? Mul(turn, s.at.rotation) : s.at.rotation);
    }
    const Matrix4x4 back = Mul(Trs(from.position, from.rotation), RigidInverse(Trs(eye.at.position, eye.at.rotation)));
    for (const Own& o : own_) {
        if (!o.sees || rt_.Destroyed(o.cam)) continue;
        if (o.looks) calls_.SetView(o.cam, Mul(o.view, back));
        engine_.SetNearClip(o.cam, o.eyeNear);
        vr_.SetField(o.cam, eye.field);
        PutLens(o, LensOf(o));
    }
}

Matrix4x4 VrEyes::LensOf(const Own& o) const { return eye_.lens(o.eyeNear, vr_.Far(o.cam)); }

void VrEyes::PutLens(const Own& o, const Matrix4x4& lens) const {
    vr_.SetProjection(o.cam, lens);
    // It follows the projection until something has set it by itself.
    if (!Same(vr_.NonJittered(o.cam), lens)) vr_.SetNonJittered(o.cam, lens);
}

void VrEyes::CentreLens(bool centred) {
    const Own& o = own_.front();
    if (!o.sees || rt_.Destroyed(o.cam)) return;
    PutLens(o, centred ? CentredLens(LensOf(o), eye_.field, eye_.aspect) : LensOf(o));
}

void VrEyes::BeforeCamera(il::Object* cam) {
    if (!atEye_) return;
    for (const Own& o : own_) {
        if (o.cam != cam || !o.sees) continue;
        PutLens(o, LensOf(o));
        // The game may have set one since.
        vr_.ResetCulling(cam);
    }
}

void VrEyes::PutBack(const Own& o) const {
    // First of all, as what follows is worked out for the shape of what it draws into.
    if (o.toScreen) vr_.SetTarget(o.cam, nullptr);
    calls_.SetRect(o.cam, o.part);
    if (!o.sees) return;
    engine_.SetNearClip(o.cam, o.nearPlane);
    vr_.SetField(o.cam, o.field);
    vr_.ResetView(o.cam);
    if (o.looks) calls_.SetView(o.cam, o.view);
    vr_.ResetProjection(o.cam);
    if (o.projects) vr_.SetProjection(o.cam, o.projection);
    if (!Same(vr_.NonJittered(o.cam), o.nonJittered)) vr_.SetNonJittered(o.cam, o.nonJittered);
    vr_.ResetCulling(o.cam);
    if (o.culls) vr_.SetCulling(o.cam, o.culling);
}

void VrEyes::End() {
    atEye_ = false;
    // What the game's own callbacks did about these pictures goes with them.
    for (const Stood& s : stood_) {
        if (rt_.Destroyed(s.transform)) continue;
        calls_.SetLocalPosition(s.transform, s.local);
        vr_.SetLocalRotation(s.transform, s.localTurn);
    }
    stood_.clear();
    for (const Own& o : own_)
        if (!rt_.Destroyed(o.cam)) PutBack(o);
    own_.clear();
}

}  // namespace uht::unity
