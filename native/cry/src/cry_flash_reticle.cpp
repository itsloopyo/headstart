// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_flash_reticle.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "cry_hud_place.h"
#include "game_screen.h"
#include "hud_shape.h"

namespace uht::cryreticle {
namespace {

namespace log = ::cameraunlock::logging;

using ElementFn = void*(__fastcall*)();
using CallFn = void(__fastcall*)(void* element, const char* name, float x, float y);

std::uintptr_t g_base = 0;
cry::FlashReticle g_reticle;
::cameraunlock::rendering::HudSpace g_stage;
ElementFn g_element = nullptr;
CallFn g_call = nullptr;

// Where the reticle was last put, and whether the game's own place has to be
// given back.
float g_lastX = 0, g_lastY = 0;
bool g_owned = false;

// A ten-thousandth of the stage is under a pixel up to 10,000 pixels across.
constexpr float kSame = 1e-4f;

bool Base(float& x, float& y) {
    const std::uint8_t* block = *reinterpret_cast<std::uint8_t* const*>(g_base + g_reticle.yBlock);
    if (!block) return false;
    float down = 0;
    std::memcpy(&down, block + g_reticle.yOffset, sizeof(down));
    if (!(down >= 0.0f && down <= 1.0f)) {
        static bool said = false;
        if (!said) log::Line("reticle: the reticle's own place down the stage reads %f, not a fraction; left to the game", down);
        said = true;
        return false;
    }
    x = 0.5f;
    y = down;
    return true;
}

bool Put(float x, float y) {
    void* element = g_element();
    if (!element) return false;
    g_call(element, g_reticle.function.c_str(), x, y);
    return true;
}

}  // namespace

void Install(std::uintptr_t moduleBase, const cry::FlashReticle& reticle, const ::cameraunlock::rendering::HudSpace& stage) {
    g_base = moduleBase;
    g_reticle = reticle;
    g_stage = stage;
    g_element = reinterpret_cast<ElementFn>(moduleBase + reticle.element);
    g_call = reinterpret_cast<CallFn>(moduleBase + reticle.call);
    log::Line("reticle: the Flash reticle is placed through %s, element getter RVA 0x%x, call RVA 0x%x",
              reticle.function.c_str(), reticle.element, reticle.call);
}

void Place(const float clean[12], const float tracked[12], float fovRadians, float ratio) {
    if (!(fovRadians > 0.087f && fovRadians < 3.05f && ratio > 0.1f && ratio < 10.0f)) return;
    float baseX = 0, baseY = 0;
    if (!Base(baseX, baseY)) return;
    const std::optional<cry::hud::StagePoint> p = cry::hud::FlashReticlePlace(clean, tracked, fovRadians, ratio, {baseX, baseY}, g_stage);
    if (!p) return;
    const float x = p->x, y = p->y;
    if (std::fabs(x - baseX) < kSame && std::fabs(y - baseY) < kSame) {
        GiveBack();
        return;
    }
    if (g_owned && std::fabs(x - g_lastX) < kSame && std::fabs(y - g_lastY) < kSame) return;
    if (!Put(x, y)) return;
    static bool said = false;
    if (!said) log::Line("reticle: the reticle follows the aim");
    said = true;
    g_lastX = x;
    g_lastY = y;
    g_owned = true;
}

void NoteShape(float ratio) {
    static std::string s_why;
    double width = 0, height = 0;
    std::string why;
    if (!screen::GameWindowSize(width, height)) why = "the game window's size does not read";
    else if (!hud::SameShape(width / height, ratio))
        why = "the " + std::to_string(ratio) + ":1 picture does not fill the " + std::to_string(static_cast<int>(width)) + "x" +
              std::to_string(static_cast<int>(height)) + " window the reticle's stage is laid over";
    if (why == s_why) return;
    s_why = why;
    if (why.empty()) hold::Ready("crosshair");
    else hold::Missing("crosshair", why);
}

void GiveBack() {
    if (!g_owned) return;
    float x = 0, y = 0;
    if (!Base(x, y) || !Put(x, y)) return;
    g_owned = false;
    static bool said = false;
    if (!said) log::Line("reticle: the reticle is given back its own place when no head turn is drawn");
    said = true;
}

}  // namespace uht::cryreticle
