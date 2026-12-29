// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// Whether the level the client has loaded may be tracked, asked every frame
// from the engine's own GetLevelName. Only a level named with a tracked prefix
// tracks (Titanfall 2's campaign maps are all sp_*); anything else, an empty
// name included, holds the pose off. A level named with a multiplayer prefix
// holds it off for the rest of the process, whatever loads after: a gate that
// stays out of matches cannot be one frame late. After
// titanfall-2-headtracking src/game_state.cpp.
namespace uht::respawn {

struct SessionRules {
    std::vector<std::string> tracked;      // level name prefixes, lower case
    std::vector<std::string> multiplayer;  // level name prefixes, lower case
    double warmupMs = 0;                   // held this long after the level changes
};

// "maps/sp_training.bsp" as "sp_training": no folders, no extension, lower case.
std::string LevelOf(const char* raw);

class SessionGate {
public:
    explicit SessionGate(SessionRules rules) : rules_(std::move(rules)) {}

    // Why the pose is held this frame, or "". `paused` is asked only on a
    // tracked level past its warmup. `nowMs` is any steady clock in ms. The
    // text lives until the next call, and is rebuilt only when the reason or
    // the level changes, since this runs every frame.
    const std::string& Held(const std::string& level, double nowMs, const std::function<bool()>& paused);
    // Holds the pose off for the rest of the process.
    void Latch(const std::string& why);
    bool Latched() const { return !latched_.empty(); }
    // The level Held was last asked of is one that tracks, paused or not.
    bool Tracks() const { return !Latched() && tracked_; }
    // Counts the level changes seen, so something read off one level's
    // objects can tell it is still that level.
    std::uint64_t LevelSerial() const { return serial_; }

private:
    enum class Hold { Unset, None, Latched, NoLevel, Untracked, Loading, Paused };

    SessionRules rules_;
    std::string latched_;
    std::string level_;
    bool seen_ = false;
    bool tracked_ = false;
    double changedAt_ = 0;
    std::uint64_t serial_ = 0;
    Hold heldFor_ = Hold::Unset;
    std::string held_;
};

}  // namespace uht::respawn
