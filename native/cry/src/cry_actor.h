// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "cry_code.h"
#include "cry_game.h"
#include "cry_value.h"

// The engine values `health` and `weapon_zoomed`, read through the client actor as
// the game's own flow nodes read an actor: the actor health nodes
// (CFlowActorCheckHealth and CFlowActorGetHealth, Crysis CryAction.dll) and the
// weapon zoom node (CFlowNode_WeaponCheckZoom, Crysis CryGame.dll), each found
// by its RTTI. Each is nothing, with `why` set, when its rule does not find
// exactly one.
namespace uht::cry {

// IActor::GetHealth on the client actor, a signed integer: the health nodes
// take the actor system off the framework global, ask its GetActor(id) for
// the actor and call the next slot on that, reading what it gives as an
// integer. `m` holds the framework and the nodes.
std::optional<value::Chain> FindHealth(const Module& m, const Framework& f, std::string& why);

// Whether the client actor's current weapon is zoomed: its inventory's current
// item id, the item system's item of that id, the item's weapon interface and
// that weapon's IsZoomed, the slots the zoom node calls in that order. `game`
// holds the node; `framework` the framework, whose vtable must hold a plain
// getter at the slot the node takes the item system through.
std::optional<value::Chain> FindZoomed(const Module& game, const Module& framework, const Framework& f, std::string& why);

}  // namespace uht::cry
