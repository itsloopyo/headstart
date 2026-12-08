// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "dti.h"
#include "first_person.h"
#include "image.h"
#include "mtf_math.h"
#include "pose_applier.h"
#include "profile.h"
#include "skeleton.h"
#include "state.h"

// [head]: the followed player's neck and head turned by the head pose, with
// every joint under them, in the world matrices the game posed them into.
namespace uht::mtf::view {

class HeadTurn {
public:
    // Finds uCoord's fields the section needs. Throws naming what the game
    // does not have. `firstPerson` finds the player followed.
    HeadTurn(const image::Image& img, const dti::Registry& reg, const profile::Head& section, state::Singletons& singletons,
             FirstPerson& firstPerson);

    // The followed player's neck and head turned by the head pose the last
    // frame was drawn with (`posed`, the applier's last), before this frame's
    // goes on `camera` (0 for none). What was turned last frame and not posed
    // again by the game since (a paused game poses nothing) is put back first,
    // so a turn never lands on a turn.
    void Turn(std::uintptr_t camera, bool posed, const uht::view::PoseApplier& applier);

private:
    // Where the neck's turn and the head's are made about, in the world.
    struct Pivots {
        V3 neck, head;
    };
    // A model of the [head] models class attached to the player.
    struct Attached {
        std::optional<skeleton::Skeleton> skeleton;
        std::optional<std::vector<int>> parents;
        // Looked for once; again only when a skeleton found goes.
        bool looked = false;
        bool saidOff = false, saidOn = false;
    };

    std::size_t TurnJoints(const skeleton::Skeleton& sk, const std::vector<int>& parent, std::optional<std::uint32_t> neck, std::uint32_t headJoint,
                           const cu::FQuat4d& neckTurn, const cu::FQuat4d& headTurn, const Pivots* given, Pivots& used);
    void TurnAttached(std::uintptr_t body, const cu::FQuat4d& neckTurn, const cu::FQuat4d& headTurn, const Pivots& pivots);
    bool FacingYaw(std::uintptr_t model, double& yaw) const;

    const dti::Registry* reg_;
    state::Singletons* singletons_;
    FirstPerson* firstPerson_;
    profile::Head section_;
    // uCoord.mQuat: the model's facing.
    std::uint32_t quatAt_ = 0;
    // The parents of the skeleton last read, by its model, joint array and
    // joint count (a read that failed is tried again the next frame: the
    // model may still be loading).
    std::uintptr_t parentsModel_ = 0, parentsOf_ = 0;
    std::uint32_t parentsCount_ = 0;
    std::optional<std::vector<int>> parents_;
    // Each matrix written last frame, as the game left it and as written.
    struct Written {
        std::uintptr_t at = 0;
        std::array<float, 16> before{}, after{};
    };
    std::vector<Written> written_;
    // TurnJoints' matrices as read and as turned, kept so a frame does not allocate.
    std::vector<std::array<float, 16>> matrices_, before_;
    bool said_ = false, saidNoParents_ = false, saidNoJoints_ = false;
    // [head] models: their class, where a uCoord holds what it is attached to
    // (uCoord.mpParent), and the skeleton and parents of each found so far.
    const dti::Class* models_ = nullptr;
    std::uint32_t parentAt_ = 0;
    std::unordered_map<std::uintptr_t, Attached> attached_;
};

}  // namespace uht::mtf::view
