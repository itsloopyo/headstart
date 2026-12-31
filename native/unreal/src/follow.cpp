// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "follow.h"

#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/unreal/ue_params.h>

namespace uht::follow {
namespace {

namespace cu = ::cameraunlock::unreal;
namespace log = ::cameraunlock::logging;

// How far a framed component's X may lie off the view's forward and still be
// stretched across the view on its Y and Z. Wide enough that a rig the game
// places a frame behind the camera stays stretched through a fast turn.
constexpr double kAlignedCos = 0.98481;  // 10 degrees

// A rotator as the engine passes one: pitch, yaw and roll where a vector has X, Y and Z.
cu::FVector Triple(const cu::FRotator& r) { return {r.Pitch, r.Yaw, r.Roll}; }

}  // namespace

void Reseater::Reseat(std::size_t which, std::uintptr_t component) {
    if (which >= seats_.size()) seats_.resize(which + 1);
    Seat& seat = seats_[which];
    const Relative own = seat.Own(component, ReadRelative(component));
    // The engine leaves a component where it is when it is given the place it
    // holds already, though its bone has moved, so another comes first.
    Relative aside = own;
    aside.location.X += 1;
    PlaceOwn(component, aside);
    PlaceOwn(component, own);
    seat.Wrote(ReadRelative(component));
}

Places::Places(const ue::Discovery& discovery, const cu::Reflection& refl) : d_(discovery) {
    const auto pe = discovery.processEvent;
    getLocation_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_GetComponentLocation");
    getRotation_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_GetComponentRotation");
    setWorld_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_SetWorldLocationAndRotation");
    setRelative_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_SetRelativeLocationAndRotation");
    setScale_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:SetRelativeScale3D");
    const std::uintptr_t scene = discovery.objects.FindPath("/Script/Engine.SceneComponent");
    const auto location = refl.Find(scene, "RelativeLocation");
    const auto rotation = refl.Find(scene, "RelativeRotation");
    const auto scale = refl.Find(scene, "RelativeScale3D");
    if (!location || !rotation || !scale)
        throw std::runtime_error("SceneComponent.RelativeLocation, RelativeRotation or RelativeScale3D is not reflected");
    relativeLocation_ = location->offset;
    relativeRotation_ = rotation->offset;
    relativeScale_ = scale->offset;
    real_ = static_cast<std::size_t>(location->size) / 3;
    if (real_ != 4 && real_ != 8) throw std::runtime_error("SceneComponent.RelativeLocation is not a vector");
    const std::size_t vector = real_ * 3;
    getLocation_.Param("ReturnValue", vector);
    getRotation_.Param("ReturnValue", vector);
    for (const cu::ScriptFunction* set : {&setWorld_, &setRelative_}) {
        set->Param("NewLocation", vector);
        set->Param("NewRotation", vector);
    }
    setScale_.Param("NewScale3D", vector);
}

Relative Places::ReadRelative(std::uintptr_t component) const {
    double v[9];
    for (int i = 0; i < 9; ++i) {
        const std::int32_t field = i < 3 ? relativeLocation_ : i < 6 ? relativeRotation_ : relativeScale_;
        const std::uintptr_t at = component + field + (i % 3) * real_;
        if (real_ == 8) {
            std::memcpy(&v[i], reinterpret_cast<const void*>(at), 8);
        } else {
            float c;
            std::memcpy(&c, reinterpret_cast<const void*>(at), 4);
            v[i] = c;
        }
    }
    return {{v[0], v[1], v[2]}, {v[3], v[4], v[5]}, {v[6], v[7], v[8]}};
}

void Places::WriteRelative(std::uintptr_t component, const Relative& at) const {
    const double v[6] = {at.location.X, at.location.Y, at.location.Z, at.rotation.Pitch, at.rotation.Yaw, at.rotation.Roll};
    for (int i = 0; i < 6; ++i) {
        const std::uintptr_t to = component + static_cast<std::uintptr_t>(i < 3 ? relativeLocation_ : relativeRotation_) + static_cast<std::size_t>(i % 3) * real_;
        const auto single = static_cast<float>(v[i]);
        std::memcpy(reinterpret_cast<void*>(to), real_ == 8 ? static_cast<const void*>(&v[i]) : &single, real_);
    }
}

void Places::SetScale(std::uintptr_t component, const cu::FVector& scale) const {
    cu::ScriptFunction::Frame f(setScale_);
    cu::SetVector(f, "NewScale3D", real_, scale);
    f.Call(component);
}

void Places::PlaceOwn(std::uintptr_t component, const Relative& own) const {
    cu::ScriptFunction::Frame f(setRelative_);
    cu::SetVector(f, "NewLocation", real_, own.location);
    cu::SetVector(f, "NewRotation", real_, Triple(own.rotation));
    f.Call(component);
}

bool Carrier::PutBack(std::uintptr_t component) {
    const auto it = carried_.find(component);
    if (it == carried_.end() || it->second.back) return false;
    Carried& c = it->second;
    c.back = true;
    const Relative now = ReadRelative(component);
    if (!Same(now.location, c.written.location) || !Same(now.rotation, c.written.rotation)) return false;
    PlaceOwn(component, c.own);
    return true;
}

void Carrier::LetGo(std::uintptr_t component, bool live) {
    const auto it = carried_.find(component);
    if (it != carried_.end() && live) {
        const Relative now = ReadRelative(component);
        const Carried& c = it->second;
        const bool placeOurs =
            !c.back && Same(now.location, c.written.location) && Same(now.rotation, c.written.rotation);
        if (placeOurs) PlaceOwn(component, c.own);
        if (Same(now.scale, c.written.scale) && !Same(now.scale, c.own.scale)) SetScale(component, c.own.scale);
        log::Line("follow: the profile's path no longer reads %s; %s", d_.objects.Name(component).c_str(),
                  placeOurs ? "it has its own place back"
                  : c.back  ? "it is where the game put it"
                            : "the game has moved it since, so it is left where it is");
    }
    carried_.erase(component);
    misaligned_.erase(component);
}

void Carrier::Apply(std::uintptr_t component, double multiplier, const cu::FVector& cleanEye, const cu::FRotator& clean,
                    const cu::FVector& drawnEye, const cu::FRotator& drawn, double stretch) {
    const Relative now = ReadRelative(component);
    const auto it = carried_.find(component);
    const bool ours = it != carried_.end() && !it->second.back && Same(now.location, it->second.written.location) &&
                      Same(now.rotation, it->second.written.rotation);
    // The game sets a rig's place each frame and its scale seldom, so the scale
    // is told apart on its own: still what was written means still stretched.
    const bool scaleOurs = it != carried_.end() && Same(now.scale, it->second.written.scale);
    Relative own = ours ? it->second.own : now;
    own.scale = scaleOurs ? it->second.own.scale : now.scale;
    if (ours) PlaceOwn(component, own);
    const bool turned = !(Same(cleanEye, drawnEye) && Same(clean, drawn));
    if (!turned && stretch == 1) {
        if (!Same(now.scale, own.scale)) SetScale(component, own.scale);
        carried_.erase(component);
        misaligned_.erase(component);
        return;
    }

    cu::ScriptFunction::Frame at(getLocation_);
    at.Call(component);
    cu::ScriptFunction::Frame facing(getRotation_);
    facing.Call(component);
    const cu::FVector p = cu::GetVector(at, "ReturnValue", real_);
    const cu::FVector r = cu::GetVector(facing, "ReturnValue", real_);

    if (turned) {
        const cu::FQuat4d turn = cu::QuatScaleTurn(
            cu::QuatMul(cu::QuatFromEulerDeg(drawn.Pitch, drawn.Yaw, drawn.Roll),
                        cu::QuatInv(cu::QuatFromEulerDeg(clean.Pitch, clean.Yaw, clean.Roll))),
            multiplier);
        const cu::FVector arm = cu::QuatRotateVec(turn, {p.X - cleanEye.X, p.Y - cleanEye.Y, p.Z - cleanEye.Z});
        const cu::FRotator to = cu::QuatToRotator(cu::QuatMul(turn, cu::QuatFromEulerDeg(r.X, r.Y, r.Z)));

        cu::ScriptFunction::Frame set(setWorld_);
        cu::SetVector(set, "NewLocation", real_, {drawnEye.X + arm.X, drawnEye.Y + arm.Y, drawnEye.Z + arm.Z});
        cu::SetVector(set, "NewRotation", real_, Triple(to));
        set.Call(component);
    }
    cu::FVector scale = own.scale;
    if (stretch != 1) {
        // The game's own placement, before the carry, against the clean view.
        const cu::FVector x = cu::QuatRotateVec(cu::QuatFromEulerDeg(r.X, r.Y, r.Z), {1, 0, 0});
        const cu::FVector f = cu::QuatRotateVec(cu::QuatFromEulerDeg(clean.Pitch, clean.Yaw, clean.Roll), {1, 0, 0});
        const bool aligned = x.X * f.X + x.Y * f.Y + x.Z * f.Z > kAlignedCos;
        const auto said = misaligned_.find(component);
        if (said == misaligned_.end() || said->second != !aligned)
            log::Line(aligned ? "follow: %s is stretched across the view by %.3f to frame the FOV it is drawn at"
                              : "follow: %s does not lie along the view (its X is off the view's forward), so it is left "
                                "at the game's FOV rather than stretched by %.3f",
                      d_.objects.Name(component).c_str(), stretch);
        misaligned_[component] = !aligned;
        if (aligned) scale = {own.scale.X, own.scale.Y * stretch, own.scale.Z * stretch};
    }
    if (!Same(now.scale, scale)) SetScale(component, scale);
    carried_[component] = {own, ReadRelative(component), false};
}

}  // namespace uht::follow
