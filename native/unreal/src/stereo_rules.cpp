// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_rules.h"

#include <algorithm>
#include <exception>

#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/memory/memory_view.h>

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

std::vector<std::uintptr_t> UnderDraw(std::span<const std::uintptr_t> outwards, std::uintptr_t enginesDraw) {
    const auto ours = std::ranges::find(outwards, std::uintptr_t{0});
    if (ours == outwards.end() || ours == outwards.begin()) return {};
    std::vector<std::uintptr_t> found;
    for (auto at = ours - 1; at != outwards.begin();) {
        const std::uintptr_t f = *--at;
        if (f == enginesDraw) found.clear();
        else if (std::ranges::find(found, f) == found.end()) found.push_back(f);
    }
    return found;
}

const char* EmptyEngineField(const std::function<std::optional<std::uintptr_t>(const char*)>& held) {
    // DebugEditorMaterial is one the editor alone loads and draws with. The LevelColoration ones are what debug
    // view modes draw with, so a game that leaves them empty cannot be in one. The ConstraintLimit ones are filled and
    // drawn with by code that a game's shipping build leaves out. PreviewShadowsIndicatorMaterial is as empty there, and
    // the renderer draws with it as soon as it is not.
    for (const char* name : {"GameSingleton", "DebugEditorMaterial", "LevelColorationLitMaterial", "LevelColorationUnlitMaterial", "ConstraintLimitMaterialPrismatic",
                             "ConstraintLimitMaterial"})
        if (held(name) == 0) return name;
    return nullptr;
}

std::uintptr_t TakeAdded(std::uintptr_t array, std::int32_t before) {
    std::int32_t& count = *reinterpret_cast<std::int32_t*>(array + sizeof(std::uintptr_t));
    if (before < 0 || count != before + 1) return 0;
    count = before;
    return (*reinterpret_cast<const std::uintptr_t* const*>(array))[before];
}

AsItWas::AsItWas(std::uintptr_t object, std::size_t size)
    : object_(object), words_(reinterpret_cast<const std::uint64_t*>(object), reinterpret_cast<const std::uint64_t*>(object) + size / 8) {}

std::vector<std::size_t> AsItWas::PutBack() {
    // Below 4 GB is where a float beside a zero reads as one.
    const auto address = [](std::uint64_t word) { return word > UINT32_MAX && cameraunlock::memory::PlausiblePtr(word); };
    std::vector<std::size_t> changed;
    for (std::size_t i = 0; i < words_.size(); ++i) {
        std::uint64_t& now = reinterpret_cast<std::uint64_t*>(object_)[i];
        if (now == words_[i] || address(now) || address(words_[i])) continue;
        now = words_[i];
        changed.push_back(i * 8);
    }
    return changed;
}

bool KeptObjects::Alive() {
    if (picture_ && (!Holds() || !HoldsPlayer())) {
        const std::uint64_t asksAt = asksAt_;
        LetGo();
        asksAt_ = asksAt;
    }
    return player_ != 0;
}

void KeptObjects::Keep(std::uintptr_t player, std::uintptr_t field, std::uintptr_t picture, std::uintptr_t own) {
    player_ = player;
    field_ = field;
    own_ = own;
    if (own) *reinterpret_cast<std::uintptr_t*>(own) = player;
    Keep(picture);
}

void KeptObjects::Keep(std::uintptr_t picture) { *reinterpret_cast<std::uintptr_t*>(field_) = picture_ = picture; }

void KeptObjects::LetGo() {
    if (Holds()) *reinterpret_cast<std::uintptr_t*>(field_) = 0;
    if (own_ && HoldsPlayer()) *reinterpret_cast<std::uintptr_t*>(own_) = 0;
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

float ToldSettings::At(std::wstring_view name, std::optional<float> menu) const {
    const auto told = told_.find(std::wstring(name));
    if (told != told_.end()) return told->second;
    if (!menu) throw std::runtime_error("the engine does not say what its settings are at, and the game has no user settings yet");
    return *menu;
}

bool HeldSettings::Hold() {
    // A game that sets one of them back this often will not have it held.
    constexpr int kTimes = 20;
    bool finished = false, already = true;
    for (const HeldSetting& s : settings_) {
        if (!engine_.Has(s.name)) continue;
        const float now = engine_.Get(s.name);
        auto held = std::ranges::find(held_, &s, &Held::setting);
        if (now == s.value) continue;
        already = false;
        if (!always_ && held != held_.end() && held->times == kTimes) continue;
        // Between two levels there is no world to ask the engine from, and a later call does this.
        if (!finished && !(finished = engine_.Finish())) return false;
        if (held == held_.end()) {
            engine_.Unset(s.name);
            held = held_.insert(held_.end(), {&s, now, engine_.Get(s.name) != now, 0});
            if (!held->byConsole) Close(s);
        } else {
            // Changed by the console since, and that is what the game gets back.
            held->was = now;
            held->byConsole = true;
        }
        ++held->times;
        engine_.Set(s.name, s.value);
    }
    return already;
}

// Notes a setting that the engine does not open to the game's menu again.
void HeldSettings::Close(const HeldSetting& s) {
    const std::optional<float> menu = engine_.Menu(s.name);
    if (!menu || std::ranges::find(closed_, &s, &Closed::setting) != closed_.end()) return;
    engine_.Set(s.name, s.value);
    engine_.Unset(s.name);
    if (engine_.Get(s.name) == s.value) closed_.push_back({&s, *menu});
}

void HeldSettings::Follow() {
    bool finished = false;
    for (Closed& c : closed_) {
        const std::optional<float> menu = engine_.Menu(c.setting->name);
        if (!menu || *menu == c.menu) continue;
        if (!finished && !(finished = engine_.Finish())) return;
        c.menu = *menu;
        engine_.Set(c.setting->name, *menu);
    }
}

bool HeldSettings::GiveBack() {
    if (held_.empty()) return true;
    if (!engine_.Finish()) return false;
    for (const Held& h : held_) {
        const wchar_t* const name = h.setting->name;
        // Changed by the console since, for the game or for the player.
        if (engine_.Get(name) != h.setting->value) continue;
        const auto closed = std::ranges::find(closed_, h.setting, &Closed::setting);
        const std::optional<float> menu = closed == closed_.end() ? std::nullopt : engine_.Menu(name);
        // Changed there while it was held.
        const bool chosen = menu && *menu != closed->menu;
        if (chosen) closed->menu = *menu;
        engine_.Set(name, chosen ? *menu : h.was);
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
