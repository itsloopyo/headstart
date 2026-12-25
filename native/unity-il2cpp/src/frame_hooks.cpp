// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "frame_hooks.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "method_info.h"
#include "player_loop.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

FrameListener* g_listener = nullptr;
// A frame has come, and the listener is in place to be told of the next.
std::atomic<bool> g_framed = false, g_listens = false;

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
    if (g_listens) {
        g_listener->Tick();
    } else if (!g_framed.exchange(true)) {
        g_framed.notify_one();
    }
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

void OnFrameBegan(const il::Method*) { g_listener->FrameBegan(); }

void OnLateUpdated(const il::Method*) { g_listener->LateUpdated(); }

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

// A system of ours in the player loop, and the engine's that it comes after.
struct Watch {
    const char* name;
    il::Object* after;
    LoopSystem ours;
};

// Looked up once.
struct Loop {
    il::Array* (*get)() = nullptr;
    void (*set)(il::Array*) = nullptr;
    il::Class* callback = nullptr;
    // Static and without parameters, as the callback is.
    const il::Method* shape = nullptr;
    il::MethodShape layout;
    std::vector<Watch> watches;
    // The watch of a frame's start is among them.
    bool begins = false;
} g_loop;

il::Object* TypeKept(const il::Api& api, il::Class* c) {
    il::Object* type = api.type_get_object(api.class_get_type(c));
    api.gchandle_new(type, false);
    return type;
}

// A system is told apart by its type, and a profiler shows its name: no game has one of any that `type` is here.
Watch MakeWatch(Runtime& rt, const Loop& loop, const char* after, il::Class* type, void (*handler)(const il::Method*)) {
    const il::Api& api = rt.Api();
    il::Class* engines = rt.Find(std::string("UnityEngine.PlayerLoop.") + after);
    if (!engines) throw std::runtime_error(std::string("this game's build has no ") + after);
    const LoopSystem ours{TypeKept(api, type), MakeDelegate(rt, loop.callback, loop.shape, loop.layout, reinterpret_cast<void*>(handler))};
    return {after, TypeKept(api, engines), ours};
}

void FindLoop(Runtime& rt) {
    const il::Api& api = rt.Api();
    Loop loop;
    loop.get = reinterpret_cast<decltype(loop.get)>(api.resolve_icall("UnityEngine.LowLevel.PlayerLoop::GetCurrentPlayerLoopInternal"));
    loop.set = reinterpret_cast<decltype(loop.set)>(api.resolve_icall("UnityEngine.LowLevel.PlayerLoop::SetPlayerLoopInternal"));
    if (!loop.get || !loop.set || !api.array_new) throw std::runtime_error("this game's build has no way to its player loop");
    loop.callback = rt.Find("UnityEngine.LowLevel.PlayerLoopSystem.UpdateFunction");
    if (!loop.callback) throw std::runtime_error("this game's build has no PlayerLoopSystem.UpdateFunction");
    il::Class* system = rt.Require(kCoreModule, "UnityEngine.LowLevel", "PlayerLoopSystemInternal");
    std::uint32_t align = 0;
    if (api.class_value_size(system, &align) != static_cast<std::int32_t>(sizeof(LoopSystem)))
        throw std::runtime_error("this Unity's " + rt.FullName(system) + " is not laid out as the player loop's systems are known to be");
    loop.shape = rt.RequireMethod(rt.Require("UnityEngine.UIModule.dll", "UnityEngine", "Canvas"), "SendWillRenderCanvases", {}, true);
    loop.layout = ShapeOf(api, loop.shape);
    loop.watches.push_back(MakeWatch(rt, loop, "PreLateUpdate.ScriptRunBehaviourLateUpdate", system, &OnLateUpdated));
    loop.watches.push_back(MakeWatch(rt, loop, "PostLateUpdate.FinishFrameRendering", loop.callback, &OnFrameDrawn));
    g_loop = std::move(loop);
}

// Those of `watches` that are not in the game's player loop, into it. Whether there were any.
bool PutIn(Runtime& rt, const std::vector<Watch>& watches) {
    const il::Api& api = rt.Api();
    il::Array* now = g_loop.get();
    il::Class* element = api.class_get_element_class(reinterpret_cast<il::Object*>(now)->klass);
    const auto* systems = static_cast<const LoopSystem*>(il::Elements(now));
    std::vector<LoopSystem> loop(systems, systems + il::Length(now));
    const std::size_t had = loop.size();
    for (const Watch& w : watches) {
        if (std::any_of(loop.begin(), loop.end(), [&w](const LoopSystem& s) { return s.type == w.ours.type; })) continue;
        const std::string why = InsertAfter(loop, w.after, w.ours);
        if (!why.empty()) throw std::runtime_error(std::string("nothing can be put in the player loop after ") + w.name + ": " + why);
    }
    if (loop.size() == had) return false;
    il::Array* ours = api.array_new(element, loop.size());
    // The row copied from still holds every object in it, so none is lost to a collection meanwhile.
    std::memcpy(il::Elements(ours), loop.data(), loop.size() * sizeof(LoopSystem));
    g_loop.set(ours);
    return true;
}

}  // namespace

void WaitForFirstFrame(Runtime& rt) {
    il::Class* canvas = rt.Require("UnityEngine.UIModule.dll", "UnityEngine", "Canvas");
    Hook(rt.RequireMethod(canvas, "SendWillRenderCanvases", {}, true), &OnWillRenderCanvases, g_willRenderCanvases, "Canvas.SendWillRenderCanvases");
    g_framed.wait(false);
    log::Line("discovery: the game has come to a frame");
}

void InstallFrameHooks(Runtime& rt, const Engine& engine, bool scriptablePipeline, bool endOfFrame, FrameListener& listener) {
    g_listener = &listener;
    // Before any hook: the game's thread asks for the pipeline's end from inside them.
    if (scriptablePipeline) {
        il::Class* rpm = rt.Require(kCoreModule, "UnityEngine.Rendering", "RenderPipelineManager");
        const il::Method* raise = rt.RequireMethod(rpm, "BeginCameraRendering", {"UnityEngine.Rendering.ScriptableRenderContext", "UnityEngine.Camera"}, true);
        g_pipeline = {rpm, raise, ShapeOf(rt.Api(), raise)};
    }
    g_listens = true;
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
    if (!g_loop.get) FindLoop(rt);
}

void WatchPipelineEnd(Runtime& rt) {
    if (g_pipeline.end) return;
    Subscribe(rt, PipelineEnd(rt), &OnEndContext);
    g_pipeline.end = true;
}

bool WatchLoop(Runtime& rt) { return PutIn(rt, g_loop.watches); }

void WatchFrameBegin(Runtime& rt) {
    if (g_loop.begins) return;
    // Unity 2020 waits in the TimeUpdate before it, and older ones inside it.
    const Watch begin = MakeWatch(rt, g_loop, "Initialization", rt.Require(kCoreModule, "UnityEngine.LowLevel", "PlayerLoopSystem"), &OnFrameBegan);
    PutIn(rt, {begin});
    // Once it has gone in, as 3D is refused where one of them cannot.
    g_loop.watches.push_back(begin);
    g_loop.begins = true;
    log::Line("hook: the player loop, after Initialization");
}

}  // namespace uht::unity
