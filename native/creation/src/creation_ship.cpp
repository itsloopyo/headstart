// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_ship.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "creation_detour.h"
#include "creation_view.h"
#include "node_math.h"
#include <cameraunlock/memory/process_memory.h>
#include "ship_math.h"

namespace uht::creation::ship {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;

const cameraunlock::memory::ProcessMemory g_mem;
Layout g_layout{};
std::size_t g_copyBytes = 0;
std::uintptr_t g_player = 0;  // the global the player character is kept in

SRWLOCK g_lock = SRWLOCK_INIT;
Conversions<16> g_kept;  // under g_lock
// Whether the last piloted shot went along the view the game holds, under
// g_lock: the circle stays where the game puts it until a shot is aimed clean
// again.
bool g_asIs = false;

// An exterior camera the ray builder is handed holds the converted rotation
// as the conversion left it, to float rounding.
constexpr double kSameExterior = 1e-7;
// A conversion re-composes the drawn local under a parent that has moved
// since, so the camera it converts differs from the frame drawn: measured in
// Starfield's ship flight, 1e-7 to 4e-7 (summed squared differences) holding
// course and 1.2e-5 steering hard. Convert carries the parent's turn exactly,
// so the nearest recent frame is the one to take whatever the difference;
// past this bound, about 1.3 degrees, it is counted and logged, not refused.
constexpr double kNearFrame = 1e-3;
// A conversion older than this is not the one behind a shot or a drawn frame.
constexpr std::uint64_t kRecentMs = 250;
// The parent rotation is floats: its rows are unit and square to this.
constexpr double kRotationTolerance = 1e-3;
// The largest copy of the exterior camera the ray builder may be handed.
constexpr std::size_t kCopyMax = 0x400;

using ConvertFn = void (*)(void*, void*, void*, float*);
using AimFn = bool (*)(void*, void*, const float*, void*, void*, const float*, float, float*);
using PilotFn = std::uintptr_t (*)(void*);
ConvertFn g_convert = nullptr;
AimFn g_aim = nullptr;
PilotFn g_pilot = nullptr;

std::atomic<bool> g_loggedFirstConvert{false}, g_loggedFirstAim{false};
std::atomic<ULONGLONG> g_convertFailLoggedAt{0}, g_aimFailLoggedAt{0}, g_convertRateAt{0}, g_aimRateAt{0}, g_pilotLoggedAt{0};

// Counts since the last rate line.
std::atomic<std::uint32_t> g_conversions{0}, g_farConversions{0}, g_shots{0}, g_looseShots{0}, g_asIsShots{0};
std::atomic<std::uint64_t> g_farthestBits{0}, g_looseBits{0}, g_pairingBits{0};

void Raise(std::atomic<std::uint64_t>& bits, double v) {
    std::uint64_t before = bits.load();
    double d;
    std::memcpy(&d, &before, sizeof(d));
    while (v > d) {
        std::uint64_t now;
        std::memcpy(&now, &v, sizeof(now));
        if (bits.compare_exchange_weak(before, now)) return;
        std::memcpy(&d, &before, sizeof(d));
    }
}

double Take(std::atomic<std::uint64_t>& bits) {
    const std::uint64_t b = bits.exchange(0);
    double d;
    std::memcpy(&d, &b, sizeof(d));
    return d;
}

// The angle between two cameras' forward axes, the first stored row.
double ForwardAngle(const double a[3][3], const double b[3][3]) {
    const double d = a[0][0] * b[0][0] + a[0][1] * b[0][1] + a[0][2] * b[0][2];
    return std::acos(std::fmax(-1.0, std::fmin(1.0, d))) * 180.0 / 3.14159265358979323846;
}

// The parent rotation the conversion wrote out, float parent[3][4].
bool ReadParent(const float* parent, double out[3][3]) {
    float raw[12];
    if (!g_mem.Read(reinterpret_cast<std::uintptr_t>(parent), raw, sizeof(raw))) return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[i][j] = raw[i * 4 + j];
    return IsRotation(out, kRotationTolerance);
}

void LogConvertRate() {
    if (!Due(g_convertRateAt, kTallyLogMs)) return;
    const std::uint32_t n = g_conversions.exchange(0), distant = g_farConversions.exchange(0);
    const double farthest = Take(g_farthestBits);
    if (distant)
        log::Line("ship: %u of %u conversions of the player's camera in the last %llu s lay past %.0e from every recent frame "
                  "(farthest %.2e) and took the nearest frame's head turn all the same",
                  distant, n, kTallyLogMs / 1000, kNearFrame, farthest);
}

void ConvertDetour(void* context, void* cell, void* source, float* parent) {
    const auto at = reinterpret_cast<std::uintptr_t>(source);
    Transform drawn{};
    const bool player = at && at == view::Node() && ReadTransform(g_mem, at + g_layout.world, g_layout.storage, drawn);
    const bool mine = at && at == view::Node();
    const Match m = player ? view::MatchOf(drawn.rot) : Match{};
    g_convert(context, cell, source, parent);
    if (mine && !player && Due(g_convertFailLoggedAt, kRepeatLogMs))
        log::Line("ship: the player's camera was converted into the ship's space but its transform does not read; its shots go "
                  "as the game has them");
    if (!player) return;
    double p[3][3];
    if (!ReadParent(parent, p)) {
        // Nothing is kept: a shot through this conversion finds no recent
        // conversion and goes as the game has it, and the circle with it.
        if (Due(g_convertFailLoggedAt, kRepeatLogMs))
            log::Line("ship: the ship camera's conversion wrote out a parent that is not a rotation; its shots go as the game "
                      "has them");
        return;
    }
    Kept k;
    k.at = GetTickCount64();
    if (!m.any) {
        // No frame drew the head since the history was emptied: the camera,
        // the view and the aim are the game's own.
        k.c = Convert(drawn, drawn, drawn, p);
    } else if (m.clean) {
        // The camera held a frame's clean camera, which the projection puts
        // back after the frame: the shots go along it as they are, while the
        // screen shows that frame's head-turned view.
        k.c = Convert(drawn, drawn, drawn, p);
        k.frame = m.pair;
        k.aimClean = true;
    } else {
        k.c = Convert(drawn, m.pair.view, m.pair.clean, p);
        k.frame = m.pair;
        k.turn = k.aimClean = true;
    }
    AcquireSRWLockExclusive(&g_lock);
    g_kept.Keep(k);
    ReleaseSRWLockExclusive(&g_lock);
    ++g_conversions;
    if (m.any) {
        Raise(g_farthestBits, m.error);
        Raise(g_pairingBits, m.error);
    }
    if (m.any && m.error >= kNearFrame) ++g_farConversions;
    LogConvertRate();
    if (k.turn && !g_loggedFirstConvert.exchange(true))
        log::Line("ship: the player's camera converted into the ship's space, the view %.1f degrees from the clean camera",
                  ForwardAngle(m.pair.view.rot, m.pair.clean.rot));
}

void LogAimRate() {
    if (!Due(g_aimRateAt, kTallyLogMs)) return;
    const std::uint32_t n = g_shots.exchange(0), loose = g_looseShots.exchange(0), asIs = g_asIsShots.exchange(0);
    const double nearest = Take(g_looseBits), pairing = Take(g_pairingBits);
    if (n)
        log::Line("ship: %u shots of the player's ship in the last %llu s; %u matched no conversion within %.0e (nearest %.2e at "
                  "worst) and took the newest one's; %u went as the game has them; conversions lay at most %.2e from their frames",
                  n, kTallyLogMs / 1000, loose, kSameExterior, nearest, asIs, pairing);
}

// A piloted shot that goes along the clean aim: the circle goes back to it.
void Aimed() {
    AcquireSRWLockExclusive(&g_lock);
    g_asIs = false;
    ReleaseSRWLockExclusive(&g_lock);
    LogAimRate();
}

// A piloted shot that goes along the view the game holds: the circle follows.
void AsIs(const char* why, std::uintptr_t camera) {
    AcquireSRWLockExclusive(&g_lock);
    g_asIs = true;
    ReleaseSRWLockExclusive(&g_lock);
    ++g_asIsShots;
    if (Due(g_aimFailLoggedAt, kRepeatLogMs))
        log::Line("ship: a shot through the exterior camera at 0x%llx goes as the game has it: %s", static_cast<unsigned long long>(camera),
                  why);
    LogAimRate();
}

bool AimDetour(void* context, void* camera, const float* screen, void* craft, void* weapon, const float* muzzle, float range,
               float* out) {
    const auto at = reinterpret_cast<std::uintptr_t>(camera);
    // Only the ship the player flies; other ships' shots are theirs.
    const std::uintptr_t player = g_mem.Ptr(g_player);
    if (!at || !craft || !player || g_pilot(craft) != player) {
        // A camera holding a conversion of the player's head-turned view aims
        // the player's ship: a pilot found wrong would leave its shots on the
        // head, so it is told.
        Transform seen{};
        Kept k;
        double error = INFINITY;
        bool converted = false;
        if (at && ReadTransform(g_mem, at + g_layout.world, g_layout.storage, seen)) {
            AcquireSRWLockShared(&g_lock);
            converted = g_kept.Find(seen.rot, kSameExterior, k, error) && k.turn;
            ReleaseSRWLockShared(&g_lock);
        }
        if (converted && Due(g_pilotLoggedAt, kRepeatLogMs))
            log::Line("ship: a shot through a conversion of the player's head-turned view comes from a ship the player is not "
                      "found to fly (%s); it goes as the game has it",
                      player ? "another pilot" : "no player character");
        return g_aim(context, camera, screen, craft, weapon, muzzle, range, out);
    }
    ++g_shots;
    Transform held{}, clean{};
    bool loose = false;
    double error = INFINITY;
    const Standing standing = Stand(at, held, clean, loose, error);
    if (standing == Standing::Unread) {
        AsIs("its transform does not read", at);
        return g_aim(context, camera, screen, craft, weapon, muzzle, range, out);
    }
    if (standing == Standing::OwnUnturned) return g_aim(context, camera, screen, craft, weapon, muzzle, range, out);
    if (standing == Standing::Unconverted) {
        AsIs("no conversion of the player's view was kept in the last 250 ms, so it carries no head turn", at);
        return g_aim(context, camera, screen, craft, weapon, muzzle, range, out);
    }
    if (loose) {
        ++g_looseShots;
        Raise(g_looseBits, error);
    }
    if (standing == Standing::Clean) {
        Aimed();
        return g_aim(context, camera, screen, craft, weapon, muzzle, range, out);
    }
    // The whole of the largest copy where it reads, so a read the code
    // analysis missed still finds the camera's own bytes; else what the ray
    // was found to read, the rest zeroed.
    alignas(16) std::uint8_t copy[kCopyMax];
    bool copied = g_mem.Read(at, copy, kCopyMax);
    if (!copied) {
        std::memset(copy, 0, sizeof(copy));
        copied = g_mem.Read(at, copy, g_copyBytes);
    }
    if (!copied || !view::WriteTransform(reinterpret_cast<std::uintptr_t>(copy) + g_layout.world, clean, g_layout.storage)) {
        // Fired along the head: the circle shows it.
        AsIs("it could not be copied to stand at the clean camera", at);
        return g_aim(context, camera, screen, craft, weapon, muzzle, range, out);
    }
    if (!g_loggedFirstAim.exchange(true))
        log::Line("ship: a shot aimed from the clean camera, %.2f degrees from the view's", ForwardAngle(held.rot, clean.rot));
    Aimed();
    return g_aim(context, copy, screen, craft, weapon, muzzle, range, out);
}

}  // namespace

