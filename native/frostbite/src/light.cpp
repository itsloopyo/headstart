// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "light.h"

#include <Windows.h>

#include <array>
#include <atomic>
#include <cstring>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>

#include "beam.h"
#include "feature_log.h"
#include "live_light.h"

namespace uht::frostbite::light {
namespace {

namespace log = ::cameraunlock::logging;

using SetFn = std::uintptr_t(__fastcall*)(void* manager, std::uint32_t handle, const float* rows, void* extra);

// A view older than this is not the one on screen (a load, the head pose's hook not called): lights are left as the
// game sets them.
constexpr std::uint64_t kViewFreshMs = 200;
// A light set again within this of its last setting is one the game moves every frame, so a lamp set once near the
// camera is not taken up. A taken light not set again within it is let go: the game has stopped moving it, or it is
// gone and its handle may come back as another light's.
constexpr std::uint32_t kEveryFrameMs = 100;
// The table of when each light was last set, by its handle; a slot two handles share is taken by the latest, and two
// lights set every frame that share one are never seen as set every frame. 65536 slots keep that to under 1 in 100
// for a light among 500 set every frame.
constexpr std::size_t kSeenBits = 16;
// How many lights may be turned with the head at once: a weapon may carry a beam and its wider spill.
constexpr std::size_t kBeams = 4;
// A beam slot holds the light's handle, kTaken, and from kAxisShift up the axis its beam runs along: the row, plus 3
// when it runs the row's negative way.
constexpr std::uint64_t kTaken = 1ull << 32;
constexpr int kAxisShift = 33;
constexpr std::uint64_t kHandleAndTaken = kTaken | 0xFFFFFFFFull;
constexpr std::uint64_t kReportMs = 10000;

struct State {
    std::uintptr_t module = 0;
    std::size_t size = 0;
    found::LightSetter setter;
    std::atomic<bool> tried{false};
    std::atomic<bool> on{false};
    SetFn original = nullptr;

    SRWLOCK viewLock = SRWLOCK_INIT;
    nd::Camera clean{}, drawn{};
    std::uint64_t viewMs = 0;

    std::array<std::atomic<std::uint64_t>, (1u << kSeenBits)> seen{};
    std::array<std::atomic<std::uint64_t>, kBeams> beams{};
    // When each beam slot's light was last set.
    std::array<std::atomic<std::uint64_t>, kBeams> beamSetMs{};
    std::atomic<std::uint64_t> turnedMs{0};
    std::atomic<std::uint64_t> reportedMs{0};

    // The light that came nearest to being taken up since the last report, while none was.
    std::mutex nearLock;
    bool haveNear = false;
    std::uint32_t nearHandle = 0;
    beam::Fit nearest;
    std::uint64_t missReportedMs = 0;

