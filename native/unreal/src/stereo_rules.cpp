// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_rules.h"

#include <algorithm>
#include <exception>

#include <cameraunlock/hooks/vtable_slot.h>

namespace uht::eyes {

bool KeptObjects::Alive() {
    if (picture_ && !Holds()) player_ = field_ = picture_ = 0;
    return player_ != 0;
}

void KeptObjects::Refused(std::uint64_t now) {
    if (!picture_) player_ = 0;
    asksAt_ = now + kAgainMs;
}

void KeptObjects::Keep(std::uintptr_t picture) { *reinterpret_cast<std::uintptr_t*>(field_) = picture_ = picture; }

void KeptObjects::LetGo() {
    if (Holds()) *reinterpret_cast<std::uintptr_t*>(field_) = 0;
    *this = {};
}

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

std::vector<std::uintptr_t> PutEntriesBack(const std::vector<std::uintptr_t>& entries, std::uintptr_t ours, std::uintptr_t original, const std::string& what,
                                           const std::function<void(const std::string&)>& say) {
    std::vector<std::uintptr_t> left;
    for (const std::uintptr_t entry : entries) {
        const auto* const holds = reinterpret_cast<const volatile std::uintptr_t*>(entry);
        if (*holds != ours) continue;
        try {
            cameraunlock::hooks::SwapSlot(reinterpret_cast<void**>(entry), reinterpret_cast<void*>(original), what);
        } catch (const std::exception& e) {
            say(e.what());
        }
        if (*holds == ours) left.push_back(entry);
    }
    return left;
}

}  // namespace uht::eyes
