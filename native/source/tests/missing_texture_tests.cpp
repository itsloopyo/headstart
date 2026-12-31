// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "method.h"
#include "missing_texture.h"

#ifdef _WIN64
#define UHT_NO_EDX
#else
#define UHT_NO_EDX (void)edx;
#endif

#ifndef _WIN64
// The engine's names. What their methods do is put in by Methods below.
#define UHT_FOUR(n) virtual void n##0() {} virtual void n##1() {} virtual void n##2() {} virtual void n##3() {}
#define UHT_THIRTY_TWO UHT_FOUR(A) UHT_FOUR(B) UHT_FOUR(C) UHT_FOUR(D) UHT_FOUR(E) UHT_FOUR(F) UHT_FOUR(G) UHT_FOUR(H)
class CModelInfoClient { public: UHT_THIRTY_TWO };
class CMaterial { public: UHT_THIRTY_TWO };
class CMaterial_QueueFriendly { public: UHT_THIRTY_TWO };
class CMaterialVar { public: UHT_THIRTY_TWO };
class CTexture { public: UHT_THIRTY_TWO };
#undef UHT_THIRTY_TWO
#undef UHT_FOUR

__declspec(naked) void Pops0() { __asm ret }
__declspec(naked) void Pops4() { __asm ret 4 }
__declspec(naked) void Pops8() { __asm ret 8 }
__declspec(naked) void Pops12() { __asm ret 12 }
__declspec(naked) void Pops20() { __asm ret 20 }
__declspec(naked) void PassesOn() {
    __asm {
        mov ecx, [ecx + 4]
        mov eax, [ecx]
        jmp dword ptr [eax + 16]
    }
}
__declspec(naked) void ValueIsDefined() {
    __asm {
        mov cl, [ecx + 0x1C]
        _emit 0x33  // xor eax, eax as the games' compiler writes it. clang-cl would write 31 C0.
        _emit 0xC0
        and cl, 15
        cmp cl, 6
        setne al
        ret
    }
}
__declspec(naked) void TextureIsError() {
    __asm {
        mov eax, [ecx + 0x18]
        and eax, 1
        ret
    }
}

__declspec(noinline) uht::source::Va TableOf(const volatile void* object) { return *static_cast<const volatile uht::source::Va*>(object); }

// Puts `method` at `slot` of the table that `object`'s class has in this program.
void Method(const void* object, std::size_t slot, void (*method)()) {
    void* const at = reinterpret_cast<void*>(TableOf(object) + slot * sizeof(void*));
    DWORD before = 0;
    CHECK(VirtualProtect(at, sizeof(void*), PAGE_READWRITE, &before));
    std::memcpy(at, &method, sizeof(method));
    CHECK(VirtualProtect(at, sizeof(void*), before, &before));
}
#endif

