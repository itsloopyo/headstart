// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "game.h"
#include "profile.h"

// When the pose is held off: the engine's own gates every HPL3 game has, and
// the profile's [[gate]]s, read through the game's script functions.
namespace uht::hpl3::view {

// The objects a path starts from, for the frame being drawn.
struct Roots {
    std::uintptr_t player = 0, camera = 0, viewport = 0, map = 0;
};

// What `getter` reads from its root in `r`.
std::optional<double> Read(const Getter& getter, const Roots& r);
// Whether any of `getters` reads non-zero.
bool AnyTruthy(const std::vector<Getter>& getters, const Roots& r);

class Gates {
public:
    // Resolves every gate path through `registry`, throwing on one the game
    // does not register. `game` and `profile` must outlive it.
    Gates(const Game& game, const Registry& registry, const Profile& profile);

    // Why the pose is held off this frame; empty when it applies. The text
    // lives as long as the gates.
    std::string_view HeldBy(const Roots& r) const;
    // One log line for each of the profile's gates.
    void Log() const;

private:
    using Gate = profile::BasicGate<Path>;
    struct Resolved {
        const Gate* gate;
        Getter path;
        std::vector<Getter> unless, unlessAny;
        std::string unreadable;  // the reason given when the path has no object to read
    };
    static std::string_view Holds(const Resolved& rg, const Roots& r);

    const Game& game_;
    const Profile& profile_;
    std::vector<Resolved> gates_;
};

// Each of `paths` resolved through `registry`.
std::vector<Getter> Resolve(const Registry& registry, const std::vector<Path>& paths);

}  // namespace uht::hpl3::view
