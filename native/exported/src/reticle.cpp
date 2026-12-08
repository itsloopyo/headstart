// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "aim_marker_overlay.h"
#include "hooks.h"
#include "reticle_parts.h"
#include "view_hook.h"

namespace uht::exported::reticle {
namespace detail {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

State g;

namespace {

double CmAlongAim(const Runtime& rt) {
    const BoundReticle& r = *g.reticle;
    if (r.distance) {
        const auto units = r.distance->Number(rt);
        if (units && std::isfinite(*units) && *units > 0) return *units * 100.0 / g.map.unitsPerMetre;
        if (!g.loggedDistance) {
            g.loggedDistance = true;
            log::Line("reticle: %s read %s, so the aim is taken %.0f m down the view", r.spec.distance->text.c_str(),
                      units ? std::to_string(*units).c_str() : "nothing", r.spec.shared.distanceCm / 100.0);
        }
    }
    return r.spec.shared.distanceCm;
}

}  // namespace

namespace {

// What keeps the crosshair off the aim, put together into one report for the hold
// (aim_hold.h): the GUI element given up on, the screen's size while it was read in the
// last kStaleMs, and each element given up on that was called in the last kStaleMs (one
// not called since has gone).
SRWLOCK g_readyLock = SRWLOCK_INIT;
std::string g_screenWhy, g_guiWhy;
std::uint64_t g_screenAt = 0;
std::map<std::uintptr_t, std::pair<std::string, std::uint64_t>> g_elementWhy;
constexpr std::uint64_t kStaleMs = 1000;

}  // namespace

void ReportCrosshair() {
    const std::uint64_t now = GetTickCount64();
    AcquireSRWLockExclusive(&g_readyLock);
    std::erase_if(g_elementWhy, [now](const auto& e) { return now - e.second.second > kStaleMs; });
    if (now - g_screenAt > kStaleMs) g_screenWhy.clear();
    std::string held = !g_screenWhy.empty() ? g_screenWhy : g_guiWhy;
    if (held.empty() && !g_elementWhy.empty()) held = g_elementWhy.begin()->second.first;
    // Told under the lock, so a report worked out earlier on another thread cannot land after this one.
    if (held.empty()) uht::hold::Ready("crosshair");
    else uht::hold::Missing("crosshair", held);
    ReleaseSRWLockExclusive(&g_readyLock);
}

void NoteElementFailed(std::uintptr_t element, const std::string& why) {
    AcquireSRWLockExclusive(&g_readyLock);
    g_elementWhy[element] = {why, GetTickCount64()};
    ReleaseSRWLockExclusive(&g_readyLock);
    ReportCrosshair();
}

void NoteFailedElementCalled(std::uintptr_t element) {
    AcquireSRWLockExclusive(&g_readyLock);
    if (const auto it = g_elementWhy.find(element); it != g_elementWhy.end()) it->second.second = GetTickCount64();
    ReleaseSRWLockExclusive(&g_readyLock);
}

void NoteElementPlaced(std::uintptr_t element) {
    AcquireSRWLockExclusive(&g_readyLock);
    g_elementWhy.erase(element);
    ReleaseSRWLockExclusive(&g_readyLock);
    ReportCrosshair();
}

void NoteGuiFailed(const std::string& why) {
    AcquireSRWLockExclusive(&g_readyLock);
    g_guiWhy = why;
    ReleaseSRWLockExclusive(&g_readyLock);
    ReportCrosshair();
}

// The screen's pixels as the hook reads them; nothing, logged once, when
// they do not read.
bool Screen(const Runtime& rt, double& width, double& height) {
    const BoundReticle& r = *g.reticle;
    const auto w = r.width.Number(rt);
    const auto h = r.height.Number(rt);
    const bool read = w && h && *w > 0 && *h > 0;
    if (!read && !g.loggedScreen) {
        g.loggedScreen = true;
        log::Line("reticle: the screen read as %s by %s", w ? std::to_string(*w).c_str() : "nothing", h ? std::to_string(*h).c_str() : "nothing");
    }
    AcquireSRWLockExclusive(&g_readyLock);
    g_screenWhy = read ? std::string() : "the screen's size, which the crosshair is placed by, does not read";
    g_screenAt = GetTickCount64();
    ReleaseSRWLockExclusive(&g_readyLock);
    ReportCrosshair();
    if (!read) return false;
    width = *w;
    height = *h;
    return true;
}

// Where the clean aim lands in the tracked view `drawn`, as pixels from the
// middle of the screen; nothing when it is behind the eye.
std::optional<Offset> CleanAim(const view::Drawn& drawn, const Runtime& rt, double width, double height) {
    const double cm = drawn.aimCm ? std::min(*drawn.aimCm, kInfinityCm) : CmAlongAim(rt);
    const cu::FVector f = frame::LookOf(drawn.cleanRotation);
    const Vec3 aim{drawn.cleanLocation.x + f.X * cm, drawn.cleanLocation.y + f.Y * cm, drawn.cleanLocation.z + f.Z * cm};
    const std::optional<Offset> at = Project(aim, drawn.location, drawn.rotation, drawn.fov, drawn.verticalFov, width, height);
    if (at && !g.loggedMove) {
        g.loggedMove = true;
        log::Line("reticle: first crosshair moved by (%.1f, %.1f) px on a %.0f x %.0f screen, the aim %.1f m away", at->x, at->y,
                  width, height, cm / 100.0);
    }
    // The aim can cross a silhouette every frame, so a release build says each
    // of a cast that hit, one that met nothing and none at all once, and a dev
    // build says what the cast found at most once a second.
    const int kind = !drawn.aimCm ? 0 : std::isinf(*drawn.aimCm) ? 1 : 2;
    const unsigned long long now = GetTickCount64();
    if (kDevLog ? now - g.aimLoggedAt >= 1000 : !(g.aimKindsLogged & (1 << kind))) {
        g.aimKindsLogged |= 1 << kind;
        g.aimLoggedAt = now;
        if (kind == 2) log::Line("reticle: the crosshair is on what the clean aim meets, %.2f m out", cm / 100.0);
        else if (kind == 1) log::Line("reticle: the clean aim meets nothing within %.0f m; the crosshair is on its direction", uht::view::kAimCastCm / 100.0);
        else log::Line("reticle: no cast of the clean aim; the crosshair is %.1f m down it", cm / 100.0);
    }
    return at;
}

}  // namespace detail

void Report() { detail::ReportCrosshair(); }

int Install(const BoundReticle& reticle, const frame::Map& map, int firstSlot) {
    detail::g.reticle = &reticle;
    detail::g.map = map;
    if (reticle.gui) return detail::InstallGui(reticle, firstSlot);
    if (!reticle.spec.element.empty()) return detail::InstallElement(reticle, firstSlot);
    if (!reticle.spec.lock.empty()) return detail::InstallVertices(reticle, firstSlot);
    return detail::InstallPoints(reticle, firstSlot);
}

}  // namespace uht::exported::reticle
