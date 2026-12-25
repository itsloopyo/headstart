// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "body.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "live_light.h"
#include "vector3.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

// ShadowCastingMode.ShadowsOnly.
constexpr int kShadowsOnly = 3;
// A character can spawn after its camera: a miss is looked at again this often.
constexpr unsigned long long kLookAgainMs = 1000;
// A [hide] with no names looks again this often, so a hat put on is in view no longer than that.
constexpr unsigned long long kHideAgainMs = 250;

// Unity's Quaternion == : the same rotation to within float error.
bool Same(const Quaternion& a, const Quaternion& b) {
    return std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) > 0.999999f;
}

}  // namespace

Body::Body(Runtime& rt, Engine& engine, const profile::Profile& profile, const Runtime::Roots& roots)
    : rt_(rt), engine_(engine), profile_(profile), roots_(roots) {
    if (profile_.hide) {
        renderer_ = rt_.Require(kCoreModule, "UnityEngine", "Renderer");
        shadowGet_ = rt_.RequireMethod(renderer_, "get_shadowCastingMode", {}, false);
        shadowSet_ = rt_.RequireMethod(renderer_, "set_shadowCastingMode", {"UnityEngine.Rendering.ShadowCastingMode"}, false);
    }
}

void Body::CarryFollows(const HeadMove& move) {
    if (!carried_.empty()) return;
    for (const profile::Follow& f : profile_.follows) {
        const PathValue v = rt_.Evaluate(f.component, roots_);
        if (!v.Ok()) {
            once_.Line("follow|" + f.component.text + "|" + v.detail, "follow: " + f.component.text + " unreadable: " + v.detail);
            continue;
        }
        il::Object* t = engine_.TransformOfValue(v.value);
        if (!t || std::any_of(carried_.begin(), carried_.end(), [t](const auto& c) { return c.first == t; })) continue;
        const Carried c{engine_.Position(t), engine_.Rotation(t)};
        const Quaternion scaled = ScaleTurn(move.turn, uht::view::LightMultiplier());
        const Vector3 turned = Rotate(scaled, Difference(c.position, move.cleanEye));
        engine_.SetPosition(t, Sum(move.trackedEye, turned));
        engine_.SetRotation(t, Mul(scaled, c.rotation));
        carried_.emplace_back(t, c);
        const std::string carried = "follow carried|" + f.component.text;
        if (!once_.Said(carried))
            once_.Line(carried, "follow: " + f.component.text + " (" + engine_.Name(t) + ") turns with the head at " + std::to_string(uht::view::LightMultiplier()) + "x");
    }
}

void Body::DropFollows() {
    for (const auto& [t, c] : carried_) {
        if (rt_.Destroyed(t)) continue;
        engine_.SetPosition(t, c.position);
        engine_.SetRotation(t, c.rotation);
    }
    carried_.clear();
}

bool Body::Animation() {
    if (animationLooked_) return animator_ && isHuman_ && boneTransform_ && humanBodyBones_;
    animationLooked_ = true;
    animator_ = rt_.Find("UnityEngine.Animator");
    humanBodyBones_ = rt_.Find("UnityEngine.HumanBodyBones");
    if (animator_) {
        isHuman_ = rt_.MethodOf(animator_, "get_isHuman", std::vector<std::string>{}, false);
        boneTransform_ = rt_.MethodOf(animator_, "GetBoneTransform", std::vector<std::string>{"UnityEngine.HumanBodyBones"}, false);
    }
    if (!animator_ || !isHuman_ || !boneTransform_ || !humanBodyBones_) {
        log::Line("head: this build has no Animator.isHuman or Animator.GetBoneTransform, so there is no humanoid bone to find");
        return false;
    }
    return true;
}

il::Object* Body::AnimatorUnder(il::Object* transform) {
    if (!Animation()) return nullptr;
    for (il::Object* a : engine_.ComponentsInChildren(transform, animator_))
        if (IsHuman(a)) return a;
    return nullptr;
}

bool Body::IsHuman(il::Object* animator) { return Call<bool>(isHuman_, animator); }

