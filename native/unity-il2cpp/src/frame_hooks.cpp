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
#include "player_loop.h"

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

// What a camera event of a scriptable pipeline is subscribed to with, once its hooks are in.
struct Pipeline {
    il::Class* manager = nullptr;
    const il::Method* raise = nullptr;
    il::MethodShape layout;
    bool end = false;
} g_pipeline;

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

void OnEndContext(std::uintptr_t, il::Object* cameras, const il::Method*) { g_listener->EndFrame(cameras); }

void OnFrameDrawn(const il::Method*) { g_listener->FrameDrawn(); }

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
        throw std::runtime_error("a delegate of the engine's cannot be made: " + why);
    log::Line("il2cpp: a MethodInfo is 0x%zx bytes%s", shape.size, shape.virtualPointer ? ", with a virtual code pointer second" : "");
    return shape;
}

// A delegate of `type` that calls `handler`, never collected. It is made the way compiled code makes one: its
// constructor is handed a MethodInfo, here a copy of `shape` (static, with the delegate's own parameters) with
// the code pointer swapped for the handler.
il::Object* MakeDelegate(Runtime& rt, il::Class* type, const il::Method* shape, const il::MethodShape& layout, void* handler) {
    const il::Api& api = rt.Api();
    const il::Method* ctor = rt.RequireMethod(type, ".ctor", {"System.Object", "System.IntPtr"}, false);
    if (!ctor->pointer) throw std::runtime_error(rt.FullName(type) + "..ctor has no compiled code in this build");

    auto* method = static_cast<void**>(::operator new(layout.size));
    std::memcpy(method, shape, layout.size);
    if (layout.virtualPointer) method[1] = handler;
    method[0] = handler;

    il::Object* made = api.object_new(type);
    api.gchandle_new(made, false);
    Call<void>(ctor, made, static_cast<il::Object*>(nullptr), reinterpret_cast<std::intptr_t>(method));
    return made;
}

// Adds a handler to one of RenderPipelineManager's camera events. The render
// pipelines raise them through RenderPipelineManager.BeginCameraRendering, which
// the compiler inlines into them, so a hook on that method is never reached.
void Subscribe(Runtime& rt, const char* event, SrpCameraFn handler) {
    const il::Api& api = rt.Api();
    il::Class* rpm = g_pipeline.manager;
    il::Field* field = api.class_get_field_from_name(rpm, event);
    if (!field) throw std::runtime_error(std::string("this game's build has no RenderPipelineManager.") + event);
    il::Class* action = api.class_from_type(api.field_get_type(field));
    il::Class* delegate = rt.Require("mscorlib.dll", "System", "Delegate");
    const il::Method* combine = rt.RequireMethod(delegate, "Combine", {"System.Delegate", "System.Delegate"}, true);
    il::Object* ours = MakeDelegate(rt, action, g_pipeline.raise, g_pipeline.layout, reinterpret_cast<void*>(handler));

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

// Its delegate takes (ScriptableRenderContext, List<Camera>): a struct and an object
// reference, passed as the camera events' two are, so their raiser's MethodInfo serves.
// Before Unity 2021.1 there is endFrameRendering alone, with a Camera[].
const char* PipelineEnd(Runtime& rt) {
    return rt.Api().class_get_field_from_name(g_pipeline.manager, "endContextRendering") ? "endContextRendering" : "endFrameRendering";
}

// Where our system goes, looked up once.
struct FrameEnd {
    il::Array* (*get)() = nullptr;
    void (*set)(il::Array*) = nullptr;
    il::Object* after = nullptr;  // the type of the system that draws the frame
    LoopSystem ours{};
} g_frameEnd;

void FindFrameEnd(Runtime& rt) {
    const il::Api& api = rt.Api();
    FrameEnd end;
    end.get = reinterpret_cast<decltype(end.get)>(api.resolve_icall("UnityEngine.LowLevel.PlayerLoop::GetCurrentPlayerLoopInternal"));
    end.set = reinterpret_cast<decltype(end.set)>(api.resolve_icall("UnityEngine.LowLevel.PlayerLoop::SetPlayerLoopInternal"));
    if (!end.get || !end.set || !api.array_new) throw std::runtime_error("this game's build has no way to its player loop");
    il::Class* draws = rt.Find("UnityEngine.PlayerLoop.PostLateUpdate.FinishFrameRendering");
    il::Class* callback = rt.Find("UnityEngine.LowLevel.PlayerLoopSystem.UpdateFunction");
    if (!draws || !callback) throw std::runtime_error("this game's build has no PostLateUpdate.FinishFrameRendering or PlayerLoopSystem.UpdateFunction");
    il::Class* system = rt.Require(kCoreModule, "UnityEngine.LowLevel", "PlayerLoopSystemInternal");
    std::uint32_t align = 0;
    if (api.class_value_size(system, &align) != static_cast<std::int32_t>(sizeof(LoopSystem)))
        throw std::runtime_error("this Unity's " + rt.FullName(system) + " is not laid out as the player loop's systems are known to be");
    end.after = api.type_get_object(api.class_get_type(draws));
    api.gchandle_new(end.after, false);
    // Static and without parameters, as the callback is.
    const il::Method* shape =
        rt.RequireMethod(rt.Require("UnityEngine.UIModule.dll", "UnityEngine", "Canvas"), "SendWillRenderCanvases", {}, true);
    // A system is told apart by its type, and a profiler shows its name: no game has one of the callback's own type.
    end.ours.type = api.type_get_object(api.class_get_type(callback));
    api.gchandle_new(static_cast<il::Object*>(end.ours.type), false);
    end.ours.updateDelegate = MakeDelegate(rt, callback, shape, ShapeOf(api, shape), reinterpret_cast<void*>(&OnFrameDrawn));
    g_frameEnd = end;
}

}  // namespace

