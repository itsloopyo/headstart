// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The 32-bit builds' weapon update (Far Cry 3 Blood Dragon,
// dunia_reticle_discovery.h SiteX86): the crosshair sent to the player's
// entity, and whether a player's weapon is in play.

#include "dunia_reticle.h"

#include <Windows.h>

#include <atomic>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>

#include "dunia_pawn_camera.h"
#include "dunia_reticle_parts.h"

namespace uht::duniareticle {

#if !defined(_WIN64)
namespace {

namespace log = ::cameraunlock::logging;
using parts::Field;

// The weapon update and the calls the crosshair's message is made and sent
// with. Each is the game's own, called the way the update calls it, on the
// thread the update runs on.
using UpdateX86 = std::uintptr_t(__thiscall*)(void* weapon, float dt);
// Far Cry 3's own FC3.dll: (weapon, float dt) on the stack, ret 8.
using UpdateStackX86 = std::uintptr_t(__stdcall*)(void* weapon, float dt);
using ThisGet = std::uintptr_t(__thiscall*)(void* self);
using CdeclGet = std::uintptr_t(__cdecl*)(std::uintptr_t);
using Dispatch = std::uintptr_t(__thiscall*)(void* to, void* message);

// Room for the message on the stack; discovery reads how much of it the
// update fills (0x20 in Blood Dragon).
constexpr std::uint32_t kMessageRoom = 0x40;
// A player's weapon component not updated for this long: not in play (a
// menu, a load, the pause screen, a comic).
constexpr ULONGLONG kPlayingMs = 500;

// The weapon component's update, thiscall (component, float dt, dword), ret 8;
// what it leaves in eax is handed back as it was.
using ComponentX86 = std::uintptr_t(__fastcall*)(void* component, void* edx, float dt, std::uint32_t extra);

struct StateX86 {
    dunia::reticle::SiteX86 site;
    UpdateX86 update = nullptr;
    UpdateStackX86 updateStack = nullptr;
    ComponentX86 component = nullptr;
    // Whether a 32-bit form moves the crosshair: this one with a [reticle],
    // or the Magma HUD's.
    bool crosshair = false;
    std::atomic<ULONGLONG> playerAt{0};
    parts::Sent sent;
    log::LogLimit ownerLogs{8};
};

StateX86 gx;

// The update's own test of its owner before it projects a scripted aim: the
// owner's controller, as the character it drives, cast to a player.
bool IsPlayer(std::uintptr_t owner) {
    const auto& s = gx.site;
    const auto controller = Field<std::uintptr_t>(owner + s.controller);
    if (!controller) return false;
    const auto vtable = Field<std::uintptr_t>(controller);
    const auto asked = reinterpret_cast<ThisGet>(Field<std::uintptr_t>(vtable + s.controllerCall))(reinterpret_cast<void*>(controller));
    if (!asked) return false;
    const std::uintptr_t character = reinterpret_cast<ThisGet>(s.toCharacter)(reinterpret_cast<void*>(asked));
    return character && reinterpret_cast<CdeclGet>(s.asPlayer)(character) != 0;
}

void Send(std::uintptr_t owner, float x, float y) {
    const auto& s = gx.site;
    alignas(16) std::uint8_t message[kMessageRoom] = {};
    if (s.messageCtor) reinterpret_cast<ThisGet>(s.messageCtor)(message);
    std::memcpy(message, &s.messageVtable, sizeof(std::uint32_t));
    if (s.messageAllOnes) std::memset(message + s.messageAllOnes, 0xff, sizeof(std::uint32_t));
    const auto entity = Field<std::uintptr_t>(owner + s.entity);
    std::memcpy(message + s.messageId, reinterpret_cast<const void*>(entity), 8);
    const float xy[2] = {x, y};
    std::memcpy(message + s.messageXy, xy, sizeof(xy));
    const auto to = Field<std::uintptr_t>(entity + s.dispatcher);
    const auto vtable = Field<std::uintptr_t>(to);
    reinterpret_cast<Dispatch>(Field<std::uintptr_t>(vtable + s.dispatchCall))(reinterpret_cast<void*>(to), message);
}

std::uintptr_t __fastcall UpdateDetourX86(void* weapon, void* /*edx*/, float dt) {
    const auto* w = static_cast<const std::uint8_t*>(weapon);
    const bool scripted = w[gx.site.flag] != 0;
    const std::uintptr_t r = gx.update(weapon, dt);
    const auto field = Field<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(weapon) + gx.site.ownerField);
    if (!field) return r;
    const std::uintptr_t owner = reinterpret_cast<ThisGet>(gx.site.ownerGetter)(reinterpret_cast<void*>(field));
    if (!owner || !IsPlayer(owner)) return r;
    parts::NoteWeapon(weapon);
    parts::PlaceSent(gx.sent, &Send, owner, scripted ? reinterpret_cast<const float*>(w + gx.site.place) : nullptr);
    return r;
}

// The entity at +at of the block at +block of the object at `object`, 0 where
// any link is missing.
std::uintptr_t EntityOf(std::uintptr_t object, std::uint32_t block, std::uint32_t at) {
    if (!object) return 0;
    const auto b = Field<std::uintptr_t>(object + block);
    return b ? Field<std::uintptr_t>(b + at) : 0;
}

// Far Cry 3's own form: a weapon is the player's when its owner's entity is
// the entity of the pawn the player's camera follows; the message goes to
// that pawn, as the update sends it to its owner's CPawn.
std::uintptr_t __stdcall UpdateDetourStackX86(void* weapon, float dt) {
    const auto& s = gx.site;
    const auto* w = static_cast<const std::uint8_t*>(weapon);
    const bool scripted = w[s.flag] != 0;
    const std::uintptr_t r = gx.updateStack(weapon, dt);
    const std::uintptr_t pawn = duniapawn::PlayerPawn();
    if (!pawn) return r;
    const std::uintptr_t owner = EntityOf(Field<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(weapon) + s.ownerField), s.ownerBlock, s.ownerEntity);
    const std::uintptr_t player = EntityOf(pawn, s.entity, s.dispatcher);
    if (!owner || owner != player) {
        if (const char* tail = gx.ownerLogs.Take())
            log::Line("reticle: weapon %p's owner is entity %p, the player's pawn %p is entity %p: not the player's%s", weapon,
                      reinterpret_cast<void*>(owner), reinterpret_cast<void*>(pawn), reinterpret_cast<void*>(player), tail);
        return r;
    }
    parts::NoteWeapon(weapon);
    parts::PlaceSent(gx.sent, &Send, pawn, scripted ? reinterpret_cast<const float*>(w + s.place) : nullptr);
    return r;
}

