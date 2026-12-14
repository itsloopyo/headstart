// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_split_hud.h"

#include <stdexcept>
#include <string>

#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>

namespace uht::ascent::split_hud {
namespace {

static_assert(sizeof(Transform) == 28);

const ue::Discovery* g_d = nullptr;
std::uintptr_t g_library = 0;  // SlateBlueprintLibrary's default object
std::int32_t g_transform = 0;
cu::ScriptFunction g_geometry, g_localSize, g_toAbsolute, g_toLocal, g_setTransform;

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

Transform Now(std::uintptr_t widget) { return *reinterpret_cast<const Transform*>(widget + static_cast<std::uintptr_t>(g_transform)); }

void Write(std::uintptr_t widget, const Transform& to) {
    cu::ScriptFunction::Frame f(g_setTransform);
    f.Set("InTransform", to);
    f.Call(widget);
}

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl) {
    const char *kWidget = "/Script/UMG.Widget", *kLibrary = "/Script/UMG.Default__SlateBlueprintLibrary";
    const auto t = discovery.objects.FindPaths({kWidget, kLibrary});
    if (!t[0]) throw std::runtime_error(std::string(kWidget) + " is not loaded");
    if (!t[1]) throw std::runtime_error(std::string(kLibrary) + " is not loaded");
    const auto transform = refl.Find(t[0], "RenderTransform");
    if (!transform || transform->size != static_cast<std::int32_t>(sizeof(Transform)))
        throw std::runtime_error("Widget.RenderTransform is not a 28-byte transform");
    g_transform = transform->offset;
    const auto function = [&](const char* path) { return cu::ScriptFunction(refl, discovery.processEvent, path); };
    g_geometry = function("/Script/UMG.Widget:GetCachedGeometry");
    g_localSize = function("/Script/UMG.SlateBlueprintLibrary:GetLocalSize");
    g_toAbsolute = function("/Script/UMG.SlateBlueprintLibrary:LocalToAbsolute");
    g_toLocal = function("/Script/UMG.SlateBlueprintLibrary:AbsoluteToLocal");
    g_setTransform = function("/Script/UMG.Widget:SetRenderTransform");
    const auto geometry = static_cast<std::size_t>(g_geometry.Param("ReturnValue").size);
    for (const cu::ScriptFunction* f : {&g_localSize, &g_toAbsolute, &g_toLocal}) {
        f->Param("Geometry", geometry);
        f->Param("ReturnValue", sizeof(Point));
    }
    g_toAbsolute.Param("LocalCoordinate", sizeof(Point));
    g_toLocal.Param("AbsoluteCoordinate", sizeof(Point));
    g_setTransform.Param("InTransform", sizeof(Transform));
    g_library = t[1];
    g_d = &discovery;
}

Places PlacesOf(std::uintptr_t inner, std::uintptr_t outer) {
    const Geometry in(inner), out(outer);
    const Point from = in.ToLocal(out.ToAbsolute({0, 0})), to = in.ToLocal(out.ToAbsolute(out.Size()));
    return {in.Size(), {from, {to.x - from.x, to.y - from.y}}};
}

void MovedWidget::Move(std::uintptr_t widget, const Change& change) {
    if (widget_ && (widget != widget_ || !cu::Live(g_d->objects, widget_, index_))) PutBack();
    if (!widget_) {
        widget_ = widget;
        index_ = *reinterpret_cast<const std::int32_t*>(widget + cu::kUObjectIndex);
    }
    if (const auto to = Step(held_, change, Now(widget))) Write(widget, *to);
}

bool MovedWidget::PutBack() {
    if (!widget_) return false;
    const bool live = cu::Live(g_d->objects, widget_, index_);
    if (live)
        if (const auto game = Step(held_, std::nullopt, Now(widget_))) Write(widget_, *game);
    widget_ = 0;
    held_ = {};
    return live;
}

}  // namespace uht::ascent::split_hud
