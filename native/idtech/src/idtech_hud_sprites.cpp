// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "idtech_world_parts.h"
#include <cameraunlock/memory/process_memory.h>

// Doom 3 BFG's Flash HUD crosshair (idtech_world.h, hud::Install).
namespace uht::idtech::world {

using namespace parts;

namespace {

namespace log = ::cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

constexpr std::size_t kSpriteScan = 0x400;

struct Sprites {
    std::vector<std::string> sprites;
    void* original = nullptr;
    // Where a sprite instance keeps the pointer to its name, once the first
    // sprites drawn have shown it; -1 until then, -2 when they did not.
    std::atomic<std::int32_t> nameAt{-1};
    std::mutex learnLock;
    std::unordered_set<std::uintptr_t> learnedFrom;
    std::array<std::uint32_t, kSpriteScan / sizeof(std::uintptr_t)> namesAt{};
};
Sprites g_sprites;

bool NamesCursor(std::uintptr_t text) {
    const std::string name = g_mem.Ascii(text, kNameMax);
    if (name.empty()) return false;
    for (const std::string& s : g_sprites.sprites)
        if (s == name) return true;
    return false;
}

// Where sprite instances keep their names, learnt from the first sprites
// drawn. The name is an idStr (len, data, allocedAndFlag, baseBuffer[20])
// and a name under 20 characters, an empty one too, sits in its own
// baseBuffer, so in a 32-bit game its data pointer points 8 bytes past
// itself. Sprite
// instances lie side by side, 0x90 apart in the Steam build, so such a
// pointer also turns up a whole instance or more further on, in a neighbour:
// the name is the first place where most of the sprites have one.
constexpr std::size_t kNameLearnSprites = 16;
constexpr std::size_t kNameLearnAgree = 12;

void LearnNameAt(std::uintptr_t sprite) {
    std::uintptr_t words[kSpriteScan / sizeof(std::uintptr_t)];
    if (!g_mem.Read(sprite, words, sizeof words)) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true))
            log::Line("hud: a sprite instance could not be read whole while learning where names are kept, so it does not count");
        return;
    }
    std::lock_guard<std::mutex> lock(g_sprites.learnLock);
    if (g_sprites.nameAt.load(std::memory_order_relaxed) != -1 || !g_sprites.learnedFrom.insert(sprite).second) return;
    for (std::size_t i = 0; i < std::size(words); ++i)
        if (words[i] == sprite + i * sizeof(std::uintptr_t) + 8) ++g_sprites.namesAt[i];
    if (g_sprites.learnedFrom.size() < kNameLearnSprites) return;
    for (std::size_t i = 0; i < std::size(words); ++i) {
        if (g_sprites.namesAt[i] < kNameLearnAgree) continue;
        const auto at = static_cast<std::int32_t>(i * sizeof(std::uintptr_t));
        g_sprites.nameAt.store(at, std::memory_order_release);
        log::Line("hud: a sprite instance keeps its name at +0x%x, where %u of the first %zu sprites drawn hold one", at,
                  g_sprites.namesAt[i], kNameLearnSprites);
        return;
    }
    g_sprites.nameAt.store(-2, std::memory_order_release);
    log::Line("hud: no offset in the first %zu sprites drawn holds a name in at least %zu of them, so the crosshair is drawn where the game put it",
              kNameLearnSprites, kNameLearnAgree);
}

// Whether `sprite` is one of the profile's, by its name.
bool IsCursor(std::uintptr_t sprite) {
    const std::int32_t at = g_sprites.nameAt.load(std::memory_order_acquire);
    if (at == -1) LearnNameAt(sprite);
    if (at < 0) return false;
    return NamesCursor(g_mem.Ptr(sprite + static_cast<std::uintptr_t>(at)));
}

BOOL CALLBACK PickLargestWindow(HWND window, LPARAM param) {
    auto& best = *reinterpret_cast<std::pair<HWND, LONG>*>(param);
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    RECT r{};
    if (owner != GetCurrentProcessId() || !IsWindowVisible(window) || !GetClientRect(window, &r)) return TRUE;
    if (const LONG area = r.right * r.bottom; area > best.second) best = {window, area};
    return TRUE;
}

