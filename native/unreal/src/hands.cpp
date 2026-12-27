// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hands.h"

#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>
#include <cameraunlock/unreal/ue_params.h>

namespace uht::hands {
namespace {

namespace log = ::cameraunlock::logging;

}  // namespace

Grower::Grower(const ue::Discovery& discovery, const cu::Reflection& refl) : Places(discovery, refl), refl_(refl) {
    const std::uintptr_t scene = discovery.objects.FindPath("/Script/Engine.SceneComponent");
    const auto parent = refl.Find(scene, "AttachParent"), children = refl.Find(scene, "AttachChildren");
    if (!parent || !children) throw std::runtime_error("SceneComponent.AttachParent or AttachChildren is not reflected");
    attachParent_ = parent->offset;
    attachChildren_ = children->offset;
    primitive_ = discovery.objects.FindPath("/Script/Engine.PrimitiveComponent");
    collision_ = cu::ScriptFunction(refl, discovery.processEvent, "/Script/Engine.PrimitiveComponent:GetCollisionEnabled");
    if (!primitive_ || collision_.Param("ReturnValue").size != 1)
        throw std::runtime_error("PrimitiveComponent:GetCollisionEnabled does not return one byte");
    for (const cu::ScriptFunction* set : {&setWorld_, &setRelative_}) set->Param("bTeleport", sizeof(bool));
}

std::vector<std::uintptr_t> Grower::ChildrenOf(std::uintptr_t component) const {
    const auto& mem = *d_.objects.mem;
    const std::uintptr_t array = component + static_cast<std::uintptr_t>(attachChildren_);
    const std::uintptr_t data = mem.Ptr(array);
    const auto count = mem.Or0<std::int32_t>(array + sizeof(std::uintptr_t));
    std::vector<std::uintptr_t> children;
    for (std::int32_t i = 0; data && i < count; ++i) children.push_back(mem.Ptr(data + static_cast<std::uintptr_t>(i) * sizeof(std::uintptr_t)));
    return children;
}

bool Grower::Collides(std::uintptr_t component) const {
    std::uintptr_t c = d_.objects.Class(component);
    while (c && c != primitive_) c = refl_.Super(c);
    if (!c) return false;
    cu::ScriptFunction::Frame f(collision_);
    f.Call(component);
    return f.Get<std::uint8_t>("ReturnValue") != 0;
}

void Grower::Grow(const std::vector<std::uintptr_t>& components, const cu::FVector& eye, double by) {
    const cu::Objects& o = d_.objects;
    std::erase_if(kept_, [&](const auto& k) { return !cu::Live(o, k.first, k.second.index); });
    const auto top = Topmost(components, [&](std::uintptr_t c) { return o.mem->Ptr(c + static_cast<std::uintptr_t>(attachParent_)); });
    for (const std::uintptr_t component : top) {
        if (const std::uintptr_t hit = Colliding(component, [&](std::uintptr_t c) { return ChildrenOf(c); }, [&](std::uintptr_t c) { return Collides(c); })) {
            const auto index = o.mem->Or0<std::int32_t>(component + cu::kUObjectIndex);
            if (const auto [at, first] = refused_.try_emplace(component, index); first || std::exchange(at->second, index) != index)
                log::Line("vr: %s stays as small as the game draws it: %s has collision", o.PathName(component).c_str(), o.PathName(hit).c_str());
            continue;
        }
        const auto [at, first] = kept_.try_emplace(component);
        Kept& k = at->second;
        const follow::Relative now = ReadRelative(component);
        if (first) {
            k.index = o.mem->Or0<std::int32_t>(component + cu::kUObjectIndex);
            k.left = k.own = now;
            log::Line("vr: %s is drawn %.2f times as large and as far off for the eyes", o.PathName(component).c_str(), by);
        }
        k.own = OwnPlace(now, k.own, k.left);
        cu::ScriptFunction::Frame place(getLocation_);
        place.Call(component);
        cu::ScriptFunction::Frame facing(getRotation_);
        facing.Call(component);
        k.grown = true;
        cu::ScriptFunction::Frame set(setWorld_);
        cu::SetVector(set, "NewLocation", real_, Grown(eye, cu::GetVector(place, "ReturnValue", real_), by));
        cu::SetVector(set, "NewRotation", real_, cu::GetVector(facing, "ReturnValue", real_));
        set.Set("bTeleport", true);
        set.Call(component);
        SetScale(component, {k.own.scale.X * by, k.own.scale.Y * by, k.own.scale.Z * by});
    }
}

void Grower::PutBack() {
    for (auto& [component, k] : kept_) {
        if (!k.grown || !cu::Live(d_.objects, component, k.index)) continue;
        k.grown = false;
        // Whatever moved it since did so from where it was grown to, and that would be grown again.
        PlaceOwn(component, k.own, true);
        SetScale(component, k.own.scale);
        k.left = ReadRelative(component);
    }
}

}  // namespace uht::hands
