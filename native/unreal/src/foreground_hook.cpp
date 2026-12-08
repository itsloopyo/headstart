// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "foreground_hook.h"

#include <Windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "foreground.h"
#include "runtime_hooks.h"

namespace uht::foreground {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
namespace cu = ::cameraunlock::unreal;

// Eight integer arguments passed straight through: the functions tried take
// fewer, and the extra ones are only the caller's stack slots read and handed on.
using Fn = std::uintptr_t(__fastcall*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t,
                                       std::uintptr_t, std::uintptr_t, std::uintptr_t);

// How far into an out-parameter the two projections are looked for.
// FSceneViewProjectionData is 0x140 bytes in Wonderlands (its weapon
// projection at +0x90), 0x110 in stock 4.27.
constexpr std::size_t kSpan = 0x200;
constexpr std::size_t kMaxCandidates = 4;
// Calls with the two FOVs apart before a function is taken to hold no weapon projection.
constexpr int kTries = 300;
// Matches in a row, at the same argument and offsets, before a function's
// projections are taken as found and written to.
constexpr int kMatches = 5;
constexpr int kLooking = -1, kNone = -2;
// Render call sites walked from before the search for candidates is given up.
constexpr std::size_t kMaxWalked = 32;

struct Candidate {
    std::atomic<std::uintptr_t> target{0};
    Fn original = nullptr;
    // Which argument holds the projections (2 for r8, 3 for r9), kLooking or kNone.
    std::atomic<int> arg{kLooking};
    std::ptrdiff_t world = 0, weapon = 0;
    int tries = 0;
    // The match being confirmed: argument, offsets and how many calls in a row.
    int seenArg = 0, seen = 0;
    std::ptrdiff_t seenWorld = 0, seenWeapon = 0;
    bool loggedTurn = false, loggedLost = false;
};
std::array<Candidate, kMaxCandidates> g_candidates;

struct Setup {
    const cameraunlock::memory::LoadedModule* code = nullptr;
    std::unordered_set<std::uintptr_t> functions;
    std::ptrdiff_t fov = 0, foreground = 0;
    std::size_t realSize = 4;
};
Setup g;
std::atomic<bool> g_on{false};

// Game thread only: the return addresses already walked from, and the functions tried.
std::unordered_set<std::uintptr_t> g_walked;
std::unordered_set<std::uintptr_t> g_tried;
std::size_t g_used = 0;
bool g_loggedFull = false;

// The view the render call inside the current hooked call handed back.
struct Last {
    bool set = false;
    cu::FRotator clean{}, tracked{};
    double fov = 0, foreground = 0;
};
thread_local Last t_last;

unsigned long long Rva(std::uintptr_t at) { return static_cast<unsigned long long>(at - g.code->Map().base); }

template <class T>
void Calibrate(Candidate& c, std::size_t index, const std::array<std::uintptr_t, 2>& args) {
    // With the FOVs equal the passes cannot be told apart, and need no turn.
    if (std::abs(t_last.fov - t_last.foreground) < 1) return;
    constexpr std::size_t kMatrix = 16 * sizeof(T);
    const cameraunlock::memory::ProcessMemory mem;
    for (int k = 0; k < 2; ++k) {
        if (!args[k]) continue;
        std::array<unsigned char, kSpan + 16 * sizeof(double)> bytes{};
        if (!mem.Read(args[k], bytes.data(), kSpan + kMatrix)) continue;
        std::array<std::ptrdiff_t, kSpan / 16> found{};
        std::size_t count = 0;
        for (std::size_t off = 0; off < kSpan; off += 16)
            if (IsPerspective(reinterpret_cast<const T*>(bytes.data() + off))) found[count++] = static_cast<std::ptrdiff_t>(off);
        for (std::size_t i = 0; i < count; ++i)
            for (std::size_t j = 0; j < count; ++j) {
                if (i == j) continue;
                const Lens world = LensOf(reinterpret_cast<const T*>(bytes.data() + found[i]));
                const Lens weapon = LensOf(reinterpret_cast<const T*>(bytes.data() + found[j]));
                if (!IsForegroundOf(world, weapon, t_last.fov, t_last.foreground)) continue;
                if (c.seen && (c.seenArg != k + 2 || c.seenWorld != found[i] || c.seenWeapon != found[j])) c.seen = 0;
                c.seenArg = k + 2, c.seenWorld = found[i], c.seenWeapon = found[j];
                if (++c.seen < kMatches) return;
                c.world = found[i], c.weapon = found[j];
                c.arg.store(k + 2);
                log::Line("foreground: the weapon is drawn through the projection at +0x%llx of r%d of the LocalPlayer "
                          "function at RVA 0x%llx (FOV %.1f, ForegroundFOV %.1f; the world's projection is at +0x%llx); "
                          "it is turned so the clean aim lands where the world puts it",
                          static_cast<unsigned long long>(c.weapon), k + 8,
                          Rva(c.target.load()), t_last.fov, t_last.foreground,
                          static_cast<unsigned long long>(c.world));
                return;
            }
    }
    c.seen = 0;
    if (++c.tries >= kTries) {
        c.arg.store(kNone);
        log::Line("foreground: the LocalPlayer function at RVA 0x%llx (candidate %zu) hands back no weapon projection; "
                  "left alone",
                  Rva(c.target.load()), index + 1);
    }
}

template <class T>
void Turn(Candidate& c, std::uintptr_t data) {
    // Read through the guard: the argument was a projection data pointer in
    // every call seen, which says nothing for certain about this one.
    const cameraunlock::memory::ProcessMemory mem;
    T world[16], weapon[16];
    if (!data || !mem.Read(data + c.world, world, sizeof world) || !mem.Read(data + c.weapon, weapon, sizeof weapon) ||
        !IsPerspective(world) || !IsPerspective(weapon)) {
        if (!c.loggedLost) {
            c.loggedLost = true;
            log::Line("foreground: a call of the LocalPlayer function at RVA 0x%llx handed back no projections at "
                      "+0x%llx and +0x%llx; that call's weapon is not turned (logged once)",
                      Rva(c.target.load()), static_cast<unsigned long long>(c.world),
                      static_cast<unsigned long long>(c.weapon));
        }
        return;
    }
    const Dir aim = CleanAimInView(t_last.clean, t_last.tracked);
    if (aim.x * aim.x + aim.y * aim.y < 1e-12) return;
    const auto turn = Correction(aim, LensOf(world), LensOf(weapon));
    if (!turn) return;
    Prepend(*turn, weapon);
    std::memcpy(reinterpret_cast<void*>(data + c.weapon), weapon, sizeof weapon);
    if (!c.loggedTurn) {
        c.loggedTurn = true;
        log::Line("foreground: first turn of the weapon's projection, clean aim at (%.3f, %.3f) of the drawn view", aim.x / aim.z,
                  aim.y / aim.z);
    }
}

template <std::size_t I>
std::uintptr_t __fastcall Hook(std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4, std::uintptr_t a5,
                               std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8) {
    Candidate& c = g_candidates[I];
    t_last.set = false;
    const std::uintptr_t r = c.original(a1, a2, a3, a4, a5, a6, a7, a8);
    if (!t_last.set) return r;
    const int arg = c.arg.load(std::memory_order_relaxed);
    if (arg == kNone) return r;
    if (arg == kLooking) {
        if (g.realSize == 8) Calibrate<double>(c, I, {a3, a4});
        else Calibrate<float>(c, I, {a3, a4});
        if (c.arg.load() < 0) return r;
    }
    const std::uintptr_t data = c.arg.load() == 2 ? a3 : a4;
    if (g.realSize == 8) Turn<double>(c, data);
    else Turn<float>(c, data);
    return r;
}

template <std::size_t... I>
constexpr std::array<void*, kMaxCandidates> HookTable(std::index_sequence<I...>) {
    return {reinterpret_cast<void*>(&Hook<I>)...};
}
const std::array<void*, kMaxCandidates> kHooks = HookTable(std::make_index_sequence<kMaxCandidates>{});

// Off the game thread: MinHook suspends every other thread while it patches,
// and the game thread is inside the render call that asked.
void Install(std::size_t index) {
    std::lock_guard<std::mutex> hold(RuntimeHooks());
    Candidate& c = g_candidates[index];
    auto& hm = hooks::HookManager::Instance();
    void* target = reinterpret_cast<void*>(c.target.load());
    if (const auto s = hm.CreateHook(target, kHooks[index], reinterpret_cast<void**>(&c.original)); s != hooks::HookStatus::Ok) {
        c.arg.store(kNone);
        log::Line("foreground: no detour on the LocalPlayer function at RVA 0x%llx: %s",
                  Rva(c.target.load()), hooks::HookStatusToString(s));
        return;
    }
    if (const auto s = hm.EnableHook(target); s != hooks::HookStatus::Ok) {
        c.arg.store(kNone);
        log::Line("foreground: detour on the LocalPlayer function at RVA 0x%llx not enabled: %s",
                  Rva(c.target.load()), hooks::HookStatusToString(s));
        return;
    }
    log::Line("foreground: looking for the weapon projection in the LocalPlayer function at RVA 0x%llx",
              Rva(c.target.load()));
}

void Try(std::uintptr_t root) {
    if (!root || !g.functions.count(root) || !g_tried.insert(root).second) return;
    if (g_used >= kMaxCandidates) {
        if (!g_loggedFull) {
            g_loggedFull = true;
            log::Line("foreground: %zu LocalPlayer functions are already being looked in; the one at RVA 0x%llx is not",
                      kMaxCandidates, Rva(root));
        }
        return;
    }
    const std::size_t index = g_used++;
    g_candidates[index].target.store(root);
    try {
        std::thread(Install, index).detach();
    } catch (const std::exception& e) {
        g_candidates[index].arg.store(kNone);
        log::Line("foreground: no thread to hook the LocalPlayer function at RVA 0x%llx: %s",
                  Rva(root), e.what());
    }
}

// The render call's caller and the one above it: the projection is built
// right after the view point comes back, either in the function that asked for
// it or in the one that called that.
void Walk(std::uintptr_t returnAddress) {
    if (g_used >= kMaxCandidates || !g_walked.insert(returnAddress).second) return;
    if (g_walked.size() > kMaxWalked) {
        if (g_walked.size() == kMaxWalked + 1)
            log::Line("foreground: %zu render call sites walked without filling the candidates; no more are walked", kMaxWalked);
        return;
    }
    std::array<void*, 16> frames{};
    const USHORT n = RtlCaptureStackBackTrace(0, static_cast<DWORD>(frames.size()), frames.data(), nullptr);
    for (USHORT i = 0; i < n; ++i) {
        if (reinterpret_cast<std::uintptr_t>(frames[i]) != returnAddress) continue;
        Try(g.code->RootOf(returnAddress));
        if (i + 1 < n) Try(g.code->RootOf(reinterpret_cast<std::uintptr_t>(frames[i + 1])));
        return;
    }
    log::Line("foreground: the render call's return address RVA 0x%llx is not on the walked stack",
              Rva(returnAddress));
}

}  // namespace

void Start(const cameraunlock::memory::LoadedModule& code, const std::unordered_set<std::uintptr_t>& localPlayerFunctions,
           std::ptrdiff_t fovAfterLocation, std::ptrdiff_t foregroundAfterLocation, std::size_t realSize) {
    g.code = &code;
    g.functions = localPlayerFunctions;
    g.fov = fovAfterLocation;
    g.foreground = foregroundAfterLocation;
    g.realSize = realSize;
    g_on.store(true);
}

void Drawn(std::uintptr_t returnAddress, std::uintptr_t viewInfoLocation, const cu::FRotator& clean,
           const cu::FRotator& tracked) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    t_last = {true, clean, tracked, *reinterpret_cast<const float*>(viewInfoLocation + g.fov),
              *reinterpret_cast<const float*>(viewInfoLocation + g.foreground)};
    Walk(returnAddress);
}

}  // namespace uht::foreground