    log::LogLimit waiting{1}, taken{8}, dropped{8}, reports{6}, missing{4}, full{2};
};
State* g = nullptr;

// Whether `handle` was last set within kEveryFrameMs; notes this setting.
bool SetEveryFrame(std::uint32_t handle, std::uint64_t now) {
    const std::size_t slot = static_cast<std::uint32_t>(handle * 2654435761u) >> (32 - kSeenBits);
    const std::uint64_t was = g->seen[slot].exchange((static_cast<std::uint64_t>(handle) << 32) | static_cast<std::uint32_t>(now));
    return static_cast<std::uint32_t>(was >> 32) == handle && was != 0 &&
           static_cast<std::uint32_t>(now) - static_cast<std::uint32_t>(was) < kEveryFrameMs;
}

// The beam slot `handle` was taken up in, with what the slot holds, or -1.
int BeamOf(std::uint32_t handle, std::uint64_t& held) {
    for (std::size_t k = 0; k < kBeams; ++k) {
        held = g->beams[k].load(std::memory_order_relaxed);
        if ((held & kHandleAndTaken) == (handle | kTaken)) return static_cast<int>(k);
    }
    return -1;
}

// Takes up `handle` in a beam slot that is empty or whose light has not been set for kEveryFrameMs.
bool Take(std::uint32_t handle, const beam::Fit& f, std::uint64_t now) {
    const std::uint64_t axis = static_cast<std::uint64_t>(f.axis + (f.negative ? 3 : 0)) << kAxisShift;
    for (std::size_t k = 0; k < kBeams; ++k) {
        std::uint64_t held = g->beams[k].load(std::memory_order_relaxed);
        if (held && now - g->beamSetMs[k].load(std::memory_order_relaxed) <= kEveryFrameMs) continue;
        g->beamSetMs[k].store(now, std::memory_order_relaxed);
        if (g->beams[k].compare_exchange_strong(held, handle | kTaken | axis)) return true;
    }
    return false;
}

const char* AxisName(const beam::Fit& f) {
    static constexpr const char* kNames[] = {"+X", "+Y", "+Z", "-X", "-Y", "-Z"};
    return kNames[f.axis + (f.negative ? 3 : 0)];
}

void NoteNear(std::uint32_t handle, const beam::Fit& f) {
    if (f.axis < 0 || f.fromCameraM >= beam::kNearM) return;
    const auto miss = [](const beam::Fit& x) { return x.aheadM > 0 ? x.gapM / x.aheadM : 1e9; };
    std::lock_guard<std::mutex> hold(g->nearLock);
    if (g->haveNear && (miss(f) >= miss(g->nearest) || (miss(f) == miss(g->nearest) && f.degrees >= g->nearest.degrees))) return;
    g->haveNear = true;
    g->nearHandle = handle;
    g->nearest = f;
}

std::uintptr_t __fastcall SetTransform(void* manager, std::uint32_t handle, const float* rows, void* extra) {
    const std::uint64_t now = GetTickCount64();
    nd::Camera clean, drawn;
    bool fresh;
    AcquireSRWLockShared(&g->viewLock);
    clean = g->clean;
    drawn = g->drawn;
    fresh = g->viewMs && now - g->viewMs <= kViewFreshMs;
    ReleaseSRWLockShared(&g->viewLock);
    const bool everyFrame = SetEveryFrame(handle, now);
    if (!fresh) return g->original(manager, handle, rows, extra);

    const auto* given = reinterpret_cast<const float(*)[4]>(rows);
    std::uint64_t held = 0;
    const int beamAt = BeamOf(handle, held);
    beam::Fit fit;
    if (beamAt >= 0) {
        const int axis = static_cast<int>(held >> kAxisShift);
        fit = beam::MeasureAlong(given, clean, axis % 3, axis >= 3);
        if (!everyFrame || !beam::Keeps(fit)) {
            g->beams[beamAt].compare_exchange_strong(held, 0);
            if (const char* tail = g->dropped.Take()) {
                if (!everyFrame)
                    log::Line("light: light %08X no longer turns with the head: the game had not set it for over %u ms%s", handle, kEveryFrameMs, tail);
                else if (fit.axis < 0)
                    log::Line("light: light %08X no longer turns with the head: the axis its beam ran along has no length%s", handle, tail);
                else if (fit.fromCameraM >= beam::kNearM)
                    log::Line("light: light %08X no longer turns with the head: the game set it %.2f m from its camera%s", handle, fit.fromCameraM, tail);
                else
                    log::Line("light: light %08X no longer turns with the head: its beam is %.1f degrees off the camera's line of sight%s", handle,
                              fit.degrees, tail);
            }
            return g->original(manager, handle, rows, extra);
        }
        g->beamSetMs[beamAt].store(now, std::memory_order_relaxed);
    } else {
        if (!everyFrame) return g->original(manager, handle, rows, extra);
        fit = beam::Measure(given, clean);
        if (!beam::Takes(fit)) {
            NoteNear(handle, fit);
            return g->original(manager, handle, rows, extra);
        }
        if (!Take(handle, fit, now)) {
            if (const char* tail = g->full.Take())
                log::Line("light: light %08X would turn with the head, but %zu lights the game sets every frame already do%s", handle, kBeams, tail);
            return g->original(manager, handle, rows, extra);
        }
        if (const char* tail = g->taken.Take())
            log::Line("light: light %08X turns with the head %.2fx: the game sets it every frame %.2f m from its camera, its %s axis %.1f degrees "
                      "off the camera's line of sight and crossing it %.1f cm wide, %.2f m ahead%s",
                      handle, uht::view::LightMultiplier(), fit.fromCameraM, AxisName(fit), fit.degrees, fit.gapM * 100, fit.aheadM, tail);
    }

    alignas(16) float turned[4][4];
    std::memcpy(turned, rows, sizeof(turned));
    float c[4][4], d[4][4];
    WriteTransform(clean, &c[0][0]);
    WriteTransform(drawn, &d[0][0]);
    ::cameraunlock::effects::CarryTurn(turned, c, d, uht::view::LightMultiplier());
    g->turnedMs.store(now, std::memory_order_relaxed);

    std::uint64_t last = g->reportedMs.load(std::memory_order_relaxed);
    if (now - last > kReportMs && g->reportedMs.compare_exchange_strong(last, now)) {
        if (const char* tail = g->reports.Take())
            log::Line("light: light %08X turned %.1f degrees for a head turn of %.1f%s", handle, ::cameraunlock::effects::BasisTurnDegrees(given, turned),
                      ::cameraunlock::effects::BasisTurnDegrees(c, d), tail);
    }
    return g->original(manager, handle, &turned[0][0], extra);
}

// Puts the hook in once the game has made its light manager: true once that is settled, either way.
bool Hook() {
    const auto manager = *reinterpret_cast<const std::uintptr_t*>(g->module + g->setter.manager);
    if (!manager) {
        if (const char* tail = g->waiting.Take())
            log::Line("light: the game's light manager is not made yet; the weapon's light turns with the head once it is%s", tail);
        return false;
    }
    try {
        const auto table = *reinterpret_cast<const std::uintptr_t*>(manager);
        const auto fn = *reinterpret_cast<const std::uintptr_t*>(table + g->setter.slot);
        if (fn < g->module || fn >= g->module + g->size)
            throw std::runtime_error("the light manager's slot +" + found::Hex(g->setter.slot) + " holds " + found::Hex(fn) + ", outside the game's exe");
        const found::Image image(reinterpret_cast<const std::uint8_t*>(g->module), g->size, g->module);
        const auto rva = static_cast<std::uint32_t>(fn - g->module);
        if (!found::SplitsLightHandle(image, rva))
            throw std::runtime_error("the light manager's slot +" + found::Hex(g->setter.slot) + " holds +" + found::Hex(rva) +
                                     ", which does not split a light's handle");
        ::cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(fn), reinterpret_cast<void*>(&SetTransform),
                                                  reinterpret_cast<void**>(&g->original), "the light manager's transform setter");
        g->missReportedMs = GetTickCount64();
        g->on = true;
        feature::On("light-follow");
        log::Line("light: the light manager's transform setter at +%s goes through the head; the weapon's light is told by where it sits "
                  "and aims against the game's camera",
                  found::Hex(rva).c_str());
    } catch (const std::exception& e) {
        log::Line("light: off: %s", e.what());
        feature::Off("light-follow", std::string("the game's light manager does not read as the backend expects: ") + e.what());
    }
    return true;
}

void ReportMissing(std::uint64_t now) {
    if (now - g->turnedMs.load(std::memory_order_relaxed) < kReportMs) {
        g->missReportedMs = now;
        return;
    }
    if (now - g->missReportedMs < kReportMs) return;
    g->missReportedMs = now;
    std::lock_guard<std::mutex> hold(g->nearLock);
    if (const char* tail = g->missing.Take()) {
        const beam::Fit& f = g->nearest;
        if (!g->haveNear)
            log::Line("light: no light turned with the head in the last %llu s: the game moves no light every frame within %.0f m of its camera%s",
                      static_cast<unsigned long long>(kReportMs / 1000), beam::kNearM, tail);
        else
            log::Line("light: no light turned with the head in the last %llu s; the nearest the game moves every frame is light %08X, %.2f m "
                      "from its camera, its %s axis %.1f degrees off the camera's line of sight and crossing it %.1f cm wide, %.2f m ahead%s",
                      static_cast<unsigned long long>(kReportMs / 1000), g->nearHandle, f.fromCameraM, AxisName(f), f.degrees, f.gapM * 100,
                      f.aheadM, tail);
    }
    g->haveNear = false;
}

}  // namespace

void Install(std::uintptr_t module, std::size_t size, const found::LightSetter& setter) {
    g = new State();
    g->module = module;
    g->size = size;
    g->setter = setter;
}

bool Installed() { return g != nullptr; }

void NoteView(const nd::Camera& clean, const nd::Camera& drawn) {
    if (!g) return;
    const std::uint64_t now = GetTickCount64();
    AcquireSRWLockExclusive(&g->viewLock);
    g->clean = clean;
    g->drawn = drawn;
    g->viewMs = now;
    ReleaseSRWLockExclusive(&g->viewLock);
    if (!g->tried && Hook()) g->tried = true;
    if (g->on) ReportMissing(now);
}

}  // namespace uht::frostbite::light
