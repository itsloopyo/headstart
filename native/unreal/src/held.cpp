// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "held.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>
#include <cameraunlock/unreal/ue_params.h>

namespace uht::held {
namespace {

namespace log = ::cameraunlock::logging;

}  // namespace

Turner::Turner(skeleton::Animator& animator, const ue::Discovery& discovery, const cu::Reflection& refl, const profile::Held& held)
    : Places(discovery, refl), animator_(animator), held_(held) {
    const auto asset = refl.Find(discovery.objects.FindPath("/Script/Engine.SkinnedMeshComponent"), "SkeletalMesh");
    if (!asset) throw std::runtime_error("SkinnedMeshComponent.SkeletalMesh is not reflected");
    meshAsset_ = asset->offset;
    animator.Add(*this);
}

bool Turner::Named(std::uintptr_t object) {
    const cu::Objects& o = d_.objects;
    const auto index = o.mem->Or0<std::int32_t>(object + cu::kUObjectIndex);
    if (object == named_ && index == namedIndex_) return isNamed_;
    named_ = object;
    namedIndex_ = index;
    const std::uintptr_t asset = o.mem->Ptr(object + static_cast<std::uintptr_t>(meshAsset_));
    const std::string name = asset ? o.Name(asset) : std::string{};
    isNamed_ = std::ranges::count(held_.meshes, name) > 0;
    log::Line("vr: %s is used, which is %s", name.c_str(), isNamed_ ? "held up to the eyes" : "left where the game has it");
    return isNamed_;
}

void Turner::Turn(std::uintptr_t object, bool acting, std::uintptr_t body, const cu::FVector& eye, const cu::FRotator& clean, double ahead, const cu::FVector& rise, double seconds) {
    const cu::Objects& o = d_.objects;
    holds_ = object ? Named(object) : holds_ && acting;
    if (object && holds_) {
        object_ = object;
        index_ = namedIndex_;
    }
    const double down = std::max(0.0, -std::remainder(clean.Pitch, 360.0));
    const double part = ease_.Next(holds_, seconds);
    if (part == 0) return;
    turn_ = Turned(eye, clean.Yaw, clean.Yaw + part * std::remainder(ahead - clean.Yaw, 360.0), part * held_.share * down, {part * rise.X, part * rise.Y, part * rise.Z});
    body_ = body;
    askedMs_ = GetTickCount64();
    if (body) animator_.PoseFromView(body);
    if (!cu::Live(o, object_, index_)) return;
    own_ = seat_.Own(object_, ReadRelative(object_));
    cu::ScriptFunction::Frame place(getLocation_), facing(getRotation_);
    place.Call(object_);
    facing.Call(object_);
    const cu::FVector angles = cu::GetVector(facing, "ReturnValue", real_);
    const Xf to = head_bones::Compose(turn_, {cu::QuatFromEulerDeg(angles.X, angles.Y, angles.Z), cu::GetVector(place, "ReturnValue", real_)});
    const cu::FRotator turned = cu::QuatToRotator(to.q);
    cu::ScriptFunction::Frame set(setWorld_);
    cu::SetVector(set, "NewLocation", real_, to.t);
    cu::SetVector(set, "NewRotation", real_, {turned.Pitch, turned.Yaw, turned.Roll});
    set.Call(object_);
    turned_ = true;
}

void Turner::PutBack() {
    if (!turned_) return;
    turned_ = false;
    if (!cu::Live(d_.objects, object_, index_)) return;
    PlaceOwn(object_, own_);
    seat_.Wrote(ReadRelative(object_));
}

bool Turner::Wants(std::uintptr_t mesh) {
    constexpr std::uint64_t kStaleMs = 100;
    return mesh == body_ && GetTickCount64() - askedMs_ <= kStaleMs;
}

void Turner::Pose(const skeleton::Skeleton& s, std::uintptr_t, const Xf& meshToWorld, std::vector<Xf>& pose, std::vector<bool>& moved) {
    if (TurnArms(s, turn_, meshToWorld, held_.arms, pose, moved) || armless_ == s.mesh) return;
    armless_ = s.mesh;
    log::Line("vr: %s lacks a bone that [held] arms names, so the hands stay where the game has them", d_.objects.Name(s.mesh).c_str());
}

}  // namespace uht::held
