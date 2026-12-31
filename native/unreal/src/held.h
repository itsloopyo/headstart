// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "follow.h"
#include "profile.h"
#include "skeleton.h"

// [held]: what the player's character holds to read. A game shows it by tilting its camera down at the hands. In a headset
// the view stays level and the player's own neck has to do that. So while such a thing is held it is turned round the eye,
// with the arms that hold it: up by most of what the camera is tilted, and to the middle of the player's view. It is turned for the picture alone: the game's
// camera, and what the player picks and drags with it, stay as they are.
namespace uht::held {

namespace cu = ::cameraunlock::unreal;
namespace head_bones = ::cameraunlock::camera::head_bones;
using head_bones::Xf;

// How much of the turn is made, 0 to 1. It comes and goes with the thing that is held, and not from one frame to the next.
class Ease {
public:
    // `step` is the seconds since the last frame.
    double Next(bool holds, double step);

private:
    double at_ = 0;
};

inline double Ease::Next(bool holds, double step) {
    // A frame that took longer moves it no further than this, or a hitch would be a jump.
    constexpr double kEaseSeconds = 0.25, kLongestStep = 0.1, kLeast = 0.002;
    at_ += ((holds ? 1 : 0) - at_) * (1 - std::exp(-std::clamp(step, 0.0, kLongestStep) / kEaseSeconds));
    if (!holds && at_ < kLeast) at_ = 0;
    return at_;
}

// What the game's camera has before it at the yaw `from` is turned round `eye` to the yaw `to`, and up by `degrees`, and
// goes up with an eye that is `rise` over it.
inline Xf Turned(const cu::FVector& eye, double from, double to, double degrees, const cu::FVector& rise) {
    const cu::FQuat4d q = cu::QuatMul(cu::QuatFromEulerDeg(0, to, 0),
                                      cu::QuatMul(cu::QuatFromEulerDeg(degrees, 0, 0), cu::QuatInv(cu::QuatFromEulerDeg(0, from, 0))));
    const cu::FVector r = cu::QuatRotateVec(q, eye);
    return {q, {eye.X - r.X + rise.X, eye.Y - r.Y + rise.Y, eye.Z - r.Z + rise.Z}};
}

// Moves `arms`, and all below them, by `turn` of the world. False, with nothing moved, when the skeleton lacks one of them.
inline bool TurnArms(const skeleton::Skeleton& s, const Xf& turn, const Xf& meshToWorld, const std::vector<std::string>& arms, std::vector<Xf>& pose,
              std::vector<bool>& moved) {
    std::vector<int> roots;
    for (const std::string& name : arms) {
        const int bone = s.Find(name);
        if (bone < 0) return false;
        roots.push_back(bone);
    }
    Xf by = head_bones::Compose(head_bones::Inverse(meshToWorld), head_bones::Compose(turn, meshToWorld));
    by.t = {by.t.X / s.scale.X, by.t.Y / s.scale.Y, by.t.Z / s.scale.Z};
    for (std::size_t i = 0; i < pose.size(); ++i) {
        if (std::ranges::none_of(roots, [&](int bone) { return s.Under(static_cast<int>(i), bone); })) continue;
        pose[i] = head_bones::Compose(by, pose[i]);
        moved[i] = true;
    }
    return true;
}

class Turner : follow::Places, public skeleton::Job {
public:
    // Throws when the build lacks a function or field this needs.
    Turner(skeleton::Animator& animator, const ue::Discovery& discovery, const cu::Reflection& refl, const profile::Held& held);

    // Game thread, in the frame's draw, after all that reads where the game has the hands. `object` is what the profile's
    // path reads, or 0, and `action` what its `while` reads: with no `object`, the last one is held for as long as that is
    // attached to it. `clean` is the game's own view, and `ahead` the yaw
    // the player has before them, which free aim leaves up to its limits from the game's. `rise` is how far over the clean
    // eye the player's is.
    void Turn(std::uintptr_t object, std::uintptr_t action, std::uintptr_t body, const cu::FVector& eye, const cu::FRotator& clean, double ahead,
              const cu::FVector& rise, double seconds);
    // Game thread, once a frame is drawn. The arms are the game's again with its next pose. A frame that was not drawn
    // `forEyes` ends it all: what is held then comes up anew when the eyes are drawn again.
    void PutBack(bool forEyes);

    bool Wants(std::uintptr_t mesh) override;
    void Pose(const skeleton::Skeleton& s, std::uintptr_t anim, const Xf& meshToWorld, std::vector<Xf>& pose, std::vector<bool>& moved) override;

private:
    // One the player holds, or has let go of and is on its way back to where the game has it.
    struct Thing {
        std::uintptr_t component = 0;
        std::int32_t index = -1;  // the object's, so a new component at the address is told apart
        Ease ease;
        follow::Relative own;
        bool turned = false;
    };

    bool Named(std::uintptr_t object);
    bool HangsFrom(std::uintptr_t component, std::uintptr_t thing) const;
    std::vector<std::uintptr_t> ChildrenOf(std::uintptr_t component) const;
    bool Simulates(std::uintptr_t component) const;
    // The part of it that physics moves, or itself when it is attached to something: its place is then not ours to write.
    std::uintptr_t MovedByTheGame(std::uintptr_t component) const;
    void Move(Thing& thing, const Xf& turn);
    // Puts a component with all that hangs from it at `at`, unseen by the game. The engine's own ways to move one look
    // for what it now touches: the box that starts Sam's story hangs from his envelope, and would say it was left.
    void Place(std::uintptr_t component, const follow::Relative& at) const;

    skeleton::Animator& animator_;
    const profile::Held& held_;
    const cu::Reflection& refl_;
    std::uintptr_t primitive_ = 0;
    std::int32_t meshAsset_ = 0, attachParent_ = 0, attachChildren_ = 0, simulates_ = 0;
    std::uint8_t simulatesBit_ = 0;
    cu::ScriptFunction setAbsolute_;
    struct Absolute {
        const char* param;
        std::int32_t byte;
        std::uint8_t bit;
    };
    std::vector<Absolute> absolute_;
    Ease arms_;
    Xf turn_;
    std::vector<Thing> things_;
    std::uintptr_t body_ = 0, armless_ = 0;  // `body_` is 0 while the arms are the game's
    // What was looked at last: a component, by its object's index, and the mesh it then showed.
    std::uintptr_t looked_ = 0, lookedAsset_ = 0;
    std::int32_t lookedIndex_ = -1;
    bool isNamed_ = false, leftSaid_ = false;
    std::uintptr_t holding_ = 0;
    std::int32_t holdingIndex_ = -1;
    double before_ = -1;  // the last frame's seconds
};

}  // namespace uht::held
