// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "weapon_view_fov.h"

#include <stdexcept>

#include <cameraunlock/unreal/ue_params.h>

namespace uht::weapon {

namespace cu = ::cameraunlock::unreal;

ViewFov::ViewFov(const ue::Discovery& discovery, const cu::Reflection& refl, const std::string& parameter)
    : d_(discovery), refl_(refl), parameter_(parameter) {
    const auto pe = discovery.processEvent;
    get_ = cu::ScriptFunction(refl, pe, "/Script/Engine.KismetMaterialLibrary:GetScalarParameterValue");
    set_ = cu::ScriptFunction(refl, pe, "/Script/Engine.KismetMaterialLibrary:SetScalarParameterValue");
    toName_ = cu::ScriptFunction(refl, pe, "/Script/Engine.KismetStringLibrary:Conv_StringToName");
    strings_ = discovery.objects.FindPath("/Script/Engine.Default__KismetStringLibrary");
    library_ = discovery.objects.FindPath("/Script/Engine.Default__KismetMaterialLibrary");
    collectionClass_ = discovery.objects.FindPath("/Script/Engine.MaterialParameterCollection");
    if (!strings_ || !library_ || !collectionClass_)
        throw std::runtime_error("KismetStringLibrary, KismetMaterialLibrary or MaterialParameterCollection is not loaded");
    if (toName_.Param("InString").size != 16)
        throw std::runtime_error("KismetStringLibrary:Conv_StringToName does not take a 16-byte FString");
    if (get_.Param("ParameterName").size != toName_.Param("ReturnValue").size ||
        set_.Param("ParameterName").size != toName_.Param("ReturnValue").size)
        throw std::runtime_error("Conv_StringToName's FName is not the size KismetMaterialLibrary takes");
    if (get_.Param("ReturnValue").size != 4 || set_.Param("ParameterValue").size != 4)
        throw std::runtime_error("KismetMaterialLibrary's scalar parameter is not a float");
    for (const cu::ScriptFunction* f : {&get_, &set_})
        for (const char* object : {"WorldContextObject", "Collection"}) f->Param(object, sizeof(std::uintptr_t));
}

float ViewFov::Get(std::uintptr_t context, std::uintptr_t collection) {
    if (name_.empty()) name_ = cu::NameOfString(toName_, strings_, parameter_);
    cu::ScriptFunction::Frame f(get_);
    f.Set<std::uintptr_t>("WorldContextObject", context);
    f.Set<std::uintptr_t>("Collection", collection);
    f.SetBytes("ParameterName", name_.data(), name_.size());
    f.Call(library_);
    return f.Get<float>("ReturnValue");
}

void ViewFov::Set(std::uintptr_t context, std::uintptr_t collection, float degrees) const {
    cu::ScriptFunction::Frame f(set_);
    f.Set<std::uintptr_t>("WorldContextObject", context);
    f.Set<std::uintptr_t>("Collection", collection);
    f.SetBytes("ParameterName", name_.data(), name_.size());
    f.Set<float>("ParameterValue", degrees);
    f.Call(library_);
}

bool ViewFov::IsCollection(std::uintptr_t collection, std::string& why) const {
    if (refl_.IsA(d_.objects.Class(collection), collectionClass_)) return true;
    why = d_.objects.Name(collection) + " is a " + d_.objects.ClassName(collection) + ", not a MaterialParameterCollection";
    return false;
}

std::optional<double> ViewFov::Read(std::uintptr_t context, std::uintptr_t collection, std::string& why) {
    if (!IsCollection(collection, why)) return std::nullopt;
    const float now = Get(context, collection);
    if (now != 0) return now;
    // The engine answers 0 for a parameter the collection does not have.
    why = d_.objects.Name(collection) + "'s " + parameter_ + " reads 0, so it is not there or the game has not set it";
    return std::nullopt;
}

bool ViewFov::Write(std::uintptr_t context, std::uintptr_t collection, float degrees, std::string& why) {
    if (!IsCollection(collection, why)) return false;
    const float now = Get(context, collection);
    // The engine answers 0 for a parameter the collection does not have.
    if (!(now > 1 && now < 179)) {
        why = d_.objects.Name(collection) + "'s " + parameter_ + " does not read as a FOV in degrees";
        return false;
    }
    if (const auto v = over_.Give(now, degrees)) Set(context, collection, *v);
    return true;
}

void ViewFov::PutBack(std::uintptr_t context, std::uintptr_t collection) {
    if (!over_.Written()) return;
    if (const auto v = over_.Back(Get(context, collection))) Set(context, collection, *v);
}

}  // namespace uht::weapon