void InstallFrameHooks(Runtime& rt, const Engine& engine, bool scriptablePipeline, bool endOfFrame, FrameListener& listener) {
    g_listener = &listener;
    // Before any hook: the game's thread asks for the pipeline's end from inside them.
    if (scriptablePipeline) {
        il::Class* rpm = rt.Require(kCoreModule, "UnityEngine.Rendering", "RenderPipelineManager");
        const il::Method* raise = rt.RequireMethod(rpm, "BeginCameraRendering", {"UnityEngine.Rendering.ScriptableRenderContext", "UnityEngine.Camera"}, true);
        g_pipeline = {rpm, raise, ShapeOf(rt.Api(), raise)};
    }
    il::Class* canvas = rt.Require("UnityEngine.UIModule.dll", "UnityEngine", "Canvas");
    Hook(rt.RequireMethod(canvas, "SendWillRenderCanvases", {}, true), &OnWillRenderCanvases, g_willRenderCanvases, "Canvas.SendWillRenderCanvases");
    if (scriptablePipeline) {
        Subscribe(rt, "beginCameraRendering", &OnBeginCamera);
        Subscribe(rt, "endCameraRendering", &OnEndCamera);
        if (endOfFrame) WatchPipelineEnd(rt);
    } else {
        Hook(rt.RequireMethod(engine.CameraClass(), "FireOnPreCull", {"UnityEngine.Camera"}, true), &OnPreCull, g_preCull, "Camera.FireOnPreCull");
        Hook(rt.RequireMethod(engine.CameraClass(), "FireOnPostRender", {"UnityEngine.Camera"}, true), &OnPostRender, g_postRender, "Camera.FireOnPostRender");
    }
}

void RequireFrameEnds(Runtime& rt, bool scriptablePipeline) {
    if (scriptablePipeline && !g_pipeline.end && !rt.Api().class_get_field_from_name(g_pipeline.manager, PipelineEnd(rt)))
        throw std::runtime_error(std::string("this game's build has no RenderPipelineManager.") + PipelineEnd(rt));
    if (!g_frameEnd.get) FindFrameEnd(rt);
}

void WatchPipelineEnd(Runtime& rt) {
    if (g_pipeline.end) return;
    Subscribe(rt, PipelineEnd(rt), &OnEndContext);
    g_pipeline.end = true;
}

bool WatchFrameDrawn(Runtime& rt) {
    const il::Api& api = rt.Api();
    il::Array* now = g_frameEnd.get();
    il::Class* element = api.class_get_element_class(reinterpret_cast<il::Object*>(now)->klass);
    const auto* systems = static_cast<const LoopSystem*>(il::Elements(now));
    std::vector<LoopSystem> loop(systems, systems + il::Length(now));
    for (const LoopSystem& s : loop)
        if (s.type == g_frameEnd.ours.type) return false;
    const std::string why = InsertAfter(loop, g_frameEnd.after, g_frameEnd.ours);
    if (!why.empty()) throw std::runtime_error("the frame's end cannot be put in the player loop after PostLateUpdate.FinishFrameRendering: " + why);
    il::Array* ours = api.array_new(element, loop.size());
    // The row copied from still holds every object in it, so none is lost to a collection meanwhile.
    std::memcpy(il::Elements(ours), loop.data(), loop.size() * sizeof(LoopSystem));
    g_frameEnd.set(ours);
    return true;
}

}  // namespace uht::unity
