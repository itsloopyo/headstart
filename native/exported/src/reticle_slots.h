// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace uht::exported::reticle {

// An entry for each crosshair element the game calls, up to N at once. An
// element the game has not called for `retiredMs` went with the HUD it
// belonged to, and its entry is free for the next one, so a session that
// rebuilds the HUD on every load does not run out. The game may still hold
// that element and call it again later (a HUD hidden for a while): what its
// entry had moved or hidden is parked by the element's address and given back
// then (`back` runs on it under the entry's lock), so the place it was moved
// to is not taken for the game's own. The address may instead belong to a new
// element by then: its place is measured against what was written, and
// `back` checks what can be read again, such as whether it is hidden. The
// newest kMaxParked are kept; past that the oldest is dropped, and Find says
// so.
template <class State, int N>
struct ElementSlots {
    struct Entry {
        SRWLOCK lock = SRWLOCK_INIT;
        State state;                  // under `lock`
        std::uintptr_t ui = 0;        // under the caller's table lock
        std::uint64_t lastSeenMs = 0;  // under the caller's table lock
    };
    enum class Outcome { Seen, Added, AddedBack, Busy, Full };
    static constexpr std::size_t kMaxParked = 64;

    Entry entries[N];
    std::vector<std::pair<std::uintptr_t, State>> parked;

    // The entry for `ui`, under the caller's table lock. `moved(state)`: the
    // state has something of the element's moved or hidden. Busy: a free
    // entry's own lock was held, so nothing is moved this time. `dropped`:
    // a parked state was dropped to keep kMaxParked.
    template <class Moved, class Back>
    Entry* Find(std::uintptr_t ui, std::uint64_t now, std::uint64_t retiredMs, Moved moved, Back back, Outcome& outcome,
                bool& dropped) {
        dropped = false;
        Entry* oldest = &entries[0];
        for (Entry& en : entries) {
            if (en.ui == ui) {
                en.lastSeenMs = now;
                outcome = Outcome::Seen;
                return &en;
            }
            if (en.lastSeenMs < oldest->lastSeenMs) oldest = &en;
        }
        const bool free = !oldest->ui || now - oldest->lastSeenMs > retiredMs;
        if (!free) {
            outcome = Outcome::Full;
            return nullptr;
        }
        if (!TryAcquireSRWLockExclusive(&oldest->lock)) {
            outcome = Outcome::Busy;
            return nullptr;
        }
        if (oldest->ui && moved(oldest->state)) dropped = Park(oldest->ui, std::move(oldest->state));
        outcome = Outcome::Added;
        oldest->state = State{};
        for (auto it = parked.begin(); it != parked.end(); ++it)
            if (it->first == ui) {
                oldest->state = std::move(it->second);
                parked.erase(it);
                outcome = Outcome::AddedBack;
                back(oldest->state);
                break;
            }
        oldest->ui = ui;
        oldest->lastSeenMs = now;
        ReleaseSRWLockExclusive(&oldest->lock);
        return oldest;
    }

private:
    bool Park(std::uintptr_t ui, State&& state) {
        for (auto& p : parked)
            if (p.first == ui) {
                p.second = std::move(state);
                return false;
            }
        parked.emplace_back(ui, std::move(state));
        if (parked.size() <= kMaxParked) return false;
        parked.erase(parked.begin());
        return true;
    }
};

}  // namespace uht::exported::reticle
