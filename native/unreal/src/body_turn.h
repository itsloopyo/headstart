// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <Windows.h>

#include "discovery.h"
#include <cameraunlock/unreal/ue_object_sweep.h>
#include "skeleton.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

// [first_person] turn_body_yaw with no steering module: the body is drawn
// facing the view by turning the pose the game's animation has just produced
// about the mesh's origin. The actor keeps the game's heading, so where the
// game moves the character the way its actor faces (Hogwarts Legacy, run h7:
// a turned actor walked forward on the strafe key), the walk is still the
// game's; the legs play its forward walk turned to the view.
namespace uht::first_person {

namespace cu = ::cameraunlock::unreal;
using ::cameraunlock::camera::head_bones::Xf;

// Turns every bone of `pose` about the mesh's origin and marks it moved, but
// for the bones of `except` and all below them, which keep the animation's
// place. False, with nothing turned, when the skeleton lacks one of `except`.
inline bool TurnBones(const skeleton::Skeleton& s, const cu::FQuat4d& turn, const std::vector<std::string>& except,
                      std::vector<Xf>& pose, std::vector<bool>& moved) {
    std::vector<int> kept;
    for (const std::string& name : except) {
        const int bone = s.Find(name);
        if (bone < 0) return false;
        kept.push_back(bone);
    }
    for (std::size_t i = 0; i < pose.size(); ++i) {
        bool keep = false;
        for (const int bone : kept) keep = keep || s.Under(static_cast<int>(i), bone);
        if (keep) continue;
        pose[i] = ::cameraunlock::camera::head_bones::Compose({turn, {0, 0, 0}}, pose[i]);
        moved[i] = true;
    }
    return true;
}

class BodyTurner : public skeleton::Job {
public:
    // Throws when the build lacks Actor:K2_GetActorRotation.
    BodyTurner(skeleton::Animator& animator, const ue::Discovery& discovery, const cu::Reflection& refl,
               std::vector<std::string> except);

    // Game thread, every frame the view is at the eye: `mesh`, the body of
    // `pawn`, is drawn with the actor facing `yaw` from the next pose on. A
    // mesh not asked for in a while, or let go, is the game's again.
    void Want(std::uintptr_t mesh, std::uintptr_t pawn, double yaw);
    void LetGo(std::uintptr_t mesh);

    // Game thread, from the view's render call, after Want and before the eye
    // is read off the mesh: poses it now, with this frame's want, in a game
    // whose post-evaluate calls never arrive (skeleton::Animator::PoseFromView).
    void DrawNow(std::uintptr_t mesh) { animator_.PoseFromView(mesh); }

    bool Wants(std::uintptr_t mesh) override;
    void Pose(const skeleton::Skeleton& s, std::uintptr_t anim, const Xf& meshToWorld, std::vector<Xf>& pose,
              std::vector<bool>& moved) override;

private:
    static constexpr std::uint64_t kStaleMs = 250;
    static constexpr std::size_t kMost = 8;
    struct Wanted {
        std::uintptr_t mesh = 0, pawn = 0;
        std::int32_t pawnIndex = -1;
        double yaw = 0;
        std::uint64_t ms = 0;
    };
    // Under lock_: the fresh request for `mesh`, else null.
    const Wanted* Find(std::uintptr_t mesh, std::uint64_t nowMs) const;

    skeleton::Animator& animator_;
    const ue::Discovery& d_;
    cu::ScriptFunction actorRotation_;
    std::size_t real_ = 4;
    std::vector<std::string> except_;
    std::uintptr_t missingLoggedFor_ = 0;  // the mesh last logged as lacking one of except_
    SRWLOCK lock_ = SRWLOCK_INIT;
    std::vector<Wanted> wanted_;
};

}  // namespace uht::first_person
