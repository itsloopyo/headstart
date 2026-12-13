// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_ammo.h"

#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>

namespace uht::ascent::ammo {
namespace {

namespace log = ::cameraunlock::logging;

const ue::Discovery* g_d = nullptr;  // null where Install found something missing
const cu::Reflection* g_refl = nullptr;
std::uintptr_t g_library = 0;  // SlateBlueprintLibrary's default object
std::uintptr_t g_gridSlot = 0;
std::int32_t g_slot = 0, g_transform = 0, g_parent = 0, g_column = 0;
cu::ScriptFunction g_geometry, g_localSize, g_toAbsolute, g_toLocal, g_setTranslation;

// The controller class last asked for its panel, and where it keeps it.
std::uintptr_t g_controllerClass = 0;
std::optional<std::int32_t> g_panelField;

std::uintptr_t g_panel = 0;  // moved, until it is put back
std::int32_t g_index = -1;
Held g_held;

template <class T>
T Read(std::uintptr_t at) {
    return *reinterpret_cast<const T*>(at);
}

std::int32_t Offset(const cu::Reflection& refl, std::uintptr_t cls, const char* path, const char* name, const char* type) {
    if (!cls) throw std::runtime_error(std::string(path) + " is not loaded");
    const auto f = refl.Find(cls, name);
    if (!f || f->type != type) throw std::runtime_error(std::string(path) + "." + name + " is not a reflected " + type);
    return f->offset;
}

// A widget's place on screen as of its last layout.
class Geometry {
public:
    explicit Geometry(std::uintptr_t widget) : frame_(g_geometry) { frame_.Call(widget); }

