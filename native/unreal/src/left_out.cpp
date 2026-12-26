// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "left_out.h"

#include <format>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>

namespace uht::eyes {

namespace cu = ::cameraunlock::unreal;

LeftOut::LeftOut(const ue::Discovery& discovery, const cu::Reflection& refl)
    : d_(discovery),
      refl_(refl),
      hidden_(discovery, refl),
      list_({
          [this](Part p) { return cu::Live(d_.objects, p.object, p.index); },
          [this](std::uintptr_t controller, std::uintptr_t component) { return hidden_.Holds(controller, component); },
          [this](std::uintptr_t controller, std::uintptr_t component, std::string& why) { return hidden_.Hide(controller, component, why); },
          [this](std::uintptr_t controller, std::uintptr_t component) { hidden_.Show(controller, component); },
      }) {
    const std::uintptr_t scene = discovery.objects.FindPath("/Script/Engine.SceneComponent");
    primitive_ = discovery.objects.FindPath("/Script/Engine.PrimitiveComponent");
    if (!scene || !primitive_) throw std::runtime_error("SceneComponent or PrimitiveComponent is not loaded");
    const auto attached = refl.Find(scene, "AttachChildren");
    if (!attached || attached->type != "ArrayProperty") throw std::runtime_error("SceneComponent has no AttachChildren array");
    attached_ = static_cast<std::uintptr_t>(attached->offset);
}

void LeftOut::Frame(std::uintptr_t controller, const std::vector<std::uintptr_t>& components, const std::string& missing) {
    std::vector<Part> parts;
    for (const std::uintptr_t c : WithAttached(components, [this](std::uintptr_t at) { return AttachedTo(at); }))
        if (refl_.IsA(d_.objects.Class(c), primitive_)) parts.push_back(PartAt(c));
    const std::string why = list_.Frame(PartAt(controller), parts);
    if (std::exchange(saidMissing_, missing) != missing && !missing.empty())
        ::cameraunlock::logging::Line("3d: %s, so [stereo] without leaves it drawn", missing.c_str());
    if (!why.empty()) Say(std::format("{} of the {} parts [stereo] without names are not drawn; the rest stay, as {}", list_.Ours(), parts.size(), why));
    else if (!parts.empty()) Say(std::format("the {} parts [stereo] without names are not drawn", parts.size()));
    else if (!components.empty()) Say("what [stereo] without names has nothing in it that is drawn");
    else if (!said_.empty()) Say("what [stereo] without names is drawn as the game has it");
}

Part LeftOut::PartAt(std::uintptr_t object) const {
    return {object, d_.objects.mem->Or0<std::int32_t>(object + cu::kUObjectIndex)};
}

std::vector<std::uintptr_t> LeftOut::AttachedTo(std::uintptr_t component) const {
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const std::uintptr_t data = mem.Ptr(component + attached_);
    const std::int32_t count = data ? mem.Or0<std::int32_t>(component + attached_ + sizeof(std::uintptr_t)) : 0;
    std::vector<std::uintptr_t> children;
    for (std::int32_t n = 0; n < count; ++n) children.push_back(mem.Ptr(data + static_cast<std::uintptr_t>(n) * sizeof(std::uintptr_t)));
    return children;
}

void LeftOut::Say(const std::string& what) {
    if (std::exchange(said_, what) != what) ::cameraunlock::logging::Line("3d: %s", what.c_str());
}

}  // namespace uht::eyes
