// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "player.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <thread>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/heap_search.h>

#include "discover.h"
#include "memscan.h"

namespace uht::evolution::player {
namespace {

namespace log = ::cameraunlock::logging;

constexpr DWORD kCheckEveryMs = 500;
constexpr DWORD kLookAgainAfterMs = 1000;
std::atomic<std::uintptr_t> g_avatar{0};

using memscan::Read;
using memscan::ReadByte;

// What the avatar at `a` says, Absent unless the object there has the
// avatar's vtable, a player handle (found::Player::playerHandle) leading to
// an object whose first dword is a vtable, and a reticle byte of 0 or 1. The
// game keeps one Jackie whose handle leads to nothing from before the first
// level (rig run d16).
// A live avatar with no health is dead, as the HUD script has it: it hides
// the reticle and shows the death message at 0 or below. `player`, when
// given, gets the object the handle leads to; it is meaningful only when the
// answer is not Absent.
State Of(std::uintptr_t a, std::uint32_t* player = nullptr) {
    if (!a) return State::Absent;
    const found::Player& p = found::Get().player;
    std::uint32_t vtable = 0, handle = 0, followed = 0, followedVtable = 0;
    if (!Read(a, vtable) || vtable != p.avatarVtable) return State::Absent;
    if (!Read(a + p.playerHandle, handle) || !Read(handle, followed) || !followed) return State::Absent;
    if (player) *player = followed;
    if (!Read(followed, followedVtable) || !p.vtables.Holds(followedVtable)) return State::Absent;
    std::uint8_t shown = 0;
    if (!ReadByte(a + p.reticleShown, shown) || shown > 1) return State::Absent;
    std::uint32_t health = 0;
    if (!Read(a + p.health, health)) return State::Absent;
    if (static_cast<std::int32_t>(health) <= 0) return State::Dead;
    return shown ? State::Playing : State::Scripted;
}

// Whether the player an avatar's handle leads to is the human player at
// this machine: a HumanPlayer whose IsLocal byte is set.
bool LocalHuman(std::uint32_t player) {
    const found::Player& p = found::Get().player;
    std::uint32_t vtable = 0;
    std::uint8_t local = 0;
    return p.humanPlayerVtable && Read(player, vtable) && vtable == p.humanPlayerVtable && ReadByte(player + p.isLocal, local) && local;
}

void Watch() {
    std::uintptr_t loggedLive = 0;
    int loggedLives = -1, loggedLocals = -1;
    // Whether the avatar held was told from another by its local player,
    // which is then checked again each time.
    bool byLocal = false;
    for (;;) {
        std::uint32_t heldPlayer = 0;
        if (Of(g_avatar.load(), &heldPlayer) != State::Absent && (!byLocal || LocalHuman(heldPlayer))) {
            Sleep(kCheckEveryMs);
            continue;
        }
        g_avatar.store(0);
        const ULONGLONG started = GetTickCount64();
        int lives = 0, locals = 0;
        std::uintptr_t found = 0, local = 0;
        const cameraunlock::memory::HeapSearch look = cameraunlock::memory::FindInPrivateMemory(found::Get().player.avatarVtable, [&](std::uintptr_t a) {
            std::uint32_t player = 0;
            if (Of(a, &player) == State::Absent) return;
            ++lives;
            found = a;
            if (LocalHuman(player)) {
                ++locals;
                local = a;
            }
        });
        // Two avatars with a player were found in the restaurant at the start
        // of Survive The Hit (rig run e4, 2026-11-24); then the one the local
        // human player controls is taken. That pick has not run in the game.
        const std::uintptr_t live = lives == 1 ? found : locals == 1 ? local : 0;
        byLocal = lives > 1 && live;
        g_avatar.store(live);
        if (live != loggedLive || lives != loggedLives || locals != loggedLocals) {
            if (live)
                log::Line("player: the player's avatar is %p, of %d with a player, %d of them the local human player's (%zu dwords in memory "
                          "hold its class's vtable; looked in %llu ms)",
                          reinterpret_cast<void*>(live), lives, locals, look.matches, GetTickCount64() - started);
            else
                log::Line("player: %d avatars with a player, %d of them the local human player's (%zu dwords in memory hold its class's vtable; "
                          "looked in %llu ms)",
                          lives, locals, look.matches, GetTickCount64() - started);
            loggedLive = live;
            loggedLives = lives;
            loggedLocals = locals;
        }
        if (look.unread)
            log::Line("player: QueryWorkingSetEx failed on %zu runs of pages (last error %lu), which were not looked in", look.unread, look.lastError);
        Sleep(live ? kCheckEveryMs : kLookAgainAfterMs);
    }
}

}  // namespace

void Start() {
    std::thread([] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        Watch();
    }).detach();
    log::Line("player: looking for the player's avatar in the game's memory");
}

State Now() { return Of(g_avatar.load()); }

bool Zoomed() {
    const std::uintptr_t a = g_avatar.load();
    std::uint32_t posture = 0;
    const found::Player& p = found::Get().player;
    return a && p.zoomBit && Read(a + p.posture, posture) && (posture & p.zoomBit);
}

}  // namespace uht::evolution::player
