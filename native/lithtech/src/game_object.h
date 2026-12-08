// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "image.h"

// The one object of a game class that the game code's data reaches, found by
// the class's RTTI name. The game modules are loaded from temporary copies at
// a new base each run, so nothing about them is carried but names.
namespace uht::lithtech {

struct Located {
    std::string module;
    std::uintptr_t vtable = 0;
    std::uintptr_t slot = 0;    // the pointer variable, or 0 for a static object
    std::uintptr_t object = 0;  // the static object; read through `slot` otherwise

    // The object as it is now, or 0 while the pointer is empty or reaches
    // something else.
    std::uintptr_t Live() const;
};

// Reads every game module, so not on the render thread. Empty while no module
// declares the class or none of its objects is reached yet.
std::optional<Located> Locate(const std::vector<Module>& modules, const std::string& className);

// The one pointer member within `scanBytes` of `owner` that reaches an object
// whose vtable is `vtable`, as an offset; 0 when there is none or several reach
// different objects.
std::uintptr_t FindMember(std::uintptr_t owner, std::uintptr_t vtable, std::uintptr_t scanBytes);

std::string Rtti(const std::string& className);

// F.E.A.R. 2: the game code's update of a carried light, found by the loop in
// it that hands the light's engine handles, `stride` bytes apart and as many as
// the uint32 at `count` says, to ILTClient's SetObjectTransform (vtable byte
// offset `setOffset`) through the module's ILTClient holder variable
// `clientVar` (GameClient.dll 0x1007116a in the Steam build):
//   mov ecx,[clientVar]; mov edx,[ecx]; mov edx,[edx+setOffset]; ...;
//   call edx; add edi,1; add ebx,stride; cmp edi,[esi+count]
// The function starts after the int3 padding before it, on 16 bytes, with
// sub esp; the walk back stops at the first 0xCC byte, so one inside the body
// before the loop (an immediate or a displacement) leaves the function unfound.
// `at` is 0 when the module has none, and `several` says it has two. Throws
// when `setOffset` or `stride` is above 127, which the loop would not encode
// in a byte, or when `count` is below 128, which it would.
struct LightUpdate {
    std::uintptr_t at = 0;
    bool several = false;
};
LightUpdate FindLightUpdate(const Module& m, std::uintptr_t clientVar, std::uint32_t setOffset, std::uint32_t stride,
                               std::uint32_t count);

// F.E.A.R. 2's carried light as its game code lays it out, read out of the
// instructions that use each member (GameClient.dll in the Steam build):
//   the Flashlight's TurnOn (0x100711c0) and TurnOff (0x10070710), told by
//   their shape: each tests the on byte, follows the light's character
//   (+player[0]) to its flashlight component (+player[1]) and compares the
//   light at +player[2] with itself, then walks the engine light handles from
//   +lights, +stride apart, counted at +count (TurnOn's loop bound is max),
//   and sets or clears the on byte. The two must agree.
//   TurnOff sends the Flashlight's ClientFX sequence, at +sequence, to its End
//   state (0x100708f4).
//   The sequence's Loop state, the one code that pushes "LoopFX", creates the
//   running effect into its link at +link (0x10051db5), whose instance pointer
//   is the link's first word, then shows it (CClientFXInstance::Show,
//   0x1004e9d0), which walks the instance's effect list at +effectList, each
//   link {prev, next, effect}.
// `why` says what was not found, or found more than once. The shapes, as
// FindShape reads them:
namespace fear2_light {
// F.E.A.R. 2's Flashlight::TurnOn(bool, ...), from its first instruction to
// setting the on byte; its loop hands each engine light handle to the same
// interface slot TurnOff's does.
inline constexpr std::string_view kTurnOn =
    "81 EC ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 38 5F {on} ?? ?? ?? ?? ?? ?? ?? "
    "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? C2 08 00 "
    "8B 47 {p0} ?? ?? ?? ?? 8B 80 {p1:4} 8D 88 {p2:4} ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
    "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 8D 6F {lights} ?? ?? ?? ?? ?? ?? ?? "
    "?? ?? ?? ?? ?? ?? ?? 3B B7 {count:4} 8B 0D {iface:4} ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 8B 42 {slot} FF D0 "
    "?? ?? ?? 83 C5 {stride} 83 FE {max} ?? ?? 39 5F {p0} C6 47 {on} 01";
// Flashlight::TurnOff, the same way to clearing the on byte.
inline constexpr std::string_view kTurnOff =
    "81 EC ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 38 5F {on} ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? C2 04 00 "
    "8B 47 {p0} ?? ?? ?? ?? 8B 80 {p1:4} 8D 88 {p2:4} ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
    "?? ?? ?? ?? 39 9F {count:4} ?? ?? 8D 6F {lights} ?? ?? ?? ?? "
    "?? ?? ?? ?? ?? ?? ?? 8B 0D {iface:4} ?? ?? ?? ?? ?? ?? ?? 8B 42 {slot} FF D0 "
    "?? ?? ?? 83 C5 {stride} 3B B7 {count:4} ?? ?? 39 5F {p0} 88 5F {on}";
// In TurnOff: the sequence's virtual SetState(2), its End state.
inline constexpr std::string_view kSequenceEnd = "8B 87 {sequence:4} 8B 50 04 8D 8F {sequence:4} 6A 02 FF D2";
inline constexpr std::uintptr_t kTurnOffReach = 0x400;
// Loop_OnEnter: shuts down what the link holds, then reads the record's
// "LoopFX" and creates it into the link (passed in edi), then shows the
// instance the link's first word now holds.
inline constexpr std::string_view kLoopLink = "8B 4E {link} 85 C9 57 8D 7E {link}";
inline constexpr std::uintptr_t kLinkBefore = 0x40;
inline constexpr std::string_view kLoopShow = "57 89 5C 24 ?? E8 ?? ?? ?? ?? 8B 0F 85 C9 5B 74 ?? 0F B6 56 ?? 52 E8 {show:4}";
inline constexpr std::uintptr_t kShowAfter = 0x80;
// CClientFXInstance::Show(bool): from the list head's next, each link's effect
// at +8 and the next link at +4, back to the head.
inline constexpr std::string_view kShow = "53 8B 5C 24 08 55 56 8B E9 8B 75 {next} 57 8D 7D {list} 3B F7 74 ?? 84 DB 8B 4E 08 8B 76 04";
}  // namespace fear2_light

struct Fear2Light {
    std::string module;
    std::vector<std::uint32_t> player;
    std::uint32_t on = 0, lights = 0, stride = 0, count = 0, max = 0;
    std::uint32_t sequence = 0, link = 0, effectList = 0;
    std::uintptr_t turnOn = 0, turnOff = 0, loop = 0;
};
struct Fear2LightFound {
    std::optional<Fear2Light> light;
    std::string why;
};
Fear2LightFound FindFear2Light(const std::vector<Module>& modules);

// F.E.A.R.'s carried light as its game code lays it out, read out of the
// instructions that use each member. GameClient.dll of the 1.08 patch,
// Extraction Point and Perseus Mandate hold the same code at other addresses,
// TurnOn but for its registers (1.08's addresses here):
//   the Flashlight's TurnOff (0x1004cc50) and TurnOn (0x1004d400), told by
//   their shape: each tests the on byte and walks the engine light handles
//   from +lights, +stride apart, counted at +count (TurnOn's loop bound is
//   max), through ILTCommon's SetObjectFlags, then clears or sets the on byte.
//   The two must agree. TurnOff sends the Flashlight's ClientFX sequence, at
//   +sequence, to its End state (0x1004cd7b).
//   TurnOn updates the light at once (Update(1000.0f), 0x1004cfb0), whose
//   first call, Helper_GetTransform (0x1004bb00), tests the object the light
//   follows at +follows before it reads its transform.
//   The sequence's Loop state, the one code that pushes "LoopFX", creates the
//   running effect into its link at +link (0x1001e2cb), whose first word is
//   the instance, then shows it (sets a byte on it, 0x1001bf50).
//   CClientFXInstance's OnLinkBroken, in the vtable its RTTI names
//   (0x1001c580), walks the instance's effect list at +effectList.
namespace fear_light {
inline constexpr std::string_view kTurnOff =
    "51 53 8B D9 8A 43 {on} ?? ?? ?? ?? ?? ?? ?? ?? C3 8B 83 {count:4} ?? ?? ?? ?? ?? ?? ?? ?? 8D 7B {lights} "
    "?? ?? ?? ?? ?? ?? 8B 0D {iface:4} ?? ?? 6A 01 6A 00 6A 00 50 FF 52 {slot} "
    "8B 83 {count:4} ?? 83 C7 {stride} ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? C6 43 {on} 00";
// The expansions keep `this` in edi and walk the handles with ebx, where 1.08
// uses ebx and edi, so the registers are left open.
inline constexpr std::string_view kTurnOn =
    "51 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 8A ?? {on} 84 C0 0F 85 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
    "33 F6 8D ?? {lights} ?? ?? ?? ?? ?? ?? ?? 8B ?? {count:4} 8B 0D {iface:4} ?? ?? ?? ?? 6A 01 1B ED F7 DD 55 6A 00 50 "
    "FF 52 {slot} 46 83 ?? {stride} 83 FE {max} ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? C6 ?? {on} 01";
// In TurnOff: the sequence's virtual SetState(2), its End state.
inline constexpr std::string_view kSequenceEnd = "8B 83 {sequence:4} 8D 8B {sequence:4} 6A 02 FF 10";
inline constexpr std::uintptr_t kTurnOffReach = 0x200;
// In TurnOn: Update(1000.0f).
inline constexpr std::string_view kUpdateNow = "68 00 00 7A 44 8B ?? E8 {update:4}";
inline constexpr std::uintptr_t kTurnOnReach = 0x200;
// Update's start: a transform on the stack, its last store 1.0f, handed to
// Helper_GetTransform.
inline constexpr std::string_view kUpdate =
    "83 EC ?? 53 56 57 8D 44 24 ?? 50 8B F1 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
    "C7 44 24 ?? 00 00 80 3F E8 {transform:4}";
// Helper_GetTransform's start: the object it follows read and tested, and with
// none the transform it was handed zeroed.
inline constexpr std::string_view kGetTransform = "83 EC ?? 56 8B F1 8B 56 {follows} 33 C9 3B D1 75 ?? 8B 44 24 ?? 89 08 89 48 04";
// Loop_OnEnter: shuts down what the link holds; then, after the push of
// "LoopFX", shows the instance the link's first word now holds.
inline constexpr std::string_view kLoopLink = "8B 43 {link} 85 C0 8D 73 {link}";
inline constexpr std::uintptr_t kLinkBefore = 0x60;
inline constexpr std::string_view kLoopShow = "8B 0E 85 C9 74 ?? E8 {show:4}";
inline constexpr std::uintptr_t kShowAfter = 0xC0;
inline constexpr std::string_view kShow = "C6 41 ?? 01 C3";
// CClientFXInstance::OnLinkBroken: from the list head's next, back to the head.
inline constexpr std::string_view kUnlinked =
    "8B 44 24 04 83 EC ?? 53 56 57 8B F9 8D 4F ?? 3B C1 75 ?? 8B CF E8 ?? ?? ?? ?? 8B 77 {next} 83 C7 {list} 3B F7";
inline constexpr std::size_t kInstanceSlots = 8;
}  // namespace fear_light

struct FearLight {
    std::string module;
    std::uint32_t follows = 0, on = 0, lights = 0, stride = 0, count = 0, max = 0;
    std::uint32_t sequence = 0, link = 0, effectList = 0;
    std::uintptr_t turnOn = 0, turnOff = 0, loop = 0;
};
struct FearLightFound {
    std::optional<FearLight> light;
    std::string why;
};
FearLightFound FindFearLight(const std::vector<Module>& modules);

// The ClientFX effect module's light effect as its code lays it out
// (ClientFx.fxd of F.E.A.R. 1.08, Extraction Point and Perseus Mandate, and of
// F.E.A.R. 2; 1.08's addresses here, F.E.A.R. 2's Steam build in brackets).
// The module has no RTTI, so the effect is told by its type number:
//   the exported fxDelete (0x10008010 [0x10007700]) switches on the effect's
//   type, the uint32 at +typeOffset, one case per type from 1, each handing
//   the effect to its type's bank;
//   the effect table's "DynaLight" entry {name, create, ...} creates from one
//   of those banks (0x10008610 [0x10007260]), whose case gives the type number;
//   CDynaLightFX's constructor (0x1000f6e0 [0x1000dd10]) hands that number to
//   CBaseFX's and, after its vtable, clears its light at +light;
//   EnumerateObjects, in that vtable (0x1000f730 [0x1000dd60]), hands the
//   light at +light to the callback it is given.
// The two games' compilers write the same code differently (fxDelete's
// decrement, its cases' arguments, and F.E.A.R. 2's light past +0x7F, so read
// with a four-byte displacement), so each game has its own set of shapes.
namespace fx_light {
struct Code {
    std::string_view remove, removeCase, constructor, enumerate;
    bool lightDword;  // the light's offset is read from a four-byte displacement, not a byte
};
inline constexpr Code kCode[] = {
    // F.E.A.R., Extraction Point and Perseus Mandate
    {"8B 44 24 04 8B 48 {type} 49 83 F9 {last} 0F 87 ?? ?? ?? ?? FF 24 8D {table:4}", "6A 01 50 B9 {bank:4} E8",
     "56 6A {type} 8B F1 E8 ?? ?? ?? ?? C7 06 {vtable:4} C7 46 {light} 00 00 00 00",
     "8B 41 {light} 85 C0 74 ?? 8B 54 24 08 52 50 51 FF 54 24 10", false},
    // F.E.A.R. 2
    {"8B 44 24 04 8B 48 {type} 83 C1 FF 83 F9 {last} 0F 87 ?? ?? ?? ?? FF 24 8D {table:4}", "50 B9 {bank:4} E8",
     "56 6A {type} 8B F1 E8 ?? ?? ?? ?? C7 06 {vtable:4} C7 86 {light:4} 00 00 00 00",
     "8B 81 {light:4} 85 C0 74 ?? 8B 54 24 08 52 50 51 FF 54 24 10", true},
};
inline constexpr std::uintptr_t kCreateReach = 16;
inline constexpr std::size_t kSlots = 16;
}  // namespace fx_light

struct EffectLayout {
    std::string module;
    std::uint32_t typeOffset = 0, type = 0, light = 0;
    std::uintptr_t remove = 0, constructor = 0;
};
struct EffectLayoutFound {
    std::optional<EffectLayout> layout;
    std::string why;
};
EffectLayoutFound FindEffectLayout(const std::vector<Module>& modules);

// Whether [[object + path[0]] + path[1]] + path[2] is `object` itself.
bool LeadsBack(std::uintptr_t object, const std::vector<std::uint32_t>& path);

// The effects on a ClientFX instance's effect list, an LTList whose head
// {prev, next} is at `instance + list`. Each node is the LTLink
// {prev, next, CBaseFX*} the effect holds. `error` says why the walk stopped
// when the list is not laid out that way.
struct EffectList {
    std::vector<std::uintptr_t> effects;
    std::string error;
};
EffectList Effects(std::uintptr_t instance, std::uint32_t list, std::size_t maxEffects);

}  // namespace uht::lithtech
