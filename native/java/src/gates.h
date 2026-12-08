// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <string>
#include <vector>

#include "profile.h"

// The profile's gates, with every path they read laid out in one list. The host
// reads that list each frame (NaN where a link is null) and the gates decide
// here, the same way every backend's gates do.
namespace uht::java::gates {

struct Bound {
    profile::Gate gate;
    int path = 0;
    std::vector<int> unless, unlessAny;
};

struct Set {
    std::vector<std::string> paths;
    std::vector<Bound> gates;
};

inline Set Bind(const std::vector<profile::Gate>& list) {
    Set s;
    const auto index = [&s](const std::string& path) {
        for (std::size_t i = 0; i < s.paths.size(); ++i)
            if (s.paths[i] == path) return static_cast<int>(i);
        s.paths.push_back(path);
        return static_cast<int>(s.paths.size() - 1);
    };
    for (const profile::Gate& g : list) {
        Bound b;
        b.gate = g;
        b.path = index(g.path);
        for (const std::string& u : g.unless) b.unless.push_back(index(u));
        for (const std::string& u : g.unlessAny) b.unlessAny.push_back(index(u));
        s.gates.push_back(std::move(b));
    }
    return s;
}

inline bool Truthy(double v) { return !std::isnan(v) && v != 0; }

// Why the pose is held off, or empty when every gate lets it through.
// `values` holds one number per path in s.paths.
inline std::string HeldBy(const Set& s, const double* values) {
    using Kind = profile::Gate::Kind;
    for (const Bound& b : s.gates) {
        bool allUnless = !b.unless.empty();
        for (int u : b.unless) allUnless = allUnless && Truthy(values[u]);
        if (allUnless) continue;
        bool anyUnless = false;
        for (int u : b.unlessAny) anyUnless = anyUnless || Truthy(values[u]);
        if (anyUnless) continue;
        const double v = values[b.path];
        if (std::isnan(v)) {
            // Names are all found at start, so only a null link gets here.
            if (b.gate.unreadable == profile::Gate::Unreadable::Pass) continue;
            return b.gate.reason + " (" + b.gate.path + " has a null link)";
        }
        bool block = false;
        switch (b.gate.kind) {
            case Kind::WhileTrue: block = v != 0; break;
            case Kind::WhileFalse: block = v == 0; break;
            case Kind::WhileEquals: block = v == b.gate.value; break;
            case Kind::UnlessEquals: block = v != b.gate.value; break;
            case Kind::WhileAbove: block = v > b.gate.value; break;
            case Kind::WhileBelow: block = v < b.gate.value; break;
            case Kind::Class:
            case Kind::ViewNear: break;  // refused by profile::Parse
        }
        if (block && !::uht::profile::CutsceneLifted(b.gate)) return b.gate.reason;
    }
    return {};
}

}  // namespace uht::java::gates
