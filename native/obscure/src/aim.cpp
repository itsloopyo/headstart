// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim.h"

#include <cmath>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "character.h"
#include "detour.h"
#include "discover.h"
#include "lean.h"
#include "look.h"
#include "view.h"
#include "zoe.h"

namespace uht::obscure::aim {
namespace {

namespace log = ::cameraunlock::logging;

using VectorFn = float*(__fastcall*)(void* item, void* edx, float* out);
using FireFn = int(__fastcall*)(void* gun, void* edx);
// CPlayerHuman's SetDirection keeps the facing level and turns the skeleton
// and the AI mobility with it.
using SetDirectionFn = void(__fastcall*)(void* human, void* edx, const float* direction);

// The farthest the look is followed for the point a shot is turned onto; a
// look that meets nothing nearer is aimed this far out.
constexpr double kReach = 10000;
// Under a millimetre between two updates is standing still.
constexpr double kStillCm = 0.1;
// A muzzle nearer the point than this gives no direction to turn the shot onto.
constexpr double kShortestShot = 1e-3;
// A facing within this of the look on both ground axes is already turned to it.
constexpr float kFacedWithin = 1e-4f;

struct Seat {
    std::uintptr_t human = 0;
    float position[3]{};
    bool logged = false;
};
Seat g_seats[character::kPlayers];

using code::U32;

const found::Items& It() { return *found::Get().items.value; }

VectorFn g_direction = nullptr;
FireFn g_fire = nullptr;
bool g_loggedShot[character::kPlayers]{};
bool g_loggedLock[character::kPlayers]{};

// The player whose first-person look a gun follows; -1 when its holder is not
// a local player in first person.
int Shooter(void* gun) {
    const int player = PlayerOf(U32(reinterpret_cast<std::uintptr_t>(gun) + It().owner));
    if (player < 0 || !view::FirstPersonLook(player)) return -1;
    return player;
}

float* __fastcall GunDirection(void* gun, void* edx, float* out) {
    g_direction(gun, edx, out);
    const int player = Shooter(gun);
    if (player < 0) return out;
    const look::Look l = *view::FirstPersonLook(player);
    const V3 eye = *view::FirstPersonEye(player);
    const V3 f = look::Forward(l);
    const double reach = lean::FirstHit(eye, {eye.x + f.x * kReach, eye.y + f.y * kReach, eye.z + f.z * kReach}).value_or(kReach);
    const V3 target{eye.x + f.x * reach, eye.y + f.y * reach, eye.z + f.z * reach};
    float m[3];
    reinterpret_cast<VectorFn>(U32(U32(reinterpret_cast<std::uintptr_t>(gun)) + It().muzzle))(gun, nullptr, m);
    const V3 d{target.x - m[0], target.y - m[1], target.z - m[2]};
    const double n = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (!(n > kShortestShot)) return out;
    Store({d.x / n, d.y / n, d.z / n}, out);
    if (!g_loggedShot[player]) {
        g_loggedShot[player] = true;
        log::Line("aim: player %d's gun was pointed at what the look meets, %.0f cm out, along (%.3f %.3f %.3f)", player + 1,
                  reach, out[0], out[1], out[2]);
    }
    return out;
}

int __fastcall GunFire(void* gun, void* edx) {
    const int player = Shooter(gun);
    if (player < 0) return g_fire(gun, edx);
    const std::uintptr_t human = U32(reinterpret_cast<std::uintptr_t>(gun) + It().owner);
    auto* const monster = reinterpret_cast<std::uint32_t*>(human + It().lockedMonster);
    auto* const object = reinterpret_cast<std::uint32_t*>(human + It().lockedObject);
    const std::uint32_t lockedMonster = *monster;
    const std::uint32_t lockedObject = *object;
    if (!lockedMonster && !lockedObject) return g_fire(gun, edx);
    *monster = 0;
    *object = 0;
    const int fired = g_fire(gun, edx);
    *monster = lockedMonster;
    *object = lockedObject;
    if (!g_loggedLock[player]) {
        g_loggedLock[player] = true;
        log::Line("aim: player %d's shot was fired along the look past the lock, which was put back after it", player + 1);
    }
    return fired;
}

}  // namespace

int PlayerOf(std::uintptr_t human) {
    if (!human) return -1;
    for (int i = 0; i < character::kPlayers; ++i)
        if (const std::uintptr_t real = found::RealPlayer(i); real && U32(real + found::Get().core.playerCharacter) == human) return i;
    return -1;
}

bool Aiming(int player) {
    const auto& aim = found::Get().aim.value;
    const std::uintptr_t real = found::RealPlayer(player);
    if (!aim || !real) return false;
    const std::uintptr_t human = U32(real + found::Get().core.playerCharacter);
    return human && U32(human + aim->state) == aim->aiming;
}

void Install() {
    const found::Items& it = It();
    // Every gun shares its direction and its fire (discover.cpp), so one original serves them all.
    g_direction = reinterpret_cast<VectorFn>(U32(it.guns[0] + it.direction));
    detour::PatchVtables(it.guns, it.direction, reinterpret_cast<void*>(&GunDirection), "gun");
    const std::uintptr_t fire = U32(it.guns[0] + it.fire);
    cameraunlock::hooks::InstallHookOrThrow(fire, reinterpret_cast<void*>(&GunFire), &g_fire, "CItGun's fire");
    log::Line("aim: the guns' direction (vtable +0x%X of %zu gun classes) and their fire (%p) follow a first-person look",
              static_cast<unsigned>(it.direction), it.guns.size(), reinterpret_cast<void*>(fire));
}

void Face(std::uintptr_t realPlayer, int player, double yaw) {
    const auto& body = found::Get().body.value;
    if (!body) return;
    Seat& s = g_seats[player];
    const std::uintptr_t human = U32(realPlayer + found::Get().core.playerCharacter);
    if (!human) return;
    const auto* at = reinterpret_cast<const float*>(human + body->position);
    const bool known = s.human == human;
    const double moved = std::sqrt((at[0] - s.position[0]) * (at[0] - s.position[0]) +
                                   (at[1] - s.position[1]) * (at[1] - s.position[1]) +
                                   (at[2] - s.position[2]) * (at[2] - s.position[2]));
    s.human = human;
    s.position[0] = at[0], s.position[1] = at[1], s.position[2] = at[2];
    const bool still = known && moved < kStillCm;
    if (!still) return;
    const float* f = reinterpret_cast<const float*>(human + body->facing);
    const float want[3] = {static_cast<float>(std::cos(yaw)), static_cast<float>(std::sin(yaw)), 0.0f};
    if (std::fabs(f[0] - want[0]) < kFacedWithin && std::fabs(f[1] - want[1]) < kFacedWithin) return;
    reinterpret_cast<SetDirectionFn>(U32(U32(human) + body->setDirection))(reinterpret_cast<void*>(human), nullptr, want);
    if (!s.logged) {
        s.logged = true;
        log::Line("aim: player %d's character, standing still, was turned to face the look (%.3f %.3f)", player + 1, f[0], f[1]);
    }
}

}  // namespace uht::obscure::aim
