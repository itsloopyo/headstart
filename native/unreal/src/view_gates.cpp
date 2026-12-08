// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_gates.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include <cameraunlock/math/angle_utils.h>

namespace uht::view {

Gates::Gates(Scene& scene, const ue::Discovery& discovery, const cu::Reflection& refl, std::uintptr_t gameplayStatics)
    : scene_(scene),
      d_(discovery),
      refl_(refl),
      isGamePaused_(refl, discovery.processEvent, "/Script/Engine.GameplayStatics:IsGamePaused"),
      gameplayStatics_(gameplayStatics) {
    isGamePaused_.Param("WorldContextObject", sizeof(std::uintptr_t));
    isGamePaused_.Param("ReturnValue", sizeof(bool));
}

void Gates::Use(const profile::Profile& profile) {
    profile_ = &profile;
    for (const profile::Gate& gate : profile.gates) {
        if (gate.kind != profile::Gate::Kind::ViewNear) continue;
        componentLocation_ = cu::ScriptFunction(refl_, d_.processEvent, "/Script/Engine.SceneComponent:K2_GetComponentLocation");
        componentForward_ = cu::ScriptFunction(refl_, d_.processEvent, "/Script/Engine.SceneComponent:GetForwardVector");
        componentLocation_.Param("ReturnValue", d_.layout.realSize * 3);
        componentForward_.Param("ReturnValue", d_.layout.realSize * 3);
        break;
    }
}

bool Gates::GamePaused(std::uintptr_t controller) const {
    cu::ScriptFunction::Frame f(isGamePaused_);
    f.Set("WorldContextObject", controller);
    f.Call(gameplayStatics_);
    return f.Get<bool>("ReturnValue");
}

// Whether the clean view sits on `component`, by distance and by angle
// between their forward axes.
bool Gates::ViewNear(std::uintptr_t component, const profile::Gate& gate, const cu::FVector& location,
                     const cu::FRotator& rotation, std::string& why) const {
    if (!d_.objects.Class(component) || !scene_.ClassMatches(component, kSceneComponent)) {
        why = gate.path.text + " is not a scene component";
        return false;
    }
    cu::ScriptFunction::Frame at(componentLocation_);
    at.Call(component);
    cu::ScriptFunction::Frame facing(componentForward_);
    facing.Call(component);
    const cu::FVector p = scene_.ReturnedVector(at), f = scene_.ReturnedVector(facing);
    const cu::FVector v = cu::QuatRotateVec(cu::QuatFromEulerDeg(rotation.Pitch, rotation.Yaw, rotation.Roll), {1, 0, 0});
    const double dx = p.X - location.X, dy = p.Y - location.Y, dz = p.Z - location.Z;
    const double cm = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double cosine = (f.X * v.X + f.Y * v.Y + f.Z * v.Z) / std::sqrt(f.X * f.X + f.Y * f.Y + f.Z * f.Z);
    const double deg = std::acos(cosine < -1 ? -1 : cosine > 1 ? 1 : cosine) * ::cameraunlock::math::kRadToDeg;
    return cm <= gate.maxCm && deg <= gate.maxDeg;
}

// Empty when the gate lets the pose through, otherwise why not.
std::string Gates::GateHolds(const profile::Gate& gate, const Roots& roots, const cu::FVector& location,
                             const cu::FRotator& rotation) {
    if (!gate.unless.empty() && scene_.AllTruthy(gate.unless, roots)) return {};
    if (scene_.AnyTruthy(gate.unlessAny, roots)) return {};
    std::string why;
    bool missing = false;
    const std::optional<ue::Value> v = scene_.Read(gate.path, roots, why, &missing);
    // A gate that lets an unreadable value through builds no message for it.
    const bool passUnreadable = gate.unreadable == profile::Gate::Unreadable::Pass ||
                                (gate.unreadable == profile::Gate::Unreadable::PassIfMissing && missing);
    const auto unreadable = [&](const auto& what) { return passUnreadable ? std::string{} : gate.reason + " (" + what() + ")"; };
    if (!v) return unreadable([&] { return "unreadable: " + why; });
    const auto noObject = [&] { return gate.path.text + " is no object"; };
    bool block = false;
    switch (gate.kind) {
        case profile::Gate::Kind::WhileTrue: block = v->Truthy(); break;
        case profile::Gate::Kind::WhileFalse: block = !v->Truthy(); break;
        case profile::Gate::Kind::WhileAbove: block = Number(*v) > gate.value; break;
        case profile::Gate::Kind::WhileBelow: block = Number(*v) < gate.value; break;
        case profile::Gate::Kind::WhileEquals: block = Number(*v) == gate.value; break;
        case profile::Gate::Kind::UnlessEquals: block = Number(*v) != gate.value; break;
        case profile::Gate::Kind::Class:
            if (v->kind != ue::Value::Kind::Object || !v->object) return unreadable(noObject);
            block = (!gate.forbid.empty() && scene_.ClassMatches(v->object, gate.forbid)) ||
                    (!gate.require.empty() && !scene_.ClassMatches(v->object, gate.require));
            break;
        case profile::Gate::Kind::ViewNear:
            if (v->kind != ue::Value::Kind::Object || !v->object) return unreadable(noObject);
            if (std::string unread; !ViewNear(v->object, gate, location, rotation, unread)) {
                if (!unread.empty()) return unreadable([&] { return unread; });
                block = true;
            }
            break;
    }
    return block && !::uht::profile::CutsceneLifted(gate) ? gate.reason : std::string{};
}

// The gate is asked every frame, so the class names are read again only when
// either class changes.
std::string Gates::ViewTargetHeld(std::uintptr_t viewTarget, std::uintptr_t pawn) const {
    struct Named {
        bool noTarget;
        std::uintptr_t viewTargetClass, pawnClass;
        std::string text;
    };
    thread_local std::optional<Named> last;
    const cu::Objects& o = d_.objects;
    const std::uintptr_t viewTargetClass = o.Class(viewTarget), pawnClass = o.Class(pawn);
    const auto named = [&](std::uintptr_t cls) { return cls ? o.Name(cls) : std::string("of a class that does not read"); };
    if (!last || last->noTarget != !viewTarget || last->viewTargetClass != viewTargetClass || last->pawnClass != pawnClass)
        last = Named{!viewTarget, viewTargetClass, pawnClass,
                     "view target is not the pawn (view target " + (viewTarget ? named(viewTargetClass) : "none") +
                         ", pawn " + named(pawnClass) + ")"};
    return last->text;
}

std::string Gates::HeldBy(std::uintptr_t controller, const cu::FVector& location, const cu::FRotator& rotation) {
    const ControllerFields& fields = scene_.Fields();
    const Roots roots = scene_.RootsOf(controller);
    const std::uintptr_t pawn = roots.pawn;
    if (!pawn) return profile_->playerActor ? "no player actor (" + profile_->playerActor->text + " reads none)" : "no pawn";
    if (profile_->cursorGate && (ReadAt<std::uint8_t>(controller + fields.cursorByte) & fields.cursorMask) &&
        (profile_->cursorUnless.empty() || !scene_.AllTruthy(profile_->cursorUnless, roots)))
        return "mouse cursor shown";
    if (profile_->viewTargetGate && roots.viewTarget != pawn) return ViewTargetHeld(roots.viewTarget, pawn);
    if (profile_->pausedGate && GamePaused(controller)) return "game paused";
    for (const profile::Gate& gate : profile_->gates)
        if (std::string held = GateHolds(gate, roots, location, rotation); !held.empty()) return held;
    return {};
}

std::string Gates::HeldFor(const std::vector<std::string>& reasons, std::uintptr_t controller, const cu::FVector& location,
                           const cu::FRotator& rotation) {
    if (reasons.empty()) return {};
    const Roots roots = scene_.RootsOf(controller);
    for (const profile::Gate& gate : profile_->gates)
        // A gate held because its value does not read answers more than its reason.
        if (std::find(reasons.begin(), reasons.end(), gate.reason) != reasons.end() &&
            GateHolds(gate, roots, location, rotation) == gate.reason)
            return gate.reason;
    return {};
}

}  // namespace uht::view
