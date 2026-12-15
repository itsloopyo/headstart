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
#include "light_parents.h"
#include "live_light.h"

namespace uht::frostbite::light {
namespace {

namespace log = ::cameraunlock::logging;

// The light manager's transform setter, and the transform store's.
using SetFn = std::uintptr_t(__fastcall*)(void* self, std::uint32_t handle, const float* rows, void* extra);
// The light manager's maker of lights, and the transform store's of transforms: the handle comes back in the low 32 bits.
using CreateFn = std::uintptr_t(__fastcall*)(void* self, const void* a, const void* b, std::uintptr_t c);
using TransformOfFn = const std::uint32_t*(__fastcall*)(void* manager, std::uint32_t light);
using SetParentFn = std::uintptr_t(__fastcall*)(void* store, std::uint32_t handle, const std::uint32_t* parent, std::uintptr_t c);

// A view older than this is not the one on screen (a load, the head pose's hook not called): lights are left as the
// game sets them.
constexpr std::uint64_t kViewFreshMs = 200;
// A light set again within this of its last setting is one the game moves every frame, so a lamp set once near the
// camera is not taken up. A taken light not set again within it may give its place to another light, and is let
// go when it is set again and no longer points where the aim does (beam.h StillHeld).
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
// A head turn smaller than this is not reported: it would not show whether the light followed.
constexpr double kReportTurnDeg = 5.0;

// The transforms of one kind the game sets, told apart by handle: the lights', and those lights hang from. The two
// number their handles apart, so each has its own record of what is set every frame and what turns with the head.
struct CarriedSet {
    const char* what;
    std::array<std::atomic<std::uint64_t>, (1u << kSeenBits)> seen{};
    std::array<std::atomic<std::uint64_t>, kBeams> beams{};
    // When each beam slot's transform was last set.
    std::array<std::atomic<std::uint64_t>, kBeams> beamSetMs{};
    std::atomic<std::uint64_t> reportedMs{0};
    std::atomic<std::uint64_t> turnedMs{0};

    // The one that came nearest to being taken up since the last report, while none was.
    std::mutex nearLock;
    bool haveNear = false;
    std::uint32_t nearHandle = 0;
    beam::Fit nearest;
    std::uint64_t missReportedMs = 0;

    // Counted apart, so a light taken up and let go over and over does not use up the lines about the other kind.
    log::LogLimit taken{8}, dropped{8}, reports{6}, full{2}, missing{4};
};

struct State {
    std::uintptr_t module = 0;
    std::size_t size = 0;
    found::LightSetter setter;
    std::atomic<bool> tried{false};
    std::atomic<bool> on{false};
    SetFn setLight = nullptr;
    SetFn setTransform = nullptr;
    CreateFn createLight = nullptr;
    CreateFn createTransform = nullptr;
    SetParentFn setParent = nullptr;
    TransformOfFn transformOf = nullptr;

    SRWLOCK viewLock = SRWLOCK_INIT;
    nd::Camera clean{}, drawn{};
    std::uint64_t viewMs = 0;

    LightParents parents;
    CarriedSet lights{"light"};
    CarriedSet hung{"light's parent transform"};

