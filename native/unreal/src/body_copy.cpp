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
    : d_(discovery), refl_(refl), head_(std::move(head)), spare_(std::move(spare)) {
    try {
        playerHidden_.emplace(discovery, refl);
    } catch (const std::exception& e) {
        log::Line("first person: the body is hidden from its owner, and not by the player's own list: %s", e.what());
    }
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
    ownerNoSee_ = fn("/Script/Engine.PrimitiveComponent:SetOwnerNoSee", {{"bNewOwnerNoSee", kBool}});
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
    groups_ = flag("/Script/Engine.PrimitiveComponent", "bLightAttachmentsAsGroup");
    actorHidden_ = flag("/Script/Engine.Actor", "bHidden");
    ownerNoSees_ = flag("/Script/Engine.PrimitiveComponent", "bOwnerNoSee");
    log::Line("first person: the body stays whole, and its own player sees a copy of it with %s and the bones under it "
              "following %s, hidden on the body; an unseen copy casts its shadow there", head_.c_str(), spare_.c_str());
}

BodyCopy::Ref BodyCopy::RefTo(std::uintptr_t object) {
    return {object, *reinterpret_cast<const std::int32_t*>(object + cu::kUObjectIndex)};
}

void BodyCopy::Group(std::uintptr_t mesh, bool on) const {
    if (groups_.In(mesh) == on) return;
    groups_.Set(mesh, on);
    // The renderer reads the flag when the mesh is next made anew for it, which
    // SetCastShadow asks for when it changes something.
    const bool casts = casts_.In(mesh);
    for (const bool to : {!casts, casts}) Switch(castShadow_, "NewCastShadow", mesh, to);
}

void BodyCopy::Switch(const cu::ScriptFunction& fn, const char* param, std::uintptr_t object, bool on) {
    cu::ScriptFunction::Frame f(fn);
    f.Set(param, on);
    f.Call(object);
}

void BodyCopy::ForceLod(std::uintptr_t mesh, std::int32_t lod) const {
    cu::ScriptFunction::Frame f(forceLod_);
    f.Set("InNewForcedLOD", lod);
    f.Call(mesh);
}

std::int32_t BodyCopy::ForcedLod(std::uintptr_t mesh) const {
    return *reinterpret_cast<const std::int32_t*>(mesh + forcedLod_);
}

