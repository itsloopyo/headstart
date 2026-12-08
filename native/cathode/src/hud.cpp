// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "hud_viewport.h"

namespace uht::cathode::hud {
namespace {

namespace log = ::cameraunlock::logging;

// thiscall(manager, name): the overlay record, or null. It takes the
// manager's own lock for the walk (discover.h Hud).
using FindFn = void*(__fastcall*)(void* manager, void* edx, const char* name);

struct Overlay {
    std::string name;
    bool onlyAiming = false;
    Baseline baseline;
    std::string said;
};

found::Hud g_hud;
// The profile's overlays in its order; the first one's buffer is the frame's.
std::vector<Overlay> g_overlays;
bool g_restored = true;
std::optional<double> g_bufferAspect;

void Say(Overlay& o, const char* what) {
    if (o.said == what) return;
    o.said = what;
    log::Line("hud: %s %s", o.name.c_str(), what);
}

Viewport* ViewportOf(Overlay& o, std::uintptr_t& player) {
    void* manager = *reinterpret_cast<void**>(g_hud.manager);
    if (!manager) return nullptr;
    const auto record = reinterpret_cast<std::uintptr_t>(reinterpret_cast<FindFn>(g_hud.find)(manager, nullptr, o.name.c_str()));
    if (!record) {
        Say(o, "is not loaded");
        return nullptr;
    }
    if (!cameraunlock::memory::SafeCopy(&player, record + g_hud.player, sizeof player) || !player) {
        Say(o, "has no Scaleform player");
        return nullptr;
    }
    Viewport copy{};
    if (!cameraunlock::memory::SafeCopy(&copy, player + g_hud.viewport, sizeof copy)) {
        Say(o, "has no readable viewport where the code reads it: left alone");
        return nullptr;
    }
    char b[160];
    if (!Plausible(copy)) {
        std::snprintf(b, sizeof b, "has no viewport where the code reads it (buffer %dx%d, at %d,%d, %dx%d): left alone", copy.bufferWidth,
                      copy.bufferHeight, copy.left, copy.top, copy.width, copy.height);
        Say(o, b);
        return nullptr;
    }
    if (&o == &g_overlays.front()) g_bufferAspect = static_cast<double>(copy.bufferWidth) / copy.bufferHeight;
    std::snprintf(b, sizeof b, "is drawn in a %dx%d viewport of a %dx%d buffer, and follows the aim", copy.width, copy.height,
                  copy.bufferWidth, copy.bufferHeight);
    Say(o, b);
    return reinterpret_cast<Viewport*>(player + g_hud.viewport);
}

}  // namespace

void Init(const found::Hud& hud, const profile::Hud& recipe) {
    g_hud = hud;
    g_overlays.clear();
    std::string names;
    for (const std::string& n : recipe.overlays) {
        Overlay& o = g_overlays.emplace_back();
        o.name = n;
        o.onlyAiming = std::find(recipe.whileAiming.begin(), recipe.whileAiming.end(), n) != recipe.whileAiming.end();
        names += (names.empty() ? "" : ", ") + n;
    }
    log::Line("hud: the crosshair's overlays (%s) are moved onto the aim; UI manager %p, find %p, movie at overlay +0x%X, viewport at movie +0x%X",
              names.c_str(), reinterpret_cast<void*>(hud.manager), reinterpret_cast<void*>(hud.find), static_cast<unsigned>(hud.player),
              static_cast<unsigned>(hud.viewport));
}

void Update(std::optional<Ndc> aim, bool aiming) {
    if (g_overlays.empty() || (!aim && g_restored)) return;
    for (Overlay& o : g_overlays) {
        std::uintptr_t player = 0;
        Viewport* v = ViewportOf(o, player);
        if (!v) continue;
        const Origin at = o.baseline.Next(player, *v, aiming || !o.onlyAiming ? aim : std::nullopt);
        v->left = at.left;
        v->top = at.top;
    }
    // An overlay not found this frame keeps its shift, and is put back when
    // it is found again.
    g_restored = std::none_of(g_overlays.begin(), g_overlays.end(), [](const Overlay& o) { return o.baseline.shifted; });
}

std::optional<double> BufferAspect() {
    if (g_overlays.empty()) return std::nullopt;
    if (!g_bufferAspect) {
        std::uintptr_t player = 0;
        ViewportOf(g_overlays.front(), player);
    }
    return g_bufferAspect;
}

}  // namespace uht::cathode::hud
