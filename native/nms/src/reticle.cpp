// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <Windows.h>
#include <intrin.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "aim_hold.h"
#include "frame.h"
#include "game_screen.h"
#include "reticle_layout.h"
#include "state.h"
#include "view_hook.h"

namespace uht::nms::reticle {
namespace {

namespace log = ::cameraunlock::logging;

// How often a placed crosshair is logged, in draws.
constexpr std::uint64_t kLogEvery = 2000;

using RenderFn = void (*)(void* gui);
RenderFn g_original = nullptr;
std::uintptr_t g_return = 0;
std::atomic<std::uint64_t> g_placed{0};
std::atomic<bool> g_loggedFov{false};
std::atomic<bool> g_loggedFault{false};
std::atomic<bool> g_loggedLayout{false};
std::atomic<bool> g_loggedShip{false};
std::atomic<bool> g_loggedAspect{false};
std::atomic<bool> g_lastShip{false};
std::atomic<bool> g_loggedCanvas{false};
NGuiLayout g_layout;
CanvasRule g_rule;
std::uintptr_t g_globals = 0;
using SizeFn = float* (*)(void* block, float* out);
SizeFn g_sizeFn = nullptr;

// The canvas the render is about to lay the gui out on, by the render's own rule.
bool CanvasGuarded(std::uintptr_t gui, Canvas& out) {
    __try {
        const bool own = CU_SEH_LOAD(reinterpret_cast<const char*>(gui + g_rule.customFlag)) != 0;
        const bool screen = CU_SEH_LOAD(reinterpret_cast<const char*>(gui + g_rule.screenFlag)) != 0;
        out = ChooseCanvas(g_rule, own, reinterpret_cast<const float*>(gui + g_rule.customSize), screen, [](float* size) {
            const std::uintptr_t block = CU_SEH_LOAD(reinterpret_cast<const std::uintptr_t*>(g_globals));
            g_sizeFn(reinterpret_cast<void*>(block + g_rule.sizeArg), size);
        });
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

// What a fault left moved is put back before it is reported, so no group stays
// shifted or hidden.
bool PlaceGuarded(std::uintptr_t gui, const Canvas& canvas, const Target& target, Saved* saved, int& n, bool& hasLayer) {
    __try {
        hasLayer = Place(g_layout, gui, canvas, target, saved, n);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

bool ShownGuarded(std::uintptr_t gui, bool& shown, bool& hasLayer) {
    __try {
        shown = ReticleShown(g_layout, gui, hasLayer);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

bool RestoreGuarded(const Saved* saved, int n) {
    __try {
        Restore(saved, n);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

void RenderDetour(void* gui) {
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) != g_return) return g_original(gui);
    // On foot the shot leaves along the clean camera, so every anchor goes where
    // the clean centre is drawn. In a ship the game lays its sights out itself,
    // following the stick (no-mans-sky-headtracking .lab/NOTES.md "2026-09-20
    // ship right-stick reticle correction"), through the clean camera here,
    // since only the drawn rows are posed: the owner saw them stay at the
    // centre through a head turn (2026-12-03). So each anchor is carried from
    // where the clean view has it to where the drawn view draws that direction.
    const std::optional<bool> ship = state::InShip();
    if (!ship) {
        if (!g_loggedShip.exchange(true))
            log::Line("crosshair: the game's ship getter did not read, so the crosshair is left where the game draws it while it does not");
        return g_original(gui);
    }
    const std::optional<double> aspect = state::Aspect();
    if (!aspect) {
        if (!g_loggedAspect.exchange(true))
            log::Line("crosshair: the graphics manager's render size did not read, so the crosshair is left where the game draws it while it does not");
        return g_original(gui);
    }
    bool shown = false, hasLayer = true;
    if (!ShownGuarded(reinterpret_cast<std::uintptr_t>(gui), shown, hasLayer)) {
        if (!g_loggedFault.exchange(true)) log::Line("crosshair: the crosshair's layout did not read; it stays where the game draws it");
        return g_original(gui);
    }
    if (!hasLayer && !g_loggedLayout.exchange(true)) log::Line("crosshair: the crosshair gui has no RETICLE layer; it stays where the game draws it");
    if (!shown) return g_original(gui);
    // Checked at each draw of the HUD's gui while its RETICLE layer shows, the head
    // posed or held, so the hold is renewed while the shapes differ and lets go once
    // they agree, the layer is hidden or the gui is not drawn this way.
    Canvas canvas;
    if (!CanvasGuarded(reinterpret_cast<std::uintptr_t>(gui), canvas) || !std::isfinite(canvas.width) || !std::isfinite(canvas.height) ||
        !(canvas.width > 0) || !(canvas.height > 0)) {
        if (!g_loggedCanvas.exchange(true)) log::Line("crosshair: the crosshair's canvas size did not read; it stays where the game draws it");
        return g_original(gui);
    }
    double screenW = 0, screenH = 0;
    screen::GameWindowSize(screenW, screenH);
    if (const std::string why = CanvasUnsettled(canvas, *aspect, screenW, screenH); !why.empty()) {
        hold::HoldBriefly("crosshair", why);
        return g_original(gui);
    }
    const std::optional<view::Pair> pair = view::LastPair();
    if (!pair) return g_original(gui);
    if (!(pair->vfovDeg > 0)) {
        if (!g_loggedFov.exchange(true))
            log::Line("feature: crosshair off: the drawn camera's FOV does not read, so the crosshair stays where the game draws it while the head is turned");
        return g_original(gui);
    }
    const Ndc aim = ProjectAim(pair->clean, pair->drawn, pair->vfovDeg, *aspect);
    Ndc from{}, to{};
    const Target target = [&](const Ndc& at) {
        const Ndc there = *ship ? Reproject(pair->clean, pair->drawn, pair->vfovDeg, *aspect, at.x, at.y) : aim;
        if (!from.valid) from = at, to = there;
        return there;
    };
    Saved saved[kMaxSaved];
    int n = 0;
    if (!PlaceGuarded(reinterpret_cast<std::uintptr_t>(gui), canvas, target, saved, n, hasLayer)) {
        RestoreGuarded(saved, n);
        if (!g_loggedFault.exchange(true)) log::Line("crosshair: the crosshair's layout did not read; it stays where the game draws it");
        return g_original(gui);
    }
    if (n > 0 && *ship != g_lastShip.exchange(*ship)) g_placed.store(0, std::memory_order_relaxed);
    if (n > 0 && g_placed.fetch_add(1, std::memory_order_relaxed) % kLogEvery == 0)
        log::Line("crosshair: %s placed %d group(s), the first from ndc (%.4f, %.4f) to (%.4f, %.4f), vfov %.2f, aspect %.4f, canvas %.0f x %.0f",
                  *ship ? "in a ship" : "on foot", n, from.x, from.y, to.x, to.y, pair->vfovDeg, *aspect, canvas.width, canvas.height);
    g_original(gui);
    if (!RestoreGuarded(saved, n) && !g_loggedFault.exchange(true))
        log::Line("crosshair: the crosshair's layout was gone after its draw; nothing was put back");
}

}  // namespace

void Install(const Crosshair& crosshair, std::uint32_t globals, std::uintptr_t moduleBase) {
    g_layout = crosshair.layout;
    g_rule = crosshair.canvas;
    g_globals = moduleBase + globals;
    g_sizeFn = reinterpret_cast<SizeFn>(moduleBase + crosshair.canvas.sizeFn);
    g_return = moduleBase + crosshair.ret;
    void* target = reinterpret_cast<void*>(moduleBase + crosshair.render);
    cameraunlock::hooks::InstallHookOrThrow(target, &RenderDetour, &g_original, "the gui render");
    log::Line("crosshair: hooked the gui render at RVA 0x%X for the draw returning to RVA 0x%X (HUD +0x%X)", crosshair.render, crosshair.ret,
              crosshair.gui);
}

}  // namespace uht::nms::reticle
