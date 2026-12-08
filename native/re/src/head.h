// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include <cameraunlock/re_engine/scene.h>

#include "field_chain.h"
#include "player.h"
#include "pose_applier.h"
#include "profile.h"
#include "re_frame.h"
#include "rt/rt.h"

// The character's own neck and head turn with the tracked head, by the pose the
// view was given: the neck takes kNeckShare of the turn and the head the rest,
// held to a neck's limits (core camera/head_bones.h, shared with every backend). The turn goes
// on after the animation has posed the skeleton and before the frame is drawn,
// and the animation's own rotations are put back after EndRendering. After
// resident-evil-requiem-headtracking src/camera/character_head.cpp.
//
// A mesh can draw from a skeleton of its own that copies the player's joints
// (Resident Evil 3's pl2000 holds the animated skeleton, and Body, Face and Hair
// under it each hold a copy with SameJointsConstraint set). The copies the
// profile names are turned the same way as the player's own skeleton, all read
// before any is written.
namespace uht::re::head {

class Turner {
public:
    // Finds the joint methods and hooks the profile's stages. Throws naming what
    // is missing.
    Turner(Player& player, const profile::Head& head, const view::PoseApplier& applier);

private:
    struct Skeleton {
        void* transform = nullptr;
        void* neck = nullptr;
        void* head = nullptr;
        void* neckParent = nullptr;
        void* headParent = nullptr;
    };
    // A skeleton turned this frame, with its neck and head as the animation left them.
    struct Turned {
        void* neck = nullptr;
        void* head = nullptr;
        Quat neckLocal{}, headLocal{};
    };
    enum class Seen { Player, Shadow };

    static void AfterAnimation();
    static void AfterShadow();
    static void AfterRendering();

    void Turn(Seen stage);
    void Restore();
    // The copies of the player's skeleton that draw it: with [head]
    // copies_under_root every skeleton under the root with the neck and head
    // but the first person body, and the ones the profile's fields hold.
    // Looked for again on a cadence.
    void FindCopies(void* ctx, void* root);
    void* CopyField(void* ctx, std::size_t i);
    // A skeleton's turn, worked out from its joints before any is written.
    struct Planned {
        Turned was;
        Quat neck{}, head{};
        double facing = 0;
    };
    void Plan(void* ctx, const Skeleton& s, const pose::HeadPose& pose, Planned& out) const;
    // The player root's transform and which skeleton is drawn, or false.
    bool FindSkeleton(void* ctx, Seen& seen, Skeleton*& skeleton);
    bool Joints(void* ctx, void* transform, Skeleton& out) const;
    bool Live(const Skeleton& k) const;
    void* ShadowChild(void* ctx, void* root) const;

    using Getter = void* (*)(void* ctx, void* self);
    using BoolGetter = bool (*)(void* ctx, void* self);
    using QuatGetter = void* (*)(void* out, void* ctx, void* self);
    using QuatSetter = void (*)(void* ctx, void* self, const void* value);
    using Find = void* (*)(void* ctx, void* self, void* type);

    profile::Head profile_;
    Player* player_;
    const view::PoseApplier* applier_;
    Getter getJoints_ = nullptr, jointName_ = nullptr, jointParent_ = nullptr;
    Getter child_ = nullptr, next_ = nullptr, gameObject_ = nullptr, objectName_ = nullptr;
    BoolGetter draw_ = nullptr;
    QuatGetter transformRotation_ = nullptr, jointRotation_ = nullptr, jointLocalRotation_ = nullptr;
    QuatSetter setJointLocalRotation_ = nullptr;
    Find getComponent_ = nullptr;
    const rt::Type* transformType_ = nullptr;
    const rt::Type* jointType_ = nullptr;
    const rt::Type* gameObjectType_ = nullptr;
    const rt::Type* meshType_ = nullptr;
    const rt::Type* copiesType_ = nullptr;
    std::vector<FieldChain> copyChains_;

    Skeleton own_, shadow_;
    std::vector<Skeleton> copies_;
    int framesToSearch_ = 0;
    int copyLogsLeft_ = 4;
    bool saidNoCopiesComponent_ = false;
    Seen loggedSeen_ = Seen::Player;
    bool loggedAny_ = false;
    bool saidNoJoints_[2] = {};

    // What was turned this frame, to be put back.
    std::vector<Turned> turned_;
    // This frame's plans, kept to reuse their storage.
    std::vector<Planned> planned_;
};

}  // namespace uht::re::head
