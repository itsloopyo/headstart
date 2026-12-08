// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_bones.h"

#include <cmath>

#include <cameraunlock/logging/file_log.h>

#include "lean_body.h"

namespace uht::head {
namespace {

namespace log = ::cameraunlock::logging;

// A lean shorter than this, in cm, leaves the body as the animation has it.
constexpr double kLeastLeanCm = 0.01;

// A mesh scaled smaller than this on any axis is not drawn to be seen, and a
// lean through it would be divided by next to nothing.
constexpr double kLeastScale = 1e-3;

bool Leans(const cu::FVector& v) { return std::fabs(v.X) + std::fabs(v.Y) + std::fabs(v.Z) >= kLeastLeanCm; }

}  // namespace

Turner::Turner(skeleton::Animator& animator, const profile::Head& head) : animator_(animator), profile_(head) {
    animator.Add(*this);
    log::Line("head: %s turns its %s bone%s%s with the tracked head, %.0f%% of the turn in the neck, by %.2f",
              profile_.mesh.text.c_str(), profile_.bone.c_str(), profile_.neck.empty() ? "" : " and ",
              profile_.neck.c_str(), profile_.neckShare * 100, profile_.multiplier);
    if (!profile_.leanFrom.empty())
        log::Line("head: in first person the body leans with the view, bent from %s up to the neck, so the head stays "
                  "round the eye",
                  profile_.leanFrom.c_str());
}

void Turner::Want(std::uintptr_t mesh, const cu::FQuat4d& worldTurn, const cu::FVector& worldLean) {
    AcquireSRWLockExclusive(&lock_);
    wants_.Set(mesh, worldTurn, worldLean, GetTickCount64());
    ReleaseSRWLockExclusive(&lock_);
}

bool Turner::Wants(std::uintptr_t mesh) {
    AcquireSRWLockExclusive(&lock_);
    const bool wanted = wants_.Find(mesh, GetTickCount64()) != nullptr;
    ReleaseSRWLockExclusive(&lock_);
    return wanted;
}

cu::FVector Turner::Leaned(std::uintptr_t mesh) {
    AcquireSRWLockExclusive(&lock_);
    const Requests::Want* const want = wants_.Find(mesh, GetTickCount64());
    const cu::FVector leaned = want ? want->leaned : cu::FVector{0, 0, 0};
    const std::uint64_t pass = want ? want->leanedPass : 0;
    const int head = want ? want->head : -1;
    ReleaseSRWLockExclusive(&lock_);
    if (!Leans(leaned)) return {0, 0, 0};
    // Read off the head, which the lean moved: a bone it barely moved could
    // match a pose the game evaluated since.
    const std::optional<std::uint64_t> shown = animator_.ShownPass(mesh, head);
    return shown && *shown == pass ? leaned : cu::FVector{0, 0, 0};
}

void Turner::Pose(const skeleton::Skeleton& s, std::uintptr_t, const Xf& meshToWorld, std::vector<Xf>& pose,
                  std::vector<bool>& moved) {
    AcquireSRWLockExclusive(&lock_);
    Requests::Want* const want = wants_.Find(s.mesh, GetTickCount64());
    if (!want) {
        ReleaseSRWLockExclusive(&lock_);
        return;
    }
    if (s.meshIndex != want->bonesIndex) {
        want->bonesIndex = s.meshIndex;
        const int head = s.Find(profile_.bone);
        const int neck =
            profile_.neck.empty() ? (head >= 0 ? s.parent[static_cast<std::size_t>(head)] : -1) : s.Find(profile_.neck);
        want->head = want->neck = -1;
        want->spine.clear();
        if (head < 0 || neck < 0)
            log::Line("head: no %s bone %s in %s; this character's head is the game's", head < 0 ? "head" : "neck",
                      head < 0 ? profile_.bone.c_str() : profile_.neck.c_str(), profile_.mesh.text.c_str());
        else if (!s.Under(head, neck))
            log::Line("head: %s is not below %s; this character's head is the game's", profile_.bone.c_str(),
                      s.names[static_cast<std::size_t>(neck)].c_str());
        else
            want->head = head, want->neck = neck;
        if (want->head >= 0 && !profile_.leanFrom.empty()) {
            want->spine = lean::Spine(s.parent, s.Find(profile_.leanFrom), neck);
            if (want->spine.empty())
                log::Line("head: %s has no bone %s with %s below it, so its body does not lean with the first-person "
                          "view",
                          profile_.mesh.text.c_str(), profile_.leanFrom.c_str(),
                          s.names[static_cast<std::size_t>(neck)].c_str());
            else
                log::Line("head: %s leans with the first-person view, bent over %zu bone%s from %s, the head kept "
                          "upright",
                          profile_.mesh.text.c_str(), want->spine.size(), want->spine.size() == 1 ? "" : "s",
                          profile_.leanFrom.c_str());
        }
    }
    const int head = want->head, neck = want->neck;
    const cu::FQuat4d worldTurn = want->turn;
    const cu::FVector worldLean = want->lean;
    const std::vector<int> spine = want->spine;
    const bool scaled = std::fabs(s.scale.X) >= kLeastScale && std::fabs(s.scale.Y) >= kLeastScale &&
                        std::fabs(s.scale.Z) >= kLeastScale;
    const bool leans = head >= 0 && !spine.empty() && scaled && Leans(worldLean);
    if (head >= 0 && !spine.empty() && !scaled && !scaleLogged_) {
        scaleLogged_ = true;
        log::Line("head: %s is scaled (%.4f %.4f %.4f), next to nothing on an axis, so its body does not lean while it is",
                  profile_.mesh.text.c_str(), s.scale.X, s.scale.Y, s.scale.Z);
    }
    want->leaned = leans ? worldLean : cu::FVector{0, 0, 0};
    want->leanedPass = s.pass;
    ReleaseSRWLockExclusive(&lock_);
    if (head < 0) return;
    if (leans) {
        const cu::FVector r = cu::QuatRotateVec(cu::QuatInv(meshToWorld.q), worldLean);
        const std::vector<bool> bent =
            lean::Lean(pose, s.parent, spine, neck, head, {r.X / s.scale.X, r.Y / s.scale.Y, r.Z / s.scale.Z});
        for (std::size_t i = 0; i < moved.size(); ++i) moved[i] = moved[i] || bent[i];
    }
    const std::vector<bool> turned =
        head_bones::TurnNeckAndHead(pose, s.parent, neck, head, head_bones::InComponent(worldTurn, meshToWorld.q), profile_.neckShare);
    for (std::size_t i = 0; i < moved.size(); ++i) moved[i] = moved[i] || turned[i];
}

}  // namespace uht::head
