// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

#include "aim_stub.h"

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "red_frame.h"
#include "view.h"

namespace uht::red::aim {
namespace {

namespace log = cameraunlock::logging;

std::atomic<std::uint32_t> g_checked{0}, g_turned{0}, g_clean{0};

// A round within this of the drawn forward, and nearer it than the clean one,
// is taken to follow the drawn view. The weapons' spread is a few degrees.
constexpr double kFollowsDeg = 12.0;
// Below this head turn the two views cannot be told apart and nothing is turned.
constexpr double kMinTurnDeg = 1.0;
constexpr double kDegPerRadian = 57.29577951308232;

double AngleDeg(const float a[3], const float b[3]) {
    const double d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    const double na = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    const double nb = std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
    if (na <= 0 || nb <= 0) return 180.0;
    return std::acos(std::fmax(-1.0, std::fmin(1.0, d / (na * nb)))) * kDegPerRadian;
}

void Peel(float* dir) {
    view::Last v;
    if (view::LastView(v) != view::Snapshot::Posed) return;
    g_checked.fetch_add(1, std::memory_order_relaxed);
    float cleanFwd[3], drawnFwd[3];
    frame::Forward(v.clean, cleanFwd);
    frame::Forward(v.drawn, drawnFwd);
    if (AngleDeg(cleanFwd, drawnFwd) < kMinTurnDeg) return;
    const double toDrawn = AngleDeg(dir, drawnFwd), toClean = AngleDeg(dir, cleanFwd);
    if (toClean <= toDrawn) {
        if (toClean < kFollowsDeg) g_clean.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (toDrawn > kFollowsDeg) return;
    // clean * conj(drawn): the drawn view's frame back onto the clean one.
    const float* c = v.clean;
    const float d[4] = {-v.drawn[0], -v.drawn[1], -v.drawn[2], v.drawn[3]};
    const float q[4] = {c[3] * d[0] + c[0] * d[3] + c[1] * d[2] - c[2] * d[1], c[3] * d[1] - c[0] * d[2] + c[1] * d[3] + c[2] * d[0],
                        c[3] * d[2] + c[0] * d[1] - c[1] * d[0] + c[2] * d[3], c[3] * d[3] - c[0] * d[0] - c[1] * d[1] - c[2] * d[2]};
    float out[3];
    frame::Turn(q, dir, out);
    std::memcpy(dir, out, sizeof out);
    g_turned.fetch_add(1, std::memory_order_relaxed);
}

// What the stub calls, with the direction's register spilled to `v`.
void PeelSpilled(float* v) noexcept { Peel(v); }

}  // namespace

std::string Install(std::uintptr_t base, const discover::Found& found) {
    const std::pair<const discover::Found::Direction*, const char*> parts[] = {
        {&found.fireDirection, "the fire routine's direction"}, {&found.hitscanDirection, "each hitscan round's direction"}};
    std::string off;
    for (const auto& [part, what] : parts)
        if (!*part) off += std::string(off.empty() ? "" : "; ") + what + " was not found: " + part->why;
    if (!off.empty()) return off;
    void* in = nullptr;
    for (const auto& [part, what] : parts) {
        void* const site = reinterpret_cast<void*>(base + part->rva);
        try {
            aim_stub::Install(site, part->xmm, &PeelSpilled, what);
        } catch (const std::exception& e) {
            // Disabled, not removed: a round may be in its stub, on the way to the trampoline.
            if (in) cameraunlock::hooks::HookManager::Instance().DisableHook(in);
            return std::string(what) + " could not be hooked: " + e.what();
        }
        in = site;
    }
    for (const auto& [part, what] : parts)
        log::Line("aim: %s is checked against the clean view (+0x%X, xmm%d)", what, part->rva, part->xmm);
    return {};
}

Counts Take() {
    Counts c;
    c.checked = g_checked.exchange(0, std::memory_order_relaxed);
    c.turned = g_turned.exchange(0, std::memory_order_relaxed);
    c.clean = g_clean.exchange(0, std::memory_order_relaxed);
    return c;
}

}  // namespace uht::red::aim
