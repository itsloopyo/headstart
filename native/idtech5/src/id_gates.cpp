// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "id_gates.h"

namespace uht::idt {
namespace {

bool Holds(const Gate& gate, const std::optional<double>& v) {
    if (!v) return gate.unreadable == Gate::Unreadable::Block;
    switch (gate.kind) {
        case Gate::Kind::WhileTrue: return *v != 0;
        case Gate::Kind::WhileFalse: return *v == 0;
        case Gate::Kind::WhileEquals: return *v == gate.value;
        case Gate::Kind::UnlessEquals: return *v != gate.value;
        case Gate::Kind::WhileAbove: return *v > gate.value;
        case Gate::Kind::WhileBelow: return *v < gate.value;
        case Gate::Kind::Class:
        case Gate::Kind::ViewNear: return false;
    }
    return false;
}

}  // namespace

bool ReadsTruthy(const PathReader& read, const BoundPath& path) {
    const std::optional<double> v = read(path);
    return v && *v != 0;
}

std::string GateHold(const std::vector<BoundGate>& gates, const PathReader& read) {
    for (const BoundGate& b : gates) {
        const Gate& gate = b.gate;
        const std::optional<double> v = read(b.path);
        if (!Holds(gate, v) || (v && ::uht::profile::CutsceneLifted(gate))) continue;
        bool aside = !b.unless.empty();
        for (const BoundPath& u : b.unless) aside = aside && ReadsTruthy(read, u);
        for (const BoundPath& u : b.unlessAny) aside = aside || ReadsTruthy(read, u);
        if (aside) continue;
        return v ? gate.reason : gate.reason + " (" + gate.path.text + " does not read)";
    }
    return {};
}

}  // namespace uht::idt
