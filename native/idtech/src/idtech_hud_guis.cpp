// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "idtech_world_parts.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::idtech::world {

using namespace parts;

namespace {

namespace log = ::cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

// Doom 3's GUI crosshair. The GUIs drawn through idUserInterfaceLocal::Redraw
// whose names the profile gives, and the desktop window one of them is about
// to draw on this thread with where to draw it.
struct GuiHud {
    std::vector<std::string> guis;
    void* guiOriginal = nullptr;
    void* windowOriginal = nullptr;
};
GuiHud g_gui;
struct GuiShift {
    std::uintptr_t desktop = 0;
    float dx = 0, dy = 0;
};
thread_local GuiShift t_guiShift;

// The GUIs' own size, which every GUI is laid out in and stretched from to
// the whole window (DOOM-3 neo/ui/DeviceContext.h VIRTUAL_WIDTH and
// VIRTUAL_HEIGHT).
constexpr float kGuiWidth = 640.0f, kGuiHeight = 480.0f;

bool NamesGui(std::uintptr_t ui) {
    const std::string name = g_mem.Ascii(g_mem.Ptr(ui + static_cast<std::uintptr_t>(AimDiscovery().guiNameAt)), kNameMax);
    if (name.empty()) return false;
    for (const std::string& g : g_gui.guis)
        if (_stricmp(g.c_str(), name.c_str()) == 0) return true;
    return false;
}

using GuiRedrawFn = void(__fastcall*)(void*, void*, int);
void __fastcall GuiRedrawDetour(void* ui, void* edx, int time) {
    const auto original = reinterpret_cast<GuiRedrawFn>(g_gui.guiOriginal);
    const auto at = reinterpret_cast<std::uintptr_t>(ui);
    if (!AimArmed() || !NamesGui(at)) return original(ui, edx, time);
    const AimPlace aim = AimNow();
    if (!aim.shown) return original(ui, edx, time);
    const std::uintptr_t desktop = g_mem.Ptr(at + static_cast<std::uintptr_t>(AimDiscovery().guiDesktopAt));
    // Only a plain idWindow's Redraw is hooked, and every GUI's desktop is one.
    if (!desktop || g_mem.Ptr(desktop) != AimDiscovery().windowVtable) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) log::Line("hud: a crosshair GUI's desktop is not an idWindow, so it was drawn where the game put it");
        return original(ui, edx, time);
    }
    float dx, dy;
    CursorShift(aim.x, aim.y, kGuiWidth, kGuiHeight, dx, dy);
    static std::atomic<bool> loggedStill{false}, loggedMoved{false};
    const bool moved = std::fabs(dx) > 2 || std::fabs(dy) > 2;
    if (!(moved ? loggedMoved : loggedStill).exchange(true))
        log::Line("hud: a crosshair GUI drawn moved by (%.1f, %.1f) of its 640 by 480", dx, dy);
    // Cleared however the draw ends, an error the game throws through it too,
    // so no later window takes this shift.
    struct Clear {
        ~Clear() { t_guiShift = {}; }
    } clear;
    t_guiShift = {desktop, dx, dy};
    original(ui, edx, time);
}

using WindowRedrawFn = void(__fastcall*)(void*, void*, float, float);
void __fastcall WindowRedrawDetour(void* window, void* edx, float x, float y) {
    const auto original = reinterpret_cast<WindowRedrawFn>(g_gui.windowOriginal);
    if (t_guiShift.desktop && reinterpret_cast<std::uintptr_t>(window) == t_guiShift.desktop && x == 0.0f && y == 0.0f) {
        const GuiShift s = t_guiShift;
        t_guiShift = {};
        return original(window, edx, s.dx, s.dy);
    }
    return original(window, edx, x, y);
}

}  // namespace

void hud::InstallGuis(const Discovery& d, std::vector<std::string> guis, double distanceCm, double cmPerUnit) {
    SetAim(d, distanceCm, cmPerUnit);
    g_gui.guis = std::move(guis);
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(d.windowRedraw), reinterpret_cast<void*>(&WindowRedrawDetour), &g_gui.windowOriginal, "idWindow::Redraw");
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(d.guiRedraw), reinterpret_cast<void*>(&GuiRedrawDetour), &g_gui.guiOriginal, "idUserInterfaceLocal::Redraw");
    ArmAim();
    std::string names;
    for (const std::string& g : g_gui.guis) names += (names.empty() ? "" : ", ") + g;
    if (d.trace)
        log::Line("hud: the GUIs %s are drawn on the clean aim, where the render world's trace meets it or %.0f m out", names.c_str(),
                  distanceCm / 100.0);
    else
        log::Line("hud: the GUIs %s are drawn on the clean aim %.0f m out: %s", names.c_str(), distanceCm / 100.0, d.traceWhy.c_str());
}

}  // namespace uht::idtech::world
