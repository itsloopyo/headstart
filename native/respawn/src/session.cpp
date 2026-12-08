// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "session.h"

#include <cctype>

namespace uht::respawn {
namespace {

bool StartsWithAny(const std::string& s, const std::vector<std::string>& prefixes) {
    for (const std::string& p : prefixes)
        if (s.compare(0, p.size(), p) == 0) return true;
    return false;
}

}  // namespace

std::string LevelOf(const char* raw) {
    if (!raw) return {};
    std::string s(raw);
    if (const auto slash = s.find_last_of("/\\"); slash != std::string::npos) s.erase(0, slash + 1);
    if (const auto dot = s.find('.'); dot != std::string::npos) s.erase(dot);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

const std::string& SessionGate::Held(const std::string& level, double nowMs, const std::function<bool()>& paused) {
    if (!seen_ || level != level_) {
        seen_ = true;
        level_ = level;
        changedAt_ = nowMs;
        ++serial_;
        tracked_ = StartsWithAny(level, rules_.tracked);
        heldFor_ = Hold::Unset;
        if (latched_.empty() && StartsWithAny(level, rules_.multiplayer))
            latched_ = "the multiplayer level " + level + " loaded, so the pose stays off until the game restarts";
    }
    const Hold now = !latched_.empty()                        ? Hold::Latched
                     : level.empty()                          ? Hold::NoLevel
                     : !tracked_                              ? Hold::Untracked
                     : nowMs - changedAt_ < rules_.warmupMs   ? Hold::Loading
                     : paused()                               ? Hold::Paused
                                                              : Hold::None;
    if (now == heldFor_) return held_;
    heldFor_ = now;
    switch (now) {
        case Hold::Latched: held_ = latched_; break;
        case Hold::NoLevel: held_ = "no level is loaded"; break;
        case Hold::Untracked: held_ = "the level " + level + " is not one the profile tracks"; break;
        case Hold::Loading: held_ = "the level " + level + " is loading"; break;
        case Hold::Paused: held_ = "the game is paused"; break;
        case Hold::None:
        case Hold::Unset: held_.clear(); break;
    }
    return held_;
}

void SessionGate::Latch(const std::string& why) {
    if (latched_.empty()) latched_ = why;
}

}  // namespace uht::respawn
