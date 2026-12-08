// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "feature_log.h"
#include "idtech_world_parts.h"

namespace uht::idtech::world {

using namespace parts;

namespace {

namespace log = ::cameraunlock::logging;

// BRINK's sdUI windows. A crosshair window's rect is set, as the window is
// laid out, to the rect the game gave it moved by where the clean aim lands
// in the desktop's own size, and the window flagged to be laid out again;
// the layout that follows places it and everything in it there. What the
// game last gave is kept per window, and taken again whenever the rect is no
// longer what was written (the game set it anew: a new screen size, the GUI
// loaded again).
struct SdWindows {
    SdUi ui;
    std::vector<std::string> names;
    double distanceCm = 0;
    void* original = nullptr;
    std::atomic<bool> armed{false};
    struct Placed {
        std::array<float, 4> given, written;
    };
    std::mutex lock;
    std::map<std::uintptr_t, Placed> placed;
};
SdWindows g_sd;
// A crosshair window that could not be placed holds the pose for kWindowHeldMs after
// each layout that says so (aim_hold.h HoldBriefly), so the hold lasts while any window
// fails, whichever window it is, and lets go by itself once none has for that long. A
// failed window is written to again on each of its layouts, which marks it to be laid
// out again, so its next layout renews the hold and says whether it takes the rect.
// One placed, or not failed for kWindowHeldMs, is taken off the list. The
// crosshair's feature line says off once for each reason, and on again once the list
// is empty.
std::map<std::uintptr_t, std::uint64_t> g_failedWindows;
std::set<std::string> g_offSaid;
std::mutex g_failedWindowsLock;
constexpr std::uint64_t kWindowHeldMs = 1000;

bool WindowFailed(std::uintptr_t window) {
    std::lock_guard<std::mutex> lock(g_failedWindowsLock);
    return g_failedWindows.contains(window);
}

void WindowNotPlaced(std::uintptr_t window, const std::string& why) {
    bool say = false;
    {
        std::lock_guard<std::mutex> lock(g_failedWindowsLock);
        g_failedWindows[window] = GetTickCount64();
        say = g_offSaid.insert(why).second;
    }
    hold::HoldBriefly("crosshair", why, kWindowHeldMs);
    if (say) feature::Off("crosshair", why);
}

void WindowPlaced(std::uintptr_t window) {
    const std::uint64_t now = GetTickCount64();
    bool say = false;
    {
        std::lock_guard<std::mutex> lock(g_failedWindowsLock);
        g_failedWindows.erase(window);
        std::erase_if(g_failedWindows, [now](const auto& w) { return now - w.second > kWindowHeldMs; });
        say = g_failedWindows.empty() && !g_offSaid.empty();
        if (say) g_offSaid.clear();
    }
    if (say) feature::On("crosshair");
}

template <typename T>
T& At(std::uintptr_t object, std::int32_t offset) {
    return *reinterpret_cast<T*>(object + static_cast<std::uintptr_t>(offset));
}

bool NamedCrosshair(std::uintptr_t window) {
    const std::uintptr_t pooled = At<std::uintptr_t>(window, g_sd.ui.nameAt);
    if (!pooled) return false;
    const char* name = reinterpret_cast<const char*>(pooled + static_cast<std::uintptr_t>(g_sd.ui.nameChars));
    for (const std::string& n : g_sd.names)
        if (_stricmp(n.c_str(), name) == 0) return true;
    return false;
}

void Once(std::atomic<bool>& done, const char* format, ...) {
    if (done.exchange(true)) return;
    char line[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    va_end(args);
    log::Line("%s", line);
}

using SetVec4Fn = void(__fastcall*)(void*, void*, const float*);

// A rect written to a window before it is laid out, to be checked after.
struct Placing {
    std::array<float, 4> want;
    float dx, dy, width, height;
    // A plain sdUIWindow on a whole-screen desktop, whose layout says whether it was placed.
    bool fits;
};

std::optional<Placing> PlaceWindow(std::uintptr_t window) {
    // The desktop, as the game's own walk up the tree finds it (slot 51
    // stops at a node with no window).
    std::uintptr_t root = window;
    for (;;) {
        const std::uintptr_t node = At<std::uintptr_t>(root, g_sd.ui.parentNode);
        const std::uintptr_t up = node ? At<std::uintptr_t>(node, g_sd.ui.nodeWindow) : 0;
        if (!up) break;
        root = up;
    }
    const auto& desktop = At<std::array<float, 4>>(root, g_sd.ui.rectValue);
    const AimPlace aim = AimNow();
    bool shown = aim.shown;
    // Only a plain sdUIWindow's rect is kept where ApplyLayout reads it.
    bool fits = false;
    if (At<std::uintptr_t>(window, 0) != g_sd.ui.vtable || At<std::uintptr_t>(root, 0) != g_sd.ui.vtable) {
        WindowNotPlaced(window, "a crosshair window or its desktop is not a plain sdUIWindow");
        shown = false;
    } else if (desktop[0] != 0.0f || desktop[1] != 0.0f || !(desktop[2] > 0.0f) || !(desktop[3] > 0.0f)) {
        char why[160];
        std::snprintf(why, sizeof why, "a crosshair window's desktop is at (%.1f, %.1f) %.1f by %.1f, not the whole screen", desktop[0], desktop[1],
                      desktop[2], desktop[3]);
        WindowNotPlaced(window, why);
        shown = false;
    } else {
        fits = true;
    }
    float dx = 0, dy = 0;
    if (shown) CursorShift(aim.x, aim.y, desktop[2], desktop[3], dx, dy);
    const auto& rect = At<std::array<float, 4>>(window, g_sd.ui.rectValue);
    std::array<float, 4> want;
    {
        std::lock_guard<std::mutex> lock(g_sd.lock);
        auto [it, added] = g_sd.placed.try_emplace(window, SdWindows::Placed{rect, rect});
        if (!added && it->second.written != rect) it->second.given = rect;
        want = {it->second.given[0] + dx, it->second.given[1] + dy, it->second.given[2], it->second.given[3]};
        it->second.written = want;
    }
    if (want == rect && !WindowFailed(window)) return std::nullopt;
    reinterpret_cast<SetVec4Fn>(g_sd.ui.setVec4)(reinterpret_cast<void*>(window + static_cast<std::uintptr_t>(g_sd.ui.rectProperty)), nullptr,
                                                 want.data());
    if (rect != want) {
        WindowNotPlaced(window, "the crosshair window's rect would not take a new value");
        return std::nullopt;
    }
    At<std::uint8_t>(window, g_sd.ui.dirtyAt) |= g_sd.ui.dirtyMask;
    return Placing{want, dx, dy, desktop[2], desktop[3], fits};
}

using ApplyLayoutFn = void(__fastcall*)(void*, void*);
void __fastcall ApplyLayoutDetour(void* window, void* edx) {
    const auto at = reinterpret_cast<std::uintptr_t>(window);
    const std::optional<Placing> p =
        g_sd.armed.load(std::memory_order_acquire) && NamedCrosshair(at) ? PlaceWindow(at) : std::nullopt;
    reinterpret_cast<ApplyLayoutFn>(g_sd.original)(window, edx);
    if (!p) return;
    // Laid out from the rect written: the flag is cleared and the rect kept.
    static std::atomic<bool> still{false}, moved{false};
    if ((At<std::uint8_t>(at, g_sd.ui.dirtyAt) & g_sd.ui.dirtyMask) || At<std::array<float, 4>>(at, g_sd.ui.rectValue) != p->want) {
        WindowNotPlaced(at, "the crosshair window was not laid out from the rect written to it");
        return;
    }
    if (p->fits) WindowPlaced(at);
    Once(std::fabs(p->dx) > 2 || std::fabs(p->dy) > 2 ? moved : still, "hud: a crosshair window was laid out moved by (%.1f, %.1f) of its %.0f by %.0f desktop",
         p->dx, p->dy, p->width, p->height);
}

}  // namespace

void hud::AimWindows(const Discovery& d, std::vector<std::string> windows, double distanceCm, double cmPerUnit) {
    SetAim(d, distanceCm, cmPerUnit);
    g_sd.names = std::move(windows);
    g_sd.distanceCm = distanceCm;
    ArmAim();
}

void hud::InstallWindows(const SdUi& ui) {
    g_sd.ui = ui;
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(ui.applyLayout), reinterpret_cast<void*>(&ApplyLayoutDetour), &g_sd.original, "sdUIWindow::ApplyLayout");
    g_sd.armed.store(true, std::memory_order_release);
    std::string names;
    for (const std::string& w : g_sd.names) names += (names.empty() ? "" : ", ") + w;
    if (AimDiscovery().trace)
        log::Line("hud: the windows %s are hooked to be laid out on the clean aim, where the render world's trace meets it or %.0f m out", names.c_str(),
                  g_sd.distanceCm / 100.0);
    else
        log::Line("hud: the windows %s are hooked to be laid out on the clean aim %.0f m out: %s", names.c_str(), g_sd.distanceCm / 100.0,
                  AimDiscovery().traceWhy.c_str());
}

}  // namespace uht::idtech::world
