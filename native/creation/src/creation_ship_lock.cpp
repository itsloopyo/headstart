// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_ship_lock.h"

#include <Windows.h>
#include <intrin.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "creation_detour.h"
#include "creation_ship.h"
#include "creation_view.h"
#include "node_math.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::creation::ship_lock {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;

const cameraunlock::memory::ProcessMemory g_mem;
Layout g_layout{};
Code g_code{};

// The scorers the picker was found to hand its copies; one detour each.
constexpr std::size_t kMaxScorers = 4;
// The most of the camera the lock angle is handed a copy of.
constexpr std::size_t kCopyMax = 0x400;
// The globals the picker writes, snapshotted around a pick that may be undone.
constexpr std::size_t kMaxStores = 8;
// A copy the picker made agrees with the camera read just before it to float
// rounding; anything further is something else. Starfield counts a unit a
// metre.
constexpr float kSameAxis = 1e-3f;
constexpr float kSameEye = 1e-2f;
// The angle handed back for a target with no clean measure to hold: as far
// off the nose as a target can be, so the head's view never takes a lock.
constexpr float kOffNose = 3.14159265f;
// How long a clean measure of a target's angle is held for it.
constexpr ULONGLONG kHoldAngleMs = 1000;

using PickFn = std::uintptr_t (*)(void*, std::uintptr_t);
using ScoreFn = std::uintptr_t (*)(void**, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using CameraFn = std::uintptr_t (*)(void*);
using AngleFn = float (*)(std::uintptr_t, std::uintptr_t);
PickFn g_pick = nullptr;
ScoreFn g_score[kMaxScorers] = {};
CameraFn g_camera = nullptr;
AngleFn g_angle = nullptr;

// A pick on this thread: the camera as drawn and as it stands clean, whether
// the two differ enough that the picker's copies must be rewritten, and what
// the scorers found of those copies.
struct Aim {
    // The camera as it stood when the pick began; the copies must hold it.
    bool turned = false;
    float eye[3] = {}, forward[3] = {};
    float cleanEye[3] = {}, cleanForward[3] = {};
    bool seen = false;    // a scorer found the copies at the camera or already clean
    bool failed = false;  // a copy that did not read, or was neither
};
thread_local Aim* t_aim = nullptr;
// Picks running on any thread, to tell a scorer called from another thread.
std::atomic<int> g_picking{0};

// A lock angle on this thread, and whether its camera could not be given clean.
struct Angle {
    bool failed = false;
};
thread_local Angle* t_angle = nullptr;
// The last clean measure on this thread.
struct Measure {
    std::uintptr_t ship = 0, target = 0;
    float angle = 0;
    ULONGLONG at = 0;
};
thread_local Measure t_measure;

std::atomic<ULONGLONG> g_rateAt{0}, g_pickFailAt{0}, g_angleFailAt{0}, g_callerAt{0};
std::atomic<std::uint32_t> g_picks{0}, g_turnedPicks{0}, g_heldPicks{0}, g_unmatched{0}, g_offThread{0};
// Every scorer call made off a pick's thread, never reset: a pick that sees it
// move has had copies rated where its aim could not reach them.
std::atomic<std::uint64_t> g_offThreadEver{0};
std::atomic<std::uint32_t> g_angles{0}, g_turnedAngles{0}, g_heldAngles{0};
// Those that stood clean by the newest conversion's head turn, the camera
// matching none kept (as the ship's shots count theirs).
std::atomic<std::uint32_t> g_loosePicks{0}, g_looseAngles{0};
// The widest turn between the view and the clean camera handed on since the
// last rate line, in hundredths of a degree.
std::atomic<std::uint32_t> g_widestPick{0}, g_widestAngle{0};
std::atomic<bool> g_loggedPick{false}, g_loggedAngle{false};

void Widen(std::atomic<std::uint32_t>& widest, double degrees) {
    const auto v = static_cast<std::uint32_t>(degrees * 100.0 + 0.5);
    std::uint32_t before = widest.load();
    while (v > before && !widest.compare_exchange_weak(before, v)) {
    }
}

void LogRate() {
    if (!Due(g_rateAt, kTallyLogMs)) return;
    const std::uint32_t picks = g_picks.exchange(0), turned = g_turnedPicks.exchange(0), held = g_heldPicks.exchange(0);
    const std::uint32_t unmatched = g_unmatched.exchange(0), offThread = g_offThread.exchange(0);
    const std::uint32_t angles = g_angles.exchange(0), turnedAngles = g_turnedAngles.exchange(0), heldAngles = g_heldAngles.exchange(0);
    const std::uint32_t loosePicks = g_loosePicks.exchange(0), looseAngles = g_looseAngles.exchange(0);
    const double widestPick = g_widestPick.exchange(0) / 100.0, widestAngle = g_widestAngle.exchange(0) / 100.0;
    if (picks || angles || offThread)
        log::Line("lock-on: in the last %llu s %u target picks (%u from the clean camera, up to %.1f degrees from the view's, %u of them by "
                  "the newest conversion's turn as the camera matched none kept; %u held at the caller's target; %u scorer copies "
                  "neither the camera's nor the clean camera's; %u scorer calls made on another thread while a pick ran) and %u lock "
                  "angles (%u from the clean camera, up to %.1f degrees, %u by the newest conversion's turn; %u held)",
                  kTallyLogMs / 1000, picks, turned, widestPick, loosePicks, held, unmatched, offThread, angles, turnedAngles, widestAngle,
                  looseAngles, heldAngles);
}

// At most every kTallyLogMs for each of the picker and the angle, so one does not
// hide the other and a state lasting a whole flight stays a few lines.
void Why(std::atomic<ULONGLONG>& last, const char* what, const char* why) {
    if (Due(last, kTallyLogMs)) log::Line("lock-on: %s is held, not left to the head's view: %s", what, why);
}

const char* Reason(ship::Standing s) {
    switch (s) {
        case ship::Standing::Unread: return "the camera's transform does not read";
        case ship::Standing::Unconverted: return "no conversion of the player's view was kept in the last 250 ms";
        default: return "";
    }
}

double ForwardAngle(const Transform& a, const Transform& b) {
    const double d = a.rot[0][0] * b.rot[0][0] + a.rot[0][1] * b.rot[0][1] + a.rot[0][2] * b.rot[0][2];
    return std::acos(std::fmax(-1.0, std::fmin(1.0, d))) * 180.0 / 3.14159265358979323846;
}

bool Near(const float* p, const float* q, float tolerance) {
    return std::fabs(p[0] - q[0]) <= tolerance && std::fabs(p[1] - q[1]) <= tolerance && std::fabs(p[2] - q[2]) <= tolerance;
}

// Hands the copy at `slot` of the picker's context its clean value, when it is
// a pointer into this thread's stack at the picker's copy of `drawn`.
void Rewrite(Aim& aim, void** context, int slot, const float* drawn, const float* clean, float tolerance) {
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    void* at = nullptr;
    float held[3];
    const bool read = g_mem.Read(reinterpret_cast<std::uintptr_t>(context + slot), &at, sizeof(at));
    const auto p = reinterpret_cast<std::uintptr_t>(at);
    if (!read || p < low || p + sizeof(held) > high || !g_mem.Read(p, held, sizeof(held))) {
        ++g_unmatched;
        aim.failed = true;
        return;
    }
    if (Near(held, clean, tolerance)) {  // a scorer before has rewritten it
        aim.seen = true;
        return;
    }
    if (!Near(held, drawn, tolerance)) {
        ++g_unmatched;
        aim.failed = true;
        return;
    }
    std::memcpy(at, clean, sizeof(held));
    aim.seen = true;
}

template <std::size_t N>
std::uintptr_t ScoreDetour(void** context, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d, std::uintptr_t e) {
    if (Aim* aim = t_aim) {
        // Unturned, the clean camera is the one the pick began with, so a copy
        // holding anything else (the head's view composed since) fails it.
        if (context) {
            const Code::Scorer& s = g_code.scorers[N];
            Rewrite(*aim, context, s.eyeSlot, aim->eye, aim->cleanEye, kSameEye);
            Rewrite(*aim, context, s.forwardSlot, aim->forward, aim->cleanForward, kSameAxis);
        }
    } else if (g_picking.load() > 0) {
        // A pick runs on another thread and hands its copies here, where its
        // aim is not: they are rated as they stand, so that pick is undone.
        ++g_offThread;
        ++g_offThreadEver;
    }
    return g_score[N](context, a, b, c, d, e);
}

void* const kScoreDetours[kMaxScorers] = {reinterpret_cast<void*>(&ScoreDetour<0>), reinterpret_cast<void*>(&ScoreDetour<1>),
                                          reinterpret_cast<void*>(&ScoreDetour<2>), reinterpret_cast<void*>(&ScoreDetour<3>)};

// The target the caller returning to `ret` keeps, handed back as the pick.
std::uintptr_t Hold(void* result, std::uintptr_t ret) {
    ++g_heldPicks;
    std::uint32_t target = 0;
    bool known = false;
    for (const Code::Caller& c : g_code.callers)
        if (c.ret == ret) known = g_mem.Read(c.global, &target, sizeof(target));
    if (!known) {
        // No target, as the picker starts its own result.
        target = 0;
        if (Due(g_callerAt, kTallyLogMs))
            log::Line("lock-on: a held pick for a call returning to RVA 0x%llX, which discovery did not find, hands back no target",
                      static_cast<unsigned long long>(ret));
    }
    cameraunlock::memory::SafeWriteBytes(reinterpret_cast<std::uintptr_t>(result), &target, sizeof(target));
    return reinterpret_cast<std::uintptr_t>(result);
}

struct Snapshot {
    std::uint64_t value[kMaxStores] = {};
    bool read[kMaxStores] = {};
};

void Take(Snapshot& s) {
    for (std::size_t k = 0; k < g_code.stores.size(); ++k) s.read[k] = g_mem.Read(g_code.stores[k].global, &s.value[k], g_code.stores[k].bytes);
}

void PutBack(const Snapshot& s) {
    for (std::size_t k = 0; k < g_code.stores.size(); ++k)
        if (s.read[k]) cameraunlock::memory::SafeWriteBytes(g_code.stores[k].global, &s.value[k], g_code.stores[k].bytes);
}

std::uintptr_t PickDetour(void* result, std::uintptr_t flags) {
    const auto ret = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    ++g_picks;
    const std::uintptr_t camera = g_mem.Ptr(g_mem.Ptr(g_code.global) + g_code.member);
    Transform held{}, clean{};
    bool loose = false;
    double error = 0;
    const ship::Standing s = camera ? ship::Stand(camera, held, clean, loose, error) : ship::Standing::Unread;
    if (s == ship::Standing::Unread || s == ship::Standing::Unconverted) {
        Why(g_pickFailAt, "a target pick", Reason(s));
        const std::uintptr_t r = Hold(result, ret);
        LogRate();
        return r;
    }
    Aim aim;
    const Transform& want = s == ship::Standing::Turned ? clean : held;
    for (int k = 0; k < 3; ++k) {
        aim.forward[k] = static_cast<float>(held.rot[0][k]);
        aim.eye[k] = static_cast<float>(held.t[k]);
        aim.cleanForward[k] = static_cast<float>(want.rot[0][k]);
        aim.cleanEye[k] = static_cast<float>(want.t[k]);
    }
    if (s == ship::Standing::Turned) {
        aim.turned = !Near(aim.eye, aim.cleanEye, kSameEye) || !Near(aim.forward, aim.cleanForward, kSameAxis);
        ++g_turnedPicks;
        if (loose) ++g_loosePicks;
    }
    Snapshot before;
    Take(before);
    const std::uint64_t offBefore = g_offThreadEver.load();
    Aim* outer = t_aim;
    t_aim = &aim;
    ++g_picking;
    const std::uintptr_t picked = g_pick(result, flags);
    --g_picking;
    t_aim = outer;
    const bool offThread = g_offThreadEver.load() != offBefore;
    // Turned, the picker's own pass over targets reads the copies after its
    // scorers have run, so a pick no scorer here saw rated along the head.
    if (aim.failed || offThread || (aim.turned && !aim.seen)) {
        PutBack(before);
        Why(g_pickFailAt, "a target pick",
            aim.failed  ? "a scorer's copy of the camera was neither the camera the pick began with nor the clean camera"
            : offThread ? "a scorer was called on another thread while it ran, where the copies could not be checked"
                        : "no scorer was handed the picker's copies of the camera on this thread, so it rated its targets along the "
                          "head's view");
        const std::uintptr_t r = Hold(result, ret);
        LogRate();
        return r;
    }
    if (aim.turned) {
        const double turnPick = ForwardAngle(held, clean);
        Widen(g_widestPick, turnPick);
        // The first with the head turned past a degree, to show the turn taken out.
        if (turnPick >= 1.0 && !g_loggedPick.exchange(true))
            log::Line("lock-on: a target picked from the clean camera, %.2f degrees from the view's", turnPick);
    }
    LogRate();
    return picked;
}

float AngleDetour(std::uintptr_t ship, std::uintptr_t target) {
    Angle a;
    Angle* outer = t_angle;
    t_angle = &a;
    const float angle = g_angle(ship, target);
    t_angle = outer;
    const ULONGLONG now = GetTickCount64();
    if (!a.failed) {
        t_measure = {ship, target, angle, now};
        return angle;
    }
    ++g_heldAngles;
    const Measure& m = t_measure;
    if (m.ship == ship && m.target == target && now - m.at <= kHoldAngleMs) return m.angle;
    return kOffNose;
}

std::uintptr_t CameraDetour(void* manager) {
    const std::uintptr_t camera = g_camera(manager);
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) != g_code.cameraReturn || !camera) return camera;
    Angle* a = t_angle;
    ++g_angles;
    Transform held{}, clean{};
    bool loose = false;
    double error = 0;
    const ship::Standing s = ship::Stand(camera, held, clean, loose, error);
    const auto fail = [&](const char* why) {
        if (a) a->failed = true;
        Why(g_angleFailAt, "the lock angle", why);
        LogRate();
        return camera;
    };
    if (s == ship::Standing::Unread || s == ship::Standing::Unconverted) return fail(Reason(s));
    // A copy of what the angle reads, which it reads and lets go of before
    // it returns: standing at the clean camera, or, where the camera stood
    // clean, as it stood then, so the view composed onto it since never
    // reaches the angle. The game's own camera keeps the view.
    alignas(16) thread_local std::uint8_t copy[kCopyMax];
    const auto at = reinterpret_cast<std::uintptr_t>(copy);
    if (!g_mem.Read(camera, copy, g_code.cameraSpan)) return fail("the camera could not be copied");
    if (s != ship::Standing::Turned) {
        Transform copied{};
        bool same = ReadTransform(g_mem, at + g_layout.world, g_layout.storage, copied);
        for (int r = 0; r < 3 && same; ++r)
            for (int c = 0; c < 3; ++c) same = same && copied.rot[r][c] == held.rot[r][c];
        if (!same) return fail("the camera turned between its read and its copy");
        LogRate();
        return at;
    }
    if (!view::WriteTransform(at + g_layout.world, clean, g_layout.storage))
        return fail("the camera's copy could not be made to stand at the clean camera");
    ++g_turnedAngles;
    if (loose) ++g_looseAngles;
    const double turnAngle = ForwardAngle(held, clean);
    Widen(g_widestAngle, turnAngle);
    // The first with the head turned past a degree, to show the turn taken out.
    if (turnAngle >= 1.0 && !g_loggedAngle.exchange(true))
        log::Line("lock-on: the lock angle measured from the clean camera, %.2f degrees from the view's", turnAngle);
    LogRate();
    return at;
}

