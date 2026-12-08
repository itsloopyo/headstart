// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "game_screen.h"
#include "idtech_view_fit.h"
#include "idtech_world_parts.h"
#include <cameraunlock/memory/process_memory.h>

// The logic UI's crosshair and world markers (idtech_world.h,
// hud::InstallLogicUi and hud::InstallLogicUiMarkers).
namespace uht::idtech::world {

using namespace parts;

namespace {

namespace log = ::cameraunlock::logging;
using idt::Mat3;
using idt::Vec3;

const cameraunlock::memory::ProcessMemory g_mem;

bool SameView(const Vec3& eyeA, const Mat3& axisA, const Vec3& eyeB, const Mat3& axisB) {
    constexpr float kClose = 1e-4f;
    for (int i = 0; i < 9; ++i)
        if (std::fabs(axisA.m[i] - axisB.m[i]) > kClose) return false;
    return std::fabs(eyeA.x - eyeB.x) <= kClose && std::fabs(eyeA.y - eyeB.y) <= kClose && std::fabs(eyeA.z - eyeB.z) <= kClose;
}

// The logic UI crosshair (hud::InstallLogicUi).
struct LogicUi {
    LogicUiShape shape;
    LogicUiCrosshair found;
    std::int32_t layoutAt = 0;
    void* updateOriginal = nullptr;
    void* drawOriginal = nullptr;
    std::atomic<bool> armed{false};
    // The controllers caught in their update. One is checked against its
    // vtable before its field is believed: the destructor puts a base class's
    // vtable back (TheGreatCircle.exe 0x1c616d0 stores 0x35edab0 at its end),
    // so a controller that is gone no longer passes.
    static constexpr std::size_t kControllers = 4;
    std::atomic<std::uintptr_t> controllers[kControllers]{};
    std::atomic<std::size_t> nextController{0};
    // The element whose sprite was last moved off its resting place, put back
    // once when no posed view is published.
    std::atomic<std::uintptr_t> moved{0};
    std::atomic<bool> saidDrawn{false}, saidMoved{false}, saidRest{false}, saidHidden{false};
};
LogicUi g_logic;

bool LiveController(std::uintptr_t c) { return c && g_mem.Ptr(c) == g_logic.found.controllerVtable; }

// Every register argument is handed on: the update tail-jumps to a function
// that reads rdx (TheGreatCircle.exe 0x1c62215 to 0x1c623a0, mov r15, rdx).
using LogicUpdateFn = void(__fastcall*)(void*, void*, void*, void*);
void __fastcall LogicUpdateDetour(void* controller, void* a2, void* a3, void* a4) {
    reinterpret_cast<LogicUpdateFn>(g_logic.updateOriginal)(controller, a2, a3, a4);
    const auto c = reinterpret_cast<std::uintptr_t>(controller);
    for (const auto& held : g_logic.controllers)
        if (held.load(std::memory_order_relaxed) == c) return;
    // A free place, or one whose controller is gone; else the oldest.
    for (auto& held : g_logic.controllers) {
        std::uintptr_t was = held.load(std::memory_order_relaxed);
        if (!LiveController(was) && held.compare_exchange_strong(was, c, std::memory_order_relaxed)) return;
    }
    g_logic.controllers[g_logic.nextController.fetch_add(1, std::memory_order_relaxed) % LogicUi::kControllers].store(
        c, std::memory_order_relaxed);
}

bool IsLogicCrosshair(std::uintptr_t element) {
    for (const auto& held : g_logic.controllers) {
        const std::uintptr_t c = held.load(std::memory_order_relaxed);
        if (LiveController(c) && g_mem.Ptr(c + static_cast<std::uintptr_t>(g_logic.shape.elementAt)) == element) return true;
    }
    return false;
}

using SetPositionFn = void(__fastcall*)(void*, float, float);
using LogicDrawFn = void(__fastcall*)(void*, void*);

// Drawn with its visible flag cleared and put straight back. No C++ objects
// here: __finally cannot share a function with unwinding.
void DrawHidden(LogicDrawFn original, void* object, void* context, std::uint8_t* visible) {
    const std::uint8_t was = *visible;
    *visible = 0;
    __try {
        original(object, context);
    } __finally {
        *visible = was;
    }
}

void __fastcall LogicDrawDetour(void* object, void* context) {
    const auto original = reinterpret_cast<LogicDrawFn>(g_logic.drawOriginal);
    const auto element = reinterpret_cast<std::uintptr_t>(object);
    if (!g_logic.armed.load(std::memory_order_acquire) || !IsLogicCrosshair(element)) return original(object, context);
    if (!g_logic.saidDrawn.exchange(true)) log::Line("hud: the crosshair element is drawn");
    const std::uintptr_t sprite = g_mem.Ptr(element + static_cast<std::uintptr_t>(g_logic.shape.spriteAt));
    float rest[2] = {};
    const bool rests = sprite && g_mem.Read(element + static_cast<std::uintptr_t>(g_logic.layoutAt), rest, sizeof rest) &&
                       std::isfinite(rest[0]) && std::isfinite(rest[1]) && rest[0] > 0 && rest[1] > 0;
    if (!rests) {
        if (!g_logic.saidRest.exchange(true))
            log::Line("hud: the crosshair element has %s, so it is drawn where the game puts it",
                      sprite ? "no resting place that reads inside the canvas" : "no sprite");
        return original(object, context);
    }
    FrameView v;
    const AimPlace aim = AimNow(v);
    const auto setPosition = reinterpret_cast<SetPositionFn>(g_logic.found.setPosition);
    // The aim belongs to a frame drawn with the player's view (NoteNoView leaves no
    // FOV) and the canvas has a known place for it.
    bool place = GetTickCount64() - aim.at <= kAimStaleMs && v.fovX > 0 && v.fovY > 0;
    float dx = 0, dy = 0;
    if (place) {
        // NoteView runs for every frame drawn with a view, posed or held, so
        // this is checked again while it holds the pose. The hold is renewed
        // only while the crosshair is drawn, and lets go kLogicHeldMs after.
        double screenW = 0, screenH = 0;
        ::uht::screen::GameWindowSize(screenW, screenH);
        const std::string why = CentredHudShift(aim.x, aim.y, rest[0] * 2, rest[1] * 2, false, PictureShape(v), screenW, screenH, dx, dy);
        if (!why.empty()) {
            constexpr std::uint64_t kLogicHeldMs = 1000;
            hold::HoldBriefly("crosshair", "the logic UI crosshair has no known place: " + why, kLogicHeldMs);
            place = false;
        }
    }
    if (place && !aim.shown && !SameView(v.cleanEye, v.cleanAxis, v.drawnEye, v.drawnAxis)) {
        // The shot lands off the drawn view, so no place on the canvas is on
        // it.
        if (!g_logic.saidHidden.exchange(true)) log::Line("hud: the crosshair is hidden while the aim is off the drawn view");
        return DrawHidden(original, object, context, reinterpret_cast<std::uint8_t*>(element + static_cast<std::uintptr_t>(g_logic.shape.visibleAt)));
    }
    if (place && aim.shown) {
        // Placed before the draw, which is what hands the position on.
        setPosition(reinterpret_cast<void*>(sprite), rest[0] + dx, rest[1] + dy);
        g_logic.moved.store(element, std::memory_order_relaxed);
        const bool off = std::fabs(dx) > 0.004f * rest[0] || std::fabs(dy) > 0.004f * rest[1];
        if (off && !g_logic.saidMoved.exchange(true))
            log::Line("hud: the crosshair, resting at (%.1f, %.1f) of a %.0fx%.0f canvas, drawn moved by (%.1f, %.1f)", rest[0], rest[1],
                      rest[0] * 2, rest[1] * 2, dx, dy);
    } else if (g_logic.moved.load(std::memory_order_relaxed) == element) {
        setPosition(reinterpret_cast<void*>(sprite), rest[0], rest[1]);
        g_logic.moved.store(0, std::memory_order_relaxed);
    }
    original(object, context);
}

// The logic UI's world markers (hud::InstallLogicUiMarkers).
constexpr std::size_t kMaxRenderView = 0x1000;
struct LogicMarkers {
    LogicUiMarkers found;
    std::size_t viewSize = 0;
    void* original = nullptr;
    std::atomic<bool> armed{false};
    std::atomic<bool> saidCarried{false}, saidDrawn{false};
    // The fitted view's layout (NoteViewLayout), under layoutLock.
    std::mutex layoutLock;
    std::array<std::int32_t, kMaxOrigins> origins{};
    std::size_t originCount = 0;
    std::int32_t axis = -1;
};
LogicMarkers g_markers;
alignas(16) thread_local std::uint8_t t_markerView[kMaxRenderView];

using MarkerProjectFn = std::uint64_t(__fastcall*)(void*, const void*);
std::uint64_t __fastcall MarkerProjectDetour(void* element, const void* view) {
    const auto original = reinterpret_cast<MarkerProjectFn>(g_markers.original);
    if (!g_markers.armed.load(std::memory_order_acquire) || !view) return original(element, view);
    FrameView v;
    const AimPlace aim = AimNow(v);
    std::array<std::int32_t, kMaxOrigins> origins;
    std::size_t originCount;
    std::int32_t axisAt;
    {
        std::lock_guard<std::mutex> lock(g_markers.layoutLock);
        origins = g_markers.origins, originCount = g_markers.originCount, axisAt = g_markers.axis;
    }
    if (axisAt < 0 || GetTickCount64() - aim.at > kAimStaleMs || SameView(v.cleanEye, v.cleanAxis, v.drawnEye, v.drawnAxis))
        return original(element, view);
    if (!g_mem.Read(reinterpret_cast<std::uintptr_t>(view), t_markerView, g_markers.viewSize)) return original(element, view);
    Vec3 eye;
    Mat3 axis;
    std::memcpy(&eye, t_markerView + origins[originCount - 1], sizeof eye);
    std::memcpy(&axis, t_markerView + axisAt, sizeof axis);
    if (!idt::Finite(eye) || !idt::Orthonormal(axis)) return original(element, view);
    // A view the pose is already on is the drawn one.
    if (SameView(eye, axis, v.drawnEye, v.drawnAxis)) {
        if (!g_markers.saidDrawn.exchange(true)) log::Line("hud: a world marker is projected through the drawn view already, so it is left as it is");
        return original(element, view);
    }
    CarryPose(v, eye, axis);
    for (std::size_t i = 0; i < originCount; ++i) std::memcpy(t_markerView + origins[i], &eye, sizeof eye);
    std::memcpy(t_markerView + axisAt, &axis, sizeof axis);
    if (!g_markers.saidCarried.exchange(true)) log::Line("hud: a world marker is projected through the view carried by the head pose");
    return original(element, t_markerView);
}

}  // namespace

void hud::InstallLogicUi(const Discovery& d, const LogicUiShape& shape, const LogicUiCrosshair& found, std::int32_t layoutAt, double distanceCm,
                         double cmPerUnit) {
    SetAim(d, distanceCm, cmPerUnit);
    g_logic.shape = shape;
    g_logic.found = found;
    g_logic.layoutAt = layoutAt;
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(found.update), reinterpret_cast<void*>(&LogicUpdateDetour), &g_logic.updateOriginal,
                                            (shape.controller + "'s update").c_str());
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(found.draw), reinterpret_cast<void*>(&LogicDrawDetour), &g_logic.drawOriginal, (shape.element + "'s draw").c_str());
    g_logic.armed.store(true, std::memory_order_release);
    ArmAim();
    log::Line("hud: the crosshair element a %s holds is drawn on the clean aim %.0f m out", shape.controller.c_str(), distanceCm / 100.0);
}

