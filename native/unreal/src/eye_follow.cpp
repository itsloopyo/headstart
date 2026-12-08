// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eye_follow.h"

#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>
#include <cameraunlock/unreal/ue_params.h>

namespace uht::eye {
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

bool Same(const cu::FVector& a, const cu::FVector& b) { return a.X == b.X && a.Y == b.Y && a.Z == b.Z; }

// FLinearColor: four floats on every engine version.
struct LinearColor {
    float r, g, b, a;
};

}  // namespace

Followers::Followers(const ue::Discovery& discovery, const cu::Reflection& refl) : d_(discovery), refl_(refl) {
    const auto pe = discovery.processEvent;
    setVector_ = cu::ScriptFunction(refl, pe, "/Script/Engine.MaterialInstanceDynamic:SetVectorParameterValue");
    stringToName_ = cu::ScriptFunction(refl, pe, "/Script/Engine.KismetStringLibrary:Conv_StringToName");
    getLocation_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_GetComponentLocation");
    setLocation_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_SetWorldLocation");
    collision_ = cu::ScriptFunction(refl, pe, "/Script/Engine.PrimitiveComponent:GetCollisionEnabled");
    stringLibrary_ = discovery.objects.FindPath("/Script/Engine.Default__KismetStringLibrary");
    if (!stringLibrary_) throw std::runtime_error("the KismetStringLibrary default object is not loaded");
    if (stringToName_.Param("InString").size != 16)
        throw std::runtime_error("KismetStringLibrary:Conv_StringToName does not take a 16-byte FString");
    if (stringToName_.Param("ReturnValue").size != setVector_.Param("ParameterName").size)
        throw std::runtime_error("Conv_StringToName's FName is not the size SetVectorParameterValue takes");
    if (setVector_.Param("Value").size != static_cast<std::int32_t>(sizeof(LinearColor)))
        throw std::runtime_error("MaterialInstanceDynamic:SetVectorParameterValue does not take a 16-byte LinearColor");
    if (collision_.Param("ReturnValue").size != 1)
        throw std::runtime_error("PrimitiveComponent:GetCollisionEnabled does not return one byte");
    real_ = static_cast<std::size_t>(setLocation_.Param("NewLocation").size) / 3;
    if (real_ != 4 && real_ != 8) throw std::runtime_error("SceneComponent:K2_SetWorldLocation's NewLocation is not a vector");
    setLocation_.Param("bSweep", sizeof(bool));
    setLocation_.Param("bTeleport", sizeof(bool));
    if (static_cast<std::size_t>(getLocation_.Param("ReturnValue").size) != real_ * 3)
        throw std::runtime_error("SceneComponent:K2_GetComponentLocation does not return the vector K2_SetWorldLocation takes");
}

Followers::Kept Followers::KeepOf(std::uintptr_t object) const {
    if (!object) return {};
    return {object, d_.objects.mem->Or0<std::int32_t>(object + cu::kUObjectIndex)};
}

std::uintptr_t Followers::LiveOf(const Kept& k) const {
    if (!k.object) return 0;
    return cu::Live(d_.objects, k.object, k.index) ? k.object : 0;
}

void Followers::Keep(const std::vector<std::pair<std::uintptr_t, const std::string*>>& materials,
                     const std::vector<Anchor>& anchors) {
    keptMaterials_.clear();
    keptAnchors_.clear();
    for (const auto& [material, parameter] : materials) keptMaterials_.emplace_back(KeepOf(material), parameter);
    for (const Anchor& a : anchors) keptAnchors_.emplace_back(KeepOf(a.component), a.expected);
}

void Followers::Again(const cu::FVector& cleanEye, const cu::FVector& drawnEye) {
    againMaterials_.clear();
    againAnchors_.clear();
    for (const auto& [kept, parameter] : keptMaterials_) againMaterials_.emplace_back(LiveOf(kept), parameter);
    for (const auto& [kept, expected] : keptAnchors_) againAnchors_.push_back({LiveOf(kept), expected});
    Frame(againMaterials_, againAnchors_, cleanEye, drawnEye);
}

bool Followers::Is(std::uintptr_t object, const char* className) const {
    const cu::Objects& o = d_.objects;
    for (std::uintptr_t c = o.Class(object); c; c = refl_.Super(c))
        if (o.Name(c) == className) return true;
    return false;
}

const std::vector<std::uint8_t>& Followers::NameOf(const std::string& text) {
    if (const auto it = names_.find(text); it != names_.end()) return it->second;
    return names_.emplace(text, cu::NameOfString(stringToName_, stringLibrary_, text)).first->second;
}

void Followers::Refuse(std::uintptr_t object, const std::string& why) {
    if (refused_.insert(object).second)
        log::Line("eye: %s is not kept with the drawn eye: %s", d_.objects.PathName(object).c_str(), why.c_str());
}

