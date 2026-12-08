// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// [reticle] window: an Unreal Engine 1 Extension window (Deus Ex's
// DeusExHUD.cross), centred in its parent through the window's own
// ConfigureChild. Deus Ex's HUD lays its children out again, the crosshair
// centred, between frames; each such placing of the crosshair is moved onto
// the aim too.

#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "reticle_kinds.h"
#include "session.h"

namespace uht::ue2::reticle::window {
namespace {

namespace log = cameraunlock::logging;

using ConfigureChild = void(__fastcall*)(std::uintptr_t window, void* edx, float x, float y, float width, float height);

// How far the game's own placing must be from the aim to be logged as moved (pixels).
constexpr float kRedirectLogged = 0.05f;

// The crosshair window's class and the Window fields read from it.
struct Fields {
    std::uintptr_t cls = 0;
    std::optional<Property> x, y, width, height, parent;
};

struct State {
    void* configureChild = nullptr;
    Fields fields;
    std::string why;
    // The parent the crosshair was last placed in, and its size.
    std::uintptr_t parent = 0;
    float parentW = 0, parentH = 0;
    bool redirectLogged = false;
    // The last posed frame's views, for OnConfigureChild.
    bool live = false;
    PosedView view;
    std::int32_t holderOffset = 0;  // the parent's property that holds the window
};
State g;

void Learn(std::uintptr_t window) {
    const Reflection& r = session::Refl();
    const std::uintptr_t cls = r.Class(window);
    if (cls == g.fields.cls) return;
    Fields w;
    w.cls = cls;
    const std::string name = r.ClassName(window);
    const auto field = [&](const char* f) {
        std::optional<Property> p = r.FindProperty(cls, f);
        if (!p) throw std::runtime_error("[reticle] " + name + " has no " + f + ", so it is not an XWindow");
        return p;
    };
    w.x = field("x");
    w.y = field("y");
    w.width = field("width");
    w.height = field("height");
    w.parent = field("winParent");
    g.fields = w;
    log::Line("reticle: %s is a %s", session::GameProfile().reticle->window->text.c_str(), name.c_str());
}

// Where the crosshair window's corner goes in its parent for the window to be
// centred on where the clean aim lands in the drawn view.
bool AimedCorner(std::uintptr_t parent, float width, float height, float& x, float& y, float& onX, float& onY) {
    const Fields& w = g.fields;
    const float screenW = Or0<float>(parent + w.width->offset), screenH = Or0<float>(parent + w.height->offset);
    if (!(screenW > 0 && screenH > 0)) return false;
    const std::optional<ScreenPoint> on = AimOnScreen(g.view, AimReach(), screenW / screenH);
    if (!on) return false;
    // The half pixel DeusExHUD.ConfigurationChanged adds, so a level head
    // leaves the crosshair where the game puts it (312.5, 232.5 in 640 by 480).
    x = static_cast<float>(on->x * screenW - width * 0.5 + 0.5);
    y = static_cast<float>(on->y * screenH - height * 0.5 + 0.5);
    onX = static_cast<float>(on->x);
    onY = static_cast<float>(on->y);
    return true;
}

// The window is checked against its parent, not against the frame's pawn,
// which a save loaded since may have freed.
void __fastcall OnConfigureChild(std::uintptr_t window, void* edx, float x, float y, float width, float height) {
    if (!session::Failed() && g.live && session::Refl().Class(window) == g.fields.cls) {
        const std::uintptr_t parent = Ptr(window + g.fields.parent->offset);
        float onX, onY;
        const float askedX = x, askedY = y;
        if (parent && Ptr(parent + g.holderOffset) == window && AimedCorner(parent, width, height, x, y, onX, onY) && !g.redirectLogged &&
            (std::abs(askedX - x) > kRedirectLogged || std::abs(askedY - y) > kRedirectLogged)) {
            g.redirectLogged = true;
            log::Line("reticle: the game placed the crosshair at %.1f, %.1f; moved to %.1f, %.1f", askedX, askedY, x, y);
        }
    }
    reinterpret_cast<ConfigureChild>(g.configureChild)(window, edx, x, y, width, height);
}

void PlaceIn(std::uintptr_t window, std::uintptr_t parent) {
    const Reflection& r = session::Refl();
    const Fields& w = g.fields;
    const float width = Or0<float>(window + w.width->offset), height = Or0<float>(window + w.height->offset);
    float x, y, onX, onY;
    if (!AimedCorner(parent, width, height, x, y, onX, onY)) return;
    if (x == Or0<float>(window + w.x->offset) && y == Or0<float>(window + w.y->offset)) return;
    // Called directly: the script function, run through ProcessEvent from the
    // render, left the window where it was.
    reinterpret_cast<ConfigureChild>(g.configureChild)(window, nullptr, x, y, width, height);
    const float placedX = Or0<float>(window + w.x->offset), placedY = Or0<float>(window + w.y->offset);
    if (placedX != x || placedY != y)
        throw std::runtime_error("[reticle] ConfigureChild left the crosshair at " + std::to_string(placedX) + ", " + std::to_string(placedY) + ", not " +
                                 std::to_string(x) + ", " + std::to_string(y));
    const float screenW = Or0<float>(parent + w.width->offset), screenH = Or0<float>(parent + w.height->offset);
    if (parent != g.parent || screenW != g.parentW || screenH != g.parentH) {
        g.parent = parent;
        g.parentW = screenW;
        g.parentH = screenH;
        log::Line("reticle: crosshair moved to (%.3f, %.3f) of %s (%s), %.1f, %.1f in its %.0f by %.0f", onX, onY, r.PathName(parent).c_str(),
                  r.ClassName(parent).c_str(), x, y, screenW, screenH);
    }
}

}  // namespace

void Install(std::uintptr_t configureChild) {
    cameraunlock::hooks::InstallHookOrThrow(configureChild, &OnConfigureChild, &g.configureChild, "XWindow::ConfigureChild");
    log::Line("reticle: %s is moved onto the clean aim each time XWindow::ConfigureChild at 0x%x places it",
              session::GameProfile().reticle->window->text.c_str(), static_cast<unsigned>(configureChild));
}

void Rest() { g.live = false; }

void Place(const PosedView& view) {
    const Reflection& r = session::Refl();
    const Path& path = *session::GameProfile().reticle->window;
    std::string why;
    const std::uintptr_t window = session::ReadObject(path, "[reticle]", why);
    if (why != g.why) {
        g.why = why;
        log::Line("reticle: %s", why.empty() ? "the crosshair window is back" : ("no crosshair window: " + why).c_str());
    }
    if (!window) return;
    Learn(window);
    const std::uintptr_t parent = Ptr(window + g.fields.parent->offset);
    if (!parent) return;
    const std::string& last = path.segments.back().names[0];
    const std::optional<Property> held = r.FindProperty(r.Class(parent), last);
    if (!held || Ptr(parent + held->offset) != window)
        throw std::runtime_error("[reticle] " + path.text + " is not held by its parent window " + r.ClassName(parent) + " as " + last);
    g.view = view;
    g.holderOffset = held->offset;
    g.live = true;
    PlaceIn(window, parent);
}

}  // namespace uht::ue2::reticle::window
