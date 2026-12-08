// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "engine.h"

#include <stdexcept>

#include "interfaces.h"

namespace uht::lithtech {
namespace {

template <class Fn>
Fn Slot(std::uintptr_t object, std::size_t index) {
    return reinterpret_cast<Fn>((*reinterpret_cast<void***>(object))[index]);
}

template <class Fn>
Fn Member(std::uintptr_t object, std::size_t offset) {
    return *reinterpret_cast<Fn*>(object + offset);
}

using Getter = void*(__thiscall*)(void*);
using Result = std::int32_t;

void* Self(std::uintptr_t object) { return reinterpret_cast<void*>(object); }

}  // namespace

void Engine::Connect(const Module& exe) {
    if (generation_ == lt::Generation::Fear2) {
        // The engine keeps a holder of its own timer interface, by name.
        std::uintptr_t timer = 0;
        for (const Holder& h : FindHolders(exe, lt::fear2::kTimerName)) {
            if (!h.impl || h.version) continue;
            if (timer && h.impl != timer)
                throw std::runtime_error(std::string("the engine's holders of ") + lt::fear2::kTimerName + " disagree");
            timer = h.impl;
        }
        if (!VtableIn(exe, timer, lt::fear2::timer_slot::Count))
            throw std::runtime_error(std::string("the engine holds no ") + lt::fear2::kTimerName + " that " + exe.name +
                                     " implements");
        timer_ = timer;
        return;
    }
    const auto get = [&](std::size_t slot, std::size_t count, const char* what) {
        const auto object = reinterpret_cast<std::uintptr_t>(Slot<Getter>(client_, slot)(Self(client_)));
        if (!VtableIn(exe, object, count))
            throw std::runtime_error(std::string("ILTClient hands out a ") + what + " interface that " + exe.name +
                                     " does not implement");
        return object;
    };
    timer_ = get(lt::client_slot::Timer, lt::timer_slot::Count, "timer");
    model_ = get(lt::client_slot::GetModelLT, lt::model_slot::Count, "model");
    common_ = get(lt::client_slot::Common, lt::common_slot::Count, "common");
}

std::optional<bool> Engine::MultiplayerExe() const {
    using Fn = bool(__thiscall*)(void*);
    if (generation_ != lt::Generation::Fear || !fear_.multiplayerExe) return std::nullopt;
    return Slot<Fn>(client_, fear_.isMultiplayerExe)(Self(client_));
}

bool Engine::GameMode(std::int32_t& mode) const {
    using Fn = Result(__cdecl*)(std::int32_t*);
    if (generation_ != lt::Generation::Fear || !fear_.gameMode)
        throw std::logic_error("GetGameMode was not recognised in this engine; view::Install refuses profiles that read it");
    return Member<Fn>(client_, lt::client_member::GetGameMode)(&mode) == lt::kOk;
}

lt::Object Engine::ClientObject() const {
    if (generation_ == lt::Generation::Fear2) {
        using Fn = lt::Object(__thiscall*)(void*);
        return Slot<Fn>(client_, lt::fear2::client_slot::ClientObject)(Self(client_));
    }
    using Fn = lt::Object(__cdecl*)();
    return Member<Fn>(client_, lt::client_member::GetClientObject)();
}

bool Engine::GetPos(lt::Object obj, lt::Vector& out) const {
    using Fn = Result(__thiscall*)(void*, lt::Object, lt::Vector*);
    const std::size_t slot = Pick(lt::client_slot::GetObjectPos, lt::fear2::client_slot::GetObjectPos);
    return Slot<Fn>(client_, slot)(Self(client_), obj, &out) == lt::kOk;
}

bool Engine::GetTransform(lt::Object obj, lt::RigidTransform& out) const {
    using Fn = Result(__thiscall*)(void*, lt::Object, lt::RigidTransform*);
    const std::size_t slot = Pick(lt::client_slot::GetObjectTransform, lt::fear2::client_slot::GetObjectTransform);
    return Slot<Fn>(client_, slot)(Self(client_), obj, &out) == lt::kOk;
}

bool Engine::SetTransform(lt::Object obj, const lt::RigidTransform& tf) const {
    using Fn = Result(__thiscall*)(void*, lt::Object, const lt::RigidTransform*);
    const std::size_t slot = Pick(lt::client_slot::SetObjectTransform, lt::fear2::client_slot::SetObjectTransform);
    return Slot<Fn>(client_, slot)(Self(client_), obj, &tf) == lt::kOk;
}

void Engine::CameraFov(lt::Object camera, float& x, float& y) const {
    using Fn = void(__cdecl*)(lt::Object, float*, float*);
    Member<Fn>(client_, fear_.getCameraFov)(camera, &x, &y);
}

bool Engine::Intersect(const lt::IntersectQuery& query, lt::IntersectInfo& info) const {
    using Fn = bool(__thiscall*)(void*, const lt::IntersectQuery*, lt::IntersectInfo*);
    const std::size_t slot = Pick(lt::client_slot::IntersectSegment, lt::fear2::client_slot::IntersectSegment);
    return Slot<Fn>(client_, slot)(Self(client_), &query, &info);
}

bool Engine::ConsoleFloat(const char* name, float& out) const {
    using FindFn = void*(__thiscall*)(void*, const char*);
    using FloatFn = float(__thiscall*)(void*, void*);
    if (generation_ == lt::Generation::Fear2)
        throw std::logic_error("F.E.A.R. 2's client names no console-variable slot; view::Install refuses profiles that read one");
    void* var = Slot<FindFn>(client_, fear_.getConsoleVariable)(Self(client_), name);
    if (!var) return false;
    out = Slot<FloatFn>(client_, fear_.getConsoleVariableFloat)(Self(client_), var);
    return true;
}

bool Engine::RenderTargetDims(std::uint32_t& w, std::uint32_t& h) const {
    using Fn = Result(__thiscall*)(void*, std::uint32_t*, std::uint32_t*);
    if (generation_ == lt::Generation::Fear2) {
        // A bool here: false, with both zeroed, before the device is up.
        using BoolFn = bool(__thiscall*)(void*, std::uint32_t*, std::uint32_t*);
        return Slot<BoolFn>(renderer_, lt::fear2::renderer_slot::GetCurrentRenderTargetDims)(Self(renderer_), &w, &h);
    }
    return Slot<Fn>(renderer_, lt::renderer_slot::GetCurrentRenderTargetDims)(Self(renderer_), &w, &h) == lt::kOk;
}

bool Engine::SimulationPaused(bool& paused) const {
    using GetFn = void*(__thiscall*)(void*);
    using PausedFn = Result(__thiscall*)(void*, void*, bool*);
    using ReleaseFn = Result(__thiscall*)(void*, void*);
    const std::size_t get = Pick(lt::timer_slot::GetSimulationTimer, lt::fear2::timer_slot::GetSimulationTimer);
    const std::size_t isPaused = Pick(lt::timer_slot::IsTimerPaused, lt::fear2::timer_slot::IsTimerPaused);
    const std::size_t release = Pick(lt::timer_slot::ReleaseTimer, lt::fear2::timer_slot::ReleaseTimer);
    void* const timer = Slot<GetFn>(timer_, get)(Self(timer_));
    if (!timer) return false;
    const bool ok = Slot<PausedFn>(timer_, isPaused)(Self(timer_), timer, &paused) == lt::kOk;
    Slot<ReleaseFn>(timer_, release)(Self(timer_), timer);
    return ok;
}

std::vector<lt::Object> Engine::ObjectsInBox(const lt::Vector& centre, const lt::Vector& half) const {
    using Fn = Result(__thiscall*)(void*, const lt::Vector*, const lt::Vector*, lt::QueryObjectsFn, void*);
    std::vector<lt::Object> out;
    const lt::QueryObjectsFn collect = [](lt::Object obj, void* user) {
        static_cast<std::vector<lt::Object>*>(user)->push_back(obj);
    };
    Slot<Fn>(client_, fear_.findObjectsInBox)(Self(client_), &centre, &half, collect, &out);
    return out;
}

bool Engine::ObjectType(lt::Object obj, std::uint32_t& type) const {
    using Fn = Result(__thiscall*)(void*, lt::Object, std::uint32_t*);
    return Slot<Fn>(common_, lt::common_slot::GetObjectType)(Self(common_), obj, &type) == lt::kOk;
}

bool Engine::Socket(lt::Object model, const char* name, std::uint32_t& socket) const {
    using Fn = Result(__thiscall*)(void*, lt::Object, const char*, std::uint32_t*);
    const std::size_t slot = Pick(lt::model_slot::GetSocket, lt::fear2::model_slot::GetSocket);
    return Slot<Fn>(model_, slot)(Self(model_), model, name, &socket) == lt::kOk;
}

bool Engine::SocketTransform(lt::Object model, std::uint32_t socket, lt::Transform& out) const {
    using Fn = Result(__thiscall*)(void*, lt::Object, std::uint32_t, lt::Transform*, bool);
    const std::size_t slot = Pick(lt::model_slot::GetSocketTransform, lt::fear2::model_slot::GetSocketTransform);
    return Slot<Fn>(model_, slot)(Self(model_), model, socket, &out, true) == lt::kOk;
}

bool Engine::Node(lt::Object model, const char* name, std::uint32_t& node) const {
    using Fn = Result(__thiscall*)(void*, lt::Object, const char*, std::uint32_t*);
    const std::uint32_t none = generation_ == lt::Generation::Fear2 ? lt::fear2::kInvalidNode : lt::kInvalidNode;
    const std::size_t slot = Pick(lt::model_slot::GetNode, lt::fear2::model_slot::GetNode);
    return Slot<Fn>(model_, slot)(Self(model_), model, name, &node) == lt::kOk && node != none;
}

std::vector<std::string> Engine::NodeNames(lt::Object model) const {
    using CountFn = Result(__thiscall*)(void*, lt::Object, std::uint32_t*);
    using NameFn = Result(__thiscall*)(void*, lt::Object, std::uint32_t, char*, std::uint32_t);
    const std::size_t countSlot = Pick(lt::model_slot::GetNumNodes, lt::fear2::model_slot::GetNumNodes);
    const std::size_t nameSlot = Pick(lt::model_slot::GetNodeName, lt::fear2::model_slot::GetNodeName);
    std::uint32_t count = 0;
    std::vector<std::string> out;
    if (Slot<CountFn>(model_, countSlot)(Self(model_), model, &count) != lt::kOk) return out;
    for (std::uint32_t i = 0; i < count; ++i) {
        char name[64] = {};
        if (Slot<NameFn>(model_, nameSlot)(Self(model_), model, i, name, sizeof name) == lt::kOk) out.emplace_back(name);
    }
    return out;
}

bool Engine::AddNodeControl(lt::Object model, std::uint32_t node, lt::NodeControlFn fn, void* user) const {
    using Fn = Result(__thiscall*)(void*, lt::Object, std::uint32_t, lt::NodeControlFn, void*);
    const std::size_t slot = Pick(lt::model_slot::AddNodeControlFn, lt::fear2::model_slot::AddNodeControlFn);
    return Slot<Fn>(model_, slot)(Self(model_), model, node, fn, user) == lt::kOk;
}

bool Engine::RemoveNodeControl(lt::Object model, std::uint32_t node, lt::NodeControlFn fn, void* user) const {
    using Fn = Result(__thiscall*)(void*, lt::Object, std::uint32_t, lt::NodeControlFn, void*);
    const std::size_t slot = Pick(lt::model_slot::RemoveNodeControlFn, lt::fear2::model_slot::RemoveNodeControlFn);
    return Slot<Fn>(model_, slot)(Self(model_), model, node, fn, user) == lt::kOk;
}

void Engine::DirtyNodes(lt::Object model) const {
    using Fn = Result(__thiscall*)(void*, lt::Object);
    Slot<Fn>(model_, Pick(lt::model_slot::DirtyAllNodeTransforms, lt::fear2::model_slot::DirtyAllNodeTransforms))(Self(model_), model);
}

void* Engine::GetSocketAddress() const {
    if (generation_ != lt::Generation::Fear2) throw std::logic_error("only F.E.A.R. 2's body is told by its socket");
    return Slot<void*>(model_, lt::fear2::model_slot::GetSocket);
}

void* Engine::GetSocketTransformAddress() const {
    if (generation_ != lt::Generation::Fear2) throw std::logic_error("only F.E.A.R. 2's eye socket reads are detoured");
    return Slot<void*>(model_, lt::fear2::model_slot::GetSocketTransform);
}

void* Engine::SceneViewAddress() const { return Slot<void*>(renderer_, lt::fear2::renderer_slot::SceneView); }
void* Engine::SceneAgainAddress() const { return Slot<void*>(renderer_, lt::fear2::renderer_slot::SceneAgain); }
void* Engine::RenderSceneAddress() const { return Slot<void*>(renderer_, lt::fear2::renderer_slot::RenderScene); }
void* Engine::RenderCameraAddress() const { return Slot<void*>(renderer_, lt::renderer_slot::RenderCamera); }
void* Engine::WorldPosToScreenPosAddress() const { return Slot<void*>(renderer_, lt::renderer_slot::WorldPosToScreenPos); }

}  // namespace uht::lithtech
