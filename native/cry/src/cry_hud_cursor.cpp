// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_hud_cursor.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "cry_eyes.h"
#include "cry_hud_place.h"
#include "game_screen.h"
#include "hud_shape.h"

namespace uht::cryhud {
namespace {

namespace log = ::cameraunlock::logging;

using SetCursorFn = void(__fastcall*)(void* self, void* element, const float* pixels, int mode);
using DimensionFn = int(__fastcall*)(void* renderer);

SetCursorFn g_setCursor = nullptr;
std::uintptr_t g_base = 0;
cry::HudCursor g_cursor;

// Several frames even at 30 fps, so a stutter never blinks the crosshair back
// to centre, and short enough that a menu opening has it back in the game's hands.
constexpr ULONGLONG kFreshMs = 250;
// Keeps a clamped crosshair inside the frame, where the HUD does not clip it.
constexpr float kEdgeMargin = 8.0f;

struct Frame {
    float clean[12]{};
    float tracked[12]{};
    float fov = 0, ratio = 0;
    ULONGLONG at = 0;
};
std::mutex g_frameLock;
Frame g_frame;
// The drawn camera's width over height, from every frame drawn, posed or not.
std::atomic<float> g_ratio{0};

// Where the crosshair was last put. It stays at that edge while the aim is
// behind the view: centre is the one place that reads as "the shot goes here".
float g_heldDx = 0, g_heldDy = 0;
bool g_held = false;

// The HUD's pixel space, as the game's own centring code reads it: on KCD2 at
// 1080p that is 960x540, not the back buffer (measured in the KCD2 mod). How that
// space is laid over the screen is seen only at 16:9, so it is placed on only while
// it, the picture and the window are one shape (hud_shape.h). Why it cannot be, or
// empty when it can; checked at each crosshair the HUD places, posed or not.
std::string HudSize(float& width, float& height, bool onPanel = false) {
    void* renderer = *reinterpret_cast<void**>(g_base + g_cursor.renderer);
    if (!renderer) return "the renderer the HUD reads its size from is not there yet";
    void** vtable = *reinterpret_cast<void***>(renderer);
    const int w = reinterpret_cast<DimensionFn>(vtable[g_cursor.widthSlot / 8])(renderer);
    const int h = reinterpret_cast<DimensionFn>(vtable[g_cursor.heightSlot / 8])(renderer);
    if (w < 320 || h < 240 || w > 16384 || h > 16384)
        return "the renderer reports a " + std::to_string(w) + "x" + std::to_string(h) +
               " HUD, which is not one; the renderer discovery found is not the HUD's";
    static std::atomic<bool> said{false};
    if (!said.exchange(true)) log::Line("hud: the HUD places its cursors in a %dx%d pixel space", w, h);
    width = static_cast<float>(w);
    height = static_cast<float>(h);
    double screenW = 0, screenH = 0;
    if (!screen::GameWindowSize(screenW, screenH)) return "the game window's size does not read";
    // In VR the HUD is on a panel of the window's shape, whatever the eyes are drawn at.
    return hud::UnknownScalingUnsettled(width, height, onPanel ? screenW / screenH : g_ratio.load(std::memory_order_relaxed), screenW, screenH);
}

bool AimOffset(float width, float height, float& dx, float& dy) {
    Frame f;
    {
        std::lock_guard<std::mutex> hold(g_frameLock);
        f = g_frame;
    }
    if (!f.at || GetTickCount64() - f.at > kFreshMs) {
        g_held = false;
        return false;
    }
    // A camera whose fields are not the ones discovery read off SetFrustum gives
    // floats that are no frustum, and a tiny FOV throws a one-degree turn
    // thousands of screens away.
    if (!(f.fov > 0.087f && f.fov < 3.05f && f.ratio > 0.1f && f.ratio < 10.0f)) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true))
            log::Line("hud: the camera's field of view (%f rad) or ratio (%f) is not a frustum; the crosshair is left to "
                      "the game",
                      f.fov, f.ratio);
        return false;
    }
    const cry::aim::Offset o = cry::hud::CursorOffset(f.clean, f.tracked, width, height, f.fov, f.ratio, kEdgeMargin);
    if (!o.inFront) {
        dx = g_heldDx;
        dy = g_heldDy;
        return g_held;
    }
    dx = g_heldDx = o.dx;
    dy = g_heldDy = o.dy;
    g_held = true;
    return true;
}

bool PlacesACrosshair(std::uintptr_t returnRva) {
    for (const std::uint32_t r : g_cursor.returns)
        if (r == returnRva) return true;
    return false;
}

void __fastcall SetCursorDetour(void* self, void* element, const float* pixels, int mode) {
    const std::uintptr_t from = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - g_base;
    if (float x = 0, y = 0; pixels && PlacesACrosshair(from) && cryeyes::AimOnPanel(x, y)) {
        float width = 0, height = 0;
        if (const std::string why = HudSize(width, height, true); !why.empty()) {
            hold::HoldBriefly("crosshair", why, kFreshMs);
            return g_setCursor(self, element, pixels, mode);
        }
        const bool dot = std::ranges::find(g_cursor.dots, static_cast<std::uint32_t>(from)) != g_cursor.dots.end();
        static std::atomic<bool> said{false};
        if (dot && !said.exchange(true)) log::Line("hud: the crosshair is put away inside the headset, where a mark in each eye is on the aim");
        return g_setCursor(self, element, cry::hud::OnThePanel(dot, x, y, width, height, kEdgeMargin).data(), mode);
    }
    if (!pixels || !PlacesACrosshair(from) || !(g_ratio.load(std::memory_order_relaxed) > 0))
        return g_setCursor(self, element, pixels, mode);
    float width = 0, height = 0;
    if (const std::string why = HudSize(width, height); !why.empty()) {
        // Renewed by each crosshair the HUD places, so the hold lasts as long as one is
        // shown that has no known place, and no longer.
        hold::HoldBriefly("crosshair", why, kFreshMs);
        return g_setCursor(self, element, pixels, mode);
    }
    float dx = 0, dy = 0;
    if (AimOffset(width, height, dx, dy)) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true)) log::Line("hud: the crosshair follows the aim");
        // Exact for the call that hands in screen centre. The combat cursor hands
        // in a point already aimed, and this shifts it to first order, which is
        // where that cursor always is.
        const float moved[2] = {pixels[0] + dx, pixels[1] + dy};
        g_setCursor(self, element, moved, mode);
        return;
    }
    g_setCursor(self, element, pixels, mode);
}

}  // namespace

void Install(std::uintptr_t moduleBase, const cry::HudCursor& cursor) {
    g_base = moduleBase;
    g_cursor = cursor;
    cameraunlock::hooks::InstallHookOrThrow(moduleBase + cursor.setter, &SetCursorDetour, &g_setCursor, "the HUD cursor setter");
    log::Line("hud: detoured the HUD cursor setter at RVA 0x%x for %zu crosshair call sites", cursor.setter,
              cursor.returns.size());
}

void NoteRatio(float ratio) { g_ratio.store(ratio, std::memory_order_relaxed); }

void Submit(const float clean[12], const float tracked[12], float fovRadians, float ratio) {
    std::lock_guard<std::mutex> hold(g_frameLock);
    std::memcpy(g_frame.clean, clean, sizeof(g_frame.clean));
    std::memcpy(g_frame.tracked, tracked, sizeof(g_frame.tracked));
    g_frame.fov = fovRadians;
    g_frame.ratio = ratio;
    g_frame.at = GetTickCount64();
}

}  // namespace uht::cryhud
