// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "once_log.h"
#include "profile.h"
#include "runtime.h"
#include "stereo_engine.h"
#include "unity_engine.h"
#include "unity_math.h"

// What the head carries ([[follow]]: a torch, a headlamp), the body it turns
// ([head]: the character's head bone) and the player's own head meshes hidden
// from the eye ([hide]); the Mono host's Runtime/Body.cs. Each is put on with the
// pose and taken off with it, and nothing compounds.
namespace uht::unity {

// The move the head makes this frame: tracked = turn * clean about the clean eye.
struct HeadMove {
    Vector3 cleanEye{};
    Vector3 trackedEye{};
    Quaternion turn{0, 0, 0, 1};
};

class Body {
public:
    Body(Runtime& rt, Engine& engine, const profile::Profile& profile, const Runtime::Roots& roots);

    // Before the tracked camera renders: every [[follow]] turns with the head, by LightMultiplier.
    void CarryFollows(const HeadMove& move);
    // After it rendered: the game gets its own transforms back.
    void DropFollows();

    // Once a frame, after the game's animation: the character's head turns as the player's
    // does. `animator` is the first-person character's, or null to look above the camera.
    void TurnHead(il::Object* cam, il::Object* animator, bool applying, const Quaternion& turn);
    void CameraChanged() { boneFor_ = nullptr; }

    // Before the render: a character's drawn body turned to face `yaw`. DropBody gives the game
    // its own facing back once the camera has rendered.
    void FaceBody(il::Object* transform, const Quaternion& yaw);
    void DropBody();

    // The player's own head meshes cast shadows only while `applying`: while the pose is on, or
    // with [first_person] only at the eye.
    void HideOwnHead(bool applying);

    // The first humanoid Animator under a body's transform, or null.
    il::Object* AnimatorUnder(il::Object* transform);
    // A humanoid Animator's bone by its HumanBodyBones name, or null.
    il::Object* Bone(il::Object* animator, const std::string& name);

private:
    struct Carried {
        Vector3 position;
        Quaternion rotation;
    };

    // [head]'s bone for `cam`, kept only where turning it does not turn the camera too.
    void FindBone(il::Object* cam, il::Object* animator);
    // The Animator [head]'s bone is on: the one the profile names where it names one, else `animator`, else the one the camera belongs to.
    il::Object* HeadAnimator(il::Object* cam, il::Object* animator);
    il::Object* HumanoidAbove(il::Object* transform);
    bool IsHuman(il::Object* animator);
    bool Animation();

    Runtime& rt_;
    Engine& engine_;
    const profile::Profile& profile_;
    const Runtime::Roots& roots_;

    // [[follow]]: each carried transform with what the game gave it.
    std::vector<std::pair<il::Object*, Carried>> carried_;

    // [head]: the bone found for the camera `boneFor_`, the game's own rotation of it and the one written over that.
    il::Object* bone_ = nullptr;
    il::Object* boneFor_ = nullptr;
    Quaternion boneOwn_{0, 0, 0, 1};
    Quaternion boneWritten_{0, 0, 0, 1};
    bool boneTurned_ = false;
    bool boneRefused_ = false;
    unsigned long long nextBoneLook_ = 0;

    // Looked up the first time a bone is asked for; a build that stripped them has no bones to turn.
    bool animationLooked_ = false;
    il::Class* animator_ = nullptr;
    const il::Method* isHuman_ = nullptr;
    const il::Method* boneTransform_ = nullptr;
    il::Class* humanBodyBones_ = nullptr;
    std::unordered_map<std::string, int> boneIds_;

    // The body drawn facing the view, the game's own rotation of it and the one written over that.
    il::Object* faced_ = nullptr;
    std::uint32_t facedHandle_ = 0;
    Quaternion facedOwn_{0, 0, 0, 1};
    Quaternion facedWritten_{0, 0, 0, 1};

    // [hide]: each renderer made shadows-only with the mode the game gave it. Nothing in the game
    // has to hold a Renderer's managed object, so a GC handle does while it is listed.
    struct Hidden {
        il::Object* renderer;
        int mode;
        GcHold hold;
    };
    il::Class* renderer_ = nullptr;
    const il::Method* shadowGet_ = nullptr;
    const il::Method* shadowSet_ = nullptr;
    std::vector<Hidden> hidden_;
    unsigned long long nextHideLook_ = 0;

    OnceLog once_;
};

}  // namespace uht::unity
