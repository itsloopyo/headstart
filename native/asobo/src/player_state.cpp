// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>

#include "player.h"

namespace uht::asobo::player {

std::string_view Moved(const std::vector<std::string_view>& states, std::string& why) {
    if (states.empty()) {
        why = "no character the player can move is found";
        return {};
    }
    std::string_view active;
    int actives = 0;
    for (const std::string_view s : states) {
        if (s.empty()) {
            why = "a character the player could move has gone (a load) and they are looked for again";
            return {};
        }
        if (s != kInactive) {
            active = s;
            ++actives;
        }
    }
    if (actives == 0) return kInactive;
    if (actives > 1) {
        why = std::to_string(actives) + " characters are moved at once, so which is the player's is not known";
        return {};
    }
    return active;
}

std::string HeldFor(std::string_view state, const std::string& unread) {
    // Without the character a death or a cutscene cannot be told from play.
    if (state.empty()) return "the player's character is not read: " + unread;
    if (state == kInactive) return "no character is moved by the player (" + kInactive + ")";
    if (const auto death = std::find(kDeath.begin(), kDeath.end(), state); death != kDeath.end())
        return "the player's character is dying or dead (" + *death + ")";
    if (state == kCutsceneWait) return "the player's character is in " + kCutsceneWait + ", read as waiting on a cutscene";
    return {};
}

}  // namespace uht::asobo::player
