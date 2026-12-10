// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Far Cry 2's crosshair, on its Magma HUD (dunia_magma_discovery.h).

#include "dunia_reticle.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "aim_hold.h"
#include "dunia_magma_place.h"
#include "dunia_reticle_parts.h"
#include "game_screen.h"

namespace uht::duniareticle {

#if !defined(_WIN64)
namespace {

namespace log = ::cameraunlock::logging;
using dunia::reticle::View;

// Far Cry 2's Magma HUD (dunia_magma_discovery.h). Its update works out once a
// frame where the crosshair goes, in HUD units from where the game puts it,
// and which state is the crosshair's; PosState's interpolation, which Magma
// runs for every state every frame, then moves that one state by it.
using HudUpdateX86 = std::uintptr_t(__fastcall*)(void* self, void* edx, std::uintptr_t arg);
using InterpolateX86 = std::uintptr_t(__fastcall*)(void* self, void* edx, void* keys);

struct MagmaX86 {
    dunia::magma::CrosshairX86 site;
    HudUpdateX86 hud = nullptr;
    InterpolateX86 interpolate = nullptr;
    // The crosshair's state in the low 32 bits, and how far to move it, x and
    // y as int16, in the high 32; 0 to leave it where the game puts it.
    std::atomic<std::uint64_t> move{0};
    // The interpolation's own: where the game put the state, and what was
    // written over it, so a frame the game leaves the state alone does not
    // move it twice.
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
    std::uintptr_t state = 0;
    std::int16_t baseX = 0, baseY = 0, wroteX = 0, wroteY = 0;
    bool wrote = false;
    std::atomic<bool> movedLogged{false}, foundLogged{false}, missingLogged{false}, faultLogged{false}, noAngleLogged{false};
    // The HUD update's own: the instance and canvas last logged (0 for not known).
    std::uint32_t canvasOf = 0;
    std::uint16_t canvasW = 0, canvasH = 0;
};
MagmaX86 gm;

// The crosshair's area instance and its state, read from the HUD under a
// structured exception guard: the instance is the HUD's own pointer, which a
// HUD torn down or rebuilt can leave stale. False when a read faults.
bool ReadCrosshair(std::uintptr_t hud, std::uint32_t& instance, std::uint32_t& state) {
    __try {
        instance = CU_SEH_LOAD(reinterpret_cast<const std::uint32_t*>(hud + gm.site.crosshairField));
        state = instance ? CU_SEH_LOAD(reinterpret_cast<const std::uint32_t*>(instance + gm.site.instanceState)) : 0u;
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

// Whether `object`'s RTTI names it `name` (MSVC 32-bit: the vtable's -1 is the
// complete object locator, whose +0xc is the type descriptor, its name at +8).
// False for anything unreadable.
bool IsClass(std::uintptr_t object, const char* name, std::size_t length) {
    __try {
        if (!object) return false;
        const auto vtable = CU_SEH_LOAD(reinterpret_cast<const std::uint32_t*>(object));
        if (!vtable) return false;
        const auto locator = CU_SEH_LOAD(reinterpret_cast<const std::uint32_t*>(vtable - 4));
        if (!locator) return false;
        const auto type = CU_SEH_LOAD(reinterpret_cast<const std::uint32_t*>(locator + 0xc));
        if (!type) return false;
        return CU_SEH_MEMCMP(reinterpret_cast<const void*>(type + 8), name, length + 1) == 0;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

// The HUD canvas the crosshair's instance is laid out on, from its package:
// the packages its first bytes point to (more than one, or none, is no answer),
// and the package's width and height. Zeros when it is not found.
struct CanvasRead {
    int packages = 0;
    std::uint32_t package = 0;
    std::uint16_t readW = 0, readH = 0;  // what the one package holds, a canvas or not
    std::uint16_t width = 0, height = 0;
};
bool ReadWords(std::uintptr_t at, std::uint16_t& a, std::uint16_t& b) {
    __try {
        a = CU_SEH_LOAD(reinterpret_cast<const std::uint16_t*>(at));
        b = CU_SEH_LOAD(reinterpret_cast<const std::uint16_t*>(at + 2));
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}
bool ReadWord32(std::uintptr_t at, std::uint32_t& v) {
    __try {
        v = CU_SEH_LOAD(reinterpret_cast<const std::uint32_t*>(at));
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}
CanvasRead ReadCanvas(std::uint32_t instance) {
    namespace mg = dunia::magma;
    CanvasRead out;
    std::uint32_t package = 0;
    for (std::uint32_t off = 0; off < mg::kPackageScan; off += 4) {
        std::uint32_t p = 0;
        if (!ReadWord32(instance + off, p) || !p || p == package) continue;
        if (!IsClass(p, mg::kPackageName, sizeof(mg::kPackageName) - 1)) continue;
        ++out.packages;
        package = p;
    }
    if (out.packages != 1) return out;
    std::uint16_t w = 0, h = 0;
    out.package = package;
    if (!ReadWords(package + mg::kPackageCanvas, w, h)) return out;
    out.readW = w;
    out.readH = h;
    if (w < mg::kCanvasMin || w > mg::kCanvasMax || h < mg::kCanvasMin || h > mg::kCanvasMax) return out;
    out.width = w;
    out.height = h;
    return out;
}

std::uintptr_t __fastcall HudUpdateDetourX86(void* self, void* edx, std::uintptr_t arg) {
    const std::uintptr_t r = gm.hud(self, edx, arg);
    std::uint32_t instance = 0, state = 0;
    if (!ReadCrosshair(reinterpret_cast<std::uintptr_t>(self), instance, state)) {
        if (!gm.faultLogged.exchange(true))
            log::Line("reticle: reading the HUD's crosshair at 0x%08x faulted; the crosshair is left where the game puts it",
                      static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(self)));
        gm.move.store(0, std::memory_order_relaxed);
        return r;
    }
    if (state && !gm.foundLogged.exchange(true))
        log::Line("reticle: the HUD's crosshair is area instance 0x%08x, its state 0x%08x", instance, state);
    // The canvas, read every frame (a HUD rebuilt for another picture shape is
    // laid out anew) and logged when it changes.
    CanvasRead canvas;
    if (instance) {
        canvas = ReadCanvas(instance);
        if (canvas.width != gm.canvasW || canvas.height != gm.canvasH || instance != gm.canvasOf) {
            if (canvas.width && (canvas.width != gm.canvasW || canvas.height != gm.canvasH))
                log::Line("reticle: the HUD's canvas is %u by %u units", canvas.width, canvas.height);
            else if (!canvas.width && canvas.packages == 1 && (gm.canvasW || gm.canvasOf != instance))
                log::Line("reticle: the HUD's package 0x%08x holds %u by %u where its canvas is, not a canvas; the crosshair is not moved",
                          canvas.package, canvas.readW, canvas.readH);
            else if (!canvas.width && (gm.canvasW || gm.canvasOf != instance))
                log::Line("reticle: the crosshair's instance 0x%08x points to %d %s among its first 0x%x bytes, not one; "
                          "its canvas is not known and the crosshair is not moved",
                          instance, canvas.packages, dunia::magma::kPackageName, dunia::magma::kPackageScan);
            gm.canvasOf = instance;
            gm.canvasW = canvas.width;
            gm.canvasH = canvas.height;
        }
    }
    if (!state && !gm.missingLogged.exchange(true))
        log::Line("reticle: the HUD has no crosshair yet (the game's Crosshair option is off, or its HUD is not built); "
                  "nothing to move until it has");
    const parts::Shot shot = parts::LastShot();
    std::uint64_t move = 0;
    const bool fresh = parts::Fresh(shot);
    if (state && fresh && shot.turned && !(shot.tanHalf > 0) && !gm.noAngleLogged.exchange(true))
        log::Line("reticle: the drawn view's angle is not known yet (no projection read); the crosshair is not moved");
    // Checked on every HUD frame the crosshair is up, the head posed or held, so the
    // hold is renewed while the picture and the window differ and lets go once they
    // agree or the crosshair is gone.
    bool placed = true;
    if (state && canvas.width && fresh) {
        double screenW = 0, screenH = 0;
        screen::GameWindowSize(screenW, screenH);
        if (const std::string why = dunia::magma::PictureUnsettled(shot.aspect, screenW, screenH); !why.empty()) {
            hold::HoldBriefly("crosshair", why);
            placed = false;
        }
    }
    if (placed && state && canvas.width && fresh && shot.turned && shot.tanHalf > 0) {
        // The crosshair marks the middle of the game's own picture; the shot
        // taken as far away, the drawn view's rotation only.
        const View drawn{shot.clean.eye, shot.drawn.forward, shot.drawn.up};
        if (const auto at = dunia::reticle::AimOnDrawn(shot.clean, drawn, parts::DistanceM(), shot.tanHalf, shot.aspect)) {
            const std::array<double, 2> place = dunia::magma::CanvasPlace(*at, canvas.width, canvas.height);
            const auto dx = static_cast<std::int16_t>(std::lround(place[0])), dy = static_cast<std::int16_t>(std::lround(place[1]));
            move = std::uint64_t{state} | (std::uint64_t{static_cast<std::uint16_t>(dx)} << 32) | (std::uint64_t{static_cast<std::uint16_t>(dy)} << 48);
            if (!gm.movedLogged.exchange(true))
                log::Line("reticle: the crosshair is moved %d, %d HUD units for the head-turned picture", dx, dy);
        }
    }
    if (!move && state) move = std::uint64_t{state};  // the state, not moved: what was written is taken back
    gm.move.store(move, std::memory_order_relaxed);
    return r;
}

std::uintptr_t __fastcall InterpolateDetourX86(void* self, void* edx, void* keys) {
    const std::uintptr_t r = gm.interpolate(self, edx, keys);
    const std::uint64_t move = gm.move.load(std::memory_order_relaxed);
    const auto state = static_cast<std::uint32_t>(move);
    if (!state || state != reinterpret_cast<std::uintptr_t>(self)) return r;
    if (gm.busy.test_and_set(std::memory_order_acquire)) return r;
    auto* x = reinterpret_cast<std::int16_t*>(state + gm.site.place);
    auto* y = x + 1;
    if (gm.state != state) {
        gm.state = state;
        gm.wrote = false;
    }
    // What the game put there this time; the same as what was written last
    // time means the game left it alone, and its own place is the one before.
    if (!(gm.wrote && *x == gm.wroteX && *y == gm.wroteY)) {
        gm.baseX = *x;
        gm.baseY = *y;
    }
    const auto dx = static_cast<std::int16_t>(move >> 32), dy = static_cast<std::int16_t>(move >> 48);
    gm.wroteX = static_cast<std::int16_t>(std::clamp(gm.baseX + dx, -32768, 32767));
    gm.wroteY = static_cast<std::int16_t>(std::clamp(gm.baseY + dy, -32768, 32767));
    gm.wrote = dx != 0 || dy != 0;
    *x = gm.wroteX;
    *y = gm.wroteY;
    gm.busy.clear(std::memory_order_release);
    return r;
}

}  // namespace

void InstallMagmaX86(const dunia::magma::CrosshairX86& site, double distanceCm) {
    gm.site = site;
    parts::SetDistance(distanceCm);
    parts::SetX86Moves();
    cameraunlock::hooks::InitializeHooksOrThrow();
    // Both made before either is turned on, so a failure leaves neither on.
    cameraunlock::hooks::CreateHookOrThrow(site.interpolate, &InterpolateDetourX86, &gm.interpolate, "the HUD's place interpolation");
    cameraunlock::hooks::CreateHookOrThrow(site.hudUpdate, &HudUpdateDetourX86, &gm.hud, "the HUD's update");
    cameraunlock::hooks::EnableHookOrThrow(site.interpolate, "the HUD's place interpolation");
    cameraunlock::hooks::EnableHookOrThrow(site.hudUpdate, "the HUD's update");
    log::Line("reticle: the HUD's crosshair is moved onto where the shot's line meets the drawn picture");
}
#endif

}  // namespace uht::duniareticle
