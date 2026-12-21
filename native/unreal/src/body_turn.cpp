// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "body_turn.h"

#include <array>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/unreal/ue_params.h>

namespace uht::first_person {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = ::cameraunlock::logging;

}  // namespace

BodyTurner::BodyTurner(skeleton::Animator& animator, const ue::Discovery& discovery, const cu::Reflection& refl,
                       std::vector<std::string> except)
    : animator_(animator), d_(discovery),
      actorRotation_(refl, discovery.processEvent, "/Script/Engine.Actor:K2_GetActorRotation"), except_(std::move(except)) {
    real_ = cu::RealOf(actorRotation_, "ReturnValue", 3);
    animator.Add(*this);
    log::Line("first person: the body will be turned to the view on its bones, about the mesh's origin");
}

void BodyTurner::Want(std::uintptr_t mesh, std::uintptr_t pawn, double yaw) {
    const std::uint64_t now = GetTickCount64();
    AcquireSRWLockExclusive(&lock_);
    Wanted* at = nullptr;
    for (Wanted& w : wanted_)
        if (w.mesh == mesh) at = &w;
    if (!at && wanted_.size() < kMost) at = &wanted_.emplace_back();
    if (!at) {
        at = &wanted_.front();
        for (Wanted& w : wanted_)
            if (w.ms < at->ms) at = &w;
    }
    *at = {mesh, pawn, *reinterpret_cast<const std::int32_t*>(pawn + cu::kUObjectIndex), yaw, now};
    ReleaseSRWLockExclusive(&lock_);
}

void BodyTurner::LetGo(std::uintptr_t mesh) {
    AcquireSRWLockExclusive(&lock_);
    for (Wanted& w : wanted_)
        if (w.mesh == mesh) w = {};
    ReleaseSRWLockExclusive(&lock_);
}

const BodyTurner::Wanted* BodyTurner::Find(std::uintptr_t mesh, std::uint64_t nowMs) const {
    for (const Wanted& w : wanted_)
        if (w.mesh == mesh && nowMs - w.ms <= kStaleMs) return &w;
    return nullptr;
}

bool BodyTurner::Wants(std::uintptr_t mesh) {
    AcquireSRWLockShared(&lock_);
    const bool wanted = Find(mesh, GetTickCount64()) != nullptr;
    ReleaseSRWLockShared(&lock_);
    return wanted;
}

void BodyTurner::Pose(const skeleton::Skeleton& s, std::uintptr_t, const Xf& meshToWorld, std::vector<Xf>& pose,
                      std::vector<bool>& moved) {
    AcquireSRWLockShared(&lock_);
    const Wanted* const found = Find(s.mesh, GetTickCount64());
    const Wanted want = found ? *found : Wanted{};
    ReleaseSRWLockShared(&lock_);
    if (!want.mesh || !cu::Live(d_.objects, want.pawn, want.pawnIndex)) return;
    // The actor's heading as the game left it this frame, which the mesh is drawn on.
    cu::ScriptFunction::Frame facing(actorRotation_);
    facing.Call(want.pawn);
    const double actorYaw = real_ == 8 ? facing.Get<std::array<double, 3>>("ReturnValue")[1]
                                       : facing.Get<std::array<float, 3>>("ReturnValue")[1];
    const cu::FQuat4d turn = head_bones::InComponent(cu::QuatFromEulerDeg(0, want.yaw - actorYaw, 0), meshToWorld.q);
    if (!TurnBones(s, turn, except_, pose, moved) && missingLoggedFor_ != s.mesh) {
        missingLoggedFor_ = s.mesh;
        log::Line("first person: %s lacks a bone turn_body_except names, so its body is not turned to the view",
                  d_.objects.Name(s.mesh).c_str());
    }
}

}  // namespace uht::first_person