il::Object* Body::Bone(il::Object* animator, const std::string& name) {
    // GetBoneTransform throws on an Animator with no humanoid avatar (Jump Space's rig).
    if (!Animation() || !IsHuman(animator)) return nullptr;
    auto it = boneIds_.find(name);
    if (it == boneIds_.end()) {
        il::Field* f = rt_.Api().class_get_field_from_name(humanBodyBones_, name.c_str());
        if (!f || !(rt_.Api().field_get_flags(f) & il::kFieldLiteral))
            throw std::runtime_error("UnityEngine.HumanBodyBones has no bone named " + name);
        std::int32_t id = 0;
        rt_.Api().field_static_get_value(f, &id);
        it = boneIds_.emplace(name, id).first;
    }
    il::Object* bone = Call<il::Object*>(boneTransform_, animator, it->second);
    return bone && !rt_.Destroyed(bone) ? bone : nullptr;
}

// The humanoid Animator the camera belongs to: on one of its parents, or under the topmost of them.
il::Object* Body::HumanoidAbove(il::Object* transform) {
    if (!Animation()) return nullptr;
    il::Object* top = transform;
    for (il::Object* p = transform; p; p = engine_.Parent(p)) {
        top = p;
        il::Object* a = engine_.ComponentOf(p, animator_);
        if (a && IsHuman(a)) return a;
    }
    for (il::Object* a : engine_.ComponentsInChildren(top, animator_))
        if (IsHuman(a)) return a;
    return nullptr;
}

il::Object* Body::HeadAnimator(il::Object* cam, il::Object* animator) {
    const profile::Head& h = profile_.head;
    if (!h.animator) {
        // In first person the camera is not part of the character; the character is.
        return animator ? animator : HumanoidAbove(engine_.TransformOf(cam));
    }
    const PathValue v = rt_.Evaluate(*h.animator, roots_);
    if (!v.Ok() || v.value.Null()) return nullptr;
    if (Animation() && (v.value.klass == animator_ || rt_.Api().class_is_subclass_of(v.value.klass, animator_, false))) return v.value.object;
    if (il::Object* t = engine_.TransformOfValue(v.value)) return AnimatorUnder(t);
    return animator;
}

void Body::FindBone(il::Object* cam, il::Object* animator) {
    boneFor_ = cam;
    bone_ = nullptr;
    boneTurned_ = false;
    boneRefused_ = false;
    nextBoneLook_ = GetTickCount64() + kLookAgainMs;
    const profile::Head& h = profile_.head;
    if (h.bonePath) {
        const PathValue v = rt_.Evaluate(*h.bonePath, roots_);
        bone_ = v.Ok() ? engine_.TransformOfValue(v.value) : nullptr;
    } else if (il::Object* a = HeadAnimator(cam, animator)) {
        bone_ = Bone(a, h.bone);
    }
    const std::string camName = engine_.Name(cam);
    if (!bone_) {
        const std::string what = h.bonePath ? h.bonePath->text : h.bone + " bone";
        once_.Line("head|" + camName, "head: no " + what + " found for camera " + camName + " yet, the body's head stays as the game poses it");
        return;
    }
    if (engine_.IsChildOf(engine_.TransformOf(cam), bone_)) {
        log::Line("head: camera %s hangs under %s, so turning it would turn the view twice; the body's head stays as the game poses it",
                  camName.c_str(), engine_.Name(bone_).c_str());
        bone_ = nullptr;
        boneRefused_ = true;
        return;
    }
    log::Line("head: %s turns with the player's head", engine_.Name(bone_).c_str());
}