void Unhook(const std::vector<std::uintptr_t>& done) {
    for (const std::uintptr_t at : done) hooks::HookManager::Instance().RemoveHook(reinterpret_cast<void*>(at));
}

template <typename Fn>
void Hook(std::uintptr_t at, void* detour, Fn* original, const char* what, std::vector<std::uintptr_t>& done) {
    try {
        creation::Hook(at, detour, original, what);
    } catch (...) {
        Unhook(done);
        throw;
    }
    done.push_back(at);
}

}  // namespace

void Install(const Layout& layout, Orientation orientation, const Code& code) {
    if (orientation != Orientation::AxesInRows)
        throw std::runtime_error("lock-on is worked out for a camera whose forward is its first stored row");
    if (code.scorers.empty() || code.scorers.size() > kMaxScorers)
        throw std::runtime_error("lock-on takes 1 to " + std::to_string(kMaxScorers) + " scorers, and the picker was found to hand its copies to " +
                                 std::to_string(code.scorers.size()));
    for (const Code::Scorer& s : code.scorers)
        if (s.eyeSlot < 0 || s.forwardSlot < 0 || s.eyeSlot == s.forwardSlot)
            throw std::runtime_error("a lock-on scorer's eye and forward slots are not two places in its context");
    if (code.callers.empty()) throw std::runtime_error("lock-on needs the calls of the picker, to hold their targets");
    if (code.stores.size() > kMaxStores)
        throw std::runtime_error("the picker writes " + std::to_string(code.stores.size()) + " globals, more than the " +
                                 std::to_string(kMaxStores) + " lock-on puts back");
    for (const Code::Store& s : code.stores)
        if (s.bytes != 1 && s.bytes != 2 && s.bytes != 4 && s.bytes != 8)
            throw std::runtime_error("the picker writes a global " + std::to_string(s.bytes) + " bytes wide");
    if (code.cameraSpan > kCopyMax)
        throw std::runtime_error("the lock angle reads " + std::to_string(code.cameraSpan) + " bytes of its camera, more than the " +
                                 std::to_string(kCopyMax) + " a copy holds");
    if (layout.world + 0x40 > code.cameraSpan)
        throw std::runtime_error("the NiCamera's world transform lies past what the lock angle reads of its camera");
    g_layout = layout;
    g_code = code;
    // The scorers first: alone they change nothing, as only the picker's
    // detour hands them a clean aim; the angle before the camera, which
    // marks the angle it is called for.
    std::vector<std::uintptr_t> done;
    for (std::size_t k = 0; k < code.scorers.size(); ++k)
        Hook(code.scorers[k].fn, kScoreDetours[k], &g_score[k], "a target scorer", done);
    Hook(code.pick, reinterpret_cast<void*>(&PickDetour), &g_pick, "the target picker", done);
    Hook(code.angle, reinterpret_cast<void*>(&AngleDetour), &g_angle, "the lock angle", done);
    Hook(code.camera, reinterpret_cast<void*>(&CameraDetour), &g_camera, "Camera::Manager's camera", done);
}

}  // namespace uht::creation::ship_lock
