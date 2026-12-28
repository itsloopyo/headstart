// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "missing_texture.h"

#include <array>
#include <cstring>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "method.h"

namespace uht::source {
namespace {

// Slots, as the Source SDK's public headers declare these interfaces.
constexpr std::size_t kGetModel = 1, kRecomputeTranslucency = 14, kGetMaterials = 16;  // IVModelInfo
constexpr std::size_t kGetMappingWidth = 4, kFindVar = 11, kSetFlag = 29, kGetFlag = 30;                        // IMaterial
constexpr std::size_t kGetTextureValue = 0, kIsDefined = 17;                                                    // IMaterialVar
constexpr std::size_t kIsError = 15;                                                                            // ITexture
constexpr int kNoDraw = 1 << 2;     // MATERIAL_VAR_NO_DRAW
constexpr int kTextureKind = 3;     // MATERIAL_VAR_TYPE_TEXTURE
constexpr int kMostMaterials = 64;
// The game lets go of its materials with a map and loads them anew.
constexpr int kAgainAfter = 100;

template <typename Fn>
Fn Method(const void* object, std::size_t slot) {
    return reinterpret_cast<Fn>((*static_cast<void* const* const*>(object))[slot]);
}

#ifndef _WIN64
bool PopsAt(const Image& image, const std::vector<Va>& methods, std::size_t slot, std::uint16_t bytes) {
    if (slot >= methods.size()) return false;
    const std::optional<Walk> walk = TryWalk(image, methods[slot], 0x4000);
    return walk && Pops(*walk, bytes);
}

std::vector<Va> MethodsOf(const Image& image, const char* type) {
    for (const Image::Vtable& v : image.AllVtables(type))
        if (!v.offset) return image.Methods(v.table, 128);
    return {};
}
#endif

}  // namespace

std::optional<ModelMaterials> FindModelMaterials(const Image& engine, const Image& materials, std::string& why) {
#ifdef _WIN64
    static_cast<void>(engine), static_cast<void>(materials);
    why = "it is looked for in 32-bit games alone";
    return std::nullopt;
#else
    const std::vector<Va> info = MethodsOf(engine, ".?AVCModelInfoClient@@"), material = MethodsOf(materials, ".?AVCMaterial@@"),
                          value = MethodsOf(materials, ".?AVCMaterialVar@@"), texture = MethodsOf(materials, ".?AVCTexture@@");
    if (!PopsAt(engine, info, kGetModel, 4) || !PopsAt(engine, info, kRecomputeTranslucency, 20) ||
        !PopsAt(engine, info, kGetMaterials, 12)) {
        why = "the engine's CModelInfoClient is laid out in another way";
        return std::nullopt;
    }
    if (!PopsAt(materials, material, kGetMappingWidth, 0) || !PopsAt(materials, material, kFindVar, 12) || !PopsAt(materials, material, kSetFlag, 8) ||
        !PopsAt(materials, material, kGetFlag, 4)) {
        why = "the engine's CMaterial is laid out in another way";
        return std::nullopt;
    }
    // What is handed out passes each call on, a flag that is set by way of the thread that draws.
    // mov ecx, [ecx+4]; mov eax, [ecx]; jmp [eax+4*kGetMappingWidth]
    constexpr std::array<std::uint8_t, 8> kPassesOn{0x8B, 0x49, 0x04, 0x8B, 0x01, 0xFF, 0x60, 4 * kGetMappingWidth};
    const std::vector<Va> handedOut = MethodsOf(materials, ".?AVCMaterial_QueueFriendly@@");
    if (handedOut.size() <= kGetFlag || materials.Read<std::array<std::uint8_t, 8>>(handedOut[kGetMappingWidth]) != kPassesOn ||
        !PopsAt(materials, handedOut, kSetFlag, 8)) {
        why = "the engine's CMaterial_QueueFriendly is laid out in another way";
        return std::nullopt;
    }
    ModelMaterials found;
    for (const Image::Vtable& v : materials.AllVtables(".?AVCMaterial_QueueFriendly@@"))
        if (!v.offset) found.material = v.table;
    if (kIsDefined < value.size() && PopsAt(materials, value, kGetTextureValue, 0)) {
        // mov cl, [ecx+at]; xor eax, eax; and cl, 15; cmp cl, 6; setne al; ret
        const auto a = materials.Read<std::array<std::uint8_t, 15>>(value[kIsDefined]);
        if (a == std::array<std::uint8_t, 15>{0x8A, 0x49, a[2], 0x33, 0xC0, 0x80, 0xE1, 0x0F, 0x80, 0xF9, 0x06, 0x0F, 0x95, 0xC0, 0xC3}) found.typeAt = a[2];
        // mov al, [ecx+at]; and al, 15; cmp al, 6; setne al; ret
        const auto b = materials.Read<std::array<std::uint8_t, 11>>(value[kIsDefined]);
        if (b == std::array<std::uint8_t, 11>{0x8A, 0x41, b[2], 0x24, 0x0F, 0x3C, 0x06, 0x0F, 0x95, 0xC0, 0xC3}) found.typeAt = b[2];
    }
    if (!found.typeAt) {
        why = "the engine's CMaterialVar is laid out in another way";
        return std::nullopt;
    }
    // mov eax, [ecx+at]; and eax, 1; ret
    std::array<std::uint8_t, 7> e{};
    if (kIsError < texture.size()) e = materials.Read<std::array<std::uint8_t, 7>>(texture[kIsError]);
    if (e != std::array<std::uint8_t, 7>{0x8B, 0x41, e[2], 0x83, 0xE0, 0x01, 0xC3}) {
        why = "the engine's CTexture is laid out in another way";
        return std::nullopt;
    }
    return found;
#endif
}

void NoMissingTextures::Placed(const void* weapon, bool inside) {
    std::int16_t model = 0;
    std::memcpy(&model, static_cast<const std::uint8_t*>(weapon) + modelIndexAt_, sizeof(model));
    if (seen_.size() > 16) seen_.clear();
    Seen& seen = seen_[weapon];
    // With no headset nothing of the game's is touched, but to put back what was left out.
    if (!inside && !said_) {
        seen = {model, false, 0};
        return;
    }
    if (seen.model == model && seen.inside == inside && (!inside || ++seen.frames < kAgainAfter)) return;
    seen = {model, inside, 0};
    if (model <= 0) return;
    const int missing = Draw(model, !inside);
    if (!missing || said_) return;
    said_ = true;
    cameraunlock::logging::Line("vr: %d of the held weapon's materials name a picture that is not in the game's files, and are left out in the headset", missing);
}

int NoMissingTextures::Draw(int model, bool drawn) {
    const void* const m = Method<const void*(__fastcall*)(UHT_THIS_TYPES, int)>(modelInfo_, kGetModel)(UHT_ON(modelInfo_), model);
    if (!m) return 0;
    // Its count is of the world's models alone. This fills in as many as a held one has.
    std::vector<void*> materials(kMostMaterials);
    Method<void(__fastcall*)(UHT_THIS_TYPES, const void*, int, void**)>(modelInfo_, kGetMaterials)(UHT_ON(modelInfo_), m, kMostMaterials, materials.data());
    int missing = 0;
    for (void* const material : materials) {
        if (!material || *static_cast<const Va*>(material) != found_.material) continue;
        // Loads it, where it has not been drawn yet. Until then its picture is a name.
        Method<int(__fastcall*)(UHT_THIS_TYPES)>(material, kGetMappingWidth)(UHT_ON(material));
        bool known = false;
        void* const picture = Method<void*(__fastcall*)(UHT_THIS_TYPES, const char*, bool*, bool)>(material, kFindVar)(UHT_ON(material), "$basetexture", &known, false);
        // Asked for its picture, a value of another kind answers with the one for a missing one.
        if (!known || !picture || (static_cast<const std::uint8_t*>(picture)[found_.typeAt] & 15) != kTextureKind) continue;
        void* const texture = Method<void*(__fastcall*)(UHT_THIS_TYPES)>(picture, kGetTextureValue)(UHT_ON(picture));
        if (!texture || !(Method<int(__fastcall*)(UHT_THIS_TYPES)>(texture, kIsError)(UHT_ON(texture)) & 0xFF)) continue;
        // One the game itself does not draw stays as it is.
        if (!leftOut_.contains(material) && (drawn || Method<bool(__fastcall*)(UHT_THIS_TYPES, int)>(material, kGetFlag)(UHT_ON(material), kNoDraw))) continue;
        if (drawn) leftOut_.erase(material);
        else leftOut_.insert(material);
        Method<void(__fastcall*)(UHT_THIS_TYPES, int, bool)>(material, kSetFlag)(UHT_ON(material), kNoDraw, !drawn);
        ++missing;
    }
    return missing;
}

}  // namespace uht::source