namespace uht::source {
namespace {

// Stand-ins for the engine's objects: a table of functions, and what they answer from.
struct Texture {
    void* const* table;
    bool missing;
};
struct Value {
    void* const* table;
    std::uint8_t pad[8];
    std::uint8_t kind;
    Texture* texture;
};
struct Material {
    void* const* table;
    Value* picture;
    std::uint8_t kindOnceLoaded;
    int loaded = 0, flagged = 0;
    bool left = false;
    bool hidden = false;  // by the game
};
struct Models {
    void* const* table;
    std::vector<Material*> materials;
};
Texture g_errorTexture{};
int g_wrongAsked = 0;

int __fastcall IsError(UHT_THIS) { UHT_NO_EDX return static_cast<Texture*>(self)->missing ? 0x7F01 : 0x7F00; }
void* __fastcall GetTextureValue(UHT_THIS) { UHT_NO_EDX
    Value* const v = static_cast<Value*>(self);
    if ((v->kind & 15) == 3) return v->texture;
    ++g_wrongAsked;
    return &g_errorTexture;
}
int __fastcall GetMappingWidth(UHT_THIS) { UHT_NO_EDX
    Material* const m = static_cast<Material*>(self);
    ++m->loaded;
    if (m->picture) m->picture->kind = m->kindOnceLoaded;
    return 64;
}
void* __fastcall FindVar(UHT_THIS, const char* name, bool* found, bool) { UHT_NO_EDX
    Material* const m = static_cast<Material*>(self);
    *found = m->picture && !std::strcmp(name, "$basetexture");
    return *found ? m->picture : nullptr;
}
void __fastcall SetFlag(UHT_THIS, int flag, bool on) { UHT_NO_EDX
    Material* const m = static_cast<Material*>(self);
    if (flag == 4) m->left = on, ++m->flagged;
}
bool __fastcall GetFlag(UHT_THIS, int flag) { UHT_NO_EDX return flag == 4 && (static_cast<Material*>(self)->left || static_cast<Material*>(self)->hidden); }
const void* __fastcall GetModel(UHT_THIS, int index) { UHT_NO_EDX return index == 7 ? self : nullptr; }
// As the engine's, which counts the materials of the world's models and none of any other.
int __fastcall MaterialCount(UHT_THIS, const void*) { UHT_NO_EDX (void)self; return 0; }
void __fastcall GetMaterials(UHT_THIS, const void* model, int count, void** out) { UHT_NO_EDX (void)self;
    const int all = static_cast<int>(static_cast<const Models*>(model)->materials.size());
    for (int i = 0; i < std::min(count, all); ++i) out[i] = static_cast<const Models*>(model)->materials[static_cast<std::size_t>(i)];
}

}  // namespace

void TestMissingTextures() {
    std::printf("-- what a held weapon has no picture for\n");
    void *textures[16]{}, *values[1]{}, *materials[31]{}, *others[31]{}, *models[17]{};
    textures[15] = reinterpret_cast<void*>(&IsError);
    values[0] = reinterpret_cast<void*>(&GetTextureValue);
    for (void** const table : {materials, others}) {
        table[4] = reinterpret_cast<void*>(&GetMappingWidth);
        table[11] = reinterpret_cast<void*>(&FindVar);
        table[30] = reinterpret_cast<void*>(&GetFlag);
        table[29] = reinterpret_cast<void*>(&SetFlag);
    }
    models[1] = reinterpret_cast<void*>(&GetModel);
    models[15] = reinterpret_cast<void*>(&MaterialCount);
    models[16] = reinterpret_cast<void*>(&GetMaterials);

    g_errorTexture = {textures, true};
    Texture metal{textures, false};
    const std::uint8_t name = 0x51, texture = 0x53, undefined = 0x56;
    Value armPicture{values, {}, name, &g_errorTexture}, gunPicture{values, {}, name, &metal}, glassPicture{values, {}, undefined, nullptr},
        nameOnly{values, {}, name, nullptr}, strangePicture{values, {}, texture, &g_errorTexture}, hiddenPicture{values, {}, texture, &g_errorTexture};
    Material arm{materials, &armPicture, texture}, gun{materials, &gunPicture, texture}, glass{materials, &glassPicture, undefined},
        unread{materials, &nameOnly, name}, bare{materials, nullptr, undefined}, strange{others, &strangePicture, texture}, hidden{materials, &hiddenPicture, texture};
    hidden.hidden = true;
    Models info{models, {&gun, &arm, &glass, nullptr, &unread, &bare, &strange, &hidden}};

    ModelMaterials found;
    found.material = reinterpret_cast<Va>(&materials[0]);
    found.typeAt = static_cast<std::uint8_t>(offsetof(Value, kind));
    NoMissingTextures parts(&info, 8, found);
    struct Weapon {
        std::uint8_t pad[8];
        std::int16_t model;
        std::uint16_t next;  // another of the game's fields
    } weapon{{}, 7, 0x1234}, second{{}, 0, 0x1234};

    // On a screen nothing is asked or touched.
    for (int i = 0; i < 300; ++i) parts.Placed(&weapon, false);
    CHECK(!arm.loaded && !arm.flagged && !gun.loaded);
    // In the headset only what has no picture goes, and it is known as soon as it is loaded.
    parts.Placed(&weapon, true);
    parts.Placed(&second, true);
    CHECK(arm.left && arm.flagged == 1);
    CHECK(!gun.flagged && !glass.flagged && !unread.flagged && !bare.flagged);
    CHECK(!g_wrongAsked);
    // One handed out in another way, as what stands for each material with no file is, and one the game hides itself.
    CHECK(!strange.loaded && !strange.flagged);
    CHECK(hidden.loaded && !hidden.flagged);
    // Not each frame, but again after a while, as the game loads its materials anew with a map.
    for (int i = 0; i < 50; ++i) parts.Placed(&weapon, true);
    CHECK(arm.flagged == 1);
    arm.left = false;
    for (int i = 0; i < 100; ++i) parts.Placed(&weapon, true);
    CHECK(arm.left && arm.flagged == 2);
    // Another weapon, or one with no such model.
    weapon.model = 9;
    parts.Placed(&weapon, true);
    CHECK(arm.left && arm.flagged == 2);
    // Back on the screen it is drawn as the game draws it, whichever weapon was held as the headset came off.
    parts.Placed(&weapon, false);
    weapon.model = 7;
    parts.Placed(&weapon, false);
    CHECK(!arm.left && arm.flagged == 3 && !gun.flagged && !hidden.flagged);
    for (int i = 0; i < 300; ++i) parts.Placed(&weapon, false);
    CHECK(arm.flagged == 3);

    std::string why;
    const Image other(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"kernel32.dll")));
    CHECK(!FindModelMaterials(other, other, why) && !why.empty());
