// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "headset_effects.h"

#include <algorithm>
#include <utility>

#include <cameraunlock/logging/file_log.h>

namespace uht::headset {
namespace {

namespace log = ::cameraunlock::logging;

// Some are only in older engines, and FilmGrainIntensity only in newer ones.
constexpr const char* kOff[] = {
    "VignetteIntensity",         "SceneFringeIntensity",  "LensFlareIntensity",      "BloomDirtMaskIntensity",
    "GrainIntensity",            "FilmGrainIntensity",    "MotionBlurAmount",        "DepthOfFieldFocalDistance",
    "DepthOfFieldNearBlurSize",  "DepthOfFieldFarBlurSize", "DepthOfFieldScale",
};

struct Seed {
    const char* name;
    float value;
};
constexpr Seed kSeeds[] = {
    {"VignetteIntensity", 0.0123f},   {"SceneFringeIntensity", 0.0234f}, {"LensFlareIntensity", 0.0345f},
    {"LensFlareBokehSize", 0.0456f},  {"LensFlareThreshold", 0.0567f},
};

// More than any engine version's FSceneView takes.
constexpr std::size_t kMostView = 0x8000;
constexpr std::size_t kPage = 0x1000;
constexpr int kTries = 120;

// Of one that lies at `from`, up to the first page that does not read.
std::vector<std::uint8_t> Bytes(const cameraunlock::memory::Memory& mem, std::uintptr_t from, std::size_t most) {
    std::vector<std::uint8_t> bytes(most);
    std::size_t had = 0;
    while (had < most) {
        const std::size_t part = std::min(most - had, kPage - (from + had) % kPage);
        if (!mem.Read(from + had, bytes.data() + had, part)) break;
        had += part;
    }
    bytes.resize(had);
    return bytes;
}

float& Float(std::uintptr_t at) { return *reinterpret_cast<float*>(at); }

}  // namespace

Effects::Effects(const cu::Reflection& refl, const cameraunlock::memory::Memory& mem) : mem_(mem) {
    const cu::Objects& objects = refl.Objs();
    const std::uintptr_t info = objects.FindPath("/Script/Engine.MinimalViewInfo"), settings = objects.FindPath("/Script/Engine.PostProcessSettings");
    if (!info || !settings) {
        GiveUp("the engine does not reflect a camera's settings");
        return;
    }
    const auto location = refl.Find(info, "Location"), in = refl.Find(info, "PostProcessSettings"), weight = refl.Find(info, "PostProcessBlendWeight");
    if (!location || !in || !weight || weight->size != 4) {
        GiveUp("a camera has no settings that are reflected");
        return;
    }
    size_ = static_cast<std::size_t>(in->size);
    settings_ = in->offset - location->offset;
    weight_ = weight->offset - location->offset;
    const auto bit = [&](const cu::Field& field) {
        Bit b;
        return refl.BoolBit(field, b.byte, b.mask) ? std::optional(b) : std::nullopt;
    };
    for (const cu::Field& field : refl.Properties(settings))
        if (field.name.starts_with("bOverride_"))
            if (const auto b = bit(field)) overrides_.push_back(*b);
    for (const Seed& seed : kSeeds) {
        const auto field = refl.Find(settings, seed.name), over = refl.Find(settings, std::string("bOverride_") + seed.name);
        if (!field || field->size != 4 || !over) continue;
        const auto b = bit(*over);
        if (!b) continue;
        planted_.push_back({static_cast<std::size_t>(field->offset), seed.value});
        plantedOverrides_.push_back(*b);
    }
    for (const char* name : kOff) {
        const auto field = refl.Find(settings, name);
        if (!field || field->size != 4) continue;
        off_.push_back(static_cast<std::size_t>(field->offset));
        names_ += (names_.empty() ? "" : ", ") + std::string(name);
    }
    if (static_cast<std::ptrdiff_t>(planted_.size()) < kPlantedLeast) GiveUp("too few of a camera's settings are reflected");
}

void Effects::GiveUp(const std::string& why) {
    gaveUp_ = true;
    log::Line("vr: the game's vignette, colour fringes, depth of field and motion blur stay as the game has them: %s", why.c_str());
}

void Effects::Plant(std::uintptr_t location) {
    if (at_ || gaveUp_) return;
    float& weight = Float(location + weight_);
    // Between the two the engine mixes them with what it had, and neither comes out.
    if (weight != 0 && weight != 1) return;
    const std::uintptr_t settings = location + settings_;
    const auto byte = [&](const Bit& b) { return reinterpret_cast<std::uint8_t*>(settings + b.byte); };
    if (weight == 0) {
        for (const Bit& b : overrides_) *byte(b) &= static_cast<std::uint8_t>(~b.mask);
        weight = 1;
    }
    for (const Bit& b : plantedOverrides_) *byte(b) |= b.mask;
    for (const Planted& p : planted_) Float(settings + p.at) = p.value;
    holds_ = true;
}

bool Effects::Quiet(std::uintptr_t view) {
    const bool held = std::exchange(holds_, false);
    if (!view) return held;
    if (held) {
        if (++tries_ > kTries) {
            GiveUp("where a view keeps them was not found");
            return true;
        }
        at_ = FindSettings(Bytes(mem_, view, kMostView), planted_);
        if (at_) log::Line("vr: each eye is drawn without the game's %s (at +0x%zx of a view)", names_.c_str(), *at_);
    }
    if (at_) {
        for (const std::size_t at : off_) Float(view + *at_ + at) = 0;
        const auto* const from = reinterpret_cast<const std::uint8_t*>(view + *at_);
        // The planted values are in that one.
        if (!held) drawn_.assign(from, from + size_);
    }
    return held;
}

eyes::PlayersLook Effects::Look(std::uintptr_t location) const {
    return {drawn_, location + static_cast<std::uintptr_t>(settings_), at_ ? Float(location + static_cast<std::uintptr_t>(weight_)) : 0.0f};
}

}  // namespace uht::headset
