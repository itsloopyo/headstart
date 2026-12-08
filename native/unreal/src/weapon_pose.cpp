// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "weapon_pose.h"

#include <cmath>
#include <cstdio>
#include <stdexcept>

#include <cameraunlock/camera/viewmodel_fov.h>
#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/unreal/ue_names.h>
#include <cameraunlock/unreal/ue_params.h>

namespace uht::weapon {

namespace viewmodel = ::cameraunlock::camera::viewmodel;

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = ::cameraunlock::logging;
using ::cameraunlock::camera::head_bones::Xf;

// A turn not renewed for this long is the backend no longer turning the
// weapon: a load, the pose held off, a weapon the game replaced.
constexpr std::uint64_t kStaleMs = 250;

// A world turn whose W is this near 1 turns nothing, and a shift this short
// (in Unreal units, centimetres) on every axis moves nothing.
constexpr double kNoTurnW = 1.0 - 1e-12;
constexpr double kNoShiftCm = 1e-6;
// A part scaled by less than this is scaled to nothing, and one whose Y or Z
// scale is this share of its X scale off it is scaled unevenly.
constexpr double kNoScale = 1e-6;
constexpr double kUnevenShare = 1e-4;
// The most scalar parameters named off one material instance.
constexpr std::int32_t kMostScalarsNamed = 512;

}  // namespace

Poser::Poser(const ue::Discovery& discovery, const cu::Reflection& refl, skeleton::Animator& animator,
             const profile::Weapon& weapon)
    : d_(discovery), refl_(refl), profile_(weapon) {
    const auto pe = discovery.processEvent;
    getLocation_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_GetComponentLocation");
    getRotation_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_GetComponentRotation");
    getScale_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_GetComponentScale");
    getMaterial_ = cu::ScriptFunction(refl, pe, "/Script/Engine.PrimitiveComponent:GetMaterial");
    getScalar_ = cu::ScriptFunction(refl, pe, "/Script/Engine.MaterialInstanceDynamic:K2_GetScalarParameterValue");
    stringToName_ = cu::ScriptFunction(refl, pe, "/Script/Engine.KismetStringLibrary:Conv_StringToName");
    stringLibrary_ = discovery.objects.FindPath("/Script/Engine.Default__KismetStringLibrary");
    if (!stringLibrary_) throw std::runtime_error("the KismetStringLibrary default object is not loaded");
    dynamicClass_ = discovery.objects.FindPath("/Script/Engine.MaterialInstanceDynamic");
    if (!dynamicClass_) throw std::runtime_error("MaterialInstanceDynamic is not loaded");
    if (stringToName_.Param("InString").size != 16)
        throw std::runtime_error("KismetStringLibrary:Conv_StringToName does not take a 16-byte FString");
    if (stringToName_.Param("ReturnValue").size != getScalar_.Param("ParameterName").size)
        throw std::runtime_error("Conv_StringToName's FName is not the size K2_GetScalarParameterValue takes");
    if (getScalar_.Param("ReturnValue").size != 4)
        throw std::runtime_error("MaterialInstanceDynamic:K2_GetScalarParameterValue does not return a float");
    if (getMaterial_.Param("ReturnValue").size != 8)
        throw std::runtime_error("PrimitiveComponent:GetMaterial does not return an object");
    getMaterial_.Param("ElementIndex", sizeof(std::int32_t));
    const std::int32_t location = getLocation_.Param("ReturnValue").size;
    if (location != 12 && location != 24)
        throw std::runtime_error("SceneComponent:K2_GetComponentLocation does not return a vector");
    if (getRotation_.Param("ReturnValue").size != location || getScale_.Param("ReturnValue").size != location)
        throw std::runtime_error("SceneComponent's rotation or scale is not the size of its location");
    real_ = static_cast<std::size_t>(location) / 3;
    animator.Add(*this);
}