#ifndef _WIN64
    // This program's own classes of the engine's names, with the methods asked for where the engine has them.
    CModelInfoClient modelInfo;
    CMaterial plain;
    CMaterial_QueueFriendly handedOut;
    CMaterialVar value;
    CTexture picture;
    Method(&modelInfo, 1, &Pops4), Method(&modelInfo, 14, &Pops20), Method(&modelInfo, 16, &Pops12);
    Method(&plain, 4, &Pops0), Method(&plain, 11, &Pops12), Method(&plain, 29, &Pops8), Method(&plain, 30, &Pops4);
    Method(&handedOut, 4, &PassesOn), Method(&handedOut, 29, &Pops8);
    Method(&value, 0, &Pops0), Method(&value, 17, &ValueIsDefined);
    Method(&picture, 15, &TextureIsError);
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    why.clear();
    const std::optional<ModelMaterials> read = FindModelMaterials(self, self, why);
    CHECK(read && why.empty());
    CHECK(read && read->material == TableOf(&handedOut) && read->material != TableOf(&plain) && read->typeAt == 0x1C);
    // One method that is another: none of it is used.
    const auto refused = [&](const void* object, std::size_t slot, void (*as)(), void (*was)(), const char* named) {
        Method(object, slot, as);
        why.clear();
        CHECK(!FindModelMaterials(self, self, why) && why.find(named) != std::string::npos);
        Method(object, slot, was);
    };
    refused(&modelInfo, 14, &Pops4, &Pops20, "CModelInfoClient ");
    refused(&plain, 11, &Pops4, &Pops12, "CMaterial ");
    refused(&handedOut, 4, &Pops0, &PassesOn, "CMaterial_QueueFriendly ");
    refused(&value, 0, &Pops4, &Pops0, "CMaterialVar ");
    refused(&value, 17, &Pops0, &ValueIsDefined, "CMaterialVar ");
    refused(&picture, 15, &Pops0, &TextureIsError, "CTexture ");
    CHECK(FindModelMaterials(self, self, why));
    CHECK(!FindModelMaterials(self, other, why) && why.find("CMaterial ") != std::string::npos);
#endif
}

}  // namespace uht::source
