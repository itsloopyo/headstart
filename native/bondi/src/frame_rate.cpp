// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "frame_rate.h"

#include <Windows.h>
#include <intrin.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "game_window.h"
#include "layout.h"

// The clock, the gate and the fades were found and measured in a running game
// by la-noire-headtracking (src/frame_rate.cpp, and its notes of 2026-11-01:
// a car driven for 3 s and coasted 2.5 s covered the same ground at 30, 60
// and 120 frames per second).
namespace uht::bondi::frame_rate {
namespace {

namespace log = ::cameraunlock::logging;

// The app object holds the ticks per frame (2 from its constructor), the
// graphics device holds the rate (59.94 from its init). Every frame delta in
// the game is ticks * (1 / rate), so writing the rate changes the step for all
// of them at once. Where the app keeps its ticks and the device its rate is
// read off the tick length (layout.cpp FindClock).
constexpr float kStockRate = 59.94f;
// Never a step longer than the game's own: below 30 fps it slows down, as the
// stock game does, rather than taking steps it was never built for.
constexpr double kMaxStep = 2.0 / 59.94;
// Only guards the division: no real frame is this short.
constexpr double kMinStep = 1e-6;
// A frame longer than a stock step is paid back over the following frames. A
// stall longer than this (a load) is let go rather than raced through.
constexpr double kMaxDebt = 0.25;
#ifdef UHT_DEV_INPUT
constexpr double kStatsSeconds = 60.0;
#endif
constexpr double kRefreshCheckSeconds = 2.0;

// The pacing gate's last test: cmp [edi+15],bl; jz run. The run branch resets
// the accumulator and lets the frame render. Taking it always keeps the
// render-queue test just before it and drops only the timing.
constexpr std::size_t kGateJumpOffset = 3;
// Screen fades advance their elapsed time (+0x20) by a fixed 1/30 s each frame
// instead of by the frame delta. Three copies, in two shapes. Their operand is
// pointed at g_fadeStep, which holds the step the frame really took.
constexpr std::string_view kFadePatternA =
    "F3 0F 10 41 20 0F 5A C0 F2 0F 58 05 ?? ?? ?? ?? 66 0F 5A D0 F3 0F 10 41 1C F3 0F 11 51 20";
constexpr std::string_view kFadePatternB =
    "F3 0F 10 41 20 F3 0F 10 49 1C 0F 5A C0 F2 0F 58 05 ?? ?? ?? ?? 66 0F 5A C0 F3 0F 11 41 20";
constexpr std::size_t kFadeOperandA = 12;
constexpr std::size_t kFadeOperandB = 17;
constexpr int kFadeSites = 3;

std::uint8_t* g_gateJump = nullptr;
double g_fadeStep = 1.0 / 30.0;
double g_stockFadeStep = 1.0 / 30.0;
void** g_deviceGlobal = nullptr;
std::uint32_t g_appTicks = 0;
std::uint32_t g_deviceRate = 0;
std::uintptr_t g_loopReturn = 0;
void* g_origDelta = nullptr;
int g_maxFps = 0;

std::atomic<bool> g_unlocked{false};

// Main loop thread only, apart from the present counters.
bool g_appliedUnlocked = false;
LARGE_INTEGER g_freq;
HANDLE g_timer = nullptr;
LONGLONG g_lastLoop = 0;
LONGLONG g_nextFrame = 0;
LONGLONG g_refreshCheckedAt = 0;
int g_refresh = 0;
double g_debt = 0;

#ifdef UHT_DEV_INPUT
std::atomic<unsigned> g_presents{0};
std::atomic<unsigned> g_syncInterval{0xFFFFFFFFu};
LONGLONG g_statsStart = 0;
unsigned g_loops = 0;
double g_wallSum = 0, g_wallMax = 0, g_stepSum = 0;
#endif

// False, with the error left for GetLastError, when the code could not be unprotected.
bool WriteCode(std::uint8_t* at, const void* bytes, std::size_t n) {
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(at, bytes, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return true;
}

// Finds the three fade advances, checks they all read one 1/30 constant, and
// points them at g_fadeStep.
void RedirectFades(const scan::Image& image) {
    std::uint8_t* a[2];
    std::uint8_t* b[3];
    const int na = scan::All(image, kFadePatternA, a, 1);
    const int nb = scan::All(image, kFadePatternB, b, 2);
    if (na != 1 || nb != 2)
        throw std::runtime_error("expected " + std::to_string(kFadeSites) + " screen fade advances, found " + std::to_string(na) + " + " +
                                 std::to_string(nb));
    std::uint8_t* operands[kFadeSites];
    int k = 0;
    for (int i = 0; i < na; ++i) operands[k++] = a[i] + kFadeOperandA;
    for (int i = 0; i < nb; ++i) operands[k++] = b[i] + kFadeOperandB;
    const std::uintptr_t constant = scan::Address(operands[0]);
    for (std::uint8_t* op : operands)
        if (scan::Address(op) != constant) throw std::runtime_error("the screen fade advances read different constants");
    if (!image.Holds(constant, sizeof(double))) throw std::runtime_error("the screen fade advance constant is outside LANoire.exe");
    double value;
    std::memcpy(&value, reinterpret_cast<const void*>(constant), sizeof value);
    if (static_cast<float>(value) != 1.0f / 30.0f)
        throw std::runtime_error("the screen fade advance constant is " + std::to_string(value) + ", not 1/30");
    g_fadeStep = g_stockFadeStep = value;
    const auto ours = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&g_fadeStep));
    for (std::uint8_t* op : operands)
        if (!WriteCode(op, &ours, 4))
            throw std::runtime_error("a screen fade advance could not be unprotected (error " + std::to_string(GetLastError()) + ")");
}

float* DeviceRate() {
    auto* device = static_cast<std::uint8_t*>(*g_deviceGlobal);
    return device ? reinterpret_cast<float*>(device + g_deviceRate) : nullptr;
}

// The refresh rate of the display the game's window is on, or 0 while there
// is no window or Windows reports no rate for it.
int DisplayRefreshRate() {
    const HWND window = GameWindow();
    if (!window) return 0;
    MONITORINFOEXW monitor = {};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return 0;
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode)) return 0;
    return mode.dmDisplayFrequency > 1 ? static_cast<int>(mode.dmDisplayFrequency) : 0;
}

