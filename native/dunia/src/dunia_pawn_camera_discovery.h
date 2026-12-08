// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// The player's camera update in the 32-bit Dunia builds (Far Cry 2, Far Cry 3
// Blood Dragon), which tells play from a menu, a load, the pause screen and a
// motion comic whether or not the player holds a weapon.
//
// Dunia names each component class through a type getter, in Blood Dragon of
// the shape
//   test byte [guard], 1; push esi; mov esi, info; jne done;
//   or dword [guard], 1; call parent's getter; push eax; push "Name";
//   mov ecx, esi; call register; done: mov eax, esi; pop esi; ret
// in Far Cry 3's own FC3.dll (whole-program optimised, 2022) of the shape
//   mov eax, 1; test byte [guard], al; jne done; or dword [guard], eax;
//   push edi; call parent's getter; push "Name"; mov ecx, eax;
//   mov edi, info; call register; pop edi; done: mov eax, info; ret
// and in Far Cry 2 of the shape
//   cmp dword [info], 0; jne done; call parent's getter; push eax;
//   push "Name"; mov ecx, info; call register; done: mov eax, info; ret
// and the class's vtable holds that getter, or a jmp to it (slot 1). The
// player's first-person camera is CCameraPawnComponent. Its per-frame update
// is thiscall (this, float dt, dword), ret 8, and is the one function in the
// class's vtable, or in its second interface's (stored at this + 4 by the
// destructor, the one of its functions that stores the vtable, slot 0), that
// starts by asking the component for its pawn and leaving when there is none and ends in ret 8 (Far Cry 2's activation, slot
// 31, starts the same way but takes nothing): `mov esi, ecx; call pawn; mov edi, eax; ...;
// test edi, edi; je out` (Blood Dragon's FC3.dll 0x432249, slot 29 of
// 0x154dd40; FC3_d3d11.dll 0x437ddb), in Far Cry 3's own FC3.dll with the
// component handed to the getter in eax: `mov ebx, ecx; push esi; push edi;
// mov eax, ebx; mov [esp + d], ebx; call pawn; mov esi, eax; mov [esp + d],
// esi; test esi, esi; je out` (0x1411300, slot 29 of 0x1f689a0), or from the
// second interface `mov edi, ecx; lea ebx, [edi - 4]; mov ecx, ebx; call
// pawn; mov esi, eax; test esi, esi; ...; je out` (Dunia.dll 0x693c00, slot 0
// of 0xe9293c). Nothing is pinned per build.
namespace uht::dunia::pawn {

// Whether the player's sights are up, as the camera reads it to place the eye
// at the weapon's ironsight or hip offset. Far Cry 2 (Dunia.dll 0x693a2b, in
// 0x693a00, the update's first call after its pawn test):
//   mov ecx, pawn; call 0x7e1c0; test byte [eax + 4], 8; je hip
// where 0x7e1c0 is `mov eax, [ecx + 0x10]; add eax, 0x2d0; ret`. The bit is the
// one the ironsight toggle (0xf3f00) sets and clears as it sends
// IronSightOnFinished and IronSightOffBegin. Blood Dragon tests a whole byte
// (FC3.dll 0x43150c in 0x4314d7: `call 0x4196bf; cmp byte [eax + 0xdd], 0`,
// 0x4196bf being `mov eax, [ecx + 0x24]; add eax, 0x180; ret`), and Far Cry
// 3's own FC3.dll the same byte with the accessor inlined (0x1410f64 in
// 0x1410f20: `mov ecx, [edi + 0x24]; cmp byte [ecx + 0x25d], 0`); both pick
// the weapon's other eye offset while it is not 0.
struct SightsX86 {
    std::uintptr_t block = 0;  // thiscall (pawn) -> the block the bit is in; 0 where the pick reads the holder itself
    // The block is the object at +holder of the pawn, +offset in; the pick
    // asks for it only with a weapon in hand, so the object may be missing.
    std::uint32_t holder = 0, offset = 0;
    std::uint32_t at = 0;      // the byte in the block
    std::uint8_t mask = 0;     // the bit set while the sights are up; 0xff for a byte tested whole
};

struct CameraX86 {
    std::uintptr_t getter = 0;        // CCameraPawnComponent's type getter
    std::uintptr_t vtable = 0;        // its vtable
    std::uint32_t getterSlot = 0;     // the getter's slot in it
    std::uintptr_t updateVtable = 0;  // the vtable the update is in: that one or the second interface's
    std::uint32_t slot = 0;           // the update's slot in it
    std::uintptr_t update = 0;        // thiscall (this, float dt, dword), ret 8
    std::uintptr_t pawn = 0;          // thiscall (component) -> the pawn it follows, 0 for none
    bool pawnInEax = false;           // the getter takes the component in eax instead (Far Cry 3's own FC3.dll)
    std::uint32_t adjust = 0;         // the component is the update's `this` less this many bytes
    std::optional<SightsX86> sights;  // none where the update and its calls test no such byte
};

struct ResultX86 {
    std::optional<CameraX86> found;
    std::string why;
};

// A Dunia class found by its name: the type getter of either shape above that
// registers it, and the one vtable holding that getter (or a jmp to it), which
// starts at the nearest address at or before that entry that the code stores
// into an object (`mov dword [reg], vtable`, by a constructor and the
// destructor). The getter is in slot 1 in every build read.
struct ClassX86 {
    std::uintptr_t getter = 0;
    std::uintptr_t vtable = 0;
    std::uint32_t getterSlot = 0;
};

struct ClassResultX86 {
    std::optional<ClassX86> found;
    std::string why;
};

ClassResultX86 FindClassX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& name);

ResultX86 DiscoverX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

std::vector<std::string> DescribeX86(const CameraX86& c, std::uintptr_t base);

// Far Cry 2's single-player game in progress: CFCXGRStateSingleInGame, the
// game-rules state of a story game in play, asks every frame it is the game's
// state which state follows it (thiscall (this, out), ret 4, starting
// `cmp byte [ecx + n], 0; je`), and no other state does that query: not the
// main menu, a load, the editor or any multiplayer state. Found as the one
// function of that shape in the class's vtable that no other vtable holds
// (Dunia.dll 0x7f7f40, slot 11 of 0xeaaec0; in Far Cry 3's own FC3.dll after
// `push ebp; mov ebp, esp`, 0xee2580, slot 12 of 0x2024bc8).
struct SingleX86 {
    std::uintptr_t vtable = 0;
    std::uint32_t slot = 0;
    std::uintptr_t query = 0;  // thiscall (this, out), ret 4
};

struct SingleResultX86 {
    std::optional<SingleX86> found;
    std::string why;
};

SingleResultX86 DiscoverSinglePlayerX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

std::vector<std::string> DescribeSinglePlayerX86(const SingleX86& s, std::uintptr_t base);

// The class name a type getter of either shape above registers, or nothing
// when `getter` is not one.
std::optional<std::uintptr_t> TypeNameOf(const cameraunlock::memory::Memory& mem, std::uintptr_t getter);

struct PawnCall {
    std::uintptr_t getter = 0;
    std::uint32_t adjust = 0;  // 4 when the update's `this` is the second interface
    bool inEax = false;        // the component is handed in eax, not ecx
};

// The pawn getter the update calls first, and how its `this` is made from the
// update's, or nothing when the update does not start that way.
std::optional<PawnCall> PawnCallOf(const cameraunlock::memory::Memory& mem, std::uintptr_t update);

}  // namespace uht::dunia::pawn