    log::LogLimit waiting{1};
};
State* g = nullptr;

// Whether `handle` was last set within kEveryFrameMs; notes this setting.
bool SetEveryFrame(CarriedSet& of, std::uint32_t handle, std::uint64_t now) {
    const std::size_t slot = static_cast<std::uint32_t>(handle * 2654435761u) >> (32 - kSeenBits);
    const std::uint64_t was = of.seen[slot].exchange((static_cast<std::uint64_t>(handle) << 32) | static_cast<std::uint32_t>(now));
    return static_cast<std::uint32_t>(was >> 32) == handle && was != 0 &&
           static_cast<std::uint32_t>(now) - static_cast<std::uint32_t>(was) < kEveryFrameMs;
}

// The beam slot `handle` was taken up in, with what the slot holds, or -1.
int BeamOf(const CarriedSet& of, std::uint32_t handle, std::uint64_t& held) {
    for (std::size_t k = 0; k < kBeams; ++k) {
        held = of.beams[k].load(std::memory_order_relaxed);
        if ((held & kHandleAndTaken) == (handle | kTaken)) return static_cast<int>(k);
    }
    return -1;
}

// Takes up `handle` in a beam slot that is empty or whose light has not been set for kEveryFrameMs.
bool Take(CarriedSet& of, std::uint32_t handle, const beam::Fit& f, std::uint64_t now) {
    const std::uint64_t axis = static_cast<std::uint64_t>(f.axis + (f.negative ? 3 : 0)) << kAxisShift;
    for (std::size_t k = 0; k < kBeams; ++k) {
        std::uint64_t held = of.beams[k].load(std::memory_order_relaxed);
        if (held && now - of.beamSetMs[k].load(std::memory_order_relaxed) <= kEveryFrameMs) continue;
        of.beamSetMs[k].store(now, std::memory_order_relaxed);
        if (of.beams[k].compare_exchange_strong(held, handle | kTaken | axis)) return true;
    }
    return false;
}

const char* AxisName(const beam::Fit& f) {
    static constexpr const char* kNames[] = {"+X", "+Y", "+Z", "-X", "-Y", "-Z"};
    return kNames[f.axis + (f.negative ? 3 : 0)];
}

void NoteNear(CarriedSet& of, std::uint32_t handle, const beam::Fit& f) {
    if (f.axis < 0 || f.fromCameraM >= beam::kNearM) return;
    const auto miss = [](const beam::Fit& x) { return x.aheadM > 0 ? x.gapM / x.aheadM : 1e9; };
    std::lock_guard<std::mutex> hold(of.nearLock);
    if (of.haveNear && (miss(f) >= miss(of.nearest) || (miss(f) == miss(of.nearest) && f.degrees >= of.nearest.degrees))) return;
    of.haveNear = true;
    of.nearHandle = handle;
    of.nearest = f;
}

// Whether what `handle` names turns with the head: true with `turned` its transform `rows` turned.
bool Turns(CarriedSet& of, std::uint32_t handle, const float* rows, float (&turned)[4][4]) {
    const std::uint64_t now = GetTickCount64();
    nd::Camera clean, drawn;
    bool fresh;
    AcquireSRWLockShared(&g->viewLock);
    clean = g->clean;
    drawn = g->drawn;
    fresh = g->viewMs && now - g->viewMs <= kViewFreshMs;
    ReleaseSRWLockShared(&g->viewLock);
    const bool everyFrame = SetEveryFrame(of, handle, now);
    if (!fresh) return false;

    const auto* given = reinterpret_cast<const float(*)[4]>(rows);
    std::uint64_t held = 0;
    const int beamAt = BeamOf(of, handle, held);
    beam::Fit fit;
    if (beamAt >= 0) {
        const int axis = static_cast<int>(held >> kAxisShift);
        fit = beam::MeasureAlong(given, clean, axis % 3, axis >= 3);
        if (!beam::StillHeld(fit, everyFrame)) {
            of.beams[beamAt].compare_exchange_strong(held, 0);
            if (const char* tail = of.dropped.Take()) {
                if (!everyFrame)
                    log::Line("light: %s %08X no longer turns with the head: the game had not set it for over %u ms, and it no longer points where the aim does%s",
                              of.what, handle, kEveryFrameMs, tail);
                else if (fit.axis < 0)
                    log::Line("light: %s %08X no longer turns with the head: the axis its beam ran along has no length%s", of.what, handle, tail);
                else if (fit.fromCameraM >= beam::kNearM)
                    log::Line("light: %s %08X no longer turns with the head: the game set it %.2f m from its camera%s", of.what, handle, fit.fromCameraM, tail);
                else
                    log::Line("light: %s %08X no longer turns with the head: its beam is %.1f degrees off the camera's line of sight%s", of.what, handle,
                              fit.degrees, tail);
            }
            return false;
        }
        of.beamSetMs[beamAt].store(now, std::memory_order_relaxed);
    } else {
        if (!everyFrame) return false;
        fit = beam::Measure(given, clean);
        if (!beam::Takes(fit)) {
            NoteNear(of, handle, fit);
            return false;
        }
        if (!Take(of, handle, fit, now)) {
            if (const char* tail = of.full.Take())
                log::Line("light: %s %08X would turn with the head, but %zu lights the game sets every frame already do%s", of.what, handle, kBeams, tail);
            return false;
        }
        if (const char* tail = of.taken.Take())
            log::Line("light: %s %08X turns with the head %.2fx: the game sets it every frame %.2f m from its camera, its %s axis %.1f degrees "
                      "off the camera's line of sight and crossing it %.1f cm wide, %.2f m ahead%s",
                      of.what, handle, uht::view::LightMultiplier(), fit.fromCameraM, AxisName(fit), fit.degrees, fit.gapM * 100, fit.aheadM, tail);
    }

    std::memcpy(turned, rows, sizeof(turned));
    float c[4][4], d[4][4];
    WriteTransform(clean, &c[0][0]);
    WriteTransform(drawn, &d[0][0]);
    ::cameraunlock::effects::CarryTurn(turned, c, d, uht::view::LightMultiplier());
    of.turnedMs.store(now, std::memory_order_relaxed);

    const double headTurn = ::cameraunlock::effects::BasisTurnDegrees(c, d);
    std::uint64_t last = of.reportedMs.load(std::memory_order_relaxed);
    if (headTurn >= kReportTurnDeg && now - last > kReportMs && of.reportedMs.compare_exchange_strong(last, now)) {
        if (const char* tail = of.reports.Take())
            log::Line("light: %s %08X turned %.1f degrees for a head turn of %.1f%s", of.what, handle, ::cameraunlock::effects::BasisTurnDegrees(given, turned),
                      headTurn, tail);
    }
    return true;
}

// Set while this thread hands a turned light on: the light manager sets it in the transform store, through SetTransform,
// where it would be turned again if another light hung from it.
thread_local bool t_turnedLight = false;

std::uintptr_t __fastcall SetLight(void* manager, std::uint32_t handle, const float* rows, void* extra) {
    alignas(16) float turned[4][4];
    if (!g->on || !Turns(g->lights, handle, rows, turned)) return g->setLight(manager, handle, rows, extra);
    t_turnedLight = true;
    const std::uintptr_t result = g->setLight(manager, handle, &turned[0][0], extra);
    t_turnedLight = false;
    return result;
}

std::uintptr_t __fastcall SetTransform(void* store, std::uint32_t handle, const float* rows, void* extra) {
    alignas(16) float turned[4][4];
    const bool turns = g->parents.Has(handle) && g->on && !t_turnedLight && Turns(g->hung, handle, rows, turned);
    return g->setTransform(store, handle, turns ? &turned[0][0] : rows, extra);
}

std::uintptr_t __fastcall CreateLight(void* manager, const void* description, const void* b, std::uintptr_t c) {
    const std::uintptr_t made = g->createLight(manager, description, b, c);
    if (const auto light = static_cast<std::uint32_t>(made)) g->parents.LightMade(*g->transformOf(manager, light));
    return made;
}

std::uintptr_t __fastcall CreateTransform(void* store, const void* a, const void* b, std::uintptr_t c) {
    const std::uintptr_t made = g->createTransform(store, a, b, c);
    g->parents.Made(static_cast<std::uint32_t>(made));
    return made;
}

std::uintptr_t __fastcall SetParent(void* store, std::uint32_t handle, const std::uint32_t* parent, std::uintptr_t c) {
    g->parents.Hung(handle, *parent);
    return g->setParent(store, handle, parent, c);
}

// The function in `slot` of the table of the object the global at `global` points to, as an RVA; throws when it is not
// in the game's exe.
std::uint32_t VirtualAt(std::uint32_t global, std::uint32_t slot, const char* whose) {
    const auto object = *reinterpret_cast<const std::uintptr_t*>(g->module + global);
    if (!object) throw std::runtime_error(std::string(whose) + " is not made yet");
    const auto table = *reinterpret_cast<const std::uintptr_t*>(object);
    const auto fn = *reinterpret_cast<const std::uintptr_t*>(table + slot);
    if (fn < g->module || fn >= g->module + g->size)
        throw std::runtime_error(std::string(whose) + "'s slot +" + found::Hex(slot) + " holds " + found::Hex(fn) + ", outside the game's exe");
    return static_cast<std::uint32_t>(fn - g->module);
}

template <typename Fn>
void HookAt(std::uint32_t rva, Fn* detour, Fn** original, const char* what) {
    ::cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(g->module + rva), reinterpret_cast<void*>(detour),
                                              reinterpret_cast<void**>(original), what);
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
        constexpr char kManager[] = "the light manager", kStore[] = "the transform store";
        const std::uint32_t setLight = VirtualAt(g->setter.manager, g->setter.slot, kManager);
        const found::Image image(reinterpret_cast<const std::uint8_t*>(g->module), g->size, g->module);
        if (!found::SplitsLightHandle(image, setLight))
            throw std::runtime_error("the light manager's slot +" + found::Hex(g->setter.slot) + " holds +" + found::Hex(setLight) +
                                     ", which does not split a light's handle");
        const auto table = *reinterpret_cast<const std::uintptr_t*>(manager);
        if (table < g->module || table >= g->module + g->size) throw std::runtime_error("the light manager's table is outside the game's exe");
        const found::LightStore store = found::DiscoverLightStore(image, static_cast<std::uint32_t>(table - g->module), setLight);
        const std::uint32_t createLight = VirtualAt(g->setter.manager, store.create, kManager);
        const std::uint32_t createTransform = VirtualAt(store.store, store.createTransform, kStore);
        const std::uint32_t setTransform = VirtualAt(store.store, store.set, kStore);
        const std::uint32_t setParent = VirtualAt(store.store, store.setParent, kStore);
        g->transformOf = reinterpret_cast<TransformOfFn>(g->module + VirtualAt(g->setter.manager, store.transformOf, kManager));
        // Forgetting reissued handles goes in before noting parents. Nothing is turned until every hook is in.
        HookAt(createTransform, &CreateTransform, &g->createTransform, "the transform store's maker of transforms");
        HookAt(createLight, &CreateLight, &g->createLight, "the light manager's maker of lights");
        HookAt(setParent, &SetParent, &g->setParent, "the transform store's parent setter");
        HookAt(setTransform, &SetTransform, &g->setTransform, "the transform store's transform setter");
        HookAt(setLight, &SetLight, &g->setLight, "the light manager's transform setter");
        g->lights.missReportedMs = g->hung.missReportedMs = GetTickCount64();
        g->on = true;
        feature::On("light-follow");
        log::Line("light: lights' transforms, set at +%s, and the transforms lights hang from, set at +%s, go through the head; lights are "
                  "made at +%s, transforms at +%s, and hung from one another at +%s",
                  found::Hex(setLight).c_str(), found::Hex(setTransform).c_str(), found::Hex(createLight).c_str(),
                  found::Hex(createTransform).c_str(), found::Hex(setParent).c_str());
    } catch (const std::exception& e) {
        log::Line("light: off: %s", e.what());
        feature::Off("light-follow", std::string("the game's light manager does not read as the backend expects: ") + e.what());
    }
    return true;
}

