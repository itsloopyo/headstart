// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_gates.h"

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

std::string HeldBy(const profile::Profile& profile) {
    using Gate = uht::profile::BasicGate<profile::Path>;
    for (const Gate& gate : profile.gates) {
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

}  // namespace uht::gamebryo::view
