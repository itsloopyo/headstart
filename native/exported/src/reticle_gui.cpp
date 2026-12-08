// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>

#include <cameraunlock/logging/file_log.h>

#include "hooks.h"
#include "reticle_parts.h"
#include "view_hook.h"

namespace uht::exported::reticle {
namespace detail {
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;
using namespace types;

// The shapes of the GUI element's calls, `this` first.
struct Shapes {
    std::size_t layout = 0, parent = 0, setF = 0, getF = 0, screenToLocal = 0;
};
Shapes g_shapes;

// --- A GUI element by path --------------------------------------------------------
// Placed on the [view] hook's thread alone, after each of its calls.

// Far enough off any screen in a parent's units to stand for hidden.
constexpr float kOffScreen = 100000.0f;
// How far an offset may drift from the one last written before it counts as
// the game having placed the element itself.
constexpr float kOffsetTolerance = 0.01f;

struct Gui {
    std::uintptr_t element = 0;
    float baseX = 0, baseY = 0, appliedX = 0, appliedY = 0;
    bool keepsOffsets = false, failed = false;
    // A failed element is tried again (TryAgain); a try that gets through a call lets the pose go.
    bool retrying = false;
    TryAgain again;
};
Gui g_gui;

std::uintptr_t PointerCall(const Symbol& fn, std::size_t shape, std::uintptr_t obj) {
    std::uint64_t a[hooks::kArgs] = {obj};
    const auto r = hooks::CallOn(fn.address, shape, a);
    return r ? static_cast<std::uintptr_t>(*r) : 0;
}

std::optional<float> GetOffset(const Symbol& fn, std::uintptr_t layout) {
    std::uint64_t a[hooks::kArgs] = {layout};
    const auto r = hooks::CallOn(fn.address, g_shapes.getF, a);
    if (!r) return std::nullopt;
    return FloatOf(*r);
}

bool SetOffset(const Symbol& fn, std::uintptr_t layout, float v) {
    std::uint64_t a[hooks::kArgs] = {layout, BitsOf(v, 0)};
    return hooks::CallOn(fn.address, g_shapes.setF, a).has_value();
}

// Stops placing the element until it is tried again. `layout` is the current
// element's, read this call, which is put back where the game had it; without
// one, nothing can be written.
void GiveUpGui(const char* what, std::uintptr_t layout) {
    g_gui.failed = true;
    g_gui.again.GaveUp(GetTickCount64());
    g_gui.retrying = false;
    const char* left = "the crosshair stays where the game puts it";
    if (layout) {
        if (!SetOffset(g.reticle->setX, layout, g_gui.baseX) || !SetOffset(g.reticle->setY, layout, g_gui.baseY))
            left = "putting the crosshair back failed too, so it may stay where it was last moved";
    } else if (g_gui.appliedX != 0 || g_gui.appliedY != 0) {
        left = "the crosshair stays where it was last moved";
    }
    log::Line("reticle: GUI element %p: %s failed; %s, and it is tried again in %llu s", reinterpret_cast<void*>(g_gui.element), what, left,
              static_cast<unsigned long long>(g_gui.again.waitMs / 1000));
    NoteGuiFailed(std::string("a call on the crosshair's GUI element failed: ") + what);
}

// A screen pixel in `element`'s own units.
bool ScreenToLocal(std::uintptr_t element, double x, double y, float& lx, float& ly) {
    const float screen[2] = {static_cast<float>(x), static_cast<float>(y)};
    float local[4] = {};
    std::uint64_t a[hooks::kArgs] = {element, reinterpret_cast<std::uint64_t>(screen), reinterpret_cast<std::uint64_t>(local)};
    const auto r = hooks::CallOn(g.reticle->screenToLocal.address, g_shapes.screenToLocal, a);
    if (!r || (*r & 0xFF) == 0) return false;
    lx = local[0];
    ly = local[1];
    return true;
}

}  // namespace

int InstallGui(const BoundReticle& reticle, int firstSlot) {
    g_shapes.layout = hooks::ShapeOf({kThis}, kPtr, reticle.layout.undecorated);
    g_shapes.parent = hooks::ShapeOf({kThis}, kPtr, reticle.parent.undecorated);
    g_shapes.setF = hooks::ShapeOf({kThis, kF32}, kVoid, reticle.setX.undecorated);
    g_shapes.getF = hooks::ShapeOf({kThis}, kF32, reticle.getX.undecorated);
    g_shapes.screenToLocal = hooks::ShapeOf({kThis, kPtr, kPtr}, kBool, reticle.screenToLocal.undecorated);
    log::Line("reticle: the GUI element %s is placed on the aim after each [view] hook call", reticle.spec.gui->text.c_str());
    return firstSlot;
}

}  // namespace detail

