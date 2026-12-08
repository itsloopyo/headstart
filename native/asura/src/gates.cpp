// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gates.h"

#include <stdexcept>

namespace uht::asura::gates {
namespace {

bool Truthy(const std::optional<double>& v) { return v && *v != 0; }

bool Blocks(const Gate& g, double x) {
    switch (g.kind) {
        case Gate::Kind::WhileTrue: return x != 0;
        case Gate::Kind::WhileFalse: return x == 0;
        case Gate::Kind::WhileEquals: return x == g.value;
        case Gate::Kind::UnlessEquals: return x != g.value;
        case Gate::Kind::WhileAbove: return x > g.value;
        case Gate::Kind::WhileBelow: return x < g.value;
        case Gate::Kind::Class:
        case Gate::Kind::ViewNear: break;
    }
    throw std::logic_error("a gate kind profile::Parse refuses reached the Asura gates");
}

bool StandsAside(const Gate& g, const ReadFn& read) {
    if (!g.unless.empty()) {
        bool all = true;
        for (const profile::Path& p : g.unless) all = all && Truthy(read(p));
        if (all) return true;
    }
    for (const profile::Path& p : g.unlessAny)
        if (Truthy(read(p))) return true;
    return false;
}

}  // namespace

std::string Held(const std::vector<Gate>& gates, const ReadFn& read) {
    for (const Gate& g : gates) {
        const std::optional<double> v = read(g.path);
        if (!v) {
            if (g.unreadable == Gate::Unreadable::Block) return g.reason + " (" + g.path.text + " gave no number)";
            continue;
        }
        if (!Blocks(g, *v) || StandsAside(g, read) || uht::profile::CutsceneLifted(g)) continue;
        return g.reason;
    }
    return {};
}

bool Any(const std::vector<profile::Path>& paths, const ReadFn& read) {
    for (const profile::Path& p : paths)
        if (Truthy(read(p))) return true;
    return false;
}

}  // namespace uht::asura::gates
