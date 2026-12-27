// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_settings.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <stdexcept>

namespace uht::eyes {
namespace {

// TArray: the data, how many and how many there is room for.
constexpr std::size_t kArray = 16;
constexpr std::int32_t kObject = sizeof(std::uintptr_t);
// An engine this short of settings is not one this has read right.
constexpr std::size_t kFewest = 3;

std::uint8_t* Bytes(std::uintptr_t settings, std::int32_t at) {
    return reinterpret_cast<std::uint8_t*>(settings + static_cast<std::uintptr_t>(at));
}
float& Float(std::uintptr_t settings, std::int32_t at) { return *reinterpret_cast<float*>(Bytes(settings, at)); }

// The size of the eyes' own pictures, and lists of what the volumes add, which the capture gets from them itself.
bool NotTheScopes(const std::string& name) { return name.starts_with("ScreenPercentage") || name.starts_with("AmbientCubemap") || name.starts_with("ColorGradingIntensity"); }

}  // namespace

ViewSettings::ViewSettings(const cu::Reflection& refl, std::uintptr_t settings) {
    std::map<std::string, cu::Field> fields;
    for (const cu::Field& f : refl.Properties(settings)) fields.emplace(f.name, f);
    const auto over = [&](const std::string& name, first_person::Flag& bit) {
        const auto f = fields.find("bOverride_" + name);
        return f != fields.end() && refl.BoolBit(f->second, bit.byte, bit.mask);
    };
    const auto real = [](const cu::Field& f) { return f.type == "FloatProperty" || f.type == "DoubleProperty"; };
    for (const auto& [name, f] : fields) {
        Value v{name, f.offset, f.size, 0, f.type == "FloatProperty" && f.size == 4, {}};
        if (NotTheScopes(name) || !over(name, v.over)) continue;
        if (f.type == "BoolProperty") {
            if (!refl.BoolBit(f, v.at, v.mask)) continue;
            v.size = 1;
        } else if (f.type == "StructProperty") {
            const std::vector<cu::Field> parts = refl.Properties(refl.PropertyStruct(f));
            if (parts.empty() || !std::ranges::all_of(parts, real)) continue;
        } else if (constexpr std::array kPlain{"IntProperty", "UInt32Property", "ByteProperty", "EnumProperty"}; !real(f) && std::ranges::count(kPlain, f.type) == 0) {
            continue;
        }
        values_.push_back(std::move(v));
    }
    if (values_.size() < kFewest) throw std::runtime_error("a view's settings are not reflected");
    const auto table = fields.find("ColorGradingLUT"), share = fields.find("ColorGradingIntensity"), materials = fields.find("WeightedBlendables");
    if (table != fields.end() && share != fields.end() && table->second.size == kObject && share->second.size == 4 && over("ColorGradingLUT", tableOver_) &&
        over("ColorGradingIntensity", tableShareOver_)) {
        table_ = table->second.offset;
        tableShare_ = share->second.offset;
    }
    if (materials != fields.end() && materials->second.size == static_cast<std::int32_t>(kArray)) materials_ = materials->second.offset;
}

void ViewSettings::Give(const PlayersLook& look, std::uintptr_t into) const {
    for (const Value& v : values_) {
        const std::uint8_t* const from = look.drawn.data() + v.at;
        std::uint8_t* const to = Bytes(into, v.at);
        if (v.mask) *to = static_cast<std::uint8_t>((*to & ~v.mask) | (*from & v.mask));
        else std::memcpy(to, from, static_cast<std::size_t>(v.size));
        v.over.Set(into, true);
    }
    if (table_ < 0) return;
    const bool has = look.weight > 0 && tableOver_.In(look.camera);
    Float(into, tableShare_) = has ? std::clamp(Float(look.camera, tableShare_), 0.0f, 1.0f) * look.weight : 0.0f;
    std::memcpy(Bytes(into, table_), has ? Bytes(look.camera, table_) : std::array<std::uint8_t, kObject>{}.data(), kObject);
    tableOver_.Set(into, has);
    tableShareOver_.Set(into, has);
}

ViewSettings::LentMaterials::LentMaterials(const ViewSettings& settings, const PlayersLook& look, std::uintptr_t into) {
    if (settings.materials_ < 0 || look.weight != 1) return;
    at_ = Bytes(into, settings.materials_);
    std::memcpy(at_, Bytes(look.camera, settings.materials_), kArray);
}

ViewSettings::LentMaterials::~LentMaterials() {
    if (at_) std::memset(at_, 0, kArray);
}

std::string ViewSettings::Differences(std::span<const std::uint8_t> drawn, std::uintptr_t other) const {
    std::string all;
    for (const Value& v : values_) {
        const std::uint8_t *const a = drawn.data() + v.at, *const b = Bytes(other, v.at);
        if (v.mask ? ((*a ^ *b) & v.mask) == 0 : std::memcmp(a, b, static_cast<std::size_t>(v.size)) == 0) continue;
        all += (all.empty() ? "" : ", ") + v.name;
        float one = 0, two = 0;
        if (v.real) {
            std::memcpy(&one, a, 4);
            std::memcpy(&two, b, 4);
        } else if (v.size == 1) {
            one = static_cast<float>(v.mask ? (*a & v.mask) != 0 : *a);
            two = static_cast<float>(v.mask ? (*b & v.mask) != 0 : *b);
        } else {
            continue;
        }
        all += " " + std::to_string(one) + " for " + std::to_string(two);
    }
    return all;
}

}  // namespace uht::eyes