    Point Size() const {
        cu::ScriptFunction::Frame f(g_localSize);
        Pass(f);
        f.Call(g_library);
        return f.Get<Point>("ReturnValue");
    }
    Point ToAbsolute(Point local) const { return Convert(g_toAbsolute, "LocalCoordinate", local); }
    Point ToLocal(Point absolute) const { return Convert(g_toLocal, "AbsoluteCoordinate", absolute); }

private:
    void Pass(cu::ScriptFunction::Frame& f) const {
        f.SetBytes("Geometry", frame_.Bytes("ReturnValue"), static_cast<std::size_t>(g_geometry.Param("ReturnValue").size));
    }
    Point Convert(const cu::ScriptFunction& function, const char* param, Point p) const {
        cu::ScriptFunction::Frame f(function);
        Pass(f);
        f.Set(param, p);
        f.Call(g_library);
        return f.Get<Point>("ReturnValue");
    }
    cu::ScriptFunction::Frame frame_;
};

std::uintptr_t PanelOf(std::uintptr_t controller) {
    const std::uintptr_t cls = g_d->objects.Class(controller);
    if (cls != g_controllerClass) {
        g_controllerClass = cls;
        const auto f = g_refl->Find(cls, "PlayerHUDReference");
        g_panelField = f && f->type == "ObjectProperty" ? std::optional<std::int32_t>(f->offset) : std::nullopt;
        if (!g_panelField)
            log::Line("ammo: %s keeps no PlayerHUDReference, so player one's ammo stays where the game has it",
                      g_d->objects.Name(cls).c_str());
    }
    return g_panelField ? Read<std::uintptr_t>(controller + static_cast<std::uintptr_t>(*g_panelField)) : 0;
}

void Translate(std::uintptr_t panel, Point to) {
    cu::ScriptFunction::Frame f(g_setTranslation);
    f.Set("Translation", to);
    f.Call(panel);
}

Point Translation(std::uintptr_t panel) { return Read<Point>(panel + static_cast<std::uintptr_t>(g_transform)); }

void PutBack() {
    if (!g_panel) return;
    if (cu::Live(g_d->objects, g_panel, g_index)) {
        if (const auto game = Step(g_held, std::nullopt, Translation(g_panel))) Translate(g_panel, *game);
        log::Line("ammo: player one's panel is where the game has it again");
    }
    g_panel = 0;
    g_held = {};
}

std::optional<Layout> LayoutOf(std::uintptr_t panel) {
    const std::uintptr_t slot = Read<std::uintptr_t>(panel + static_cast<std::uintptr_t>(g_slot));
    if (!slot || !g_refl->IsA(g_d->objects.Class(slot), g_gridSlot)) return std::nullopt;
    const std::uintptr_t grid = Read<std::uintptr_t>(slot + static_cast<std::uintptr_t>(g_parent));
    if (!grid) return std::nullopt;
    // The grid is in the widget tree of the widget that covers the window.
    const std::uintptr_t whole = g_d->objects.Outer(g_d->objects.Outer(grid));
    const Geometry w(whole), g(grid), p(panel);
    const Point from = g.ToLocal(w.ToAbsolute({0, 0})), to = g.ToLocal(w.ToAbsolute(w.Size()));
    return Layout{from, {to.x - from.x, to.y - from.y}, g.Size(), p.Size(), Read<std::int32_t>(slot + static_cast<std::uintptr_t>(g_column))};
}

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl) {
    const char* paths[] = {"/Script/UMG.Widget", "/Script/UMG.PanelSlot", "/Script/UMG.UniformGridSlot",
                           "/Script/UMG.Default__SlateBlueprintLibrary"};
    const auto t = discovery.objects.FindPaths({paths[0], paths[1], paths[2], paths[3]});
    try {
        if (!t[3]) throw std::runtime_error(std::string(paths[3]) + " is not loaded");
        g_slot = Offset(refl, t[0], paths[0], "Slot", "ObjectProperty");
        // FWidgetTransform opens with its translation.
        g_transform = Offset(refl, t[0], paths[0], "RenderTransform", "StructProperty");
        g_parent = Offset(refl, t[1], paths[1], "Parent", "ObjectProperty");
        g_column = Offset(refl, t[2], paths[2], "Column", "IntProperty");
        const std::uintptr_t pe = discovery.processEvent;
        const auto function = [&](const char* path) { return cu::ScriptFunction(refl, pe, path); };
        g_geometry = function("/Script/UMG.Widget:GetCachedGeometry");
        g_localSize = function("/Script/UMG.SlateBlueprintLibrary:GetLocalSize");
        g_toAbsolute = function("/Script/UMG.SlateBlueprintLibrary:LocalToAbsolute");
        g_toLocal = function("/Script/UMG.SlateBlueprintLibrary:AbsoluteToLocal");
        g_setTranslation = function("/Script/UMG.Widget:SetRenderTranslation");
        const auto geometry = static_cast<std::size_t>(g_geometry.Param("ReturnValue").size);
        for (const cu::ScriptFunction* f : {&g_localSize, &g_toAbsolute, &g_toLocal}) {
            f->Param("Geometry", geometry);
            f->Param("ReturnValue", sizeof(Point));
        }
        g_toAbsolute.Param("LocalCoordinate", sizeof(Point));
        g_toLocal.Param("AbsoluteCoordinate", sizeof(Point));
        g_setTranslation.Param("Translation", sizeof(Point));
    } catch (const std::exception& e) {
        log::Line("ammo: player one's panel stays where the game has it in split screen: %s", e.what());
        return;
    }
    g_library = t[3];
    g_gridSlot = t[2];
    g_refl = &refl;
    g_d = &discovery;
}

void Update(std::uintptr_t controller, const std::optional<cu::split::Part>& part) {
    if (!g_d) return;
    if (!part || (part->w >= 1 && part->h >= 1)) return PutBack();
    const std::uintptr_t panel = PanelOf(controller);
    if (g_panel && (panel != g_panel || !cu::Live(g_d->objects, g_panel, g_index))) PutBack();
    if (!panel) return;
    // Nothing to place while the game keeps the panels folded away.
    const std::optional<Layout> layout = LayoutOf(panel);
    const std::optional<Point> by = layout ? MoveTo(*layout, *part) : std::nullopt;
    if (!by) return;
    if (!g_panel) {
        g_panel = panel;
        g_index = Read<std::int32_t>(panel + cu::kUObjectIndex);
        log::Line("ammo: player one's panel goes to the left of their part of the split screen (by %.0f, %.0f)", by->x, by->y);
    }
    if (const auto to = Step(g_held, by, Translation(panel))) Translate(panel, *to);
}

}  // namespace uht::ascent::ammo