bool Poser::Want(std::uintptr_t part, const std::optional<cu::FQuat4d>& worldTurn, const cu::FVector& drawnEye,
                 const cu::FVector& shift, std::string& why) {
    std::uintptr_t mesh = 0;
    Xf want;
    const bool moves = std::fabs(shift.X) > kNoShiftCm || std::fabs(shift.Y) > kNoShiftCm || std::fabs(shift.Z) > kNoShiftCm;
    if (part && worldTurn && (std::fabs(worldTurn->W) < kNoTurnW || moves)) {
        const auto triple = [&](const cu::ScriptFunction& fn) {
            cu::ScriptFunction::Frame f(fn);
            f.Call(part);
            return cu::GetVector(f, "ReturnValue", real_);
        };
        const cu::FVector scale = triple(getScale_);
        const double s = scale.X;
        if (!(std::fabs(s) > kNoScale) || std::fabs(scale.Y - s) > kUnevenShare * std::fabs(s) ||
            std::fabs(scale.Z - s) > kUnevenShare * std::fabs(s)) {
            why = d_.objects.Name(part) + " is scaled unevenly or to nothing, so its bones cannot be turned as one";
        } else {
            const cu::FVector r = triple(getRotation_);
            want = viewmodel::LocalTurn({cu::QuatFromEulerDeg(r.X, r.Y, r.Z), triple(getLocation_)}, s, *worldTurn, drawnEye, shift);
            mesh = part;
        }
    }
    AcquireSRWLockExclusive(&lock_);
    wantMesh_ = mesh;
    want_ = want;
    wantMs_ = GetTickCount64();
    ReleaseSRWLockExclusive(&lock_);
    return mesh != 0;
}

bool Poser::Wants(std::uintptr_t mesh) {
    AcquireSRWLockShared(&lock_);
    const bool wanted = mesh == wantMesh_ && GetTickCount64() - wantMs_ <= kStaleMs;
    ReleaseSRWLockShared(&lock_);
    return wanted;
}

void Poser::Pose(const skeleton::Skeleton& s, std::uintptr_t, const Xf&, std::vector<Xf>& pose, std::vector<bool>& moved) {
    // Found by name on each pass: the Animator rebuilds a mesh's skeleton when
    // its bones change (a new skeletal mesh on the same component).
    const int view = s.Find(profile_.viewBone);
    const int top = profile_.turnBone.empty() ? -1 : s.Find(profile_.turnBone);
    const bool found = view >= 0 && (profile_.turnBone.empty() || top >= 0);
    if (s.mesh != saidMesh_ || s.meshIndex != saidIndex_ || s.bones != saidBones_) {
        saidMesh_ = s.mesh;
        saidIndex_ = s.meshIndex;
        saidBones_ = s.bones;
        said_ = false;
        if (!found) {
            std::string all;
            for (const std::string& n : s.names) all += (all.empty() ? "" : ", ") + n;
            log::Line("weapon: no %s bone in %s, so its weapon is not turned; its bones are %s",
                      (view < 0 ? profile_.viewBone : profile_.turnBone).c_str(), d_.objects.Name(s.mesh).c_str(), all.c_str());
        }
    }
    if (!found) return;
    AcquireSRWLockShared(&lock_);
    const bool wanted = wantMesh_ == s.mesh;
    const Xf turn = want_;
    ReleaseSRWLockShared(&lock_);
    if (!wanted) return;
    int turned = 0;
    for (std::size_t i = 0; i < pose.size(); ++i) {
        const int bone = static_cast<int>(i);
        if (s.Under(view, bone) || (top >= 0 && !s.Under(bone, top))) continue;
        pose[i] = head_bones::Compose(turn, pose[i]);
        moved[i] = true;
        ++turned;
    }
    if (!said_) {
        said_ = true;
        std::string kept;
        for (int b = 0; b < s.bones; ++b)
            if (s.Under(view, b)) kept += (kept.empty() ? "" : ", ") + s.names[static_cast<std::size_t>(b)];
        log::Line("weapon: %s turned in %d of its %d bones; %s keep the game's place for its camera",
                  d_.objects.Name(s.mesh).c_str(), turned, s.bones, kept.c_str());
    }
}