// The game's window, the largest visible one the process owns, looked for
// again once the one found is gone.
HWND GameWindow() {
    static std::atomic<HWND> found{nullptr};
    if (HWND w = found.load(std::memory_order_acquire); w && IsWindow(w)) return w;
    std::pair<HWND, LONG> best{nullptr, 0};
    EnumWindows(&PickLargestWindow, reinterpret_cast<LPARAM>(&best));
    found.store(best.first, std::memory_order_release);
    return best.first;
}

// swfRenderState_t holds the sprite's swfMatrix_t, whose tx and ty are its
// place on screen in the renderer's pixels, y down (DOOM-3-BFG
// neo/swf/SWF_Types.h, SWF_Render.cpp idSWF::Render); where tx sits is read
// off the game's code (Discovery::spriteTx). The state a sprite is drawn with
// already holds its own place in its parent, so moving tx and ty moves it and
// everything in it. The renderer's pixels are the game window's client area
// while the pixel aspect is 1.
std::int32_t g_tx = -1;

// The shift to put the crosshair on the aim, or false to draw it where the
// game put it.
bool CursorShiftNow(const float (&t)[2], float& dx, float& dy) {
    const AimPlace aim = AimNow();
    if (!aim.shown) return false;
    RECT client{};
    const HWND window = GameWindow();
    if (!window || !GetClientRect(window, &client)) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) log::Line("hud: the process has no visible window to measure, so the crosshair was drawn where the game put it");
        return false;
    }
    CursorShift(aim.x, aim.y, static_cast<float>(client.right), static_cast<float>(client.bottom), dx, dy);
    static std::atomic<bool> loggedStill{false}, loggedMoved{false};
    const bool moved = std::fabs(dx) > 4 || std::fabs(dy) > 4;
    if (!(moved ? loggedMoved : loggedStill).exchange(true))
        log::Line("hud: a crosshair drawn at (%.1f, %.1f) in a %ldx%ld window, moved by (%.1f, %.1f)", t[0],
                  t[1], client.right, client.bottom, dx, dy);
    return true;
}

using RenderSpriteFn = void(__fastcall*)(void*, void*, void*, std::uintptr_t, const void*, int, int);
// The crosshair's place is moved in the caller's own render state for the
// length of the draw and put back after it, so the caller sees its state as
// it left it. No C++ objects here: __finally cannot share a function with
// unwinding.
void __fastcall SpriteDetour(void* swf, void* edx, void* gui, std::uintptr_t sprite, const void* state, int time, int split) {
    const auto original = reinterpret_cast<RenderSpriteFn>(g_sprites.original);
    if (!AimArmed() || !sprite || !state || !IsCursor(sprite)) return original(swf, edx, gui, sprite, state, time, split);
    auto* tx = static_cast<std::uint8_t*>(const_cast<void*>(state)) + g_tx;
    float t[2];
    std::memcpy(t, tx, sizeof t);
    float dx, dy;
    if (!CursorShiftNow(t, dx, dy)) return original(swf, edx, gui, sprite, state, time, split);
    const float moved[2] = {t[0] + dx, t[1] + dy};
    std::memcpy(tx, moved, sizeof moved);
    __try {
        original(swf, edx, gui, sprite, state, time, split);
    } __finally {
        std::memcpy(tx, t, sizeof t);
    }
}

}  // namespace

void hud::Install(const Discovery& d, std::vector<std::string> sprites, double distanceCm, double cmPerUnit) {
    SetAim(d, distanceCm, cmPerUnit);
    g_sprites.sprites = std::move(sprites);
    g_tx = d.spriteTx;
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(d.renderSprite), reinterpret_cast<void*>(&SpriteDetour), &g_sprites.original, "RenderSprite");
    ArmAim();
    std::string names;
    for (const std::string& s : g_sprites.sprites) names += (names.empty() ? "" : ", ") + s;
    if (d.trace)
        log::Line("hud: the sprites %s are drawn on the clean aim, where the render world's trace meets it or %.0f m out",
                  names.c_str(), distanceCm / 100.0);
    else
        log::Line("hud: the sprites %s are drawn on the clean aim %.0f m out: %s", names.c_str(), distanceCm / 100.0,
                  d.traceWhy.c_str());
}

}  // namespace uht::idtech::world