void hud::InstallLogicUiMarkers(const LogicUiMarkers& found, std::int32_t viewSize) {
    if (viewSize <= 0 || static_cast<std::size_t>(viewSize) > kMaxRenderView)
        throw std::runtime_error("renderView_t is " + std::to_string(viewSize) + " bytes, which the world marker hook does not copy");
    g_markers.found = found;
    g_markers.viewSize = static_cast<std::size_t>(viewSize);
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(found.project), reinterpret_cast<void*>(&MarkerProjectDetour), &g_markers.original,
                                            "the world markers' projection");
}

void hud::NoteViewLayout(const std::vector<std::int32_t>& origins, std::int32_t axis) {
    {
        std::lock_guard<std::mutex> lock(g_markers.layoutLock);
        if (!g_markers.original) return;
        bool inside = !origins.empty() && axis >= 0 && static_cast<std::size_t>(axis) + sizeof(Mat3) <= g_markers.viewSize;
        for (std::int32_t o : origins) inside = inside && o >= 0 && static_cast<std::size_t>(o) + sizeof(Vec3) <= g_markers.viewSize;
        if (!inside) {
            log::Line("hud: the fitted view's eye or axis lies past the 0x%zx bytes of renderView_t, so the world markers are left where the game draws them",
                      g_markers.viewSize);
            return;
        }
        std::copy(origins.begin(), origins.end(), g_markers.origins.begin());
        g_markers.originCount = origins.size();
        g_markers.axis = axis;
    }
    g_markers.armed.store(true, std::memory_order_release);
    log::Line("hud: the world markers' projection is armed with the fitted view's eye and axis");
}

}  // namespace uht::idtech::world
