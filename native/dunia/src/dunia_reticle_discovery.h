// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Finds where the held weapon hands the HUD its crosshair: the weapon's
// reticle update, called (weapon, float dt, player), keeps the crosshair's
// place on screen as a float2 in the weapon and publishes it to a HUD
// property in the weapon only when either half has moved past a threshold:
//   movss xmmA, [rP+4]; subss xmmA, ..; andps xmmA, ..; comiss xmmA, ..; jbe skip
//   lea rcx, [rW+property]; mov rdx, rP; call publish
// with rP = lea [rW+position] and rW the weapon, the update's first argument.
// Read in Far Cry 6 (FC_m64d3d12.dll 0x27ee70e from Ubisoft, 0x280053e from
// Steam, both +0xb74 and +0x1340; far-cry-6-headtracking src/reticle.cpp).
// Far Cry 5 and New Dawn publish on every call instead, a copy of the float2
// made on the stack, with no threshold test:
//   movss xmmA, [rW+position]; lea rcx, [rW+property]; movss xmmB, [rW+position+4];
//   lea rdx, [rS+d]; movss [rS+d], xmmA; movss [rS+d+4], xmmB; call publish
// (FC_m64.dll: Far Cry 5 update 0x1dc09f0, +0x4e4 to +0x9b0 through 0x1d50a20;
// New Dawn 0xf6bf7c0, +0x4ec to +0xa28 through 0x1cf3f60). The place is the
// one the game's GetReticleScreenPos script call reads (Far Cry 5 0x1da9990
// returns +0x4e4, New Dawn +0x4ec). Nothing is pinned per build.
//
// Far Cry Primal sends its HUD an event instead, and only while a script
// places the crosshair (the HUD keeps it at the middle otherwise). The
// crosshair component's update, (component, float dt), asks a getter for the
// component's owner, returns at once while a flag in the component is clear,
// else works out the place, keeps it as a float2 (x right, y up), and sends:
//   mov eax, [rip+g]; mov rcx, [rO+entity]; movss xmmY, [rC+place+4];
//   movss xmmX, [rC+place]; mov [rsp+M+k], eax; ...; movss [rS+x], xmmX;
//   xorps xmmY, -0; movss [rS+x+4], xmmY; ...; lea rax, [rip+vtable];
//   lea rdx, [rsp+M]; mov [rsp+M], rax; mov rax, [rcx]; mov [rsp+M+id], rax;
//   mov rcx, [rcx+dispatcher]; mov rax, [rcx]; call [rax+slot]
// (FCPrimal.exe live image, ts 0x57d93bd3: update 0x4b5e640, owner getter
// 0x4918120 on +0x70, flag +0x3b4, place +0x3c0, event vtable 0x2bb7cc0, x at
// +0x20, sent through slot 0x58 of [[owner+0x10]+0x10]).
namespace uht::dunia::reticle {

// One field of the event other than its vtable, the sender's id and x, y:
// copied from a global of the game's when `global` is set, else `value`.
struct EventField {
    std::uint32_t at = 0;
    std::uint8_t size = 0;  // 1, 2, 4 or 8
    std::uintptr_t global = 0;
    std::int64_t value = 0;
};

constexpr std::size_t kEventFields = 8;
// The event is built in this much room, zeroed; discovery refuses a field that
// starts inside it and runs past it, and takes stores from it up as the
// update's other locals.
constexpr std::uint32_t kEventRoom = 0x40;

struct Event {
    std::uint32_t flag = 0;         // byte in the component: a script places the crosshair
    std::uint32_t ownerField = 0;   // in the component: what the owner getter is called on
    std::uintptr_t ownerGetter = 0; // (that) -> the owner, 0 for one with no HUD
    std::uint32_t entity = 0;       // in the owner: the entity block, its id at +0
    std::uint32_t dispatcher = 0;   // in the entity block: the object events go to
    std::uint32_t dispatchCall = 0; // its vtable byte offset, (dispatcher, event)
    std::uintptr_t vtable = 0;      // the event's
    std::uint32_t id = 0;           // in the event: the sender's id, 8 bytes
    std::uint32_t xy = 0;           // in the event: x right, y down, 1 at the edge
    std::uint32_t size = 0;         // the bytes the update fills, at most kEventRoom
    std::array<EventField, kEventFields> fields{};
    std::size_t fieldCount = 0;
    // The flag's test: the `je` to the update's epilogue (`done`) taken while
    // the flag is clear, with nothing else done on that path. There the
    // component is in register `component` and its owner in `owner` (x86
    // numbering, 7 for rdi), which no instruction before it writes since the
    // prologue kept them; after it the update may reuse them (Far Cry 4's
    // scripted path ends with another object in rdi). A debug register
    // breakpoint on it does what an inline detour would after the update on
    // every call with the flag clear (Far Cry 4, whose FC64.dll takes no
    // inline hooks).
    std::uintptr_t gate = 0;
    std::uintptr_t done = 0;
    std::uint8_t component = 0;
    std::uint8_t owner = 0;
};

struct Site {
    std::uintptr_t update = 0;   // (weapon, float dt, player)
    std::uintptr_t publish = 0;  // (property, const float xy[2])
    // In the weapon: the crosshair's place, x right and y down with 1 at the
    // frame's edge, and the HUD property it is published to.
    std::uint32_t position = 0;
    std::uint32_t property = 0;
    // The copy form (Far Cry 5, New Dawn): the update hands the HUD a copy of
    // its place on the way out, but returns early without it on some paths
    // (no HUD for this weapon: an NPC's gun in a cutscene), and the property
    // is not one that can be set then. The crosshair is moved inside that
    // publish only, never published on its own.
    bool insidePublish = false;
    // The event form (Far Cry Primal): `update` is the component's, `position`
    // its place (y up), and no publish or property. The detour sends the
    // event itself, on every call that has an owner.
    std::optional<Event> event;
};

struct Result {
    std::optional<Site> found;
    std::string why;
};

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code);