// Sleeps on the high resolution timer until about a millisecond before
// `until`, then spins the rest.
void WaitUntil(LONGLONG until) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const LONGLONG oneMs = g_freq.QuadPart / 1000;
    const LONGLONG left = until - now.QuadPart;
    if (left > 2 * oneMs) {
        LARGE_INTEGER due;
        due.QuadPart = -((left - oneMs) * 10000000 / g_freq.QuadPart);
        SetWaitableTimer(g_timer, &due, 0, nullptr, nullptr, FALSE);
        WaitForSingleObject(g_timer, INFINITE);
    }
    do {
        YieldProcessor();
        QueryPerformanceCounter(&now);
    } while (now.QuadPart < until);
}

int Limit(LONGLONG now) {
    if (now - g_refreshCheckedAt > static_cast<LONGLONG>(g_freq.QuadPart * kRefreshCheckSeconds)) {
        g_refreshCheckedAt = now;
        const int refresh = DisplayRefreshRate();
        if (refresh != g_refresh) {
            log::Line("fps: the game's display runs at %d Hz", refresh);
            g_refresh = refresh;
        }
    }
    return g_refresh > 0 && g_refresh < g_maxFps ? g_refresh : g_maxFps;
}

// The state the frame runs in: `unlocked`, unless the gate could not be changed.
bool Apply(bool unlocked, float* rate) {
    if (unlocked == g_appliedUnlocked) return unlocked;
    const std::uint8_t jump = unlocked ? 0xEB : 0x74;
    // Runs inside the game's main loop, so a failure is logged and the game
    // keeps the pacing it has rather than being thrown through.
    if (!WriteCode(g_gateJump, &jump, 1)) {
        log::Line("fps: the pacing gate could not be unprotected (error %lu); the frame rate stays %s", GetLastError(),
                  g_appliedUnlocked ? "unlocked" : "the game's own");
        g_unlocked = g_appliedUnlocked;
        return g_appliedUnlocked;
    }
    if (!unlocked) {
        *rate = kStockRate;
        g_fadeStep = g_stockFadeStep;
    }
    g_appliedUnlocked = unlocked;
    g_debt = 0;
    g_nextFrame = 0;
#ifdef UHT_DEV_INPUT
    g_statsStart = 0;
#endif
    log::Line("fps: %s", unlocked ? "unlocked, each step is the frame's real time" : "the game's own 30 frames per second");
    return unlocked;
}

