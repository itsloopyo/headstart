// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "discovery/game_rules.h"
#include "discovery/hit_layout.h"
#include "discovery/session_access.h"
#include "hit_result.h"

namespace uht::bedrock::session {

// Head tracking decouples where you look from where you aim, which is the same
// advantage a freelook mod gives. So it switches off whenever PvP is enabled
// and there is another player who could be fought.
//
// The rule is uniform: host, guest, Realm and dedicated server are all treated
// the same, and nobody is exempt. A solo session simply does not satisfy the
// second condition, because there is nobody to fight.
//
// Note the `pvp` game rule alone would be useless as a gate: it defaults to
// true, including in single-player worlds, so gating on it by itself would
// hold tracking off nearly everywhere.

// The member of LevelRendererPlayer that holds the IClientInstance, read off
// setupCamera by the layout resolver, the slots the game reads its game rules
// through, from ResolveGameRules, what ResolveHitEvidence found of HitResult
// and what ResolveCountReads found. Set once before the first HeldBy.
// `pvpHolds` false (the profile's [game] anticheat = [],
// uht::profile::PvpGatesHold) lets the pose through in PvP; not being in a
// world, or still joining it, holds it off either way.
void Init(std::uint32_t clientInstanceOffset, std::vector<discovery::RulesGetter> rules,
          discovery::HitEvidence hits, std::vector<discovery::CountRead> counts, bool pvpHolds);

// Why the pose is held off, or "" when it may apply. Evaluated from the render
// thread once per camera setup; throttled and cached, so the ~240Hz call rate
// costs almost nothing. `self` is the LevelRendererPlayer the camera hook was
// handed.
//
// Every state it cannot read resolves to held off: no client instance, no
// level, no local player, an implausible player count, or a game-rule vector
// that does not look the way session_access validated it. The one failure mode
// worth avoiding is tracking silently staying on during a fight.
const char* HeldBy(void* self);

// Copies the level's own pick along the clean aim for the world `self`
// renders, the one the game draws the block outline from, as far as its
// layout's fields run, and hands back that layout. False when there is no
// validated world or this build's level has no hit result read and confirmed.
// The game rewrites it every tick, so a copy can straddle one.
bool HitResult(void* self, unsigned char (&out)[camera::kHitBytesMax], discovery::HitLayout& layout);

// The local player `self` renders, through the game's own getter, or null
// before the session gate has validated this build's client or while there is
// none. Call it from the render thread, where the gate calls it.
void* LocalPlayer(void* self);

// Whether `clientInstance` holds the client instance vtable the gate last read,
// so a call into one of its getters reaches the object the gate read. False
// before the gate has read one.
bool IsClientInstance(void* clientInstance);

}  // namespace uht::bedrock::session
