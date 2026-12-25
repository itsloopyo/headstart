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

std::vector<std::uintptr_t> UnderDraw(std::span<const std::uintptr_t> outwards) {
    const auto ours = std::ranges::find(outwards, std::uintptr_t{0});
    if (ours == outwards.end() || ours == outwards.begin()) return {};
    std::vector<std::uintptr_t> found;
    for (auto at = ours - 1; at != outwards.begin();)
        if (const std::uintptr_t f = *--at; std::ranges::find(found, f) == found.end()) found.push_back(f);
    return found;
}

const char* EmptyEngineField(const std::function<std::optional<std::uintptr_t>(const char*)>& held) {
    // DebugEditorMaterial is one the editor alone loads and draws with. LevelColorationLitMaterial is what
    // debug view modes draw with, so a game that leaves it empty cannot be in one.
    for (const char* name : {"GameSingleton", "DebugEditorMaterial", "LevelColorationLitMaterial"})
        if (held(name) == 0) return name;
    return nullptr;
}

bool KeptObjects::Alive() {
    if (picture_ && !Holds()) player_ = field_ = picture_ = 0;
    return player_ != 0;
}

void KeptObjects::Keep(std::uintptr_t player, std::uintptr_t field, std::uintptr_t picture) {
    player_ = player;
    field_ = field;
    Keep(picture);
}

void KeptObjects::Keep(std::uintptr_t picture) { *reinterpret_cast<std::uintptr_t*>(field_) = picture_ = picture; }

void KeptObjects::LetGo() {
    if (Holds()) *reinterpret_cast<std::uintptr_t*>(field_) = 0;
    *this = {};
}

bool SlotsComing::InStep() {
    const std::lock_guard<std::mutex> hold(lock_);
    return inStep_ && frames_.size() <= kOnTheirWay;
}

void SlotsComing::StartAgain() {
    const std::lock_guard<std::mutex> hold(lock_);
    frames_.clear();
    inStep_ = true;
}

void SlotsComing::Built(std::optional<int> slot) {
    constexpr std::size_t kMost = 8;
    const std::lock_guard<std::mutex> hold(lock_);
    if (!slot) inStep_ = false;
    if (frames_.size() == kMost) Lose();
    frames_.push_back({slot});
}

void SlotsComing::Asked(int slot, std::uint32_t thread) {
    const std::lock_guard<std::mutex> hold(lock_);
    builder_ = thread;
    // One of the same slot that was never asked for may still be there from before.
    const auto newest = std::ranges::find_if(frames_.rbegin(), frames_.rend(), [&](const Frame& f) { return f.slot == slot && !f.asked; });
    if (newest != frames_.rend()) newest->asked = true;
}

std::ptrdiff_t SlotsComing::AskedBehindFront() const {
    return frames_.empty() ? 0 : std::count_if(frames_.begin() + 1, frames_.end(), [](const Frame& f) { return f.asked; });
}

void SlotsComing::Lose() {
    frames_.pop_front();
    inStep_ = false;
}

SlotsComing::Came SlotsComing::Presents(bool drawn, std::uint32_t thread) {
    const std::lock_guard<std::mutex> hold(lock_);
    const std::ptrdiff_t ahead = thread == builder_ ? 0 : 1;
    while (AskedBehindFront() > ahead) Lose();
    while (drawn && AskedBehindFront() > 0 && !frames_.front().asked) Lose();
    if (drawn && (frames_.empty() || !frames_.front().asked)) inStep_ = false;
    if (frames_.empty()) return {};
    const Frame front = frames_.front();
    // The renderer has not come to it, so what is presented is something else.
    if (front.slot && !front.asked && AskedBehindFront() == 0) return {};
    frames_.pop_front();
    return {true, front.asked ? front.slot : std::nullopt};
}

void HeldSettings::Hold() {
    // A game that sets one of them back this often will not have it held.
    constexpr int kTimes = 20;
    bool finished = false;
    for (const HeldSetting& s : settings_) {
        const float now = engine_.Get(s.name);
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