Standing Stand(std::uintptr_t at, Transform& held, Transform& clean, bool& loose, double& error) {
    loose = false;
    error = INFINITY;
    if (!at || !ReadTransform(g_mem, at + g_layout.world, g_layout.storage, held)) return Standing::Unread;
    Kept k;
    bool found = false;
    if (at == view::Node()) {
        // The player's own NiCamera: its frame is the one to match, in the
        // world's space.
        const Match m = view::MatchOf(held.rot);
        if (!m.any || m.clean) return Standing::OwnUnturned;
        const double identity[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        k.c = Convert(held, m.pair.view, m.pair.clean, identity);
        k.turn = k.aimClean = true;
        found = true;
    }
    AcquireSRWLockShared(&g_lock);
    if (!found) found = g_kept.Find(held.rot, kSameExterior, k, error);
    if (!found && g_kept.Newest(k) && GetTickCount64() - k.at <= kRecentMs) {
        // The camera was moved since it was converted: the head turn the
        // newest conversion carries is the frame's, whatever space it is in,
        // unless the camera is nearer that conversion's clean camera than its
        // view, and so holds the clean view already.
        found = loose = true;
        if (RotationDifference(k.c.clean, held.rot) < RotationDifference(k.c.view, held.rot)) k.turn = false;
    }
    ReleaseSRWLockShared(&g_lock);
    if (!found) return Standing::Unconverted;
    if (!k.turn) return Standing::Clean;
    clean = CleanOf(held, k.c);
    return Standing::Turned;
}

bool CircleAim(Pair& frame) {
    AcquireSRWLockShared(&g_lock);
    Kept k;
    const std::uint64_t now = GetTickCount64();
    const bool newest = g_kept.Newest(k);
    const bool asIs = g_asIs;
    ReleaseSRWLockShared(&g_lock);
    if (!newest || !k.aimClean || now - k.at > kRecentMs || asIs) return false;
    frame = k.frame;
    return true;
}

void Uninstall(const Code& code) {
    auto& hm = hooks::HookManager::Instance();
    hm.RemoveHook(reinterpret_cast<void*>(code.aim));
    hm.RemoveHook(reinterpret_cast<void*>(code.convert));
}

void Install(const Layout& layout, Orientation orientation, const Code& code) {
    if (orientation != Orientation::AxesInRows)
        throw std::runtime_error("the ship camera's conversion is worked out for a camera whose axes are stored as rows");
    if (code.cameraSpan > kCopyMax)
        throw std::runtime_error("the ship's free-aim ray reads " + std::to_string(code.cameraSpan) + " bytes of its camera, more than the " +
                                 std::to_string(kCopyMax) + " a copy holds");
    if (layout.world + 0x40 > code.cameraSpan)
        throw std::runtime_error("the NiCamera's world transform lies past what the ship's free-aim ray reads of its camera");
    g_layout = layout;
    g_copyBytes = code.cameraSpan;
    g_player = code.player;
    g_pilot = reinterpret_cast<PilotFn>(code.pilot);
    // The conversion first: alone it only keeps what it converts.
    Hook(code.convert, reinterpret_cast<void*>(&ConvertDetour), &g_convert, "the ship camera's conversion");
    try {
        Hook(code.aim, reinterpret_cast<void*>(&AimDetour), &g_aim, "the ship's free-aim ray");
    } catch (...) {
        hooks::HookManager::Instance().RemoveHook(reinterpret_cast<void*>(code.convert));
        throw;
    }
}

}  // namespace uht::creation::ship
