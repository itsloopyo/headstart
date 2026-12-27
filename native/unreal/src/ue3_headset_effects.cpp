// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_headset_effects.h"

#include <algorithm>
#include <optional>

namespace uht::ue3 {
namespace {

constexpr std::int32_t kMostEffects = 64;

std::optional<Property> Of(const Reflection& refl, std::uintptr_t type, const char* name, const char* kind) {
    std::optional<Property> p = type ? refl.FindProperty(type, name) : std::nullopt;
    if (p && p->type != kind) p.reset();
    return p;
}

}  // namespace

std::vector<Strength> HeadsetEffects(const Reflection& refl, std::uintptr_t player) {
    const cameraunlock::memory::Memory& mem = refl.Mem();
    std::vector<Strength> found;
    const auto add = [&](std::uintptr_t object, std::uintptr_t base, std::uintptr_t type, const char* name) {
        if (const std::optional<Property> p = Of(refl, type, name, "FloatProperty"))
            found.push_back({base + static_cast<std::uintptr_t>(p->offset), object, refl.Class(object), mem.Or0<std::int32_t>(object + refl.Offsets().objectIndex)});
    };
    const std::uintptr_t cls = refl.Class(player);
    if (const auto now = Of(refl, cls, "CurrentPPInfo", "StructProperty")) {
        if (const auto settings = Of(refl, refl.Extra(*now), "LastSettings", "StructProperty")) {
            const std::uintptr_t base = player + static_cast<std::uintptr_t>(now->offset) + static_cast<std::uintptr_t>(settings->offset);
            for (const char* name : {"MotionBlur_Amount", "Scene_ImageGrainScale"}) add(player, base, refl.Extra(*settings), name);
        }
    }
    const auto chainAt = Of(refl, cls, "PlayerPostProcess", "ObjectProperty");
    const std::uintptr_t chain = chainAt ? mem.Ptr(player + static_cast<std::uintptr_t>(chainAt->offset)) : 0;
    const auto effects = chain ? Of(refl, refl.Class(chain), "Effects", "ArrayProperty") : std::nullopt;
    if (!effects) return found;
    const std::uintptr_t list = chain + static_cast<std::uintptr_t>(effects->offset);
    const std::int32_t count = std::min(mem.Or0<std::int32_t>(list + sizeof(std::uintptr_t)), kMostEffects);
    for (std::int32_t i = 0; i < count; ++i) {
        const std::uintptr_t effect = mem.Ptr(mem.Ptr(list) + static_cast<std::uintptr_t>(i) * sizeof(std::uintptr_t));
        // GrainOpacity is Outlast's, whose grain is one of its own.
        if (effect)
            for (const char* name : {"MotionBlurAmount", "SceneImageGrainScale", "GrainOpacity"}) add(effect, effect, refl.Class(effect), name);
    }
    return found;
}

void QuietEffects::Hold(const std::vector<Strength>& strengths) {
    for (const Strength& s : strengths) {
        float& strength = *reinterpret_cast<float*>(s.at);
        if (strength == 0) continue;
        held_.emplace_back(s, strength);
        strength = 0;
    }
}

void QuietEffects::Release(const Reflection& refl) {
    for (const auto& [s, was] : held_) {
        if (refl.Object(s.index) != s.object || refl.Class(s.object) != s.cls) continue;
        // The game may have set it meanwhile.
        if (float& strength = *reinterpret_cast<float*>(s.at); strength == 0) strength = was;
    }
    held_.clear();
}

std::vector<std::uintptr_t> SmoothedRates(const Reflection& refl, std::uintptr_t engine) {
    std::vector<std::uintptr_t> rates;
    for (const char* name : {"MinSmoothedFrameRate", "MaxSmoothedFrameRate"})
        if (const std::optional<Property> p = Of(refl, refl.Class(engine), name, "FloatProperty")) rates.push_back(engine + static_cast<std::uintptr_t>(p->offset));
    return rates;
}

void QuickPace::Of(const std::vector<std::uintptr_t>& rates) {
    for (const std::uintptr_t rate : rates) rates_.push_back({reinterpret_cast<float*>(rate), std::nullopt});
}

void QuickPace::Hold() {
    const std::lock_guard<std::mutex> hold(lock_);
    for (Rate& r : rates_) {
        if (*r.at >= kNoLimit) continue;
        // The first time, or the game has set it since.
        r.was = *r.at;
        *r.at = kNoLimit;
    }
}

void QuickPace::Release() {
    const std::lock_guard<std::mutex> hold(lock_);
    for (Rate& r : rates_)
        if (const std::optional<float> was = std::exchange(r.was, std::nullopt); was && *r.at == kNoLimit) *r.at = *was;
}

}  // namespace uht::ue3
