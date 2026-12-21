// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "body_copy.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>

#include "body_copy_map.h"

namespace uht::first_person {
namespace {

namespace log = ::cameraunlock::logging;

constexpr std::int32_t kMostBones = 2048;
constexpr std::int32_t kMostMaterials = 256;
// ESpawnActorCollisionHandlingMethod::AlwaysSpawn and
// EAttachmentRule::SnapToTarget, by their place in EngineTypes.h (5.8). Not
// read off the enums: in A Way Out (4.17) each holds two arrays that could be
// its names.
constexpr std::uint8_t kAlwaysSpawn = 1, kSnapToTarget = 2;
// SetForcedLOD counts from 1, and 0 lets the engine choose.
constexpr std::int32_t kFullDetail = 1;

std::uintptr_t PointerAt(std::uintptr_t at) { return *reinterpret_cast<const std::uintptr_t*>(at); }

}  // namespace

BodyCopy::BodyCopy(const ue::Discovery& discovery, const cu::Reflection& refl, std::string head, std::string spare)
    : d_(discovery), refl_(refl), head_(std::move(head)), spare_(std::move(spare)), playerHidden_(discovery, refl) {
    struct Param {
        const char* name;
        std::size_t size;
    };
    const auto fn = [&](const char* path, std::initializer_list<Param> params) {
        cu::ScriptFunction f(refl, discovery.processEvent, path);
        for (const Param& p : params) f.Param(p.name, p.size);
        return f;
    };
    constexpr std::size_t kObject = sizeof(std::uintptr_t), kInt = sizeof(std::int32_t), kBool = 1, kByte = 1;
    beginSpawn_ = fn("/Script/Engine.GameplayStatics:BeginDeferredActorSpawnFromClass",
                     {{"WorldContextObject", kObject}, {"ActorClass", kObject}, {"CollisionHandlingOverride", kByte},
                      {"Owner", kObject}, {"ReturnValue", kObject}});
    const auto transform = static_cast<std::size_t>(beginSpawn_.Param("SpawnTransform").size);
    if (transform != 48 && transform != 96)
        throw std::runtime_error("an FTransform of " + std::to_string(transform) + " bytes, not 48 or 96");
    finishSpawn_ = fn("/Script/Engine.GameplayStatics:FinishSpawningActor", {{"Actor", kObject}, {"SpawnTransform", transform}});
    setReplicates_ = fn("/Script/Engine.Actor:SetReplicates", {{"bInReplicates", kBool}});
    enableCollision_ = fn("/Script/Engine.Actor:SetActorEnableCollision", {{"bNewActorEnableCollision", kBool}});
    setMesh_ = fn("/Script/Engine.SkinnedMeshComponent:SetSkeletalMesh", {{"NewMesh", kObject}, {"bReinitPose", kBool}});
    setMaster_ = fn("/Script/Engine.SkinnedMeshComponent:SetMasterPoseComponent", {{"NewMasterBoneComponent", kObject}});
    forceLod_ = fn("/Script/Engine.SkinnedMeshComponent:SetForcedLOD", {{"InNewForcedLOD", kInt}});
    attach_ = fn("/Script/Engine.SceneComponent:K2_AttachToComponent",
                 {{"Parent", kObject}, {"LocationRule", kByte}, {"RotationRule", kByte}, {"ScaleRule", kByte}});
    castShadow_ = fn("/Script/Engine.PrimitiveComponent:SetCastShadow", {{"NewCastShadow", kBool}});
    onlyOwnerSee_ = fn("/Script/Engine.PrimitiveComponent:SetOnlyOwnerSee", {{"bNewOnlyOwnerSee", kBool}});
    setMaterial_ = fn("/Script/Engine.PrimitiveComponent:SetMaterial", {{"ElementIndex", kInt}, {"Material", kObject}});
    isVisible_ = fn("/Script/Engine.SceneComponent:IsVisible", {{"ReturnValue", kBool}});
    hiddenInGame_ = fn("/Script/Engine.SceneComponent:SetHiddenInGame", {{"NewHidden", kBool}});
    numBones_ = fn("/Script/Engine.SkinnedMeshComponent:GetNumBones", {{"ReturnValue", kInt}});
    boneName_ = fn("/Script/Engine.SkinnedMeshComponent:GetBoneName", {{"BoneIndex", kInt}});
    const auto name = static_cast<std::size_t>(boneName_.Param("ReturnValue").size);
    parentBone_ = fn("/Script/Engine.SkinnedMeshComponent:GetParentBone", {{"BoneName", name}, {"ReturnValue", name}});
    hideBone_ = fn("/Script/Engine.SkinnedMeshComponent:HideBoneByName", {{"BoneName", name}, {"PhysBodyOption", kByte}});
    unhideBone_ = fn("/Script/Engine.SkinnedMeshComponent:UnHideBoneByName", {{"BoneName", name}});
    nameSize_ = name;
    physBodyNone_ = cu::EnumByte(discovery.objects, "/Script/Engine.EPhysBodyOp", "PBO_None");
    const auto object = [&](const char* path) {
        const std::uintptr_t o = discovery.objects.FindPath(path);
        if (!o) throw std::runtime_error(std::string(path) + " is not loaded");
        return o;
    };
    const auto offset = [&](std::uintptr_t cls, const char* name, const char* type) {
        const auto f = refl.Find(cls, name);
        if (!f || f->type != type)
            throw std::runtime_error(discovery.objects.Name(cls) + " has no " + type + " " + name);
        return static_cast<std::size_t>(f->offset);
    };
    statics_ = object("/Script/Engine.Default__GameplayStatics");
    actorClass_ = object("/Script/Engine.SkeletalMeshActor");
    componentClass_ = object("/Script/Engine.SkeletalMeshComponent");
    component_ = offset(actorClass_, "SkeletalMeshComponent", "ObjectProperty");
    asset_ = offset(componentClass_, "SkeletalMesh", "ObjectProperty");
    materials_ = offset(componentClass_, "OverrideMaterials", "ArrayProperty");
    forcedLod_ = offset(componentClass_, "ForcedLodModel", "IntProperty");
    destroy_ = object("/Script/Engine.Actor:K2_DestroyActor");
    const auto flag = [&](const char* path, const char* name) {
        const std::uintptr_t cls = object(path);
        const auto f = refl.Find(cls, name);
        Flag bit;
        if (!f || !refl.BoolBit(*f, bit.byte, bit.mask))
            throw std::runtime_error(discovery.objects.Name(cls) + "'s " + name + " is not a reflected bool");
        return bit;
    };
    casts_ = flag("/Script/Engine.PrimitiveComponent", "CastShadow");
    castsHidden_ = flag("/Script/Engine.PrimitiveComponent", "bCastHiddenShadow");
    actorHidden_ = flag("/Script/Engine.Actor", "bHidden");
    log::Line("first person: the body stays whole, and its own player sees a copy of it with %s and the bones under it "
              "following %s, hidden on the body", head_.c_str(), spare_.c_str());
}

BodyCopy::Ref BodyCopy::RefTo(std::uintptr_t object) {
    return {object, *reinterpret_cast<const std::int32_t*>(object + cu::kUObjectIndex)};
}

bool BodyCopy::Flag::In(std::uintptr_t object) const {
    return (*reinterpret_cast<const std::uint8_t*>(object + static_cast<std::uintptr_t>(byte)) & mask) != 0;
}

void BodyCopy::CastHidden(std::uintptr_t mesh, bool on) const {
    if (castsHidden_.In(mesh) == on) return;
    *reinterpret_cast<std::uint8_t*>(mesh + static_cast<std::uintptr_t>(castsHidden_.byte)) ^= castsHidden_.mask;
    // The renderer reads the flag when the mesh is next made anew for it, which
    // SetCastShadow asks for when it changes something.
    const bool casts = casts_.In(mesh);
    for (const bool to : {!casts, casts}) {
        cu::ScriptFunction::Frame f(castShadow_);
        f.Set("NewCastShadow", to);
        f.Call(mesh);
    }
}

void BodyCopy::ForceLod(std::uintptr_t mesh, std::int32_t lod) const {
    cu::ScriptFunction::Frame f(forceLod_);
    f.Set("InNewForcedLOD", lod);
    f.Call(mesh);
}

std::int32_t BodyCopy::ForcedLod(std::uintptr_t mesh) const {
    return *reinterpret_cast<const std::int32_t*>(mesh + forcedLod_);
}

bool BodyCopy::Live(const Ref& r) const { return r.object && cu::Live(d_.objects, r.object, r.index); }

std::vector<std::uintptr_t> BodyCopy::Materials(std::uintptr_t mesh) const {
    const std::uintptr_t data = PointerAt(mesh + materials_);
    const auto num = *reinterpret_cast<const std::int32_t*>(mesh + materials_ + sizeof(std::uintptr_t));
    if (!data || num <= 0 || num > kMostMaterials) return {};
    const auto* at = reinterpret_cast<const std::uintptr_t*>(data);
    return {at, at + num};
}

bool BodyCopy::ReadBones(std::uintptr_t mesh, std::vector<std::vector<std::uint8_t>>& fnames,
                         std::vector<std::string>& names, std::vector<int>& parents) {
    cu::ScriptFunction::Frame count(numBones_);
    count.Call(mesh);
    const auto bones = count.Get<std::int32_t>("ReturnValue");
    if (bones <= 0 || bones > kMostBones) return false;
    std::unordered_map<std::string, int> index;
    const auto text = [&](const std::uint8_t* name) {
        return cu::FNameToString(*d_.objects.mem, d_.objects.names, reinterpret_cast<std::uintptr_t>(name));
    };
    for (std::int32_t i = 0; i < bones; ++i) {
        cu::ScriptFunction::Frame f(boneName_);
        f.Set("BoneIndex", i);
        f.Call(mesh);
        const std::uint8_t* name = f.Bytes("ReturnValue");
        fnames.emplace_back(name, name + nameSize_);
        names.push_back(text(name));
        index.emplace(names.back(), i);
    }
    for (std::int32_t i = 0; i < bones; ++i) {
        cu::ScriptFunction::Frame f(parentBone_);
        f.SetBytes("BoneName", fnames[static_cast<std::size_t>(i)].data(), nameSize_);
        f.Call(mesh);
        const auto it = index.find(text(f.Bytes("ReturnValue")));
        const int parent = it == index.end() ? -1 : it->second;
        if (parent >= i) return false;
        parents.push_back(parent);
    }
    return true;
}

bool BodyCopy::MapHead(Copy& c, std::string& why) {
    std::vector<std::vector<std::uint8_t>> fnames;
    std::vector<std::string> names;
    std::vector<int> parents;
    if (!ReadBones(c.mesh.object, fnames, names, parents)) {
        why = "its bones do not read";
        return false;
    }
    const auto find = [&](const std::string& bone) {
        for (std::size_t i = 0; i < names.size(); ++i)
            if (_stricmp(names[i].c_str(), bone.c_str()) == 0) return static_cast<int>(i);
        return -1;
    };
    const int head = find(head_), spare = find(spare_);
    if (head < 0 || spare < 0) {
        why = "it has no " + (head < 0 ? head_ : spare_) + " bone";
        return false;
    }
    c.map = HeadlessMap(parents, head, spare, why);
    if (c.map.empty()) return false;
    const auto at = FindBoneMap(*d_.objects.mem, c.component.object, static_cast<std::size_t>(refl_.StructSize(componentClass_)),
                                c.map.size(), why);
    if (!at) return false;
    c.mapAt = *at;
    c.spare = fnames[static_cast<std::size_t>(spare)];
    cu::ScriptFunction::Frame f(hideBone_);
    f.SetBytes("BoneName", c.spare.data(), c.spare.size());
    f.Set("PhysBodyOption", physBodyNone_);
    f.Call(c.mesh.object);
    return KeepMap(c);
}

bool BodyCopy::KeepMap(const Copy& c) const {
    const auto& map = *reinterpret_cast<const BoneMapArray*>(c.component.object + c.mapAt);
    if (!map.data || map.num != static_cast<std::int32_t>(c.map.size())) return false;
    const std::size_t bytes = c.map.size() * sizeof(std::int32_t);
    auto* const at = reinterpret_cast<void*>(map.data);
    if (std::memcmp(at, c.map.data(), bytes) != 0) std::memcpy(at, c.map.data(), bytes);
    return true;
}

bool BodyCopy::Make(Copy& c, std::uintptr_t controller, std::uintptr_t pawn, std::uintptr_t mesh, std::string& why) {
    c.controller = RefTo(controller);
    c.pawn = RefTo(pawn);
    c.mesh = RefTo(mesh);
    c.asset = PointerAt(mesh + asset_);
    c.castHidden = castsHidden_.In(mesh);
    if (!c.asset) {
        why = "it has no skeletal mesh";
        return false;
    }
    // The transform is the identity: the copy is attached to the body below.
    std::vector<std::uint8_t> place(static_cast<std::size_t>(beginSpawn_.Param("SpawnTransform").size));
    const bool doubles = place.size() == 96;
    const auto one = [&](std::size_t real) {
        const double d = 1;
        const float s = 1;
        std::memcpy(place.data() + real * (doubles ? 8 : 4), doubles ? static_cast<const void*>(&d) : &s, doubles ? 8 : 4);
    };
    for (const std::size_t real : {3u, 8u, 9u, 10u}) one(real);
    cu::ScriptFunction::Frame spawn(beginSpawn_);
    spawn.Set("WorldContextObject", pawn);
    spawn.Set("ActorClass", actorClass_);
    spawn.SetBytes("SpawnTransform", place.data(), place.size());
    spawn.Set("CollisionHandlingOverride", kAlwaysSpawn);
    spawn.Set("Owner", pawn);
    spawn.Call(statics_);
    const auto actor = spawn.Get<std::uintptr_t>("ReturnValue");
    if (!actor) {
        why = "the game made no actor for it";
        return false;
    }
    c.actor = RefTo(actor);
    const auto flag = [](const cu::ScriptFunction& fn, const char* param, std::uintptr_t object, bool value) {
        cu::ScriptFunction::Frame f(fn);
        f.Set(param, value);
        f.Call(object);
    };
    // An online game's host would send the copy to the other player.
    flag(setReplicates_, "bInReplicates", actor, false);
    flag(enableCollision_, "bNewActorEnableCollision", actor, false);
    cu::ScriptFunction::Frame finish(finishSpawn_);
    finish.Set("Actor", actor);
    finish.SetBytes("SpawnTransform", place.data(), place.size());
    finish.Call(statics_);
    const std::uintptr_t component = PointerAt(actor + component_);
    if (!component) {
        why = "the actor made for it has no mesh component";
        return false;
    }
    c.component = RefTo(component);
    flag(castShadow_, "NewCastShadow", component, false);
    flag(onlyOwnerSee_, "bNewOnlyOwnerSee", component, true);
    cu::ScriptFunction::Frame dress(setMesh_);
    dress.Set("NewMesh", c.asset);
    dress.Set("bReinitPose", true);
    dress.Call(component);
    if (PointerAt(component + asset_) != c.asset) {
        why = "the copy did not take its skeletal mesh";
        return false;
    }
    cu::ScriptFunction::Frame attach(attach_);
    attach.Set("Parent", mesh);
    attach.Set("LocationRule", kSnapToTarget);
    attach.Set("RotationRule", kSnapToTarget);
    attach.Set("ScaleRule", kSnapToTarget);
    attach.Call(component);
    cu::ScriptFunction::Frame master(setMaster_);
    master.Set("NewMasterBoneComponent", mesh);
    master.Call(component);
    if (!MapHead(c, why)) return false;
    Follow(c);
    c.listed = playerHidden_.Hide(controller, mesh, why);
    return c.listed;
}

void BodyCopy::Follow(Copy& c) {
    // The copy is drawn at the body's level of detail, which the engine picks
    // from the views that draw the body, and this player's does not.
    if (const std::int32_t lod = ForcedLod(c.mesh.object); lod != kFullDetail) {
        c.lod = lod;
        ForceLod(c.mesh.object, kFullDetail);
    }
    std::vector<std::uintptr_t> now = Materials(c.mesh.object);
    // A slot the body no longer overrides goes back to the asset's material.
    now.resize((std::max)(now.size(), c.materials.size()));
    for (std::size_t i = 0; i < now.size(); ++i) {
        if ((i < c.materials.size() ? c.materials[i] : 0) == now[i]) continue;
        cu::ScriptFunction::Frame f(setMaterial_);
        f.Set("ElementIndex", static_cast<std::int32_t>(i));
        f.Set("Material", now[i]);
        f.Call(c.component.object);
    }
    c.materials = std::move(now);
    cu::ScriptFunction::Frame shows(isVisible_);
    shows.Call(c.mesh.object);
    const bool hidden = !shows.Get<bool>("ReturnValue") || actorHidden_.In(c.pawn.object);
    // In a view whose list hides it, a mesh casts its shadow only by
    // bCastHiddenShadow. The flag also makes a mesh the game hides cast one,
    // so it goes back while the game hides this one.
    if (hidden == c.shadowKept) {
        CastHidden(c.mesh.object, !hidden || c.castHidden);
        c.shadowKept = !hidden;
    }
    if (hidden == c.hidden) return;
    cu::ScriptFunction::Frame f(hiddenInGame_);
    f.Set("NewHidden", hidden);
    f.Call(c.component.object);
    c.hidden = hidden;
}

void BodyCopy::Remove(Copy& c) {
    if (Live(c.mesh)) {
        if (c.listed && Live(c.controller)) playerHidden_.Show(c.controller.object, c.mesh.object);
        // A level no longer as it was set here is the game's own since, and stays.
        if (c.lod && ForcedLod(c.mesh.object) == kFullDetail) ForceLod(c.mesh.object, *c.lod);
        if (c.shadowKept) CastHidden(c.mesh.object, c.castHidden);
        if (!c.spare.empty()) {
            cu::ScriptFunction::Frame f(unhideBone_);
            f.SetBytes("BoneName", c.spare.data(), c.spare.size());
            f.Call(c.mesh.object);
        }
    }
    if (Live(c.actor)) {
        using ProcessEvent = void(__fastcall*)(std::uintptr_t, std::uintptr_t, void*);
        reinterpret_cast<ProcessEvent>(d_.processEvent)(c.actor.object, destroy_, nullptr);
    }
}

bool BodyCopy::Update(int player, std::uintptr_t controller, std::uintptr_t pawn, std::uintptr_t mesh, bool atEye) {
    const std::uint64_t now = GetTickCount64();
    std::optional<Copy>& held = copies_[static_cast<std::size_t>(player)];
    CopyTries& tries = tries_[static_cast<std::size_t>(player)];
    const CopyTries::Body body = mesh ? CopyTries::Body{mesh, RefTo(mesh).index, PointerAt(mesh + asset_)} : CopyTries::Body{};
    std::string why;
    if (held) {
        const bool same = atEye && controller == held->controller.object && pawn == held->pawn.object &&
                          body == CopyTries::Body{held->mesh.object, held->mesh.index, held->asset};
        const bool stands = same && Live(held->mesh) && Live(held->pawn) && Live(held->controller) && Live(held->actor) &&
                            Live(held->component) && PointerAt(held->component.object + asset_) == held->asset;
        if (stands && KeepMap(*held) && playerHidden_.Hide(controller, mesh, why)) {
            Follow(*held);
            return true;
        }
        Remove(*held);
        held.reset();
        log::Line("first person: player %d sees the whole body again", player + 1);
        if (same) tries.Failed(body, now);
    }
    if (!atEye) tries.Clear();
    if (!atEye || !mesh || !tries.May(body, now)) return false;
    Copy made;
    if (!Make(made, controller, pawn, mesh, why)) {
        Remove(made);
        tries.Failed(body, now);
        log::Line("first person: no copy of player %d's body, %s: %s", player + 1, d_.objects.Name(mesh).c_str(), why.c_str());
        return false;
    }
    log::Line("first person: player %d sees a copy of %s (%s) without its head; the body keeps it for shadows, mirrors and "
              "the other players", player + 1, d_.objects.Name(mesh).c_str(), d_.objects.Name(made.asset).c_str());
    held = std::move(made);
    return true;
}

}  // namespace uht::first_person
