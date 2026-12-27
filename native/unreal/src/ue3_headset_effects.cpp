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

std::vector<std::uintptr_t> HeadsetEffects(const Reflection& refl, std::uintptr_t player) {
    std::vector<std::uintptr_t> found;
    const auto add = [&](std::uintptr_t base, std::uintptr_t type, const char* name) {
        if (const std::optional<Property> p = Of(refl, type, name, "FloatProperty")) found.push_back(base + static_cast<std::uintptr_t>(p->offset));
    };
    const std::uintptr_t cls = refl.Class(player);
    if (const auto now = Of(refl, cls, "CurrentPPInfo", "StructProperty")) {
        if (const auto settings = Of(refl, refl.Extra(*now), "LastSettings", "StructProperty")) {
            const std::uintptr_t base = player + static_cast<std::uintptr_t>(now->offset) + static_cast<std::uintptr_t>(settings->offset);
            for (const char* name : {"MotionBlur_Amount", "Scene_ImageGrainScale"}) add(base, refl.Extra(*settings), name);
        }
    }
    const cameraunlock::memory::Memory& mem = refl.Mem();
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
            for (const char* name : {"MotionBlurAmount", "SceneImageGrainScale", "GrainOpacity"}) add(effect, refl.Class(effect), name);
    }
    return found;
}

void QuietEffects::Hold(const std::vector<std::uintptr_t>& strengths) {
    for (const std::uintptr_t at : strengths) {
        float& strength = *reinterpret_cast<float*>(at);
        if (strength == 0) continue;
        held_.emplace_back(at, strength);
        strength = 0;
    }
}

void QuietEffects::Release(const std::vector<std::uintptr_t>& strengths) {
    // Those of a chain the game has put another in place of wait for it to come back.
    std::erase_if(held_, [&](const auto& held) {
        if (std::ranges::find(strengths, held.first) == strengths.end()) return false;
        // The game may have set it meanwhile.
        if (float& strength = *reinterpret_cast<float*>(held.first); strength == 0) strength = held.second;
        return true;
    });
}

}  // namespace uht::ue3