void ReportMissing(CarriedSet& of, std::uint64_t now) {
    if (now - of.turnedMs.load(std::memory_order_relaxed) < kReportMs) {
        of.missReportedMs = now;
        return;
    }
    if (now - of.missReportedMs < kReportMs) return;
    of.missReportedMs = now;
    std::lock_guard<std::mutex> hold(of.nearLock);
    if (const char* tail = of.missing.Take()) {
        const beam::Fit& f = of.nearest;
        if (!of.haveNear)
            log::Line("light: no %s turned with the head in the last %llu s: the game moves none every frame within %.0f m of its camera%s",
                      of.what, static_cast<unsigned long long>(kReportMs / 1000), beam::kNearM, tail);
        else
            log::Line("light: no %s turned with the head in the last %llu s; the nearest the game moves every frame is %s %08X, %.2f m "
                      "from its camera, its %s axis %.1f degrees off the camera's line of sight and crossing it %.1f cm wide, %.2f m ahead%s",
                      of.what, static_cast<unsigned long long>(kReportMs / 1000), of.what, of.nearHandle, f.fromCameraM, AxisName(f), f.degrees, f.gapM * 100,
                      f.aheadM, tail);
    }
    of.haveNear = false;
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
    if (g->on) {
        ReportMissing(g->lights, now);
        ReportMissing(g->hung, now);
    }
}

}  // namespace uht::frostbite::light