bool BodyCopy::Stands(const Double& d, std::uintptr_t asset) const {
    return Live(d.actor) && Live(d.component) && PointerAt(d.component.object + asset_) == asset;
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
    const auto at = FindBoneMap(*d_.objects.mem, c.seen.component.object, static_cast<std::size_t>(refl_.StructSize(componentClass_)),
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
    const auto& map = *reinterpret_cast<const BoneMapArray*>(c.seen.component.object + c.mapAt);
    if (!map.data || map.num != static_cast<std::int32_t>(c.map.size())) return false;
    const std::size_t bytes = c.map.size() * sizeof(std::int32_t);
    auto* const at = reinterpret_cast<void*>(map.data);
    if (std::memcmp(at, c.map.data(), bytes) != 0) std::memcpy(at, c.map.data(), bytes);
    return true;
}

bool BodyCopy::Spawn(Double& out, std::uintptr_t pawn, std::uintptr_t mesh, std::uintptr_t asset, std::string& why) {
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
    out.actor = RefTo(actor);
    // An online game's host would send the copy to the other player.
    Switch(setReplicates_, "bInReplicates", actor, false);
    Switch(enableCollision_, "bNewActorEnableCollision", actor, false);
    cu::ScriptFunction::Frame finish(finishSpawn_);
    finish.Set("Actor", actor);
    finish.SetBytes("SpawnTransform", place.data(), place.size());
    finish.Call(statics_);
    const std::uintptr_t component = PointerAt(actor + component_);
    if (!component) {
        why = "the actor made for it has no mesh component";
        return false;
    }
    out.component = RefTo(component);
    Switch(castShadow_, "NewCastShadow", component, false);
    cu::ScriptFunction::Frame dress(setMesh_);
    dress.Set("NewMesh", asset);
    dress.Set("bReinitPose", true);
    dress.Call(component);
    if (PointerAt(component + asset_) != asset) {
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
    return true;
}

bool BodyCopy::Make(Copy& c, std::uintptr_t controller, std::uintptr_t pawn, std::uintptr_t mesh, std::string& why) {
    c.controller = RefTo(controller);
    c.pawn = RefTo(pawn);
    c.mesh = RefTo(mesh);
    c.asset = PointerAt(mesh + asset_);
    if (!c.asset) {
        why = "it has no skeletal mesh";
        return false;
    }
    if (!Spawn(c.seen, pawn, mesh, c.asset, why) || !Spawn(c.shadow, pawn, mesh, c.asset, why)) return false;
    Switch(onlyOwnerSee_, "bNewOnlyOwnerSee", c.seen.component.object, true);
    // Kept from its owner and from everyone else.
    Switch(onlyOwnerSee_, "bNewOnlyOwnerSee", c.shadow.component.object, true);
    Switch(ownerNoSee_, "bNewOwnerNoSee", c.shadow.component.object, true);
    castsHidden_.Set(c.shadow.component.object, true);
    c.group = groups_.In(mesh);
    Group(mesh, false);
    if (!MapHead(c, why)) return false;
    Follow(c);
    if (!playerHidden_ && ownerNoSees_.In(mesh)) {
        why = "the game keeps it from its owner already";
        return false;
    }
    c.listed = HideBody(c, why);
    return c.listed;
}

bool BodyCopy::HideBody(const Copy& c, std::string& why) {
    if (playerHidden_) return playerHidden_->Hide(c.controller.object, c.mesh.object, why);
    if (!ownerNoSees_.In(c.mesh.object)) Switch(ownerNoSee_, "bNewOwnerNoSee", c.mesh.object, true);
    return true;
}

void BodyCopy::ShowBody(const Copy& c) {
    if (!playerHidden_) Switch(ownerNoSee_, "bNewOwnerNoSee", c.mesh.object, false);
    else if (Live(c.controller)) playerHidden_->Show(c.controller.object, c.mesh.object);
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
        for (const Double* d : {&c.seen, &c.shadow}) {
            cu::ScriptFunction::Frame f(setMaterial_);
            f.Set("ElementIndex", static_cast<std::int32_t>(i));
            f.Set("Material", now[i]);
            f.Call(d->component.object);
        }
    }
    c.materials = std::move(now);
    cu::ScriptFunction::Frame shows(isVisible_);
    shows.Call(c.mesh.object);
    const bool hidden = !shows.Get<bool>("ReturnValue") || actorHidden_.In(c.pawn.object);
    // The renderer reads the shadow copy's bCastHiddenShadow as it takes this on.
    if (const bool casts = !hidden && casts_.In(c.mesh.object); casts != c.casts) {
        Switch(castShadow_, "NewCastShadow", c.shadow.component.object, casts);
        c.casts = casts;
    }
    if (hidden == c.hidden) return;
    Switch(hiddenInGame_, "NewHidden", c.seen.component.object, hidden);
    c.hidden = hidden;
}

void BodyCopy::Remove(Copy& c) {
    if (Live(c.mesh)) {
        if (c.listed) ShowBody(c);
        if (c.group) Group(c.mesh.object, true);
        // A level no longer as it was set here is the game's own since, and stays.
        if (c.lod && ForcedLod(c.mesh.object) == kFullDetail) ForceLod(c.mesh.object, *c.lod);
        if (!c.spare.empty()) {
            cu::ScriptFunction::Frame f(unhideBone_);
            f.SetBytes("BoneName", c.spare.data(), c.spare.size());
            f.Call(c.mesh.object);
        }
    }
    using ProcessEvent = void(__fastcall*)(std::uintptr_t, std::uintptr_t, void*);
    for (const Double* d : {&c.seen, &c.shadow})
        if (Live(d->actor)) reinterpret_cast<ProcessEvent>(d_.processEvent)(d->actor.object, destroy_, nullptr);
}

bool BodyCopy::Update(int player, std::uintptr_t controller, std::uintptr_t pawn, std::uintptr_t mesh, std::uintptr_t viewTarget, bool atEye) {
    // Its owner is not who looks then, and would see the head.
    if (!playerHidden_ && viewTarget != pawn) atEye = false;
    const std::uint64_t now = GetTickCount64();
    std::optional<Copy>& held = copies_[static_cast<std::size_t>(player)];
    CopyTries& tries = tries_[static_cast<std::size_t>(player)];
    const CopyTries::Body body = mesh ? CopyTries::Body{mesh, RefTo(mesh).index, PointerAt(mesh + asset_)} : CopyTries::Body{};
    std::string why;
    if (held) {
        const bool same = atEye && controller == held->controller.object && pawn == held->pawn.object &&
                          body == CopyTries::Body{held->mesh.object, held->mesh.index, held->asset};
        const bool stands = same && Live(held->mesh) && Live(held->pawn) && Live(held->controller) && Stands(held->seen, held->asset) &&
                            Stands(held->shadow, held->asset);
        if (stands && KeepMap(*held) && HideBody(*held, why)) {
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
    log::Line("first person: player %d sees a copy of %s (%s) without its head, and a whole copy nobody sees casts "
              "the shadow there; the body keeps its head for mirrors and the other players", player + 1, d_.objects.Name(mesh).c_str(), d_.objects.Name(made.asset).c_str());
    held = std::move(made);
    return true;
}

}  // namespace uht::first_person
