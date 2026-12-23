// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_rules.h"

#include <algorithm>

namespace uht::eyes {

void HeldSettings::Hold() {
    // A game that sets one of them back this often will not have it held.
    constexpr int kTimes = 20;
    bool finished = false;
    for (const HeldSetting& s : settings_) {
        const std::int32_t now = engine_.Get(s.name);
        auto held = std::ranges::find(held_, &s, &Held::setting);
        if (now == s.value || (held != held_.end() && held->times == kTimes)) continue;
        // Between two levels there is no world to ask the engine from, and a later call does this.
        if (!finished && !(finished = engine_.Finish())) return;
        if (held == held_.end()) {
            engine_.Unset(s.name);
            held = held_.insert(held_.end(), {&s, now, engine_.Get(s.name) != now, 0});
        } else {
            // Changed by the console since, and that is what the game gets back.
            held->was = now;
            held->byConsole = true;
        }
        ++held->times;
        engine_.Set(s.name, s.value);
    }
}

bool HeldSettings::GiveBack() {
    if (held_.empty()) return true;
    if (!engine_.Finish()) return false;
    for (const Held& h : held_) {
        const wchar_t* const name = h.setting->name;
        // Changed by the console since, for the game or for the player.
        if (engine_.Get(name) != h.setting->value) continue;
        engine_.Set(name, h.was);
        if (!h.byConsole) engine_.Unset(name);
    }
    held_.clear();
    return true;
}

}  // namespace uht::eyes