// The game asks the component for its owner straight after the original, every
// time; so does this.
std::uintptr_t __fastcall ComponentDetourX86(void* component, void* edx, float dt, std::uint32_t extra) {
    const std::uintptr_t r = gx.component(component, edx, dt, extra);
    const std::uintptr_t owner = reinterpret_cast<ThisGet>(gx.site.ownerGetter)(component);
    if (owner && IsPlayer(owner)) gx.playerAt.store(GetTickCount64(), std::memory_order_relaxed);
    return r;
}

}  // namespace

void InstallX86(const dunia::reticle::SiteX86& site, bool crosshair) {
    if (site.messageSize > kMessageRoom || site.messageId + 8 > kMessageRoom || site.messageXy + 8 > kMessageRoom ||
        site.messageAllOnes + 4 > kMessageRoom)
        throw std::runtime_error("the crosshair's message is larger than the room the hook makes for it");
    gx.site = site;
    gx.crosshair = crosshair;
    cameraunlock::hooks::InitializeHooksOrThrow();
    if (site.stackWeapon) {
        if (!crosshair) return;
        cameraunlock::hooks::CreateHookOrThrow(site.update, &UpdateDetourStackX86, &gx.updateStack, "the weapon's reticle update");
        cameraunlock::hooks::EnableHookOrThrow(site.update, "the weapon's reticle update");
        log::Line("reticle: the weapon update of the pawn the player's camera follows sends the HUD where the shot's line meets the drawn picture");
        return;
    }
    // Both made before either is turned on, so a failure leaves neither on.
    cameraunlock::hooks::CreateHookOrThrow(site.component, &ComponentDetourX86, &gx.component, "the weapon component's update");
    if (crosshair) cameraunlock::hooks::CreateHookOrThrow(site.update, &UpdateDetourX86, &gx.update, "the weapon's reticle update");
    cameraunlock::hooks::EnableHookOrThrow(site.component, "the weapon component's update");
    log::Line("reticle: the player's weapon component update is watched for whether the player is in play");
    if (!crosshair) return;
    cameraunlock::hooks::EnableHookOrThrow(site.update, "the weapon's reticle update");
    log::Line("reticle: the player's weapon update sends the HUD where the shot's line meets the drawn picture");
}

bool PlayerWeaponUpdating() { return GetTickCount64() - gx.playerAt.load(std::memory_order_relaxed) <= kPlayingMs; }

namespace parts {
bool X86Moves() { return gx.crosshair; }
void SetX86Moves() { gx.crosshair = true; }
}  // namespace parts
#endif

}  // namespace uht::duniareticle
