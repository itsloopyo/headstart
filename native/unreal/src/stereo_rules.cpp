// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_rules.h"

#include <algorithm>
#include <exception>

#include <cameraunlock/hooks/vtable_slot.h>

namespace uht::eyes {

Trust::Step Trust::Next(bool wanted, bool taken, bool gone, std::uint64_t now) {
    if (!wanted) {
        *this = {};
        return Step::LetGo;
    }
    if (!taken) return Step::Flat;
    if (gone) return Step::LetGo;
    if (!draws_ && flats_ >= kFlats && now - flatSince_ >= kFlatMs) return Step::LookAgain;
    return draws_ ? Step::Stereo : Step::Flat;
}

void Trust::Taken(std::uint64_t now) {
    draws_ = false;
    wrong_ = flats_ = 0;
    flatSince_ = now;
}

void Trust::Flat(Scene scene, std::uint64_t now) {
    if (scene != Scene::Right) {
        ++flats_;
        return;
    }
    flats_ = 0;
    flatSince_ = now;
    draws_ = now >= restsUntil_;
}

bool Trust::Stereo(Scene scene, std::uint64_t now) {
    if (scene == Scene::Right) {
        wrong_ = 0;
        run_ = kRun;
        rest_ = kRestMs;
    }
    if (scene != Scene::Wrong || ++wrong_ < run_) return false;
    // A map that is looked at for a while is over with the first flat frame that is right. What is right in a flat
    // frame and wrong in 3D all the same is tried less and less often.
    if (run_ == kShortRun) {
        restsUntil_ = now + rest_;
        rest_ = std::min(rest_ * 2, kLongestRestMs);
    }
    run_ = kShortRun;
    Taken(now);
    return true;
}

bool KeptObjects::Alive() {
    if (picture_ && !Holds()) player_ = field_ = picture_ = 0;
    return player_ != 0;
}

bool KeptObjects::Answered(std::uintptr_t picture, std::uint64_t now) {
    if (picture) return true;
    // Nothing keeps a player whose first picture was refused.
    if (!picture_) player_ = 0;
    asksAt_ = now + kAgainMs;
    return false;
}

void KeptObjects::Keep(std::uintptr_t picture) { *reinterpret_cast<std::uintptr_t*>(field_) = picture_ = picture; }

void KeptObjects::LetGo() {
    if (Holds()) *reinterpret_cast<std::uintptr_t*>(field_) = 0;
    *this = {};
}

void SlotsComing::Asked(int slot, std::uint32_t thread) {
    const std::lock_guard<std::mutex> hold(lock_);
    builder_ = thread;
    slots_.push_back(slot);
    // Nothing is presented meanwhile.
    if (slots_.size() > 4) slots_.pop_front();
}

std::optional<int> SlotsComing::Presents(bool drawn, std::uint32_t thread) {
    const std::lock_guard<std::mutex> hold(lock_);
    if (!drawn) {
        if (++flat_ >= 2) slots_.clear();
        return std::nullopt;
    }
    flat_ = 0;
    const std::size_t most = thread == builder_ ? 1 : 2;
    while (slots_.size() > most) slots_.pop_front();
    if (slots_.empty()) return std::nullopt;
    const int slot = slots_.front();
    slots_.pop_front();
    return slot;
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
