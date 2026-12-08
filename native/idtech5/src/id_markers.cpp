// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// World markers under a tracked view: idView's matrix rebuilt from the tracked
// eye (Wolfenstein), or the marker functions' own projections given the
// tracked view (Void). id_hud.h says why.

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>

#include "id_frame.h"
#include "id_hook.h"
#include "id_hud.h"
#include "id_hud_common.h"

namespace uht::idt::hud {
namespace {

namespace log = ::cameraunlock::logging;
// The rebuild returns nothing in Wolfenstein; in Dishonored 2 it hands back
// the matrix and may take more than the view, so registers and the result
// are passed through whole.
using MatrixFn = std::uintptr_t(__fastcall*)(void*, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using ProjectFn = std::uintptr_t(__fastcall*)(void*, const float*, float*);
using OriginAxisFn = std::uintptr_t(__fastcall*)(void*, float*, float*);

constexpr LONGLONG kLogEveryMs = 5000;
constexpr unsigned kLinesLogged = 8;

struct Markers {
    const Discovery* d = nullptr;
    view::PoseApplier* applier = nullptr;
    double cmPerUnit = 0;
};
std::unique_ptr<Markers> g_markers;
std::atomic<MatrixFn> g_matrix{nullptr};

struct Projection {
    view::PoseApplier* applier = nullptr;
    double cmPerUnit = 0;
    std::vector<std::uintptr_t> markerReturns;
};
std::unique_ptr<Projection> g_projection;
std::atomic<ProjectFn> g_worldToScreen{nullptr};
std::atomic<ProjectFn> g_screenToWorld{nullptr};
std::atomic<OriginAxisFn> g_originAxis{nullptr};

struct Swap {
    std::uintptr_t view = 0;
    Vec3 origin;
    Mat3 axis;
};
thread_local Swap t_swap;

void SwapIn(void* idView) {
    t_swap.view = 0;
    const Markers& m = *g_markers;
    const Layout& l = m.d->layout;
    const std::uintptr_t rv = reinterpret_cast<std::uintptr_t>(idView) + static_cast<std::uintptr_t>(l.viewGameview);
    auto* origin = reinterpret_cast<Vec3*>(rv + static_cast<std::uintptr_t>(l.vieworg));
    auto* axis = reinterpret_cast<Mat3*>(rv + static_cast<std::uintptr_t>(l.viewaxis));
    if (!Finite(*origin) || !Orthonormal(*axis)) return;
    Vec3 newOrigin;
    Mat3 newAxis;
    if (!Track(*m.applier, m.cmPerUnit, *origin, *axis, newOrigin, newAxis)) return;
    t_swap = {rv, *origin, *axis};
    *origin = newOrigin;
    *axis = newAxis;
    static LONGLONG logged = 0;
    static log::LogLimit limit(kLinesLogged);
    if (!limit.Spent() && EveryMs(logged, kLogEveryMs))
        if (const char* end = limit.Take())
            log::Line("markers: idView's matrix rebuilt from the tracked eye (%.1f %.1f %.1f); the game's is (%.1f %.1f %.1f)%s",
                      newOrigin.x, newOrigin.y, newOrigin.z, t_swap.origin.x, t_swap.origin.y, t_swap.origin.z, end);
}

void SwapOut() {
    if (!t_swap.view) return;
    const Layout& l = g_markers->d->layout;
    *reinterpret_cast<Vec3*>(t_swap.view + static_cast<std::uintptr_t>(l.vieworg)) = t_swap.origin;
    *reinterpret_cast<Mat3*>(t_swap.view + static_cast<std::uintptr_t>(l.viewaxis)) = t_swap.axis;
    t_swap.view = 0;
}

// The rebuild reads the game's view and caches the matrix for the frame; the
// view goes back as soon as it returns, so nothing else reads the tracked one.
std::uintptr_t __fastcall Matrix(void* idView, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) {
    const MatrixFn original = g_matrix.load(std::memory_order_acquire);
    if (!idView) return original(idView, a, b, c);
    SwapIn(idView);
    __try {
        return original(idView, a, b, c);
    } __finally {
        SwapOut();
    }
}

bool FromMarker(void* returnAddress) {
    const std::vector<std::uintptr_t>& r = g_projection->markerReturns;
    return std::binary_search(r.begin(), r.end(), reinterpret_cast<std::uintptr_t>(returnAddress));
}

// idView's own view and the tracked one; false when the pose moves nothing.
bool Views(void* view, Vec3& origin, Mat3& axis, Vec3& trackedOrigin, Mat3& trackedAxis) {
    g_originAxis.load(std::memory_order_acquire)(view, &origin.x, axis.m);
    return Finite(origin) && Orthonormal(axis) &&
           Track(*g_projection->applier, g_projection->cmPerUnit, origin, axis, trackedOrigin, trackedAxis);
}

// Every caller is a marker function. The matrix is the game's view's, so it
// is handed the point that sits in that view where this one sits in the
// tracked view.
std::uintptr_t __fastcall MarkerWorldToScreen(void* view, const float* in, float* out) {
    const ProjectFn original = g_worldToScreen.load(std::memory_order_acquire);
    Vec3 origin, trackedOrigin;
    Mat3 axis, trackedAxis;
    if (!Views(view, origin, axis, trackedOrigin, trackedAxis)) return original(view, in, out);
    const Vec3 point = Rebase({in[0], in[1], in[2]}, trackedOrigin, trackedAxis, origin, axis);
    const std::uintptr_t result = original(view, &point.x, out);
    // The game's own placement is projected only for the line.
    static LONGLONG logged = 0;
    static log::LogLimit limit(kLinesLogged);
    if (!limit.Spent() && EveryMs(logged, kLogEveryMs))
        if (const char* end = limit.Take()) {
            float game[3] = {};
            original(view, in, game);
            log::Line("markers: (%.2f %.2f %.2f) drawn at (%.0f %.0f) for the tracked view; the game's view puts it at (%.0f %.0f)%s",
                      in[0], in[1], in[2], out[0], out[1], game[0], game[1], end);
        }
    return result;
}

// The pixels it is given are the tracked view's, so the point the game's view
// finds there goes back to where it sits for the tracked one. False (al 0)
// when the matrix would not invert, and then there is no point.
std::uintptr_t __fastcall MarkerScreenToWorld(void* view, const float* in, float* out) {
    const std::uintptr_t result = g_screenToWorld.load(std::memory_order_acquire)(view, in, out);
    Vec3 origin, trackedOrigin;
    Mat3 axis, trackedAxis;
    if (!(result & 0xFF) || !FromMarker(_ReturnAddress()) || !Views(view, origin, axis, trackedOrigin, trackedAxis)) return result;
    const Vec3 point = Rebase({out[0], out[1], out[2]}, origin, axis, trackedOrigin, trackedAxis);
    out[0] = point.x;
    out[1] = point.y;
    out[2] = point.z;
    return result;
}

// A marker clamped to the screen, and turned when behind the eye, is measured
// from the view it is drawn in.
std::uintptr_t __fastcall MarkerOriginAxis(void* view, float* origin, float* axis) {
    const std::uintptr_t result = g_originAxis.load(std::memory_order_acquire)(view, origin, axis);
    if (!FromMarker(_ReturnAddress())) return result;
    const Vec3 o{origin[0], origin[1], origin[2]};
    Mat3 a;
    std::copy(axis, axis + 9, a.m);
    Vec3 trackedOrigin;
    Mat3 trackedAxis;
    if (!Finite(o) || !Orthonormal(a) || !Track(*g_projection->applier, g_projection->cmPerUnit, o, a, trackedOrigin, trackedAxis))
        return result;
    origin[0] = trackedOrigin.x;
    origin[1] = trackedOrigin.y;
    origin[2] = trackedOrigin.z;
    std::copy(trackedAxis.m, trackedAxis.m + 9, axis);
    return result;
}

}  // namespace

void InstallMarkerProjection(const Discovery& d, view::PoseApplier& applier, double cmPerUnit) {
    g_projection = std::make_unique<Projection>(Projection{&applier, cmPerUnit, d.markers.markerReturns});
    // The accessor first: the world-to-screen reads the game's view through its original.
    HookFunction(d.markers.originAxis, reinterpret_cast<void*>(&MarkerOriginAxis), g_originAxis, "idView's origin/axis accessor");
    HookFunction(d.markers.screenToWorld, reinterpret_cast<void*>(&MarkerScreenToWorld), g_screenToWorld, "the marker screen-to-world");
    HookFunction(d.markers.worldToScreen, reinterpret_cast<void*>(&MarkerWorldToScreen), g_worldToScreen, "the marker world-to-screen");
}

void InstallMarkers(const Discovery& d, view::PoseApplier& applier, double cmPerUnit) {
    g_markers = std::make_unique<Markers>(Markers{&d, &applier, cmPerUnit});
    HookFunction(d.viewMatrixUpdate, reinterpret_cast<void*>(&Matrix), g_matrix, "idView's matrix rebuild");
}

}  // namespace uht::idt::hud