std::optional<double> Poser::MaterialScalar(std::uintptr_t part, const std::string& parameter, std::string& why) {
    cu::ScriptFunction::Frame m(getMaterial_);
    m.Set<std::int32_t>("ElementIndex", 0);
    m.Call(part);
    const auto material = m.Get<std::uintptr_t>("ReturnValue");
    if (!material) {
        why = d_.objects.Name(part) + " has no material";
        return std::nullopt;
    }
    bool dynamic = false;
    for (std::uintptr_t c = d_.objects.Class(material); c && !dynamic; c = refl_.Super(c)) dynamic = c == dynamicClass_;
    if (!dynamic) {
        why = d_.objects.Name(part) + "'s first material " + d_.objects.Name(material) + " is a " +
              d_.objects.ClassName(material) + ", not a MaterialInstanceDynamic";
        return std::nullopt;
    }
    const std::vector<std::uint8_t>& name = NameOf(parameter);
    cu::ScriptFunction::Frame s(getScalar_);
    s.SetBytes("ParameterName", name.data(), name.size());
    s.Call(material);
    const float value = s.Get<float>("ReturnValue");
    // The engine answers 0 for a parameter the material does not have.
    if (value == 0) {
        std::int32_t index = -1;
        d_.objects.mem->Get(material + cu::kUObjectIndex, index);
        auto names = scalarNames_.find(material);
        if (names == scalarNames_.end() || names->second.first != index)
            names = scalarNames_.insert_or_assign(material, std::make_pair(index, ScalarNames(material))).first;
        why = d_.objects.Name(material) + " reads 0 for " + parameter + "; the scalar parameters set on it and its parents are " +
              names->second.second;
        return std::nullopt;
    }
    return value;
}

const std::vector<std::uint8_t>& Poser::NameOf(const std::string& parameter) {
    if (const auto it = names_.find(parameter); it != names_.end()) return it->second;
    return names_.emplace(parameter, cu::NameOfString(stringToName_, stringLibrary_, parameter)).first->second;
}

std::string Poser::ScalarNames(std::uintptr_t material) const {
    const std::uintptr_t instanceClass = d_.objects.FindPath("/Script/Engine.MaterialInstance");
    const std::uintptr_t valueStruct = d_.objects.FindPath("/Script/Engine.ScalarParameterValue");
    if (!instanceClass || !valueStruct) return "not known (MaterialInstance or ScalarParameterValue is not loaded)";
    const auto values = refl_.Find(instanceClass, "ScalarParameterValues");
    const auto parent = refl_.Find(instanceClass, "Parent");
    const auto info = refl_.Find(valueStruct, "ParameterInfo");
    const auto value = refl_.Find(valueStruct, "ParameterValue");
    if (!values || !parent || !info || !value) return "not known (MaterialInstance's parameters are not reflected as expected)";
    const auto stride = static_cast<std::size_t>(refl_.StructSize(valueStruct));
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    std::string all;
    for (std::uintptr_t m = material; m && refl_.IsA(d_.objects.Class(m), instanceClass);
         m = mem.Ptr(m + static_cast<std::size_t>(parent->offset))) {
        const std::uintptr_t data = mem.Ptr(m + static_cast<std::size_t>(values->offset));
        std::int32_t count = 0;
        mem.Get(m + static_cast<std::size_t>(values->offset) + 8, count);
        for (std::int32_t i = 0; data && i < count && i < kMostScalarsNamed; ++i) {
            const std::uintptr_t at = data + static_cast<std::size_t>(i) * stride;
            float v = 0;
            mem.Get(at + static_cast<std::size_t>(value->offset), v);
            char text[32];
            std::snprintf(text, sizeof text, " %.3g", v);
            all += (all.empty() ? "" : ", ") +
                   cu::FNameToString(mem, d_.objects.names, at + static_cast<std::size_t>(info->offset)) + text;
        }
    }
    return all.empty() ? "none" : all;
}

}  // namespace uht::weapon
