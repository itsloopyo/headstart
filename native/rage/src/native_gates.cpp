// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "native_gates.h"

namespace uht::rage {

NativeGates::NativeGates(const std::vector<Gate>& gates, const std::function<std::uintptr_t(const std::string&)>& handler,
                         NativeReader read)
    : read_(read) {
    for (const Gate& g : gates) {
        Resolved r{&g, handler(g.path), {}, {}};
        for (const std::string& name : g.unless) r.unless.push_back(handler(name));
        for (const std::string& name : g.unlessAny) r.unlessAny.push_back(handler(name));
        gates_.push_back(std::move(r));
    }
}

std::string NativeGates::Held() const {
    for (const Resolved& g : gates_)
        if (std::string held = Holds(g); !held.empty()) return held;
    return {};
}

std::string NativeGates::Holds(const Resolved& g) const {
    const Gate& gate = *g.gate;
    if (!g.unless.empty()) {
        bool all = true;
        for (std::uintptr_t h : g.unless) all = all && Read(h) != 0;
        if (all) return {};
    }
    for (std::uintptr_t h : g.unlessAny)
        if (Read(h) != 0) return {};
    const double v = Read(g.handler);
    bool block = false;
    switch (gate.kind) {
        case Gate::Kind::WhileTrue: block = v != 0; break;
        case Gate::Kind::WhileFalse: block = v == 0; break;
        case Gate::Kind::WhileEquals: block = v == gate.value; break;
        case Gate::Kind::UnlessEquals: block = v != gate.value; break;
        case Gate::Kind::WhileAbove: block = v > gate.value; break;
        case Gate::Kind::WhileBelow: block = v < gate.value; break;
        case Gate::Kind::Class:
        case Gate::Kind::ViewNear: break;  // refused by Parse
    }
    return block && !::uht::profile::CutsceneLifted(gate) ? gate.reason : std::string{};
}

}  // namespace uht::rage