#ifdef UHT_DEV_INPUT
void Stats(LONGLONG now, double wall, double step, int limit) {
    if (g_statsStart == 0) {
        g_statsStart = now;
        g_loops = 0;
        g_wallSum = g_wallMax = g_stepSum = 0;
        g_presents = 0;
        return;
    }
    ++g_loops;
    g_wallSum += wall;
    g_stepSum += step;
    if (wall > g_wallMax) g_wallMax = wall;
    const double span = double(now - g_statsStart) / double(g_freq.QuadPart);
    if (span < kStatsSeconds) return;
    log::Line("fps: %.1f frames/s (limit %d), %.1f presents/s (sync %u), frame avg %.2f max %.2f ms, game time / wall %.3f", g_loops / span, limit,
              g_presents.exchange(0) / span, g_syncInterval.load(), 1000.0 * g_wallSum / g_loops, 1000.0 * g_wallMax, g_stepSum / span);
    g_statsStart = now;
    g_loops = 0;
    g_wallSum = g_wallMax = g_stepSum = 0;
}
#endif

// Runs before every call of the delta function. Only the main loop's call
// moves the clock; the others read the step the loop set.
extern "C" void __cdecl BeforeDelta(std::uintptr_t returnAddress, std::uint8_t* app) {
    if (returnAddress != g_loopReturn) return;
    float* rate = DeviceRate();
    if (!rate) return;
    const bool unlocked = Apply(g_unlocked.load(), rate);

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    int limit = 30;
    if (unlocked) {
        limit = Limit(now.QuadPart);
        // Frames are paced to a fixed schedule rather than from the last
        // frame, so the limit is met on average; a late frame restarts it.
        const LONGLONG period = g_freq.QuadPart / limit;
        if (g_nextFrame == 0 || now.QuadPart - g_nextFrame > period) g_nextFrame = now.QuadPart;
        WaitUntil(g_nextFrame);
        g_nextFrame += period;
        QueryPerformanceCounter(&now);
    }
    const double wall = g_lastLoop ? double(now.QuadPart - g_lastLoop) / double(g_freq.QuadPart) : kMaxStep;
    g_lastLoop = now.QuadPart;

    double step = kMaxStep;
    if (unlocked) {
        step = wall + g_debt;
        g_debt = 0;
        if (step > kMaxStep) {
            if (step - kMaxStep <= kMaxDebt) g_debt = step - kMaxStep;
            step = kMaxStep;
        }
        if (step < kMinStep) step = kMinStep;
        *rate = static_cast<float>(*reinterpret_cast<int*>(app + g_appTicks) / step);
        g_fadeStep = step;
    }
#ifdef UHT_DEV_INPUT
    Stats(now.QuadPart, wall, step, limit);
#endif
}

// The delta function keeps a register convention of its own (EDX in, x87
// result out), so the detour saves the registers it was handed and jumps on.
__declspec(naked) void DeltaDetour() {
    __asm {
        push ecx
        push edx
        push edx
        push dword ptr [esp + 12]
        call BeforeDelta
        add esp, 8
        pop edx
        pop ecx
        jmp dword ptr [g_origDelta]
    }
}

}  // namespace

void Start(const scan::Image& image, int maxFps) {
    g_maxFps = maxFps;
    QueryPerformanceFrequency(&g_freq);
    g_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!g_timer) throw std::runtime_error("no high resolution timer could be made (error " + std::to_string(GetLastError()) + ")");
    const layout::Clock clock = layout::FindClock(image);
    RedirectFades(image);
    g_deviceGlobal = reinterpret_cast<void**>(clock.deviceGlobal);
    g_appTicks = clock.appTicks;
    g_deviceRate = clock.deviceRate;
    g_loopReturn = reinterpret_cast<std::uintptr_t>(clock.loopCall + 7);
    g_gateJump = clock.gate + kGateJumpOffset;
    cameraunlock::hooks::InstallHookOrThrow(clock.delta, reinterpret_cast<void*>(&DeltaDetour), &g_origDelta, "the frame delta");
    log::Line("fps: found the frame clock: delta +%zx, tick +%zx, loop return +%zx, gate jump +%zx, the app's ticks at +0x%x, the device's rate at +0x%x; at most %d frames per "
              "second",
              static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(clock.delta) - image.base),
              static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(clock.tick) - image.base), static_cast<std::size_t>(g_loopReturn - image.base),
              static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(g_gateJump) - image.base), g_appTicks, g_deviceRate, maxFps);
}

void Set(bool unlocked) { g_unlocked = unlocked; }

#ifdef UHT_DEV_INPUT
void NotePresent(unsigned syncInterval) {
    g_presents.fetch_add(1, std::memory_order_relaxed);
    g_syncInterval.store(syncInterval, std::memory_order_relaxed);
}
#endif

}  // namespace uht::bondi::frame_rate