void PlaceGui(const Runtime& rt, const std::optional<view::Drawn>& drawn, bool cast, const std::optional<Vec3>& hit) {
    using namespace detail;
    if (g_gui.failed) {
        if (!g_gui.again.Due(GetTickCount64())) return;
        g_gui.failed = false;
        g_gui.retrying = true;
        g_gui.again.Trying(GetTickCount64());
    }
    const BoundReticle& r = *g.reticle;
    const std::optional<std::uintptr_t> element = r.gui->Address(rt);
    // No HUD this call: the element keeps its offsets and its base, as the
    // same element may come back.
    if (!element) return;
    const std::uintptr_t layout = PointerCall(r.layout, g_shapes.layout, *element);
    if (!layout) return GiveUpGui("reading its layout", 0);
    const std::optional<float> curX = GetOffset(r.getX, layout), curY = GetOffset(r.getY, layout);
    if (!curX || !curY) return GiveUpGui("reading its offsets", *element == g_gui.element ? layout : 0);
    if (g_gui.retrying) {
        g_gui.retrying = false;
        NoteGuiFailed({});
    }
    if (*element != g_gui.element) {
        g_gui.element = *element;
        g_gui.baseX = *curX;
        g_gui.baseY = *curY;
        g_gui.appliedX = g_gui.appliedY = 0;
        log::Line("reticle: GUI element %p found, its offsets (%.1f, %.1f)", reinterpret_cast<void*>(*element), *curX, *curY);
    } else if (std::fabs(*curX - (g_gui.baseX + g_gui.appliedX)) > kOffsetTolerance ||
               std::fabs(*curY - (g_gui.baseY + g_gui.appliedY)) > kOffsetTolerance) {
        g_gui.baseX = *curX;
        g_gui.baseY = *curY;
        g_gui.appliedX = g_gui.appliedY = 0;
    }

    float offX = 0, offY = 0;
    double width = 0, height = 0;
    const bool screen = Screen(rt, width, height);
    if (drawn && drawn->fov > 0 && screen) {
        std::optional<Offset> at;
        if (cast) {
            const cu::FVector f = frame::LookOf(drawn->cleanRotation);
            const Vec3 aim = hit ? *hit
                                 : Vec3{drawn->cleanLocation.x + f.X * kInfinityCm, drawn->cleanLocation.y + f.Y * kInfinityCm,
                                        drawn->cleanLocation.z + f.Z * kInfinityCm};
            at = Project(aim, drawn->location, drawn->rotation, drawn->fov, drawn->verticalFov, width, height);
            if (at && !g.loggedMove) {
                g.loggedMove = true;
                log::Line("reticle: first crosshair moved by (%.1f, %.1f) px on a %.0f x %.0f screen, the aim %s", at->x, at->y, width,
                          height, hit ? "on what the clean aim hits" : "with no hit from the cast, taken at infinity");
            }
        } else {
            at = CleanAim(*drawn, rt, width, height);
        }
        if (!at) {
            offX = kOffScreen;
        } else {
            const std::uintptr_t parent = PointerCall(r.parent, g_shapes.parent, *element);
            if (!parent) return GiveUpGui("finding its parent", layout);
            const Offset px = WindowPixel(*at, width, height);
            float cx = 0, cy = 0, tx = 0, ty = 0;
            if (!ScreenToLocal(parent, width * 0.5, height * 0.5, cx, cy) || !ScreenToLocal(parent, px.x, px.y, tx, ty))
                return GiveUpGui("turning a screen pixel into its parent's units", layout);
            offX = tx - cx;
            offY = ty - cy;
        }
    }
    if (offX != g_gui.appliedX || offY != g_gui.appliedY) {
        if (!SetOffset(r.setX, layout, g_gui.baseX + offX) || !SetOffset(r.setY, layout, g_gui.baseY + offY))
            return GiveUpGui("setting its offsets", layout);
        g_gui.appliedX = offX;
        g_gui.appliedY = offY;
        // A game that rounds or clamps what is set would read as moving the
        // element itself every call, and each offset would land on the last.
        if (!g_gui.keepsOffsets && offX != kOffScreen) {
            const std::optional<float> x = GetOffset(r.getX, layout), y = GetOffset(r.getY, layout);
            if (!x || !y || std::fabs(*x - (g_gui.baseX + offX)) > kOffsetTolerance ||
                std::fabs(*y - (g_gui.baseY + offY)) > kOffsetTolerance)
                return GiveUpGui("reading back the offsets it was set to", layout);
            g_gui.keepsOffsets = true;
        }
    }
}

}  // namespace uht::exported::reticle