bool Followers::Dynamic(std::uintptr_t material) {
    if (Is(material, "MaterialInstanceDynamic")) return true;
    Refuse(material, "it is not a MaterialInstanceDynamic");
    return false;
}

bool Followers::Movable(std::uintptr_t component) {
    if (!Is(component, "PrimitiveComponent")) {
        Refuse(component, "it is not a PrimitiveComponent");
        return false;
    }
    cu::ScriptFunction::Frame c(collision_);
    c.Call(component);
    // Moving it would move something the world collides with.
    if (c.Get<std::uint8_t>("ReturnValue") != 0) {
        Refuse(component, "it has collision");
        return false;
    }
    return true;
}

bool Followers::Safe(const std::vector<std::pair<std::uintptr_t, const std::string*>>& materials,
                     const std::vector<Anchor>& anchors) {
    bool safe = true;
    for (const auto& m : materials)
        if (m.first && !Dynamic(m.first)) safe = false;
    for (const Anchor& anchor : anchors) {
        if (!anchor.component) {
            safe = safe && !anchor.expected;
            continue;
        }
        if (!Movable(anchor.component)) safe = false;
    }
    return safe;
}

cu::FVector Followers::LocationOf(std::uintptr_t component) const {
    cu::ScriptFunction::Frame f(getLocation_);
    f.Call(component);
    return cu::GetVector(f, "ReturnValue", real_);
}

void Followers::MoveTo(std::uintptr_t component, const cu::FVector& to) const {
    cu::ScriptFunction::Frame f(setLocation_);
    cu::SetVector(f, "NewLocation", real_, to);
    f.Set("bSweep", false);
    f.Set("bTeleport", true);
    f.Call(component);
}

void Followers::Frame(const std::vector<std::pair<std::uintptr_t, const std::string*>>& materials,
                      const std::vector<Anchor>& anchors, const cu::FVector& cleanEye, const cu::FVector& drawnEye) {
    ++frame_;
    for (const auto& [material, parameter] : materials) {
        if (!material) continue;
        if (!Dynamic(material)) continue;
        cu::ScriptFunction::Frame f(setVector_);
        const std::vector<std::uint8_t>& name = NameOf(*parameter);
        f.SetBytes("ParameterName", name.data(), name.size());
        f.Set("Value", LinearColor{static_cast<float>(drawnEye.X), static_cast<float>(drawnEye.Y),
                                   static_cast<float>(drawnEye.Z), 1.0f});
        f.Call(material);
        if (told_.insert(material).second)
            log::Line("eye: %s's %s follows the drawn eye", d_.objects.PathName(material).c_str(), parameter->c_str());
    }
    const cu::FVector lean{drawnEye.X - cleanEye.X, drawnEye.Y - cleanEye.Y, drawnEye.Z - cleanEye.Z};
    for (const Anchor& anchor : anchors) {
        const std::uintptr_t component = anchor.component;
        if (!component) continue;
        if (!Movable(component)) continue;
        const cu::FVector now = LocationOf(component);
        const std::int32_t index = KeepOf(component).index;
        Anchored& a = anchored_[component];
        if (a.index != index) a = Anchored{};
        a.index = index;
        // Where it is now is the game's own placement unless it still holds
        // what was written: a repeat render call in the same frame must not add
        // the lean twice, and a placement of the game's is kept as the base.
        if (a.frame == 0 || !Same(now, a.written)) a.base = now;
        a.frame = frame_;
        const cu::FVector wanted{a.base.X + lean.X, a.base.Y + lean.Y, a.base.Z + lean.Z};
        if (Same(wanted, now)) {
            a.written = now;
            continue;
        }
        MoveTo(component, wanted);
        // What the engine holds after the write, so a float build's rounding
        // still reads back as ours next frame.
        a.written = LocationOf(component);
        if (told_.insert(component).second)
            log::Line("eye: %s is kept in front of the drawn eye", d_.objects.PathName(component).c_str());
    }
    // A component not seen this frame is gone from the scene or the profile's
    // path no longer reaches it; its slot may hold another object next time.
    // One still live and still where it was moved to goes back to where the game had it.
    for (auto it = anchored_.begin(); it != anchored_.end();) {
        if (it->second.frame == frame_) {
            ++it;
            continue;
        }
        const Anchored& a = it->second;
        if (cu::Live(d_.objects, it->first, a.index) && !Same(a.base, a.written) && Same(LocationOf(it->first), a.written)) {
            MoveTo(it->first, a.base);
            log::Line("eye: %s is no longer kept in front of the drawn eye; it is back where the game had it",
                      d_.objects.PathName(it->first).c_str());
        }
        it = anchored_.erase(it);
    }
}

}  // namespace uht::eye
