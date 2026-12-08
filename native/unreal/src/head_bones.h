// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <Windows.h>

#include <cameraunlock/camera/head_bones.h>
#include "profile.h"
#include "skeleton.h"

// [head]: the character's neck and head bones turn with the tracked head, so
// the turn shows on the character in third person, in mirrors and in its
// shadow. The bones are turned in the pose the game's animation has just
// produced (skeleton.h), so nothing compounds.
namespace uht::head {

namespace cu = ::cameraunlock::unreal;
namespace head_bones = ::cameraunlock::camera::head_bones;
using head_bones::Xf;

// The meshes whose heads are asked to turn, each by its own turn: one for every
// local player with a tracked head.
class Requests {
public:
    // A request not renewed for this long is the backend no longer turning that
    // character: a load, the pose held off, a character the game replaced.
    static constexpr std::uint64_t kStaleMs = 250;
    static constexpr std::size_t kMost = 8;

    struct Want {
        std::uintptr_t mesh = 0;
        cu::FQuat4d turn{0, 0, 0, 1};
        cu::FVector lean{0, 0, 0};  // world, cm
        std::uint64_t ms = 0;
        // The mesh's object index when its bones were looked for, its head and
        // neck bones, -1 when they were not found, and the spine the lean bends
        // (lean_body.h), empty when it bends none.
        std::int32_t bonesIndex = -1;
        int head = -1, neck = -1;
        std::vector<int> spine;
        // The lean the last pass over the mesh put on its head, in the world,
        // and that pass (skeleton::Skeleton::pass).
        cu::FVector leaned{0, 0, 0};
        std::uint64_t leanedPass = 0;
    };

    // `mesh` turns by `turn`, and leans by `lean`, from `nowMs`. Past kMost
    // meshes the one asked for longest ago gives up its place.
    void Set(std::uintptr_t mesh, const cu::FQuat4d& turn, const cu::FVector& lean, std::uint64_t nowMs) {
        Want* at = nullptr;
        for (Want& w : all_)
            if (w.mesh == mesh) at = &w;
        if (!at && all_.size() < kMost) at = &all_.emplace_back();
        if (!at) {
            at = &all_.front();
            for (Want& w : all_)
                if (w.ms < at->ms) at = &w;
            *at = {};
        }
        at->mesh = mesh, at->turn = turn, at->lean = lean, at->ms = nowMs;
    }

    // The request for `mesh` while it is fresh at `nowMs`, else null.
    Want* Find(std::uintptr_t mesh, std::uint64_t nowMs) {
        for (Want& w : all_)
            if (w.mesh == mesh && nowMs - w.ms <= kStaleMs) return &w;
        return nullptr;
    }

private:
    std::vector<Want> all_;
};

class Turner : public skeleton::Job {
public:
    Turner(skeleton::Animator& animator, const profile::Head& head);

    // Game thread, once a tracked frame: the head of `mesh` turns by `worldTurn`
    // and, with [head] lean_from, the body leans so the head moves by
    // `worldLean` (cm), from the next animation pass on. A mesh not asked for in
    // a while is the game's again.
    void Want(std::uintptr_t mesh, const cu::FQuat4d& worldTurn, const cu::FVector& worldLean);

    // Game thread: how far in the world the lean has moved the head of `mesh`
    // in the pose the engine has now; zero when it has none of the lean's.
    cu::FVector Leaned(std::uintptr_t mesh);

    bool Wants(std::uintptr_t mesh) override;
    void Pose(const skeleton::Skeleton& s, std::uintptr_t anim, const Xf& meshToWorld, std::vector<Xf>& pose,
              std::vector<bool>& moved) override;

private:
    skeleton::Animator& animator_;
    profile::Head profile_;
    SRWLOCK lock_ = SRWLOCK_INIT;
    Requests wants_;
    bool scaleLogged_ = false;
};

}  // namespace uht::head
