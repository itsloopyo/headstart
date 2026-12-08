// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "first_person.h"

#include <algorithm>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_params.h>

namespace uht::first_person {
namespace {

namespace log = ::cameraunlock::logging;

// How many meshes' bones are remembered before the lot is forgotten.
constexpr std::size_t kMostMeshes = 16;

}  // namespace

Eye::Eye(const ue::Discovery& discovery, const cu::Reflection& refl, const profile::FirstPerson& section)
    : d_(discovery), section_(section) {
    const std::uintptr_t pe = discovery.processEvent;
    numBones_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:GetNumBones");
    boneName_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:GetBoneName");
    socketLocation_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:GetSocketLocation");
    hideBone_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:HideBoneByName");
    unhideBone_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:UnHideBoneByName");
    nameSize_ = static_cast<std::size_t>(boneName_.Param("ReturnValue").size);
    real_ = cu::RealOf(socketLocation_, "ReturnValue", 3);
    numBones_.Param("ReturnValue", sizeof(std::int32_t));
    boneName_.Param("BoneIndex", sizeof(std::int32_t));
    socketLocation_.Param("InSocketName", nameSize_);
    hideBone_.Param("BoneName", nameSize_);
    hideBone_.Param("PhysBodyOption", sizeof(physBodyNone_));
    // PBO_None: hiding a bone leaves its physics body alone.
    physBodyNone_ = cu::EnumByte(discovery.objects, "/Script/Engine.EPhysBodyOp", "PBO_None");
    unhideBone_.Param("BoneName", nameSize_);
    if (!section_.hideComponents.empty()) {
        const std::uintptr_t primitive = discovery.objects.FindPath("/Script/Engine.PrimitiveComponent");
        if (!primitive) throw std::runtime_error("/Script/Engine.PrimitiveComponent is not loaded");
        ComponentCalls c;
        c.hiddenInGame = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:SetHiddenInGame");
        c.hiddenInGame.Param("NewHidden", 1);
        c.hiddenInGame.Param("bPropagateToChildren", 1);
        const auto hidden = refl.Find(primitive, "bHiddenInGame");
        if (!hidden || !refl.BoolBit(*hidden, c.hiddenInGameByte, c.hiddenInGameMask))
            throw std::runtime_error("PrimitiveComponent's bHiddenInGame is not a reflected bool");
        // Keeping a hidden part's shadow is not worth first person: The Ascent's
        // build has no SetCastHiddenShadow, and requiring it turned first
        // person off there.
        const auto shadow = refl.Find(primitive, "bCastHiddenShadow");
        c.keepsShadow = shadow && refl.BoolBit(*shadow, c.castHiddenShadowByte, c.castHiddenShadowMask);
        constexpr const char* kShadowCall = "/Script/Engine.PrimitiveComponent:SetCastHiddenShadow";
        if (c.keepsShadow && discovery.objects.FindPath(kShadowCall)) {
            c.castHiddenShadow = cu::ScriptFunction(refl, pe, kShadowCall);
            c.castHiddenShadow.Param("NewCastHiddenShadow", 1);
            c.shadowCall = true;
        }
        if (!c.keepsShadow)
            log::Line("first person: this build's PrimitiveComponent reflects no bCastHiddenShadow, so a part hidden from the player casts no shadow");
        else if (!c.shadowCall)
            log::Line("first person: this build has no SetCastHiddenShadow, so a hidden part keeps its shadow by its bCastHiddenShadow flag, set before it is hidden");
        componentCalls_ = std::move(c);
    }
    const std::uintptr_t controller = discovery.objects.FindPath("/Script/Engine.Controller");
    if (!controller) throw std::runtime_error("/Script/Engine.Controller is not loaded");
    const auto rotation = refl.Find(controller, "ControlRotation");
    if (!rotation) throw std::runtime_error("Controller.ControlRotation is not reflected");
    controlRotation_ = rotation->offset;
    log::Line("first person: the eye sits on %s's %s bone, %.2f m right, %.2f up and %.2f forward, facing %s; %s, %s",
              section_.body.text.c_str(), section_.bone.c_str(), section_.eyeOffsetM[0], section_.eyeOffsetM[1],
              section_.eyeOffsetM[2],
              section_.facing == profile::FirstPerson::Facing::Camera ? "the game camera's pitch and yaw, rolled level"
                                                                      : "the controller's ControlRotation",
              section_.fov > 0 ? ("vertical FOV " + std::to_string(section_.fov)).c_str() : "the game's FOV",
              section_.startOn ? "on from the start" : "off until its hotkey");
}

void Eye::Log(const std::string& line) {
    if (line == logged_) return;
    logged_ = line;
    log::Line("first person: %s", line.c_str());
}

const std::vector<std::uint8_t>* Eye::Bone(std::uintptr_t mesh) {
    const std::int32_t index = *reinterpret_cast<const std::int32_t*>(mesh + cu::kUObjectIndex);
    if (const auto it = meshes_.find(mesh); it != meshes_.end() && it->second.index == index)
        return it->second.bone.empty() ? nullptr : &it->second.bone;
    // Every load leaves its characters' meshes behind.
    if (meshes_.size() >= kMostMeshes) meshes_.clear();
    Mesh& m = meshes_[mesh];
    m = Mesh{index, {}};
    cu::ScriptFunction::Frame count(numBones_);
    count.Call(mesh);
    const std::int32_t bones = count.Get<std::int32_t>("ReturnValue");
    // A mesh asked during a load can have no bones yet (Hogwarts Legacy, run h3): ask again next frame
    // instead of keeping "no head bone" for the mesh's life.
    if (bones == 0) {
        meshes_.erase(mesh);
        Log(d_.objects.Name(mesh) + " has no bones yet");
        return nullptr;
    }
    std::string all;
    for (std::int32_t i = 0; i < bones; ++i) {
        cu::ScriptFunction::Frame f(boneName_);
        f.Set("BoneIndex", i);
        f.Call(mesh);
        const std::uint8_t* name = f.Bytes("ReturnValue");
        const std::string text = cu::FNameToString(*d_.objects.mem, d_.objects.names, reinterpret_cast<std::uintptr_t>(name));
        // FNames compare without case, as the engine's bone lookups do.
        if (_stricmp(text.c_str(), section_.bone.c_str()) == 0) {
            m.bone.assign(name, name + nameSize_);
            Log("found " + text + ", bone " + std::to_string(i) + " of " + std::to_string(bones) + " in " +
                d_.objects.Name(mesh) + " (" + d_.objects.ClassName(mesh) + ")");
            return &m.bone;
        }
        all += (all.empty() ? "" : ", ") + text;
    }
    Log("no " + section_.bone + " bone in " + d_.objects.Name(mesh) + "; its bones are " + all);
    return nullptr;
}

cu::FRotator Eye::ControlRotation(std::uintptr_t controller) const {
    const std::uintptr_t r = controller + static_cast<std::uintptr_t>(controlRotation_);
    if (real_ == 8) {
        const auto* d = reinterpret_cast<const double*>(r);
        return {d[0], d[1], 0.0};
    }
    const auto* f = reinterpret_cast<const float*>(r);
    return {f[0], f[1], 0.0};
}

bool Eye::Place(std::uintptr_t mesh, const cu::FRotator& facing, cu::FVector& location) {
    const std::vector<std::uint8_t>* name = Bone(mesh);
    if (!name) return false;
    cu::ScriptFunction::Frame at(socketLocation_);
    at.SetBytes("InSocketName", name->data(), name->size());
    at.Call(mesh);
    const cu::FVector bone = cu::GetVector(at, "ReturnValue", real_);
    location = section_.facing == profile::FirstPerson::Facing::Camera
                   ? EyeAt(bone, facing.Pitch, facing.Yaw, section_.eyeOffsetM)
                   : EyeAt(bone, facing.Yaw, section_.eyeOffsetM);
    return true;
}

void Eye::Show(const Hidden& h) {
    cu::ScriptFunction::Frame f(unhideBone_);
    f.SetBytes("BoneName", h.bone.data(), h.bone.size());
    f.Call(h.mesh);
}

void Eye::Hide(int player, std::uintptr_t mesh, bool drawn) {
    Hidden& h = hidden_[static_cast<std::size_t>(player)];
    const std::int32_t index = mesh ? *reinterpret_cast<const std::int32_t*>(mesh + cu::kUObjectIndex) : -1;
    if (h.mesh && (h.mesh != mesh || h.index != index)) {
        if (cu::Live(d_.objects, h.mesh, h.index)) {
            Show(h);
            Log("the character's body is no longer " + d_.objects.Name(h.mesh) + "; showed " + section_.bone + " on it again");
        } else {
            Log("the mesh the head was hidden on is gone");
        }
        h = Hidden{};
    }
    if (!mesh || drawn == (h.mesh != 0)) return;
    if (!drawn) {
        Show(h);
        h = Hidden{};
        Log("showed " + section_.bone + " on " + d_.objects.Name(mesh) + " again");
        return;
    }
    const std::vector<std::uint8_t>* name = Bone(mesh);
    if (!name) return;
    cu::ScriptFunction::Frame f(hideBone_);
    f.SetBytes("BoneName", name->data(), name->size());
    f.Set("PhysBodyOption", physBodyNone_);
    f.Call(mesh);
    h = Hidden{mesh, index, *name};
    Log("hid " + section_.bone + " on " + d_.objects.Name(mesh));
}

void Eye::HideComponents(int player, const std::vector<std::uintptr_t>& components, bool drawn) {
    std::vector<HiddenComponent>& hidden = hiddenComponents_[static_cast<std::size_t>(player)];
    const ComponentCalls& c = *componentCalls_;
    const auto set = [](const cu::ScriptFunction& fn, const char* param, std::uintptr_t component, bool value) {
        cu::ScriptFunction::Frame f(fn);
        f.Set(param, value);
        f.Call(component);
    };
    const auto flag = [](std::uintptr_t component, std::int32_t byte, std::uint8_t mask) {
        return (*reinterpret_cast<const std::uint8_t*>(component + static_cast<std::uintptr_t>(byte)) & mask) != 0;
    };
    // Before SetHiddenInGame, whose redraw carries a flag written directly.
    const auto shadow = [&](std::uintptr_t component, bool value) {
        if (!c.keepsShadow) return;
        if (c.shadowCall) {
            set(c.castHiddenShadow, "NewCastHiddenShadow", component, value);
            return;
        }
        auto* byte = reinterpret_cast<std::uint8_t*>(component + static_cast<std::uintptr_t>(c.castHiddenShadowByte));
        *byte = value ? static_cast<std::uint8_t>(*byte | c.castHiddenShadowMask) : static_cast<std::uint8_t>(*byte & ~c.castHiddenShadowMask);
    };
    const auto wanted = [&](std::uintptr_t component) {
        return drawn && std::find(components.begin(), components.end(), component) != components.end();
    };
    for (auto it = hidden.begin(); it != hidden.end();) {
        const bool live = cu::Live(d_.objects, it->component, it->index);
        if (live && wanted(it->component)) {
            ++it;
            continue;
        }
        if (live) {
            // A flag no longer as it was set here is the game's own since, and stays.
            if (c.keepsShadow && flag(it->component, c.castHiddenShadowByte, c.castHiddenShadowMask))
                shadow(it->component, it->castHiddenShadow);
            if (flag(it->component, c.hiddenInGameByte, c.hiddenInGameMask))
                set(c.hiddenInGame, "NewHidden", it->component, it->hiddenInGame);
            Log("showed " + d_.objects.Name(it->component) + " again");
        } else {
            Log("a component hidden from the player is gone");
        }
        it = hidden.erase(it);
    }
    if (!drawn) return;
    for (const std::uintptr_t component : components) {
        if (std::any_of(hidden.begin(), hidden.end(), [&](const HiddenComponent& h) { return h.component == component; }))
            continue;
        hidden.push_back({component, *reinterpret_cast<const std::int32_t*>(component + cu::kUObjectIndex),
                          flag(component, c.hiddenInGameByte, c.hiddenInGameMask),
                          c.keepsShadow && flag(component, c.castHiddenShadowByte, c.castHiddenShadowMask)});
        shadow(component, true);
        set(c.hiddenInGame, "NewHidden", component, true);
        Log("hid " + d_.objects.Name(component) + (c.keepsShadow ? ", its shadow kept" : ""));
    }
}

}  // namespace uht::first_person
