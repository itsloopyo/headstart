// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_gates.h"

#include <algorithm>
#include <optional>

#include "live.h"

namespace uht::gamebryo::view {
namespace {

bool AllTruthy(const std::vector<profile::Path>& paths) {
    for (const profile::Path& p : paths)
        if (!live::Truth(p).value_or(false)) return false;
    return true;
}

}  // namespace

bool AnyTruthy(const std::vector<profile::Path>& paths) {
    for (const profile::Path& p : paths)
        if (live::Truth(p).value_or(false)) return true;
    return false;
}

namespace {

std::string Held(const profile::Profile& profile, const std::vector<profile::Path>& staysIn) {
    using Gate = uht::profile::BasicGate<profile::Path>;
    using Kind = profile::Path::Kind;
    const bool stays = AnyTruthy(staysIn);
    for (const Gate& gate : profile.gates) {
        // The interface is in its menu mode in every menu, that one as well.
        if (stays && (gate.path.kind == Kind::MenuMode ||
                      std::any_of(staysIn.begin(), staysIn.end(),
                                  [&gate](const profile::Path& p) { return p.kind == gate.path.kind && p.name == gate.path.name; })))
            continue;
        if (!gate.unless.empty() && AllTruthy(gate.unless)) continue;
        if (AnyTruthy(gate.unlessAny)) continue;
        const std::optional<bool> value = live::Truth(gate.path);
        if (!value) {
            if (gate.unreadable == Gate::Unreadable::Block) return gate.reason + " (cannot be read)";
            continue;
        }
        if ((gate.kind == Gate::Kind::WhileTrue ? *value : !*value) && !::uht::profile::CutsceneLifted(gate)) return gate.reason;
    }
    if (live::Failed()) return "a live object failed its check";
    return {};
}

}  // namespace

std::string HeldBy(const profile::Profile& profile) { return Held(profile, {}); }

std::string HeldInside(const profile::Profile& profile) { return Held(profile, profile.vr.staysIn); }

}  // namespace uht::gamebryo::view
