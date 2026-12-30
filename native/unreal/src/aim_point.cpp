// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim_point.h"

#include <windows.h>

#include <array>
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>

#include "pose_applier.h"
#include "process_event_hook.h"

namespace uht::aim_point {
namespace {

namespace log = ::cameraunlock::logging;

Traced* g_traced = nullptr;

std::ptrdiff_t ObjectField(const ue::Discovery& d, const cu::Reflection& refl, const char* cls, const char* name) {
    const std::uintptr_t at = d.objects.FindPath(std::string("/Script/Engine.") + cls);
    const auto field = at ? refl.Find(at, name) : std::nullopt;
    if (!field || field->type != "ObjectProperty") throw std::runtime_error(std::string(cls) + "." + name + " is not a reflected object");
    return field->offset;
}

}  // namespace

Traced::Traced(const ue::Discovery& discovery, const cu::Reflection& refl, const view::Scene& scene, const profile::AimPoint& p)
    : d_(discovery), scene_(scene), traced_(p.traced), function_(refl, discovery.processEvent, p.function) {
    if (g_traced) throw std::logic_error("a second aim point");
    if (!scene.TellsPlayersApart()) throw std::runtime_error("the build does not say whose weapon it is that asks");
    for (const cu::Field& f : refl.Properties(discovery.objects.FindPath(p.function)))
        if (!cu::NameMatches(p.traced, f.name) && !cu::NameMatches("ReturnValue", f.name))
            throw std::runtime_error(p.function + " also takes " + f.name + ", which a second call would leave out");
    const cu::Field& flag = function_.Param(p.traced, sizeof(bool));
    std::int32_t byte = 0;
    if (flag.type != "BoolProperty" || !refl.BoolBit(flag, byte, block_.mask)) throw std::runtime_error(p.function + ": " + p.traced + " is not a bool");
    const cu::Field& point = function_.Param("ReturnValue", 3 * discovery.layout.realSize);
    block_.traced = static_cast<std::size_t>(byte);
    block_.point = static_cast<std::size_t>(point.offset);
    block_.bytes = static_cast<std::size_t>(point.size);
    instigator_ = ObjectField(discovery, refl, "Actor", "Instigator");
    controller_ = ObjectField(discovery, refl, "Pawn", "Controller");
    g_traced = this;
    process_event::CallAfter(discovery.processEvent, discovery.objects.FindPath(p.function), &Traced::After);
}

// The function is a component's of the weapon, whose instigator is who holds it.
int Traced::PlayerOf(std::uintptr_t component) const {
    const auto& mem = *d_.objects.mem;
    const std::uintptr_t weapon = d_.objects.Outer(component);
    const std::uintptr_t pawn = weapon ? mem.Ptr(weapon + static_cast<std::uintptr_t>(instigator_)) : 0;
    const std::uintptr_t controller = pawn ? mem.Ptr(pawn + static_cast<std::uintptr_t>(controller_)) : 0;
    return controller ? scene_.LocalPlayerOf(controller) : -1;
}

cu::FVector Traced::Ask(std::uintptr_t component, bool traced) const {
    cu::ScriptFunction::Frame f(function_);
    f.Set(traced_, traced);
    f.Call(component);
    if (d_.layout.realSize == sizeof(double)) return f.Get<cu::FVector>("ReturnValue");
    const auto v = f.Get<std::array<float, 3>>("ReturnValue");
    return {v[0], v[1], v[2]};
}

std::optional<Shot> Traced::Now() {
    const std::uintptr_t component = asker_.Take(GetTickCount64(), [&](std::uintptr_t c, std::int32_t index) { return cu::Live(d_.objects, c, index); });
    if (!component) return std::nullopt;
    asking_ = true;
    const cu::FVector at = Ask(component, true), end = Ask(component, false);
    asking_ = false;
    return Shot{at, std::hypot(at.X - end.X, at.Y - end.Y, at.Z - end.Z) > 1};
}

void Traced::After(std::uintptr_t self, void* params) {
    Traced& t = *g_traced;
    if (t.asking_) return;
    const auto players = [&] {
        const int player = t.PlayerOf(self);
        if (player == 0) t.asker_.Note(self, t.d_.objects.mem->Or0<std::int32_t>(self + cu::kUObjectIndex), GetTickCount64());
        return player >= 0 && uht::view::TrackingEnabled();
    };
    Answer(t.block_, static_cast<std::uint8_t*>(params), players,
           [&](std::uint8_t* point) {
               cu::ScriptFunction::Frame again(t.function_);
               again.Set(t.traced_, true);
               again.Call(self);
               static std::atomic<bool> said = false;
               if (!said.exchange(true)) log::Line("crosshair: the game projects it from where %s ends its trace", t.function_.Path().c_str());
               std::memcpy(point, again.Bytes("ReturnValue"), t.block_.bytes);
           });
}

}  // namespace uht::aim_point