std::vector<std::string> Describe(const Site& s, std::uintptr_t base);

// The 32-bit builds (Far Cry 3 Blood Dragon's FC3.dll and FC3_d3d11.dll). The
// HUD keeps the crosshair at the middle of the frame unless the weapon tells
// the player's entity where to put it: a script's SetReticleOffset (the turret
// and chopper sequences) sets a flag in the weapon, and the weapon's per-frame
// update, (weapon, float dt) thiscall, then projects the aim to the screen,
// keeps the place, and sends the player's entity a message carrying it:
//   lea ecx, [ebp+M]; call ctor; ...; mov [ebp+M], vtable;
//   movss [ebp+M+x], ..; movss [ebp+M+x+4], ..  (x right, y down, 1 at the edge)
//   mov eax, [owner+4]; [ebp+M+id] = [eax], [eax+4];
//   mov eax, [eax+0xc]; mov edx, [eax]; lea ecx, [ebp+M]; push ecx; mov ecx, eax; call [edx+0x28]
// with the owner from a getter on a field of the weapon, and, before the aim
// is projected, the owner checked to be a player:
//   [owner+0x40] -> vfunc -> thiscall -> cdecl cast, nonzero for a player.
// Read in FC3.dll 0x511063 and FC3_d3d11.dll 0x5170b4 (Steam, 0x5da84291 and
// 0x5da83ea7); every offset and call is read off the update's code.
struct SiteX86 {
    std::uintptr_t update = 0;       // thiscall (weapon, float dt), ret 4
    std::uint32_t flag = 0;          // byte in the weapon: a script placed the crosshair
    std::uint32_t place = 0;         // in the weapon: the place the script's path keeps, x right and y up
    std::uint32_t ownerField = 0;    // the weapon's field the owner getter is called on
    std::uintptr_t ownerGetter = 0;  // thiscall (field) -> owner entity, 0 for none
    std::uint32_t controller = 0;    // in the owner: what is asked whether it is a player
    std::uint32_t controllerCall = 0;  // its vtable byte offset
    std::uintptr_t toCharacter = 0;  // thiscall (that) -> ...
    std::uintptr_t asPlayer = 0;     // cdecl (...) -> the player, 0 for anything else
    std::uintptr_t messageCtor = 0;  // thiscall (message)
    std::uintptr_t messageVtable = 0;
    std::uint32_t messageSize = 0;   // bytes of the message the update fills
    std::uint32_t messageId = 0;     // in the message: the owner's entity id, two dwords
    std::uint32_t messageXy = 0;     // in the message: x and y
    std::uint32_t entity = 0;        // in the owner: the entity block (id at +0, +4)
    std::uint32_t dispatcher = 0;    // in the entity block: the object messages go to
    std::uint32_t dispatchCall = 0;  // its vtable byte offset, thiscall (dispatcher, message)
    // The update is called from the weapon slot's update, thiscall (slot,
    // float dt), only while the slot holds a weapon; that from the weapon
    // component's update, a vtable entry, thiscall (component, float dt, two
    // more dword), `ret 8`, with the slot at component+slotField. The
    // component's update runs every frame the player's character is updated,
    // armed or not, and the owner getter takes the component itself.
    std::uintptr_t slotUpdate = 0;
    std::uintptr_t component = 0;
    std::uint32_t slotField = 0;

    // Far Cry 3's own FC3.dll and FC3_d3d11.dll (whole-program optimised,
    // 2022) make the same update a different way (FC3.dll 0x32ac20,
    // FC3_d3d11.dll 0x332ca0):
    //   push ebp; mov ebp, esp; ...; mov w, [ebp+8]       (weapon, float dt), ret 8
    //   mov a, [w+0x60]; mov b, [a+0x28]; mov e, [b+0xc]  the owner's entity
    //   ... the entity's CPawn component, owner below, the one the player's
    //   first-person camera follows (dunia_pawn_camera_discovery.h)
    //   mov [esp+M+4], 0; mov [esp+M+8], -1; mov byte [esp+M+0xc], 0;
    //   mov [esp+M], vtable                                no constructor
    //   then the id, x and y and the dispatch as in Blood Dragon, on esp.
    // The message's vtable is COffsetReticulePositionEvent's, found from its
    // type getter. These have stackWeapon set, no ctor, owner/ toCharacter/
    // asPlayer, slot or component: a weapon is the player's when its owner's
    // entity, [[[w+ownerField]+ownerBlock]+ownerEntity], is the entity of the
    // pawn the player's camera follows, [[pawn+entity]+dispatcher].
    bool stackWeapon = false;
    std::uint32_t ownerBlock = 0, ownerEntity = 0;
    std::uint32_t messageAllOnes = 0;  // in the message: a dword set to -1, 0 for none
};

struct ResultX86 {
    std::optional<SiteX86> found;
    std::string why;
};

ResultX86 DiscoverX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

// The update's shape checked from its first instruction.
std::optional<SiteX86> ReadSiteX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t start);

// Far Cry 3's own form checked from its first instruction, `vtable` the
// message class's.
std::optional<SiteX86> ReadSiteStackX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t start, std::uintptr_t vtable);

std::vector<std::string> DescribeX86(const SiteX86& s, std::uintptr_t base);

}  // namespace uht::dunia::reticle
