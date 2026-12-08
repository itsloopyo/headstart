// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "red_frame.h"
#include "view.h"

namespace uht::red::aim {
namespace {

namespace log = cameraunlock::logging;

// Vector4* Normalize(const Vector4* in, Vector4* out), returning out.
using NormalizeFn = float* (*)(const float* in, float* out);
NormalizeFn g_normalize = nullptr;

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

float* Tap(const float* in, float* out) {
    float* r = g_normalize(in, out);
    Peel(r);
    return r;
}

// How far below the call a page for its jump is looked for: well inside a rel32's 2 GB.
constexpr std::uintptr_t kSearchBelow = 0x70000000;

// A page within reach of a rel32 from `site`, for the jump the call is sent through.
std::uint8_t* PageNear(std::uintptr_t site) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const std::uintptr_t gran = si.dwAllocationGranularity;
    const std::uintptr_t lo = site > kSearchBelow ? site - kSearchBelow : gran;
    for (std::uintptr_t at = (site & ~(gran - 1)) - gran; at > lo; at -= gran) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof mbi)) break;
        if (mbi.State != MEM_FREE) continue;
        if (void* p = VirtualAlloc(reinterpret_cast<void*>(at), si.dwPageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE))
            return static_cast<std::uint8_t*>(p);
    }
    return nullptr;
}

std::uint8_t* g_page = nullptr;
std::size_t g_used = 0;

// Sends the call at `site` (E8 rel32 to the normalise) to `to` instead.
std::string Route(std::uintptr_t site, void* to) {
    auto* code = reinterpret_cast<std::uint8_t*>(site);
    if (code[0] != 0xE8) return "the call is not where discovery put it";
    std::int32_t rel;
    std::memcpy(&rel, code + 1, 4);
    if (site + 5 + rel != reinterpret_cast<std::uintptr_t>(g_normalize)) return "the call no longer goes to the normalise";
    // The four bytes are rewritten while the game runs: within one cache line
    // the store lands whole for any thread fetching the call.
    if ((site + 1) % 64 > 60) return "the call's offset straddles a cache line";
    if (!g_page) g_page = PageNear(site);
    if (!g_page) return "no memory within reach of the call for its jump";
    std::uint8_t* stub = g_page + g_used;
    g_used += 16;
    // jmp [rip+0]; dq to
    const std::uint8_t jmp[6] = {0xFF, 0x25, 0, 0, 0, 0};
    std::memcpy(stub, jmp, sizeof jmp);
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(to);
    std::memcpy(stub + 6, &target, 8);
    const std::int64_t reach = reinterpret_cast<std::int64_t>(stub) - static_cast<std::int64_t>(site + 5);
    if (reach > INT32_MAX || reach < INT32_MIN) return "the jump is out of a call's reach";
    const std::int32_t newRel = static_cast<std::int32_t>(reach);
    DWORD old;
    if (!VirtualProtect(code + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return "the call's code could not be made writable";
    std::memcpy(code + 1, &newRel, 4);
    VirtualProtect(code + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), code, 5);
    return {};
}

}  // namespace

std::string Install(std::uintptr_t base, const discover::Found& found) {
    if (!found.normalize) return "the shot's direction is not checked: " + found.normalize.why;
    g_normalize = reinterpret_cast<NormalizeFn>(base + found.normalize.rva);
    std::string off;
    for (const auto& [part, what] : {std::pair{&found.fireDirection, "the fire routine's direction"},
                                     std::pair{&found.hitscanDirection, "each hitscan round's direction"}}) {
        if (!*part) {
            off += std::string(off.empty() ? "" : "; ") + what + " is not checked: " + part->why;
            continue;
        }
        const std::string why = Route(base + part->rva, reinterpret_cast<void*>(&Tap));
        if (!why.empty()) off += std::string(off.empty() ? "" : "; ") + what + " is not checked: " + why;
        else log::Line("aim: %s is checked against the clean view (+0x%X)", what, part->rva);
    }
    return off;
}

Counts Take() {
    Counts c;
    c.checked = g_checked.exchange(0, std::memory_order_relaxed);
    c.turned = g_turned.exchange(0, std::memory_order_relaxed);
    c.clean = g_clean.exchange(0, std::memory_order_relaxed);
    return c;
}

}  // namespace uht::red::aim
