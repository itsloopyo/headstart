// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "scope_capture.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>

namespace uht::eyes {
namespace {

namespace cu = ::cameraunlock::unreal;
namespace log = ::cameraunlock::logging;

constexpr std::size_t kObject = sizeof(std::uintptr_t);
// ESpawnActorCollisionHandlingMethod::AlwaysSpawn, as body_copy.cpp has it.
constexpr std::uint8_t kAlwaysSpawn = 1;
// A capture's exposure settles from what it last was over seconds. A cut makes it jump to what it measures.
constexpr int kFreshFrames = 8;
constexpr std::int32_t kMostChildren = 256;

template <class T>
T& At(std::uintptr_t object, std::int32_t offset) {
    return *reinterpret_cast<T*>(object + static_cast<std::uintptr_t>(offset));
}

}  // namespace

ScopeCapture::ScopeCapture(const ue::Discovery& discovery, const cu::Reflection& refl) : d_(discovery), refl_(refl) {
    const auto function = [&](const char* path, std::initializer_list<std::pair<const char*, std::size_t>> params) {
        cu::ScriptFunction f(refl, discovery.processEvent, path);
        for (const auto& [name, size] : params) f.Param(name, size);
        return f;
    };
    const std::size_t triple = 3 * discovery.layout.realSize;
    beginSpawn_ = function("/Script/Engine.GameplayStatics:BeginDeferredActorSpawnFromClass",
                           {{"WorldContextObject", kObject}, {"ActorClass", kObject}, {"CollisionHandlingOverride", 1}, {"ReturnValue", kObject}});
    transform_ = static_cast<std::size_t>(beginSpawn_.Param("SpawnTransform").size);
    if (transform_ != 12 * discovery.layout.realSize) throw std::runtime_error("an FTransform of " + std::to_string(transform_) + " bytes");
    finishSpawn_ = function("/Script/Engine.GameplayStatics:FinishSpawningActor", {{"Actor", kObject}, {"SpawnTransform", transform_}});
    move_ = function("/Script/Engine.SceneComponent:K2_SetWorldLocationAndRotation", {{"NewLocation", triple}, {"NewRotation", triple}});
    hide_ = function("/Script/Engine.SceneCaptureComponent:HideActorComponents", {{"InActor", kObject}});
    try {
        hide_.Param("bIncludeFromChildActors", 1);
        alsoChildActors_ = true;
    } catch (const std::exception&) {
        // Before Unreal 4.26 it has the actor alone.
    }
    const auto object = [&](const char* path) {
        const std::uintptr_t o = discovery.objects.FindPath(path);
        if (!o) throw std::runtime_error(std::string(path) + " is not loaded");
        return o;
    };
    capture_ = object("/Script/Engine.SceneCaptureComponent2D:CaptureScene");
    unhide_ = object("/Script/Engine.SceneCaptureComponent:ClearHiddenComponents");
    destroy_ = object("/Script/Engine.Actor:K2_DestroyActor");
    actorClass_ = object("/Script/Engine.Actor");
    statics_ = object("/Script/Engine.Default__GameplayStatics");
    class_ = object("/Script/Engine.SceneCapture2D");
    const std::uintptr_t component = object("/Script/Engine.SceneCaptureComponent2D");
    const auto offset = [&](std::uintptr_t cls, const char* name, std::int32_t size) {
        const auto field = refl.Find(cls, name);
        if (!field || field->size != size) throw std::runtime_error(discovery.objects.Name(cls) + " has no " + name + " of " + std::to_string(size) + " bytes");
        return field->offset;
    };
    component_ = offset(class_, "CaptureComponent2D", kObject);
    target_ = offset(component, "TextureTarget", kObject);
    fov_ = offset(component, "FOVAngle", 4);
    source_ = offset(component, "CaptureSource", 1);
    weight_ = offset(component, "PostProcessBlendWeight", 4);
    const std::uintptr_t settings = object("/Script/Engine.PostProcessSettings");
    const auto own = refl.Find(component, "PostProcessSettings"), cameras = refl.Find(object("/Script/Engine.MinimalViewInfo"), "PostProcessSettings");
    if (!own || !cameras || own->size != cameras->size) throw std::runtime_error("SceneCaptureComponent2D has no PostProcessSettings as a camera has them");
    settings_ = own->offset;
    look_.emplace(refl, settings);
    engineClass_ = object("/Script/Engine.Engine");
    engineGamma_ = offset(engineClass_, "DisplayGamma", 4);
    gamma_ = offset(object("/Script/Engine.TextureRenderTarget2D"), "TargetGamma", 4);
    root_ = offset(actorClass_, "RootComponent", kObject);
    attached_ = offset(object("/Script/Engine.SceneComponent"), "AttachChildren", 16);
    finalColour_ = cu::EnumByte(discovery.objects, "/Script/Engine.ESceneCaptureSource", "SCS_FinalColorLDR");
    const auto flag = [&](const char* name) -> std::optional<first_person::Flag> {
        const auto field = refl.Find(component, name);
        first_person::Flag bit;
        return field && refl.BoolBit(*field, bit.byte, bit.mask) ? std::optional(bit) : std::nullopt;
    };
    const auto needed = [&](const char* name) {
        const auto bit = flag(name);
        if (!bit) throw std::runtime_error(std::string("SceneCaptureComponent2D's ") + name + " is not a reflected bool");
        return *bit;
    };
    everyFrame_ = needed("bCaptureEveryFrame");
    onMovement_ = needed("bCaptureOnMovement");
    persists_ = needed("bAlwaysPersistRenderingState");
    cut_ = flag("bCameraCutThisFrame");
}

ScopeCapture::Ref ScopeCapture::RefTo(std::uintptr_t object) const { return {object, At<std::int32_t>(object, cu::kUObjectIndex)}; }

bool ScopeCapture::Live(const Ref& r) const { return r.object && cu::Live(d_.objects, r.object, r.index); }

bool ScopeCapture::Stands() const { return Live(actor_) && Live(capturing_) && Live(into_); }

bool ScopeCapture::Make(std::uintptr_t pawn, std::uintptr_t target, std::uintptr_t engine) {
    if (!refl_.IsA(d_.objects.Class(engine), engineClass_)) throw std::runtime_error("the player's outer is " + d_.objects.PathName(engine) + ", which is no engine");
    engine_ = engine;
    into_ = RefTo(target);
    if (Live(actor_) && Live(capturing_)) {
        At<std::uintptr_t>(capturing_.object, target_) = target;
        return true;
    }
    std::vector<std::uint8_t> place(transform_);
    const std::size_t real = d_.layout.realSize;
    for (const std::size_t one : {3u, 8u, 9u, 10u}) {
        const double d = 1;
        const float f = 1;
        std::memcpy(place.data() + one * real, real == 8 ? static_cast<const void*>(&d) : &f, real);
    }
    cu::ScriptFunction::Frame spawn(beginSpawn_);
    spawn.Set("WorldContextObject", pawn);
    spawn.Set("ActorClass", class_);
    spawn.SetBytes("SpawnTransform", place.data(), place.size());
    spawn.Set("CollisionHandlingOverride", kAlwaysSpawn);
    spawn.Call(statics_);
    const auto actor = spawn.Get<std::uintptr_t>("ReturnValue");
    const std::uintptr_t component = actor ? At<std::uintptr_t>(actor, component_) : 0;
    if (!component) return false;
    // Before the engine takes the component into its scene.
    everyFrame_.Set(component, false);
    onMovement_.Set(component, false);
    persists_.Set(component, true);
    At<std::uint8_t>(component, source_) = finalColour_;
    At<std::uintptr_t>(component, target_) = target;
    cu::ScriptFunction::Frame finish(finishSpawn_);
    finish.Set("Actor", actor);
    finish.SetBytes("SpawnTransform", place.data(), place.size());
    finish.Call(statics_);
    actor_ = RefTo(actor);
    capturing_ = RefTo(component);
    return true;
}

void ScopeCapture::Place(cu::ScriptFunction::Frame& frame, const char* name, double a, double b, double c) const {
    if (d_.layout.realSize == 8) frame.Set(name, std::array{a, b, c});
    else frame.Set(name, std::array{static_cast<float>(a), static_cast<float>(b), static_cast<float>(c)});
}

void ScopeCapture::Hide(std::uintptr_t actor) {
    cu::ScriptFunction::Frame f(hide_);
    f.Set("InActor", actor);
    if (alsoChildActors_) f.Set("bIncludeFromChildActors", true);
    f.Call(capturing_.object);
}

std::vector<std::uintptr_t> ScopeCapture::AttachedTo(std::uintptr_t component) const {
    const auto data = At<std::uintptr_t>(component, attached_);
    const auto count = At<std::int32_t>(component, attached_ + static_cast<std::int32_t>(kObject));
    std::vector<std::uintptr_t> all;
    for (std::int32_t i = 0; data && i < count && count <= kMostChildren; ++i)
        if (const auto one = At<std::uintptr_t>(data, i * static_cast<std::int32_t>(kObject))) all.push_back(one);
    return all;
}

std::vector<std::uintptr_t> HeldBy(std::uintptr_t pawn, std::uintptr_t root, const std::function<std::vector<std::uintptr_t>(std::uintptr_t)>& attachedTo,
                                   const std::function<std::uintptr_t(std::uintptr_t)>& outerOf, const std::function<bool(std::uintptr_t)>& isActor) {
    std::vector<std::uintptr_t> held{pawn}, parts;
    if (root) parts.push_back(root);
    for (std::size_t i = 0; i < parts.size(); ++i)
        for (const std::uintptr_t part : attachedTo(parts[i])) {
            if (std::ranges::count(parts, part)) continue;
            parts.push_back(part);
            std::uintptr_t actor = outerOf(part);
            while (actor && !isActor(actor)) actor = outerOf(actor);
            if (actor && !std::ranges::count(held, actor)) held.push_back(actor);
        }
    return held;
}

// The view is from within the player's head, and what they hold is before it. They may change weapons with the scope up.
void ScopeCapture::HideHeld(std::uintptr_t pawn) {
    for (const std::uintptr_t actor : HeldBy(
             pawn, At<std::uintptr_t>(pawn, root_), [&](std::uintptr_t c) { return AttachedTo(c); }, [&](std::uintptr_t o) { return d_.objects.Outer(o); },
             [&](std::uintptr_t o) { return refl_.IsA(d_.objects.Class(o), actorClass_); }))
        Hide(actor);
}

void FollowGamma(std::uintptr_t engine, std::int32_t displayGamma, std::uintptr_t target, std::int32_t targetGamma) {
    At<float>(target, targetGamma) = At<float>(engine, displayGamma);
}

void ScopeCapture::LetGo() {
    if (Live(actor_)) Call(actor_.object, destroy_);
    actor_ = capturing_ = into_ = {};
}

void ScopeCapture::Call(std::uintptr_t object, std::uintptr_t function) {
    using ProcessEvent = void(__fastcall*)(std::uintptr_t, std::uintptr_t, void*);
    reinterpret_cast<ProcessEvent>(d_.processEvent)(object, function, nullptr);
}

void ScopeCapture::Draw(std::uintptr_t pawn, const cu::FVector& from, const cu::FRotator& facing, float fovDeg, bool first,
                        const PlayersLook& look) {
    const std::uintptr_t component = capturing_.object, settings = component + static_cast<std::uintptr_t>(settings_);
    const bool known = !look.drawn.empty();
    if (!std::exchange(saidLook_, true)) {
        if (!known) log::Line("vr: what the player's view is exposed and coloured by is not known, so a scope may be darker or brighter than what is round it");
#ifdef UHT_DEV_INPUT
        else log::Line("vr: the player's view, for a new capture's: camera weight %.2f, %s", look.weight, look_->Differences(look.drawn, settings).c_str());
#endif
    }
    At<float>(component, weight_) = known ? 1.0f : 0.0f;
    if (known) look_->Give(look, settings);
    if (first) fresh_ = kFreshFrames;
    Call(component, unhide_);
    if (pawn) HideHeld(pawn);
    FollowGamma(engine_, engineGamma_, into_.object, gamma_);
    if (cut_) cut_->Set(component, fresh_ > 0);
    if (fresh_ > 0) --fresh_;
    At<float>(component, fov_) = fovDeg;
    cu::ScriptFunction::Frame move(move_);
    Place(move, "NewLocation", from.X, from.Y, from.Z);
    Place(move, "NewRotation", facing.Pitch, facing.Yaw, facing.Roll);
    move.Call(component);
    std::optional<ViewSettings::LentMaterials> lent;
    if (known) lent.emplace(*look_, look, settings);
    Call(component, capture_);
}

}  // namespace uht::eyes
