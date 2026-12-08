// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "frame_hooks.h"

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "method_info.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

FrameListener* g_listener = nullptr;

using StaticFn = void (*)(const il::Method*);
using CameraFn = void (*)(il::Object*, const il::Method*);
using SrpCameraFn = void (*)(std::uintptr_t, il::Object*, const il::Method*);
StaticFn g_willRenderCanvases = nullptr;
CameraFn g_preCull = nullptr;
CameraFn g_postRender = nullptr;

void OnWillRenderCanvases(const il::Method* m) {
    g_listener->Tick();
    g_willRenderCanvases(m);
}

void OnPreCull(il::Object* cam, const il::Method* m) {
    g_listener->PreRender(cam);
    g_preCull(cam, m);
}

void OnPostRender(il::Object* cam, const il::Method* m) {
    g_postRender(cam, m);
    g_listener->PostRender(cam);
}

void OnBeginCamera(std::uintptr_t, il::Object* cam, const il::Method*) { g_listener->PreRender(cam); }

void OnEndCamera(std::uintptr_t, il::Object* cam, const il::Method*) { g_listener->PostRender(cam); }

void OnEndContext(std::uintptr_t, il::Object*, const il::Method*) { g_listener->EndFrame(); }

template <class F>
void Hook(const il::Method* m, F detour, F& original, const char* name) {
    cameraunlock::hooks::InstallHookOrThrow(m->pointer, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&original), name);
    log::Line("hook: %s", name);
}

// How long the raiser's MethodInfo is and whether it carries a second code pointer, from where it keeps
// what the runtime's own exports read out of it.
il::MethodShape ShapeOf(const il::Api& api, const il::Method* m) {
    il::MethodFacts facts;
    facts.name = api.method_get_name(m);
    facts.klass = api.method_get_class(m);
    facts.returnType = api.method_get_return_type(m);
    facts.token = api.method_get_token(m);
    std::uint32_t iflags = 0;
    facts.flags = static_cast<std::uint16_t>(api.method_get_flags(m, &iflags));
    facts.iflags = static_cast<std::uint16_t>(iflags);
    facts.paramCount = static_cast<std::uint8_t>(api.method_get_param_count(m));
    il::MethodShape shape;
    std::string why;
    if (!il::FindMethodShape(m, facts, shape, why))
        throw std::runtime_error("the render pipeline's camera events cannot be subscribed to: " + why);
    log::Line("il2cpp: a MethodInfo is 0x%zx bytes%s", shape.size, shape.virtualPointer ? ", with a virtual code pointer second" : "");
    return shape;
}

// Adds a handler to one of RenderPipelineManager's camera events. The render
// pipelines raise them through RenderPipelineManager.BeginCameraRendering, which
// the compiler inlines into them, so a hook on that method is never reached.
// The delegate is made the way compiled code makes one: its constructor is
// handed a MethodInfo, here a copy of the raiser's own (static, the same two
// parameters) with the code pointer swapped for the handler.
void Subscribe(Runtime& rt, il::Class* rpm, const char* event, const il::Method* shape, const il::MethodShape& layout,
               SrpCameraFn handler) {
    const il::Api& api = rt.Api();
    il::Field* field = api.class_get_field_from_name(rpm, event);
    if (!field) throw std::runtime_error(std::string("this game's build has no RenderPipelineManager.") + event);
    il::Class* action = api.class_from_type(api.field_get_type(field));
    const il::Method* ctor = rt.RequireMethod(action, ".ctor", {"System.Object", "System.IntPtr"}, false);
    if (!ctor->pointer) throw std::runtime_error(rt.FullName(action) + "..ctor has no compiled code in this build");
    il::Class* delegate = rt.Require("mscorlib.dll", "System", "Delegate");
    const il::Method* combine = rt.RequireMethod(delegate, "Combine", {"System.Delegate", "System.Delegate"}, true);

    auto* method = static_cast<void**>(::operator new(layout.size));
    std::memcpy(method, shape, layout.size);
    if (layout.virtualPointer) method[1] = reinterpret_cast<void*>(handler);
    method[0] = reinterpret_cast<void*>(handler);

    il::Object* ours = api.object_new(action);
    api.gchandle_new(ours, false);
    Call<void>(ctor, ours, static_cast<il::Object*>(nullptr), reinterpret_cast<std::intptr_t>(method));

    api.runtime_class_init(rpm);
    il::Object* current = nullptr;
    api.field_static_get_value(field, &current);
    void* args[] = {current, ours};
    il::Object* exception = nullptr;
    il::Object* combined = api.runtime_invoke(combine, nullptr, args, &exception);
    if (exception) throw std::runtime_error("System.Delegate.Combine threw " + rt.FullName(exception->klass));
    api.field_static_set_value(field, combined);
    log::Line("hook: RenderPipelineManager.%s", event);
}

}  // namespace

void InstallFrameHooks(Runtime& rt, const Engine& engine, bool scriptablePipeline, bool endOfFrame, FrameListener& listener) {
    g_listener = &listener;
    il::Class* canvas = rt.Require("UnityEngine.UIModule.dll", "UnityEngine", "Canvas");
    Hook(rt.RequireMethod(canvas, "SendWillRenderCanvases", {}, true), &OnWillRenderCanvases, g_willRenderCanvases, "Canvas.SendWillRenderCanvases");
    if (scriptablePipeline) {
        il::Class* rpm = rt.Require(kCoreModule, "UnityEngine.Rendering", "RenderPipelineManager");
        const il::Method* raise = rt.RequireMethod(rpm, "BeginCameraRendering", {"UnityEngine.Rendering.ScriptableRenderContext", "UnityEngine.Camera"}, true);
        const il::MethodShape layout = ShapeOf(rt.Api(), raise);
        Subscribe(rt, rpm, "beginCameraRendering", raise, layout, &OnBeginCamera);
        Subscribe(rt, rpm, "endCameraRendering", raise, layout, &OnEndCamera);
        // Its delegate takes (ScriptableRenderContext, List<Camera>): a struct and an object
        // reference, passed as the camera events' two are, so their raiser's MethodInfo serves.
        if (endOfFrame) Subscribe(rt, rpm, "endContextRendering", raise, layout, &OnEndContext);
    } else {
        Hook(rt.RequireMethod(engine.CameraClass(), "FireOnPreCull", {"UnityEngine.Camera"}, true), &OnPreCull, g_preCull, "Camera.FireOnPreCull");
        Hook(rt.RequireMethod(engine.CameraClass(), "FireOnPostRender", {"UnityEngine.Camera"}, true), &OnPostRender, g_postRender, "Camera.FireOnPostRender");
    }
}

}  // namespace uht::unity
