// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "held.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>
#include <cameraunlock/unreal/ue_params.h>

#include "hands.h"

namespace uht::held {
namespace {

namespace log = ::cameraunlock::logging;

}  // namespace

Turner::Turner(skeleton::Animator& animator, const ue::Discovery& discovery, const cu::Reflection& refl, const profile::Held& held)
    : Places(discovery, refl), animator_(animator), held_(held), refl_(refl) {
    const auto field = [&](std::uintptr_t of, const char* name) {
        const auto found = refl.Find(of, name);
        if (!found) throw std::runtime_error(std::string(name) + " is not reflected");
        return *found;
    };
    const auto bit = [&](std::uintptr_t of, const char* name, std::int32_t& at, std::uint8_t& mask) {
        if (!refl.BoolBit(field(of, name), at, mask)) throw std::runtime_error(std::string(name) + " is not a bit");
    };
    meshAsset_ = field(discovery.objects.FindPath("/Script/Engine.SkinnedMeshComponent"), "SkeletalMesh").offset;
    const std::uintptr_t scene = discovery.objects.FindPath("/Script/Engine.SceneComponent");
    attachParent_ = field(scene, "AttachParent").offset;
    attachChildren_ = field(scene, "AttachChildren").offset;
    primitive_ = discovery.objects.FindPath("/Script/Engine.PrimitiveComponent");
    const cu::Field body = field(primitive_, "BodyInstance");
    bit(refl.PropertyStruct(body), "bSimulatePhysics", simulates_, simulatesBit_);
    simulates_ += body.offset;
    setAbsolute_ = cu::ScriptFunction(refl, discovery.processEvent, "/Script/Engine.SceneComponent:SetAbsolute");
    for (const auto& [name, param] : {std::pair{"bAbsoluteLocation", "bNewAbsoluteLocation"}, {"bAbsoluteRotation", "bNewAbsoluteRotation"}, {"bAbsoluteScale", "bNewAbsoluteScale"}}) {
        Absolute& a = absolute_.emplace_back(param, 0, std::uint8_t{0});
        bit(scene, name, a.byte, a.bit);
        setAbsolute_.Param(param, sizeof(bool));
    }
    animator.Add(*this);
}

bool Turner::Named(std::uintptr_t object) {
    const cu::Objects& o = d_.objects;
    const auto index = o.mem->Or0<std::int32_t>(object + cu::kUObjectIndex);
    const std::uintptr_t asset = o.mem->Ptr(object + static_cast<std::uintptr_t>(meshAsset_));
    if (object == looked_ && index == lookedIndex_ && asset == lookedAsset_) return isNamed_;
    looked_ = object;
    lookedIndex_ = index;
    lookedAsset_ = asset;
    isNamed_ = false;
    if (!asset) return false;
    const std::string name = o.Name(asset);
    isNamed_ = std::ranges::count(held_.meshes, name) > 0;
    log::Line("vr: %s is used, which is %s", name.c_str(), isNamed_ ? "held up to the eyes" : "left where the game has it");
    leftSaid_ = false;
    return isNamed_;
}

bool Turner::HangsFrom(std::uintptr_t component, std::uintptr_t thing) const {
    constexpr int kDeep = 32;
    for (int i = 0; component && i < kDeep; ++i, component = d_.objects.mem->Ptr(component + static_cast<std::uintptr_t>(attachParent_)))
        if (component == thing) return true;
    return false;
}

std::vector<std::uintptr_t> Turner::ChildrenOf(std::uintptr_t component) const {
    return follow::Attached(*d_.objects.mem, component + static_cast<std::uintptr_t>(attachChildren_));
}

bool Turner::Simulates(std::uintptr_t component) const {
    const cu::Objects& o = d_.objects;
    return (o.mem->Or0<std::uint8_t>(component + static_cast<std::uintptr_t>(simulates_)) & simulatesBit_) && refl_.IsA(o.Class(component), primitive_);
}

std::uintptr_t Turner::MovedByTheGame(std::uintptr_t component) const {
    if (d_.objects.mem->Ptr(component + static_cast<std::uintptr_t>(attachParent_))) return component;
    return hands::Colliding(component, [&](std::uintptr_t c) { return ChildrenOf(c); }, [&](std::uintptr_t c) { return Simulates(c); });
}

void Turner::Turn(std::uintptr_t object, std::uintptr_t action, std::uintptr_t body, const cu::FVector& eye, const cu::FRotator& clean, double ahead,
                  const cu::FVector& rise, double seconds) {
    const cu::Objects& o = d_.objects;
    const double step = before_ < 0 ? 0 : seconds - before_;
    before_ = seconds;
    if (object) {
        const bool named = Named(object);
        holding_ = named ? object : 0;
        holdingIndex_ = named ? lookedIndex_ : -1;
    }
    std::erase_if(things_, [&](const Thing& t) { return !cu::Live(o, t.component, t.index) || MovedByTheGame(t.component); });
    if (holding_ && (!cu::Live(o, holding_, holdingIndex_) || (!object && !HangsFrom(action, holding_)))) holding_ = 0;
    if (const std::uintptr_t part = holding_ ? MovedByTheGame(holding_) : 0) {
        if (!std::exchange(leftSaid_, true)) log::Line("vr: it stays where the game has it: %s is moved by physics or attached to something", o.PathName(part).c_str());
        holding_ = 0;
    }
    if (holding_ && std::ranges::none_of(things_, [&](const Thing& t) { return t.component == holding_; })) things_.push_back({holding_, holdingIndex_});

    const double down = std::max(0.0, -std::remainder(clean.Pitch, 360.0));
    const auto turnBy = [&](double part) {
        return Turned(eye, clean.Yaw, clean.Yaw + part * std::remainder(ahead - clean.Yaw, 360.0), part * held_.share * down,
                      {part * rise.X, part * rise.Y, part * rise.Z});
    };
    const double arms = arms_.Next(holding_ != 0, step);
    body_ = arms > 0 ? body : 0;
    if (body_) {
        turn_ = turnBy(arms);
        animator_.PoseFromView(body_);
    }
    std::erase_if(things_, [&](Thing& t) {
        const double part = t.ease.Next(t.component == holding_, step);
        if (part > 0) Move(t, turnBy(part));
        return part == 0 && t.component != holding_;
    });
}

void Turner::Move(Thing& t, const Xf& turn) {
    // It hangs from nothing, so its place beside its parent is its place in the world.
    t.own = ReadRelative(t.component);
    const cu::FRotator& r = t.own.rotation;
    const Xf to = head_bones::Compose(turn, {cu::QuatFromEulerDeg(r.Pitch, r.Yaw, r.Roll), t.own.location});
    Place(t.component, {to.t, cu::QuatToRotator(to.q), t.own.scale});
    t.turned = true;
}

void Turner::Place(std::uintptr_t component, const follow::Relative& at) const {
    WriteRelative(component, at);
    cu::ScriptFunction::Frame f(setAbsolute_);
    for (const Absolute& a : absolute_) f.Set(a.param, (d_.objects.mem->Or0<std::uint8_t>(component + static_cast<std::uintptr_t>(a.byte)) & a.bit) != 0);
    f.Call(component);
}

void Turner::PutBack(bool forEyes) {
    for (Thing& t : things_) {
        if (!t.turned) continue;
        t.turned = false;
        if (cu::Live(d_.objects, t.component, t.index) && !MovedByTheGame(t.component)) Place(t.component, t.own);
    }
    if (forEyes) return;
    things_.clear();
    arms_ = {};
    body_ = 0;
    before_ = -1;
}

bool Turner::Wants(std::uintptr_t mesh) { return mesh == body_; }

void Turner::Pose(const skeleton::Skeleton& s, std::uintptr_t, const Xf& meshToWorld, std::vector<Xf>& pose, std::vector<bool>& moved) {
    if (TurnArms(s, turn_, meshToWorld, held_.arms, pose, moved) || armless_ == s.mesh) return;
    armless_ = s.mesh;
    log::Line("vr: %s lacks a bone that [held] arms names, so the hands stay where the game has them", d_.objects.Name(s.mesh).c_str());
}

}  // namespace uht::held
