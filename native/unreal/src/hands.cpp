// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hands.h"

#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>
#include <cameraunlock/unreal/ue_params.h>

namespace uht::hands {
namespace {

namespace log = ::cameraunlock::logging;

}  // namespace

Grower::Grower(const ue::Discovery& discovery, const cu::Reflection& refl) : Places(discovery, refl) {
    const auto parent = refl.Find(discovery.objects.FindPath("/Script/Engine.SceneComponent"), "AttachParent");
    if (!parent) throw std::runtime_error("SceneComponent.AttachParent is not reflected");
    attachParent_ = parent->offset;
}

void Grower::Grow(const std::vector<std::uintptr_t>& components, const cu::FVector& eye, double by) {
    const cu::Objects& o = d_.objects;
    std::erase_if(kept_, [&](const auto& k) { return !cu::Live(o, k.first, k.second.index); });
    const auto top = Topmost(components, [&](std::uintptr_t c) { return o.mem->Ptr(c + static_cast<std::uintptr_t>(attachParent_)); });
    for (const std::uintptr_t component : top) {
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
        set.Call(component);
        SetScale(component, {k.own.scale.X * by, k.own.scale.Y * by, k.own.scale.Z * by});
    }
}

void Grower::PutBack() {
    for (auto& [component, k] : kept_) {
        if (!k.grown || !cu::Live(d_.objects, component, k.index)) continue;
        k.grown = false;
        // Whatever moved it since did so from where it was grown to, and that would be grown again.
        PlaceOwn(component, k.own);
        SetScale(component, k.own.scale);
        k.left = ReadRelative(component);
    }
}

}  // namespace uht::hands
