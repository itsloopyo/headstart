// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "own_scope.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>

#include "ue_engine.h"

namespace uht::eyes {
namespace {

namespace cu = ::cameraunlock::unreal;

constexpr std::int32_t kMostMaterials = 256;
constexpr int kMostParents = 16;

template <class T>
T& At(std::uintptr_t object, std::int32_t offset) {
    return *reinterpret_cast<T*>(object + static_cast<std::uintptr_t>(offset));
}

template <class Each>
void ForEach(const MaterialList& list, std::uintptr_t component, const Each& each) {
    const auto data = At<std::uintptr_t>(component, list.at);
    const auto count = At<std::int32_t>(component, list.at + static_cast<std::int32_t>(sizeof(std::uintptr_t)));
    if (!data || count <= 0 || count > kMostMaterials) return;
    for (std::int32_t i = 0; i < count; ++i) {
        const std::uintptr_t entry = data + static_cast<std::uintptr_t>(i) * static_cast<std::uintptr_t>(list.stride);
        each(i, At<std::uintptr_t>(entry, list.object), At<float>(entry, list.weight));
    }
}

}  // namespace

HeldMaterials::HeldMaterials(const MaterialList& list, std::vector<std::uintptr_t> components, const std::function<bool(std::uintptr_t)>& named)
    : list_(list) {
    for (const std::uintptr_t component : components)
        ForEach(list_, component, [&](std::int32_t entry, std::uintptr_t material, float& weight) {
            if (!material || weight == 0 || !named(material)) return;
            held_.push_back({component, material, entry, std::exchange(weight, 0.0f)});
        });
}

HeldMaterials::~HeldMaterials() {
    for (const Held& h : held_)
        ForEach(list_, h.component, [&](std::int32_t entry, std::uintptr_t material, float& weight) {
            if (entry == h.entry && material == h.material && weight == 0) weight = h.weight;
        });
}

OwnScope::OwnScope(const cu::Reflection& refl, std::string material) : refl_(refl), name_(std::move(material)) {
    const auto object = [&](const char* path) {
        const std::uintptr_t o = refl.Objs().FindPath(path);
        if (!o) throw std::runtime_error(std::string(path) + " is not loaded");
        return o;
    };
    const auto field = [&](std::uintptr_t type, const char* name, const char* sort) {
        const auto f = refl.Find(type, name);
        if (!f || f->type != sort) throw std::runtime_error(refl.Objs().Name(type) + " has no " + name + " that is a " + sort);
        return *f;
    };
    component_ = object("/Script/Engine.PostProcessComponent");
    instance_ = object("/Script/Engine.MaterialInstance");
    // Unreal 5 says ObjectPtrProperty for some of what 4 says ObjectProperty for.
    const auto parent = refl.Find(instance_, "Parent");
    if (!parent || parent->size != static_cast<std::int32_t>(sizeof(std::uintptr_t))) throw std::runtime_error("MaterialInstance has no Parent");
    parent_ = parent->offset;
    const cu::Field settings = field(component_, "Settings", "StructProperty");
    const cu::Field all = field(refl.PropertyStruct(settings), "WeightedBlendables", "StructProperty");
    const cu::Field array = field(refl.PropertyStruct(all), "Array", "ArrayProperty");
    const std::uintptr_t entry = object("/Script/Engine.WeightedBlendable");
    const auto held = refl.Find(entry, "Object");
    if (!held || held->size != static_cast<std::int32_t>(sizeof(std::uintptr_t))) throw std::runtime_error("WeightedBlendable has no Object");
    list_ = {settings.offset + all.offset + array.offset, refl.StructSize(entry), field(entry, "Weight", "FloatProperty").offset, held->offset};
    if (list_.stride < held->offset + held->size) throw std::runtime_error("a WeightedBlendable of " + std::to_string(list_.stride) + " bytes");
}

bool OwnScope::Named(std::uintptr_t material) const {
    const cu::Objects& objects = refl_.Objs();
    for (int up = 0; material && up < kMostParents; ++up) {
        if (objects.Name(material) == name_) return true;
        if (!refl_.IsA(objects.Class(material), instance_)) return false;
        material = At<std::uintptr_t>(material, parent_);
    }
    return false;
}

HeldMaterials OwnScope::Hold(std::uintptr_t pawn, std::int32_t index) {
    const cu::Objects& objects = refl_.Objs();
    const auto live = [&](const Component& c) { return cu::Live(objects, c.object, c.index); };
    if (!pawn || !cu::Live(objects, pawn, index)) {
        pawn_ = 0;
        of_.clear();
    } else if (pawn != pawn_ || index != pawnIndex_ || !std::ranges::all_of(of_, live)) {
        pawn_ = pawn;
        pawnIndex_ = index;
        of_.clear();
        objects.ForEach([&](std::uintptr_t o) {
            if (objects.Outer(o) == pawn && refl_.IsA(objects.Class(o), component_)) of_.push_back({o, At<std::int32_t>(o, cu::kUObjectIndex)});
            return false;
        });
        if (of_.empty() && !std::exchange(saidNone_, true))
            ::cameraunlock::logging::Line("vr: the pawn has no post process component that could draw %s", name_.c_str());
    }
    std::vector<std::uintptr_t> all;
    for (const Component& c : of_) all.push_back(c.object);
    return HeldMaterials(list_, std::move(all), [&](std::uintptr_t material) {
        if (!Named(material)) return false;
        if (!std::exchange(said_, true)) ::cameraunlock::logging::Line("vr: the game's own scope, %s, is not drawn in the headset", name_.c_str());
        return true;
    });
}

}  // namespace uht::eyes
