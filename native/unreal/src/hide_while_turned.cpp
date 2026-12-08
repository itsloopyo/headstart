// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hide_while_turned.h"

#include <algorithm>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

namespace uht::hide_while_turned {
namespace {

namespace log = ::cameraunlock::logging;

// How many meshes' bones are remembered before the lot is forgotten.
constexpr std::size_t kMostMeshes = 16;

std::string Joined(const std::vector<std::string>& v) {
    std::string out;
    for (const std::string& s : v) out += (out.empty() ? "" : ", ") + s;
    return out;
}

}  // namespace

Hider::Hider(const ue::Discovery& discovery, const cu::Reflection& refl, const profile::HideWhileTurned& section)
    : d_(discovery), refl_(refl), section_(section) {
    const std::uintptr_t pe = discovery.processEvent;
    numBones_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:GetNumBones");
    boneName_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:GetBoneName");
    isBoneHidden_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:IsBoneHiddenByName");
    hideBone_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:HideBoneByName");
    unhideBone_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:UnHideBoneByName");
    // bHiddenInGame, not SetVisibility's bVisible: the game hides and shows its
    // arms by visibility, and that stays the game's.
    setHiddenInGame_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:SetHiddenInGame");
    // Every parameter is looked up now, so a build that names one differently fails here, not inside the view hook.
    nameSize_ = static_cast<std::size_t>(boneName_.Param("ReturnValue").size);
    numBones_.Param("ReturnValue", sizeof(std::int32_t));
    boneName_.Param("BoneIndex", sizeof(std::int32_t));
    isBoneHidden_.Param("BoneName", nameSize_);
    isBoneHidden_.Param("ReturnValue", sizeof(bool));
    hideBone_.Param("BoneName", nameSize_);
    hideBone_.Param("PhysBodyOption", sizeof(physBodyNone_));
    // PBO_None: hiding a bone leaves its physics body alone.
    physBodyNone_ = cu::EnumByte(discovery.objects, "/Script/Engine.EPhysBodyOp", "PBO_None");
    unhideBone_.Param("BoneName", nameSize_);
    setHiddenInGame_.Param("NewHidden", sizeof(bool));
    setHiddenInGame_.Param("bPropagateToChildren", sizeof(bool));
    const std::uintptr_t scene = discovery.objects.FindPath("/Script/Engine.SceneComponent");
    staticMeshComponent_ = discovery.objects.FindPath("/Script/Engine.StaticMeshComponent");
    if (!scene || !staticMeshComponent_) throw std::runtime_error("SceneComponent or StaticMeshComponent is not loaded");
    const auto children = refl.Find(scene, "AttachChildren");
    const auto hiddenInGame = refl.Find(scene, "bHiddenInGame");
    const auto asset = refl.Find(staticMeshComponent_, "StaticMesh");
    if (!children || !hiddenInGame || !asset)
        throw std::runtime_error(
            "SceneComponent.AttachChildren, SceneComponent.bHiddenInGame or StaticMeshComponent.StaticMesh is not reflected");
    if (!refl.BoolBit(*hiddenInGame, hiddenInGameByte_, hiddenInGameMask_))
        throw std::runtime_error("SceneComponent.bHiddenInGame is not a bool property");
    attachChildren_ = children->offset;
    staticMesh_ = asset->offset;
    log::Line("hide while turned: on %s, bones [%s] and attached static meshes [%s], past %.1f degrees of turn",
              section_.mesh.text.c_str(), Joined(section_.bones).c_str(), Joined(section_.attached).c_str(), section_.beyondDeg);
}

void Hider::Log(const std::string& line) {
    if (line == logged_) return;
    logged_ = line;
    log::Line("hide while turned: %s", line.c_str());
}

bool Hider::Alive(std::uintptr_t mesh, std::int32_t index) const {
    // The object array, not the object's own memory, which still reads as it was once freed.
    return cu::ObjectAt(*d_.objects.mem, d_.objects.array, index) == mesh;
}

bool Hider::HiddenInGame(std::uintptr_t component) const {
    return (d_.objects.mem->Or0<std::uint8_t>(component + static_cast<std::uintptr_t>(hiddenInGameByte_)) & hiddenInGameMask_) != 0;
}

void Hider::SetHiddenInGame(std::uintptr_t component, bool hidden) {
    cu::ScriptFunction::Frame f(setHiddenInGame_);
    f.Set("NewHidden", hidden);
    f.Set("bPropagateToChildren", false);
    f.Call(component);
}

const std::vector<Hider::Name>& Hider::Bones(std::uintptr_t mesh, std::int32_t index) {
    if (const auto it = meshes_.find(mesh); it != meshes_.end() && it->second.first == index) return it->second.second;
    // Every load leaves its characters' meshes behind.
    if (meshes_.size() >= kMostMeshes) meshes_.clear();
    auto& [cachedIndex, names] = meshes_[mesh];
    cachedIndex = index;
    names.clear();
    if (section_.bones.empty()) return names;
    cu::ScriptFunction::Frame count(numBones_);
    count.Call(mesh);
    const std::int32_t bones = count.Get<std::int32_t>("ReturnValue");
    std::vector<bool> found(section_.bones.size(), false);
    std::string all;
    for (std::int32_t i = 0; i < bones; ++i) {
        cu::ScriptFunction::Frame f(boneName_);
        f.Set("BoneIndex", i);
        f.Call(mesh);
        const std::uint8_t* name = f.Bytes("ReturnValue");
        const std::string text = cu::FNameToString(*d_.objects.mem, d_.objects.names, reinterpret_cast<std::uintptr_t>(name));
        all += (all.empty() ? "" : ", ") + text;
        for (std::size_t b = 0; b < section_.bones.size(); ++b) {
            // FNames compare without case, as the engine's bone lookups do.
            if (found[b] || _stricmp(text.c_str(), section_.bones[b].c_str()) != 0) continue;
            found[b] = true;
            names.emplace_back(name, name + nameSize_);
        }
    }
    std::string missing;
    for (std::size_t b = 0; b < section_.bones.size(); ++b)
        if (!found[b]) missing += (missing.empty() ? "" : ", ") + section_.bones[b];
    if (missing.empty())
        Log("found every bone in " + d_.objects.Name(mesh) + " (" + d_.objects.ClassName(mesh) + ")");
    else
        Log(d_.objects.Name(mesh) + " has no " + missing + "; its bones are " + all);
    return names;
}

std::vector<std::uintptr_t> Hider::Attached(std::uintptr_t mesh) const {
    std::vector<std::uintptr_t> out;
    if (section_.attached.empty()) return out;
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const std::uintptr_t array = mesh + static_cast<std::uintptr_t>(attachChildren_);
    const std::uintptr_t data = mem.Ptr(array);
    const std::int32_t count = mem.Or0<std::int32_t>(array + 8);
    for (std::int32_t i = 0; data && i < count; ++i) {
        const std::uintptr_t child = mem.Ptr(data + static_cast<std::uintptr_t>(i) * sizeof(std::uintptr_t));
        if (!child || !refl_.IsA(d_.objects.Class(child), staticMeshComponent_)) continue;
        const std::uintptr_t asset = mem.Ptr(child + static_cast<std::uintptr_t>(staticMesh_));
        if (!asset) continue;
        const std::string name = d_.objects.Name(asset);
        for (const std::string& pattern : section_.attached)
            if (cu::NameMatches(pattern, name)) {
                out.push_back(child);
                break;
            }
    }
    return out;
}

void Hider::Hide(Hidden& h) {
    for (const Name& name : Bones(h.mesh, h.index)) {
        cu::ScriptFunction::Frame hidden(isBoneHidden_);
        hidden.SetBytes("BoneName", name.data(), name.size());
        hidden.Call(h.mesh);
        if (hidden.Get<bool>("ReturnValue")) continue;
        cu::ScriptFunction::Frame f(hideBone_);
        f.SetBytes("BoneName", name.data(), name.size());
        f.Set("PhysBodyOption", physBodyNone_);
        f.Call(h.mesh);
        h.bones.push_back(name);
    }
    for (const std::uintptr_t c : Attached(h.mesh)) {
        if (HiddenInGame(c)) continue;
        SetHiddenInGame(c, true);
        h.attached.push_back(c);
    }
    if (loggedHide_ != h.mesh)
        Log("hid " + std::to_string(h.bones.size()) + " bones and " + std::to_string(h.attached.size()) +
            " attached meshes on " + d_.objects.Name(h.mesh) + " (logged once a mesh)");
    loggedHide_ = h.mesh;
}

void Hider::Show(const Hidden& h) {
    for (const Name& name : h.bones) {
        cu::ScriptFunction::Frame f(unhideBone_);
        f.SetBytes("BoneName", name.data(), name.size());
        f.Call(h.mesh);
    }
    // Only what is still attached: a component the game has dropped since may be gone.
    std::size_t shown = 0;
    for (const std::uintptr_t c : Attached(h.mesh))
        if (std::find(h.attached.begin(), h.attached.end(), c) != h.attached.end()) {
            SetHiddenInGame(c, false);
            ++shown;
        }
    if (loggedShow_ != h.mesh)
        Log("showed " + std::to_string(h.bones.size()) + " bones and " + std::to_string(shown) + " attached meshes on " +
            d_.objects.Name(h.mesh) + " again (logged once a mesh)");
    loggedShow_ = h.mesh;
}

void Hider::Frame(int player, std::uintptr_t mesh, bool posed, double turnedDeg) {
    Hidden& h = hidden_[static_cast<std::size_t>(player)];
    const std::int32_t index = mesh ? *reinterpret_cast<const std::int32_t*>(mesh + cu::kUObjectIndex) : -1;
    if (h.mesh && (h.mesh != mesh || h.index != index)) {
        if (Alive(h.mesh, h.index)) {
            Show(h);
            Log("the path no longer reads " + d_.objects.Name(h.mesh) + "; its parts are shown again");
        } else {
            Log("the mesh its parts were hidden on is gone");
        }
        h = Hidden{};
    }
    if (!mesh) return;
    const bool hidden = h.mesh != 0;
    const bool turned = posed && turnedDeg > (hidden ? section_.beyondDeg - kShowMarginDeg : section_.beyondDeg);
    if (turned == hidden) return;
    if (hidden) {
        Show(h);
        h = Hidden{};
        return;
    }
    h = Hidden{mesh, index, {}, {}};
    Hide(h);
}

}  // namespace uht::hide_while_turned
