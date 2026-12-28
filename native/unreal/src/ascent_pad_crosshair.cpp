// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_pad_crosshair.h"

#include <Windows.h>

#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>

namespace uht::ascent::pad_crosshair {
namespace {

namespace log = ::cameraunlock::logging;

constexpr const char* kCrosshairClass = "WB_Crosshair_Gamepad_C";
// One per local player.
constexpr std::size_t kMostCrosshairs = 4;
// The least time between two looks for a crosshair the game has built: with
// none found, and with one, for the one the game replaces it with.
constexpr std::uint64_t kFindMs = 250;
constexpr std::uint64_t kFindAgainMs = 1000;
// A widget list longer than this was not read from the engine.
constexpr std::int32_t kMostWidgets = 65536;

struct Vec2f {
    float x = 0, y = 0;
};

// TArray<UUserWidget*> as WidgetBlueprintLibrary:GetAllWidgetsOfClass fills
// it. The engine empties the array it is handed before filling it, which frees
// the last call's allocation with the allocator that made it, so one list is
// kept from each call to the next and nothing is freed here.
struct WidgetList {
    std::uintptr_t data = 0;
    std::int32_t num = 0, max = 0;
};

struct Crosshair {
    std::uintptr_t widget = 0;
    std::int32_t index = -1;
    std::uintptr_t owner = 0;  // the player controller the game built it for
    Vec2f translation{};       // what it was last given
};

const ue::Discovery* g_d = nullptr;
std::uintptr_t g_userWidgetClass = 0, g_widgetLibrary = 0, g_slateLibrary = 0, g_layoutLibrary = 0;
cu::ScriptFunction g_allWidgets, g_owningPlayer, g_isVisible, g_cachedGeometry, g_localSize, g_localToViewport,
    g_viewportSize, g_viewportScale, g_setTranslation;
std::size_t g_geometrySize = 0;
WidgetList g_found;
std::array<Crosshair, kMostCrosshairs> g_crosshairs{};
std::size_t g_count = 0;
std::uint64_t g_foundAt = 0;
bool g_unreadable = false;

// Whether each widget class seen is the pad crosshair's, by its address and the
// slot it had: a class unloaded with its level can leave another at its address.
struct ClassSeen {
    std::int32_t index = -1;
    bool crosshair = false;
};
std::unordered_map<std::uintptr_t, ClassSeen> g_classes;

bool Live(const Crosshair& c) { return cu::Live(g_d->objects, c.widget, c.index); }

bool IsCrosshairClass(std::uintptr_t cls) {
    const cu::Objects& o = g_d->objects;
    ClassSeen& seen = g_classes[cls];
    if (seen.index < 0 || !cu::Live(o, cls, seen.index)) {
        seen.index = o.mem->Or0<std::int32_t>(cls + cu::kUObjectIndex);
        seen.crosshair = o.Name(cls) == kCrosshairClass;
    }
    return seen.crosshair;
}

void Find(std::uintptr_t controller) {
    cu::ScriptFunction::Frame f(g_allWidgets);
    f.Set("WorldContextObject", controller);
    f.Set("FoundWidgets", g_found);
    f.Set("WidgetClass", g_userWidgetClass);
    // Not top level only: since the game's 2026-11-19 update the crosshairs sit
    // in WB_FloatingWidgetManager's canvas, not in the viewport themselves.
    f.Set("TopLevelOnly", static_cast<std::uint8_t>(0));
    f.Call(g_widgetLibrary);
    g_found = f.Get<WidgetList>("FoundWidgets");
    if (g_found.num < 0 || g_found.num > kMostWidgets) {
        // Not handed to the engine again: it would free what is not its allocation.
        log::Line("pad crosshair: the engine's widget list says it holds %d, so no pad crosshair is moved", g_found.num);
        g_unreadable = true;
        g_count = 0;
        return;
    }
    std::array<Crosshair, kMostCrosshairs> found{};
    std::size_t count = 0;
    const cu::Objects& o = g_d->objects;
    for (std::int32_t i = 0; i < g_found.num && count < kMostCrosshairs; ++i) {
        const std::uintptr_t widget = o.mem->Ptr(g_found.data + static_cast<std::uintptr_t>(i) * sizeof(std::uintptr_t));
        if (!widget || !IsCrosshairClass(o.Class(widget))) continue;
        Crosshair c{widget, o.mem->Or0<std::int32_t>(widget + cu::kUObjectIndex)};
        cu::ScriptFunction::Frame owner(g_owningPlayer);
        owner.Call(widget);
        c.owner = owner.Get<std::uintptr_t>("ReturnValue");
        bool known = false;
        for (std::size_t k = 0; k < g_count && !known; ++k)
            if (g_crosshairs[k].widget == c.widget && g_crosshairs[k].index == c.index) {
                c = g_crosshairs[k];
                known = true;
            }
        if (!known)
            log::Line("pad crosshair: found %s of %s", o.PathName(widget).c_str(), c.owner ? o.PathName(c.owner).c_str() : "no player");
        found[count++] = c;
    }
    g_crosshairs = found;
    g_count = count;
    static bool saidNone = false;
    if (count == 0 && !saidNone) {
        saidNone = true;
        log::Line("pad crosshair: a player is on a pad and none of the game's %d user widgets is a %s yet", g_found.num, kCrosshairClass);
    }
}

// The crosshairs the game has now: looked for again on a timer while a player
// is on a pad, since only a pad player is shown one.
void Look(std::uintptr_t controller, bool onPad) {
    if (g_unreadable) return;
    bool alive = g_count > 0;
    for (std::size_t i = 0; i < g_count; ++i) alive = alive && Live(g_crosshairs[i]);
    const std::uint64_t now = GetTickCount64();
    if (onPad && now - g_foundAt >= (alive ? kFindAgainMs : kFindMs)) {
        g_foundAt = now;
        Find(controller);
        return;
    }
    if (!alive) g_count = 0;
}

void Give(Crosshair& c, Vec2f translation) {
    if (translation.x == c.translation.x && translation.y == c.translation.y) return;
    cu::ScriptFunction::Frame f(g_setTranslation);
    f.Set("Translation", translation);
    f.Call(c.widget);
    c.translation = translation;
}

// Where the widget was last painted, its middle in Slate units of the
// viewport; false when it is not shown or has not been painted.
bool PaintedAt(std::uintptr_t controller, std::uintptr_t widget, Vec2f& at) {
    cu::ScriptFunction::Frame visible(g_isVisible);
    visible.Call(widget);
    if ((visible.Get<std::uint8_t>("ReturnValue") & 1u) == 0) return false;
    cu::ScriptFunction::Frame geometry(g_cachedGeometry);
    geometry.Call(widget);
    const std::uint8_t* g = geometry.Bytes("ReturnValue");
    cu::ScriptFunction::Frame size(g_localSize);
    size.SetBytes("Geometry", g, g_geometrySize);
    size.Call(g_slateLibrary);
    const Vec2f local = size.Get<Vec2f>("ReturnValue");
    if (!(local.x > 0) || !(local.y > 0)) return false;
    cu::ScriptFunction::Frame toViewport(g_localToViewport);
    toViewport.Set("WorldContextObject", controller);
    toViewport.SetBytes("Geometry", g, g_geometrySize);
    toViewport.Set("LocalCoordinate", Vec2f{local.x * 0.5f, local.y * 0.5f});
    toViewport.Call(g_slateLibrary);
    at = toViewport.Get<Vec2f>("ViewportPosition");
    return std::isfinite(at.x) && std::isfinite(at.y);
}

// The viewport's size in Slate units; false before it has one.
bool Viewport(std::uintptr_t controller, Vec2f& units) {
    cu::ScriptFunction::Frame size(g_viewportSize);
    size.Set("WorldContextObject", controller);
    size.Call(g_layoutLibrary);
    cu::ScriptFunction::Frame scale(g_viewportScale);
    scale.Set("WorldContextObject", controller);
    scale.Call(g_layoutLibrary);
    const Vec2f pixels = size.Get<Vec2f>("ReturnValue");
    const float dpi = scale.Get<float>("ReturnValue");
    if (!(pixels.x > 0) || !(pixels.y > 0) || !(dpi > 0)) return false;
    units = {pixels.x / dpi, pixels.y / dpi};
    return true;
}

const cu::Reflection* g_refl = nullptr;
bool g_ready = false;
std::uint64_t g_triedAt = 0;
std::string g_waitingFor;
// How often UMG is looked for again while it is not loaded.
constexpr std::uint64_t kTryAgainMs = 2000;

// UMG's libraries are made when the game first loads its UI, which can be
// after Headstart attaches: until then the pad crosshair waits, and first
// person and the mouse's steering go on without it. False while one is not
// loaded; throws for anything else.
bool TryReady() {
    g_triedAt = GetTickCount64();
    const ue::Discovery& discovery = *g_d;
    const cu::Reflection& refl = *g_refl;
    const char* paths[] = {
        "/Script/UMG.UserWidget",
        "/Script/UMG.Default__WidgetBlueprintLibrary",
        "/Script/UMG.Default__SlateBlueprintLibrary",
        "/Script/UMG.Default__WidgetLayoutLibrary",
    };
    const auto t = discovery.objects.FindPaths(std::vector<std::string>(std::begin(paths), std::end(paths)));
    for (std::size_t i = 0; i < t.size(); ++i)
        if (!t[i]) {
            if (g_waitingFor != paths[i]) log::Line("pad crosshair: waits for %s to load", paths[i]);
            g_waitingFor = paths[i];
            return false;
        }
    g_userWidgetClass = t[0];
    g_widgetLibrary = t[1];
    g_slateLibrary = t[2];
    g_layoutLibrary = t[3];
    const std::uintptr_t pe = discovery.processEvent;
    g_allWidgets = cu::ScriptFunction(refl, pe, "/Script/UMG.WidgetBlueprintLibrary:GetAllWidgetsOfClass");
    g_owningPlayer = cu::ScriptFunction(refl, pe, "/Script/UMG.Widget:GetOwningPlayer");
    g_isVisible = cu::ScriptFunction(refl, pe, "/Script/UMG.Widget:IsVisible");
    g_cachedGeometry = cu::ScriptFunction(refl, pe, "/Script/UMG.Widget:GetCachedGeometry");
    g_localSize = cu::ScriptFunction(refl, pe, "/Script/UMG.SlateBlueprintLibrary:GetLocalSize");
    g_localToViewport = cu::ScriptFunction(refl, pe, "/Script/UMG.SlateBlueprintLibrary:LocalToViewport");
    g_viewportSize = cu::ScriptFunction(refl, pe, "/Script/UMG.WidgetLayoutLibrary:GetViewportSize");
    g_viewportScale = cu::ScriptFunction(refl, pe, "/Script/UMG.WidgetLayoutLibrary:GetViewportScale");
    g_setTranslation = cu::ScriptFunction(refl, pe, "/Script/UMG.Widget:SetRenderTranslation");
    g_geometrySize = static_cast<std::size_t>(g_cachedGeometry.Param("ReturnValue").size);
    const std::size_t ptr = sizeof(std::uintptr_t), v2 = sizeof(Vec2f);
    g_allWidgets.Param("WorldContextObject", ptr);
    g_allWidgets.Param("FoundWidgets", sizeof(WidgetList));
    g_allWidgets.Param("WidgetClass", ptr);
    g_allWidgets.Param("TopLevelOnly", 1);
    g_owningPlayer.Param("ReturnValue", ptr);
    g_isVisible.Param("ReturnValue", 1);
    g_localSize.Param("Geometry", g_geometrySize);
    g_localSize.Param("ReturnValue", v2);
    g_localToViewport.Param("WorldContextObject", ptr);
    g_localToViewport.Param("Geometry", g_geometrySize);
    g_localToViewport.Param("LocalCoordinate", v2);
    g_localToViewport.Param("ViewportPosition", v2);
    g_viewportSize.Param("WorldContextObject", ptr);
    g_viewportSize.Param("ReturnValue", v2);
    g_viewportScale.Param("WorldContextObject", ptr);
    g_viewportScale.Param("ReturnValue", sizeof(float));
    g_setTranslation.Param("Translation", v2);
    g_ready = true;
    if (!g_waitingFor.empty()) log::Line("pad crosshair: UMG is loaded, the gamepad crosshair follows the shot");
    return true;
}

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl) {
    g_d = &discovery;
    g_refl = &refl;
    TryReady();
}

void Place(std::uintptr_t controller, bool onPad, bool valid, double x, double y) {
    if (!g_ready && (GetTickCount64() - g_triedAt < kTryAgainMs || !TryReady())) return;
    Look(controller, onPad);
    if (g_count == 0) return;
    // With the shot's point behind the view the crosshair stays where it last was, as the mouse's does.
    Vec2f viewport{};
    if (!valid || !Viewport(controller, viewport)) return;
    // Screen y runs down.
    const double markX = (x + 1) * 0.5 * viewport.x, markY = (1 - y) * 0.5 * viewport.y;
    for (std::size_t i = 0; i < g_count; ++i) {
        Crosshair& c = g_crosshairs[i];
        if (c.owner != controller || !Live(c)) continue;
        // Where the game laid it out is where it was last painted less the
        // translation it was painted with. One nothing paints keeps what it has.
        Vec2f painted{};
        if (!PaintedAt(controller, c.widget, painted)) continue;
        const double moveX = std::round(markX - (painted.x - c.translation.x));
        const double moveY = std::round(markY - (painted.y - c.translation.y));
        // A move longer than the viewport cannot take a point in it to another
        // point in it, so the widget was not where it was measured; it goes
        // back where the game laid it out.
        const bool follows = std::fabs(moveX) <= viewport.x && std::fabs(moveY) <= viewport.y;
        Give(c, follows ? Vec2f{static_cast<float>(moveX), static_cast<float>(moveY)} : Vec2f{});
    }
}

bool Shown(std::uintptr_t controller) {
    if (!g_ready && (GetTickCount64() - g_triedAt < kTryAgainMs || !TryReady())) return false;
    Look(controller, true);
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_crosshairs[i].owner != controller || !Live(g_crosshairs[i])) continue;
        cu::ScriptFunction::Frame visible(g_isVisible);
        visible.Call(g_crosshairs[i].widget);
        if (visible.Get<std::uint8_t>("ReturnValue") & 1u) return true;
    }
    return false;
}

void Release(std::uintptr_t controller) {
    for (std::size_t i = 0; i < g_count; ++i) {
        Crosshair& c = g_crosshairs[i];
        if (c.owner == controller && Live(c)) Give(c, {});
    }
}

}  // namespace uht::ascent::pad_crosshair
