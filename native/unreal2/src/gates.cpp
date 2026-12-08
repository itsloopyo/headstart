// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gates.h"

#include <optional>
#include <stdexcept>

#include "session.h"

namespace uht::ue2::gates {
namespace {

// A gate's unless paths all read true, or any of its unless_any does.
bool Excused(const Gate& gate) {
    if (!gate.unless.empty()) {
        bool all = true;
        for (const Path& p : gate.unless) {
            std::string why;
            const std::optional<Value> v = session::Read(p, why);
            all = all && v && v->Truthy();
        }
        if (all) return true;
    }
    return session::AnyTruthy(gate.unlessAny);
}

std::string ClassGateHolds(const Gate& gate, const Value& v) {
    const Reflection& r = session::Refl();
    if (v.kind != Value::Kind::Object) return gate.reason + " (" + gate.path.text + " is not an object)";
    bool forbidden = false, required = gate.require.empty();
    for (const std::string& c : gate.forbid) forbidden = forbidden || (v.object && r.IsA(v.object, c));
    for (const std::string& c : gate.require) required = required || (v.object && r.IsA(v.object, c));
    // A None object is no value to judge, as unreadable, so it keeps its hold.
    if ((forbidden || !required) && !(v.object && ::uht::profile::CutsceneLifted(gate)))
        return gate.reason + " (" + gate.path.text + " is " + (v.object ? r.ClassName(v.object) : std::string("None")) + ")";
    return {};
}

bool ValueBlocks(const Gate& gate, const Value& v) {
    const double x = v.Number();
    switch (gate.kind) {
        case Gate::Kind::WhileTrue: return v.Truthy();
        case Gate::Kind::WhileFalse: return !v.Truthy();
        case Gate::Kind::WhileEquals: return x == gate.value;
        case Gate::Kind::UnlessEquals: return x != gate.value;
        case Gate::Kind::WhileAbove: return x > gate.value;
        case Gate::Kind::WhileBelow: return x < gate.value;
        case Gate::Kind::Class:
        case Gate::Kind::ViewNear: break;
    }
    throw std::logic_error("a class or view_near gate got here");
}

// Why `gate` holds the pose off; empty when it does not.
std::string Holds(const Gate& gate) {
    if (Excused(gate)) return {};
    std::string why;
    bool missing = false;
    const std::optional<Value> v = session::Read(gate.path, why, &missing);
    if (!v) {
        const bool pass = gate.unreadable == Gate::Unreadable::Pass || (gate.unreadable == Gate::Unreadable::PassIfMissing && missing);
        return pass ? std::string{} : gate.reason + " (" + gate.path.text + " unreadable: " + why + ")";
    }
    if (gate.kind == Gate::Kind::Class) return ClassGateHolds(gate, *v);
    return ValueBlocks(gate, *v) && !::uht::profile::CutsceneLifted(gate) ? gate.reason + " (" + gate.path.text + " " + v->ToString() + ")"
                                                                          : std::string{};
}

}  // namespace

std::string HeldBy() {
    const Reflection& r = session::Refl();
    const Profile& profile = session::GameProfile();
    const std::uintptr_t controller = session::Controller();
    const std::uintptr_t pawn = session::PawnOf(controller);
    if (!pawn) return "the controller has no pawn";
    if (profile.pausedGate) {
        if (const std::uintptr_t pauser = session::Pauser())
            return "the game is paused (" + r.Name(session::Level()) + ".Pauser is " + r.Name(pauser) + ")";
    }
    if (profile.viewTargetGate) {
        const std::uintptr_t target = session::Root("view_target");
        if (target && target != pawn && target != controller) return "the view is on " + r.Name(target);
    }
    for (const Gate& gate : profile.gates)
        if (std::string held = Holds(gate); !held.empty()) return held;
    return {};
}

}  // namespace uht::ue2::gates
