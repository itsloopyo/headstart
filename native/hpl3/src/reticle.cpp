// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "game.h"

namespace uht::hpl3::reticle {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

struct Vec2f {
    float x, y;
};
struct Vec3f {
    float x, y, z;
};

// All nine arguments are declared though only the position is touched: the
// colours are on the stack, and a detour declaring fewer would forward whatever
// its own stack slots held in their place.
using DrawGfxFn = void(__fastcall*)(void* imGui, const void* gfx, const Vec3f* pos, const Vec2f* size, const void* col,
                                    const void* colTopLeft, const void* colTopRight, const void* colBotRight,
                                    const void* colBotLeft);
using GetFileFn = const void*(__fastcall*)(const void* gfx);
using HudSizeFn = const Vec2f*(__fastcall*)();
// The two-argument overload exists only for scripts: a wrapper that takes the
// set last (it calls the full member with its third argument as `this`).
using GuiDrawGfxFn = void(__fastcall*)(void* gfx, const Vec3f* pos, void* set);
using ImageSizeFn = const Vec2f*(__fastcall*)(const void* gfx);
using GuiSetFn = void*(__fastcall*)();

DrawGfxFn g_original = nullptr;
GetFileFn g_getFile = nullptr;
HudSizeFn g_hudSize = nullptr;
std::vector<std::string> g_sprites;
GuiDrawGfxFn g_guiOriginal = nullptr;
ImageSizeFn g_imageSize = nullptr;
GuiSetFn g_gameHudSet = nullptr;
HudSizeFn g_hudCenterSize = nullptr;
std::atomic<bool> g_guiSeen{false};

enum class Placement { Leave, Hide, Move };
std::atomic<Placement> g_placement{Placement::Leave};
std::atomic<float> g_x{0}, g_y{0};

std::mutex g_seenLock;
std::set<std::string, std::less<>> g_seen;

bool IsCrosshair(std::string_view file) {
    for (const std::string& pattern : g_sprites)
        if (NameMatches(pattern, file)) return true;
    return false;
}

// `pos` moved by the aim's offset from the middle, in the HUD's virtual units,
// y downward (the game's own projection maps -1 to 1 across the HUD's virtual
// size: script/player/PlayerState_Interact.hps, cMath_MatrixMulDivideW then
// cLux_GetHudVirtualSize).
Vec3f OnAim(const Vec3f& pos) {
    const Vec2f hud = *g_hudSize();
    Vec3f moved = pos;
    moved.x += g_x.load(std::memory_order_relaxed) * hud.x * 0.5f;
    moved.y -= g_y.load(std::memory_order_relaxed) * hud.y * 0.5f;
    return moved;
}

void __fastcall DrawGfxDetour(void* imGui, const void* gfx, const Vec3f* pos, const Vec2f* size, const void* col,
                              const void* colTopLeft, const void* colTopRight, const void* colBotRight,
                              const void* colBotLeft) {
    const Placement placement = g_placement.load(std::memory_order_relaxed);
    // The file is read in place: this runs for every sprite the HUD draws.
    const std::string_view file = placement == Placement::Leave ? std::string_view() : TStringView(g_getFile(gfx));
    if (placement == Placement::Leave || !IsCrosshair(file)) {
        g_original(imGui, gfx, pos, size, col, colTopLeft, colTopRight, colBotRight, colBotLeft);
        return;
    }
    {
        const std::lock_guard lock(g_seenLock);
        if (!g_seen.contains(file)) {
            const std::string& name = *g_seen.emplace(file).first;
            log::Line("reticle: moving the crosshair sprite %s onto the aim", name.c_str());
        }
    }
    // A crosshair pinned to an edge would claim an aim the picture does not hold.
    if (placement == Placement::Hide) return;
    const Vec3f moved = OnAim(*pos);
    g_original(imGui, gfx, &moved, size, col, colTopLeft, colTopRight, colBotRight, colBotLeft);
}

// The game HUD's element drawn with its middle at the HUD's middle is the
// crosshair: SOMA's Player.hps places it at centre size / 2 - image size / 2.
// Anything else the game HUD draws there is left alone: half a virtual unit is
// the slack.
void __fastcall GuiDrawGfxDetour(void* gfx, const Vec3f* pos, void* set) {
    const Placement placement = g_placement.load(std::memory_order_relaxed);
    if (placement == Placement::Leave || !gfx || set != g_gameHudSet()) {
        g_guiOriginal(gfx, pos, set);
        return;
    }
    const Vec2f size = *g_imageSize(gfx);
    const Vec2f centre = *g_hudCenterSize();
    constexpr float kSlack = 0.5f;
    if (std::fabs(pos->x + size.x * 0.5f - centre.x * 0.5f) > kSlack ||
        std::fabs(pos->y + size.y * 0.5f - centre.y * 0.5f) > kSlack) {
        g_guiOriginal(gfx, pos, set);
        return;
    }
    if (!g_guiSeen.exchange(true)) log::Line("reticle: moving the GUI element drawn at the HUD's middle onto the aim");
    if (placement == Placement::Hide) return;
    const Vec3f moved = OnAim(*pos);
    g_guiOriginal(gfx, &moved, set);
}

void Detour(const Discovery& found, const Reticle& reticle, std::uintptr_t moduleBase) {
    g_getFile = reinterpret_cast<GetFileFn>(found.gfxFile);
    g_hudSize = reinterpret_cast<HudSizeFn>(found.hudVirtualSize);
    g_sprites = reticle.sprites;

    if (!g_sprites.empty()) {
        cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(found.drawGfx), reinterpret_cast<void*>(&DrawGfxDetour),
                                                reinterpret_cast<void**>(&g_original), "cImGui::DrawGfx");
        std::string sprites;
        for (const std::string& s : g_sprites) sprites += (sprites.empty() ? "" : ", ") + s;
        log::Line("reticle: detoured cImGui::DrawGfx at RVA 0x%llx; sprites %s go onto the aim, traced up to %.0f m",
                  static_cast<unsigned long long>(found.drawGfx - moduleBase), sprites.c_str(), reticle.distanceCm / 100.0);
    }
    if (reticle.centredGui) {
        g_imageSize = reinterpret_cast<ImageSizeFn>(found.guiImageSize);
        g_gameHudSet = reinterpret_cast<GuiSetFn>(found.gameHudSet);
        g_hudCenterSize = reinterpret_cast<HudSizeFn>(found.hudCenterSize);
        try {
            cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(found.guiDrawGfx), reinterpret_cast<void*>(&GuiDrawGfxDetour),
                                                    reinterpret_cast<void**>(&g_guiOriginal), "cGuiSet::DrawGfx");
        } catch (...) {
            // Not half a crosshair: the sprite detour goes too.
            if (g_original) hooks::HookManager::Instance().RemoveHook(reinterpret_cast<void*>(found.drawGfx));
            throw;
        }
        log::Line("reticle: detoured cGuiSet::DrawGfx at RVA 0x%llx; the game HUD's element at its middle goes onto the "
                  "aim, traced up to %.0f m",
                  static_cast<unsigned long long>(found.guiDrawGfx - moduleBase), reticle.distanceCm / 100.0);
    }
}

}  // namespace

bool Install(const Discovery& found, const Reticle& reticle, std::uintptr_t moduleBase) {
    // Sprites need all of cImGui's, the older GUI's element the HUD's size from
    // it; discovery finds that set whole or not at all.
    std::string missing = found.hudMissing;
    if (missing.empty() && reticle.centredGui) missing = found.guiMissing;
    return uht::hold::InstallOrMissing("crosshair", missing, [&] { Detour(found, reticle, moduleBase); });
}

void Place(double x, double y) {
    g_x.store(static_cast<float>(x), std::memory_order_relaxed);
    g_y.store(static_cast<float>(y), std::memory_order_relaxed);
    g_placement.store(Placement::Move, std::memory_order_relaxed);
}

void Hide() { g_placement.store(Placement::Hide, std::memory_order_relaxed); }

void Leave() { g_placement.store(Placement::Leave, std::memory_order_relaxed); }

}  // namespace uht::hpl3::reticle
