// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "hud_math.h"
#include "ray.h"

namespace uht::frostbite::hud {
namespace {

namespace log = ::cameraunlock::logging;

using DrawFn = void(__fastcall*)(void* renderer, const std::uint8_t* block, void* batch, const std::uint8_t* place);

// As far as the aim is followed, in metres. A lean of 40 cm moves what is further by a tenth of a degree at most.
constexpr double kFarM = 200;
// A shift older than this is not the picture's on screen: the game has stopped drawing the world, as behind a load.
constexpr std::uint64_t kShiftFreshMs = 200;
// More of `place` than the game's function reads.
constexpr std::size_t kPlaceBytes = 0x80;

// The two halves a frame's shift is handed over in, so the threads that draw take both at once.
struct Shift {
    float x = 0, y = 0;
};
static_assert(sizeof(Shift) == 8 && std::atomic<Shift>::is_always_lock_free);

struct State {
    DrawFn draw = nullptr;
    found::BlockDraw found;
    std::uint32_t shape = 0;
    std::atomic<Shift> shift{};
    std::atomic<std::uint64_t> shiftMs{0};
    // What the aim last met, in metres. Under the view's lock.
    double distance = std::numeric_limits<double>::infinity();
    std::atomic<bool> said{false};
};
State* g = nullptr;

const float* Matrix(const std::uint8_t* place, std::uint32_t at) {
    const float* m = nullptr;
    std::memcpy(&m, place + at, sizeof m);
    return m;
}

void __fastcall Draw(void* renderer, const std::uint8_t* block, void* batch, const std::uint8_t* place) {
    const bool fresh = GetTickCount64() - g->shiftMs.load(std::memory_order_relaxed) <= kShiftFreshMs;
    const Shift shift = fresh ? g->shift.load(std::memory_order_relaxed) : Shift{};
    const std::uint8_t* const fields = block + g->found.position;
    std::int32_t alone = 0;
    std::memcpy(&alone, fields + found::kBlockPlacedAlone, sizeof alone);
    const float* const screen = Matrix(place, found::kPlaceScreen);
    const float* const parent = Matrix(place, found::kPlaceParent);
    if ((shift.x == 0 && shift.y == 0) || alone || !screen || !parent ||
        !IsCentreMark(parent, reinterpret_cast<const float*>(fields), reinterpret_cast<const float*>(fields + found::kBlockPivot))) {
        g->draw(renderer, block, batch, place);
        return;
    }
    if (!g->said.exchange(true)) {
        float pivot[2];
        std::memcpy(pivot, fields + found::kBlockPivot, sizeof pivot);
        log::Line("crosshair: the mark the game draws in the middle of the screen (%.0f by %.0f) is drawn on what the shot hits", 2 * pivot[0], 2 * pivot[1]);
    }
    alignas(16) float movedScreen[16], movedParent[16];
    Moved(screen, {shift.x, shift.y}, movedScreen);
    Moved(parent, {shift.x, shift.y}, movedParent);
    alignas(16) std::uint8_t moved[kPlaceBytes];
    std::memcpy(moved, place, sizeof moved);
    const float* const screenAt = movedScreen;
    const float* const parentAt = movedParent;
    std::memcpy(moved + found::kPlaceScreen, &screenAt, sizeof screenAt);
    std::memcpy(moved + found::kPlaceParent, &parentAt, sizeof parentAt);
    g->draw(renderer, block, batch, moved);
}

}  // namespace

void Install(std::uintptr_t module, const found::BlockDraw& draw, std::uint32_t shape) {
    g = new State();
    g->found = draw;
    g->shape = shape;
    try {
        ::cameraunlock::hooks::InitializeHooksOrThrow();
        ::cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(module + draw.draw), reinterpret_cast<void*>(&Draw),
                                                  reinterpret_cast<void**>(&g->draw), "the function that draws a block of the interface");
    } catch (...) {
        g = nullptr;
        throw;
    }
}

bool Installed() { return g != nullptr; }

void Frame(const std::uint8_t* desc, double fovY, const Camera& clean, const Camera& drawn) {
    if (!g) return;
    float shape;
    std::memcpy(&shape, desc + g->shape, sizeof shape);
    if (ray::Installed() && !ray::Resting()) {
        const ray::Hit met = ray::Cast(clean.pos, clean.pos + clean.dir * kFarM);
        g->distance = met.hit ? met.along * kFarM : std::numeric_limits<double>::infinity();
    }
    const Place p = MarkShift(clean, drawn, {fovY, shape}, g->distance);
    g->shift.store({static_cast<float>(p.x), static_cast<float>(p.y)}, std::memory_order_relaxed);
    g->shiftMs.store(GetTickCount64(), std::memory_order_relaxed);
}

void Still() {
    if (g) g->shift.store({}, std::memory_order_relaxed);
}

}  // namespace uht::frostbite::hud
