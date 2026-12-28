// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_inside.h"

#include <Windows.h>

#include <algorithm>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>

#include "ascent_pointer.h"

namespace uht::ascent::inside {
namespace {

namespace log = ::cameraunlock::logging;

enum class Kind { None, Crosshair, Marker };

struct Widget {
    std::uintptr_t at = 0, cls = 0;
    std::int32_t index = -1;
    Kind kind = Kind::None;
    std::uintptr_t face = 0;  // what is hidden: the crosshair, or all that is in the marker, as the game fades the marker itself
    pointer::Hidden hidden;
    bool shown = false;  // a marker let onto its target
};

const ue::Discovery* g_d = nullptr;  // null where Install found something missing
cu::ScriptFunction g_setOpacity;
std::int32_t g_opacity = 0;  // Widget's RenderOpacity
std::int32_t g_hidesByte = 0;  // TADirectionalWidget's HideInsidescreen
std::uint8_t g_hidesMask = 0;
std::int32_t g_outByte = 0;  // and its OutOfScreen
std::uint8_t g_outMask = 0;
std::int32_t g_tree = 0, g_root = 0;  // UserWidget's WidgetTree, and that one's RootWidget

cu::SweepPace g_pace;
// What each class met in this pass is.
std::unordered_map<std::uintptr_t, Kind> g_classes;
std::vector<Widget> g_widgets;
Search g_search;
bool g_inside = false, g_gamepad = false;

Kind KindOf(const std::string& cls) {
    if (cls == "WB_Crosshair_Mouse_C" || cls == "WB_Crosshair_Gamepad_C") return Kind::Crosshair;
    return cls == "WB_DirectionalWidget_C" ? Kind::Marker : Kind::None;
}

std::uintptr_t FaceOf(const Widget& w) {
    if (w.kind == Kind::Crosshair) return w.at;
    const cu::Objects& o = g_d->objects;
    const auto held = [&](std::uintptr_t by, std::int32_t offset) {
        const std::uintptr_t object = by ? o.mem->Ptr(by + static_cast<std::uintptr_t>(offset)) : 0;
        return object && cu::Live(o, object, o.mem->Or0<std::int32_t>(object + cu::kUObjectIndex)) ? object : 0;
    };
    return held(held(w.at, g_tree), g_root);
}

void Look() {
    const std::uint64_t now = GetTickCount64();
    if (!g_search.Due(now)) return;
    const cu::Objects& o = g_d->objects;
    const bool ended = g_pace.Step(cu::ObjectCount(*o.mem, o.array), cu::SweepNowUs, [&](std::int32_t from, std::int32_t to) {
        for (std::int32_t i = from; i < to; ++i) {
            const std::uintptr_t object = cu::ObjectAt(*o.mem, o.array, i);
            if (!object) continue;
            const std::uintptr_t cls = o.Class(object);
            const auto [seen, first] = g_classes.try_emplace(cls, Kind::None);
            if (first) seen->second = KindOf(o.Name(cls));
            // A widget tree's own template is loaded with its class, and what is written there goes into every copy.
            if (seen->second == Kind::None || o.IsTemplate(object) || (o.Flags(object) & cu::kWasLoaded)) continue;
            if (std::ranges::any_of(g_widgets, [&](const Widget& w) { return w.at == object; })) continue;
            // A class unloaded during the pass can leave another at its address.
            if (KindOf(o.Name(cls)) != seen->second) {
                g_classes.erase(seen);
                continue;
            }
            g_widgets.push_back({object, cls, i, seen->second});
            log::Line("vr: %s %s", seen->second == Kind::Marker ? "found the objective marker, to go on its target:" : "found the crosshair, hidden while our mark shows the aim:", o.PathName(object).c_str());
        }
    });
    if (!ended) return;
    g_classes.clear();
    g_search.Ended(now, !g_widgets.empty());
}

void Apply(Widget& w, bool inside) {
    bool hide = inside;
    if (w.kind == Kind::Marker) {
        std::uint8_t& hides = *reinterpret_cast<std::uint8_t*>(w.at + static_cast<std::uintptr_t>(g_hidesByte));
        if (const auto write = LetOntoTarget(w.shown, inside, (hides & g_hidesMask) != 0))
            hides = static_cast<std::uint8_t>(*write ? hides | g_hidesMask : hides & ~g_hidesMask);
        // Worked out with the place it is painted at this frame.
        hide = inside && (*reinterpret_cast<const std::uint8_t*>(w.at + static_cast<std::uintptr_t>(g_outByte)) & g_outMask);
    }
    if (const std::uintptr_t face = FaceOf(w); face != w.face) {
        w.face = face;
        w.hidden = {};
    }
    if (!w.face) return;
    const float now = *reinterpret_cast<const float*>(w.face + static_cast<std::uintptr_t>(g_opacity));
    if (const auto write = pointer::Step(w.hidden, hide, now)) {
        cu::ScriptFunction::Frame f(g_setOpacity);
        f.Set("InOpacity", *write);
        f.Call(w.face);
    }
}

void LookAtOnce() {
    g_classes.clear();
    g_pace.Soon();
    g_search.AtOnce();
}

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl) {
    const auto t = discovery.objects.FindPaths({"/Script/UMG.Widget", "/Script/TheAscent.TADirectionalWidget", "/Script/UMG.WidgetTree"});
    try {
        if (!t[0] || !t[1] || !t[2]) throw std::runtime_error("the game's widget classes are not loaded");
        const auto opacity = refl.Find(t[0], "RenderOpacity");
        if (!opacity || opacity->type != "FloatProperty") throw std::runtime_error("Widget.RenderOpacity is not a reflected float");
        const auto flag = [&](const char* name, std::int32_t& byte, std::uint8_t& mask) {
            const auto f = refl.Find(t[1], name);
            if (!f || f->type != "BoolProperty" || !refl.BoolBit(*f, byte, mask))
                throw std::runtime_error(std::string("TADirectionalWidget.") + name + " is not a reflected bool");
        };
        flag("HideInsidescreen", g_hidesByte, g_hidesMask);
        flag("OutOfScreen", g_outByte, g_outMask);
        const auto tree = refl.Find(t[1], "WidgetTree"), root = refl.Find(t[2], "RootWidget");
        if (!tree || tree->type != "ObjectProperty" || !root || root->type != "ObjectProperty")
            throw std::runtime_error("what a widget is made of cannot be found");
        g_tree = tree->offset;
        g_root = root->offset;
        g_opacity = opacity->offset;
        g_setOpacity = cu::ScriptFunction(refl, discovery.processEvent, "/Script/UMG.Widget:SetRenderOpacity");
        g_setOpacity.Param("InOpacity", sizeof(float));
    } catch (const std::exception& e) {
        log::Line("vr: the game's crosshair and objective marker stay on the HUD's panel as the game has them: %s", e.what());
        return;
    }
    g_d = &discovery;
}

void Update(bool inside, bool marked, bool gamepad) {
    if (!g_d || (!inside && !g_inside)) return;
    const auto gone = std::erase_if(g_widgets, [](const Widget& w) { return !cu::Live(g_d->objects, w.at, w.index) || g_d->objects.Class(w.at) != w.cls; });
    if (std::exchange(g_gamepad, gamepad) != gamepad || gone) LookAtOnce();
    if (inside) Look();
    for (Widget& w : g_widgets) Apply(w, inside && (marked || w.kind == Kind::Marker));
    if (!inside) log::Line("vr: the crosshairs and objective markers are the game's again, %zu of them", g_widgets.size());
    g_inside = inside;
    if (inside) return;
    // A level may load before the next look, and leave another class at an address seen in this one.
    LookAtOnce();
}

}  // namespace uht::ascent::inside