void Body::TurnHead(il::Object* cam, il::Object* animator, bool applying, const Quaternion& turn) {
    const profile::Head& h = profile_.head;
    if (!h.enabled || !cam) return;
    const bool boneGone = !bone_ || rt_.Destroyed(bone_);
    // A rotation the game did not touch since the last write is the game's own one with the
    // turn on it; put the game's back first, before a new camera looks for its own bone.
    if (boneTurned_ && !boneGone && Same(engine_.LocalRotation(bone_), boneWritten_)) engine_.SetLocalRotation(bone_, boneOwn_);
    boneTurned_ = false;
    if (boneFor_ != cam || (boneGone && !boneRefused_ && GetTickCount64() >= nextBoneLook_)) FindBone(cam, animator);
    if (!bone_ || rt_.Destroyed(bone_)) return;
    if (!applying) return;
    boneOwn_ = engine_.LocalRotation(bone_);
    engine_.SetRotation(bone_, Mul(ScaleTurn(turn, static_cast<float>(h.multiplier)), engine_.Rotation(bone_)));
    boneWritten_ = engine_.LocalRotation(bone_);
    boneTurned_ = true;
}

void Body::FaceBody(il::Object* transform, const Quaternion& yaw) {
    DropBody();
    const Quaternion own = engine_.Rotation(transform);
    faced_ = transform;
    facedHandle_ = rt_.Api().gchandle_new(transform, false);
    facedOwn_ = engine_.LocalRotation(transform);
    engine_.SetRotation(transform, Mul(Mul(yaw, Inverse(Yaw(FacingYaw(own)))), own));
    facedWritten_ = engine_.LocalRotation(transform);
}

void Body::DropBody() {
    if (!faced_) return;
    il::Object* t = faced_;
    faced_ = nullptr;
    rt_.Api().gchandle_free(facedHandle_);
    if (!rt_.Destroyed(t) && Same(engine_.LocalRotation(t), facedWritten_)) engine_.SetLocalRotation(t, facedOwn_);
}

void Body::HideOwnHead(bool applying) {
    if (!profile_.hide) return;
    if (!applying) {
        while (!hidden_.empty()) {
            const Hidden h = std::move(hidden_.back());
            hidden_.pop_back();
            if (!rt_.Destroyed(h.renderer)) Call<void>(shadowSet_, h.renderer, h.mode);
        }
        nextHideLook_ = 0;
        return;
    }
    const std::vector<std::string>& names = profile_.hide->names;
    // With no names everything under the paths goes, and a head or hat the game swaps in is
    // found by looking again.
    if (names.empty() ? GetTickCount64() < nextHideLook_ : !hidden_.empty()) return;
    nextHideLook_ = GetTickCount64() + kHideAgainMs;
    std::erase_if(hidden_, [this](const Hidden& h) { return rt_.Destroyed(h.renderer); });
    std::string seen, looked;
    for (const MemberPath& path : profile_.hide->under) {
        const PathValue v = rt_.Evaluate(path, roots_);
        il::Object* under = v.Ok() ? engine_.TransformOfValue(v.value) : nullptr;
        if (!under) continue;
        looked += (looked.empty() ? "" : ", ") + engine_.Name(under);
        const std::vector<il::Object*> renderers = engine_.ComponentsInChildren(under, renderer_);
        // Asking for a name may have the garbage collector run, and nothing else keeps those still to come.
        std::vector<GcHold> holds;
        for (il::Object* r : renderers) holds.emplace_back(rt_.Api(), r);
        for (il::Object* r : renderers) {
            if (std::any_of(hidden_.begin(), hidden_.end(), [r](const Hidden& h) { return h.renderer == r; })) continue;
            const std::string name = engine_.Name(r);
            seen += (seen.empty() ? "" : ", ") + name;
            if (!names.empty() && std::find(names.begin(), names.end(), name) == names.end()) continue;
            hidden_.push_back({r, Call<int>(shadowGet_, r), GcHold(rt_.Api(), r)});
            Call<void>(shadowSet_, r, kShadowsOnly);
            once_.Line("hide|" + name, "hide: " + name + " casts only its shadow " + (profile_.firstPerson ? "at the eye" : "while the pose is on"));
        }
    }
    // The renderers' names are what a profile has to name, and nothing else shows them.
    if (hidden_.empty() && !looked.empty())
        once_.Line("hide|none|" + looked, "hide: nothing under " + looked + " is hidden by [hide]; the renderers there: " + (seen.empty() ? "none" : seen));
}

}  // namespace uht::unity
