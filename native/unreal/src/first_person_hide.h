// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// How a part of the character is kept out of the player's own view in first
// person. A bone hide (HideBoneByName) and SetHiddenInGame belong to the mesh,
// so every view drawn that frame loses the part. With two or more local
// players another player's split-screen view may draw this body, so a hide on
// the mesh is used then only where nothing else keeps the head out of the
// player's own view. The player's own list
// (PlayerController.HiddenPrimitiveComponents) reaches that player's view
// alone.
namespace uht::first_person {

enum class HideBy { Nothing, OwnView, EveryView };

// Whether this player's view is the only one drawn, so a hide on the mesh
// reaches no other player. A count that does not read (0) is taken as one
// player.
inline bool AloneOnScreen(std::int32_t localPlayers) { return localPlayers < 2; }

// How a [first_person] hide_components entry is hidden: through the player's
// own list where it takes the component, else from every view only while no
// other local player draws it, else not at all.
inline HideBy HideComponent(bool ownListTakesIt, std::int32_t localPlayers) {
    if (ownListTakesIt) return HideBy::OwnView;
    return AloneOnScreen(localPlayers) ? HideBy::EveryView : HideBy::Nothing;
}

// Whether the [first_person] bone is hidden on the body. With other local
// players drawn it stays shown once the player's own list holds a part of
// the head (hide_components); a profile with none, or a list that takes none,
// keeps the bone hide, as a face in the player's own view is the worse fault.
// Where the player sees a copy of the body without its head (spare_bone), the
// body keeps the bone whoever is drawn, for its shadow.
inline bool HideBoneOnBody(std::int32_t localPlayers, bool ownListHidesAny, bool ownCopy) {
    return !ownCopy && (AloneOnScreen(localPlayers) || !ownListHidesAny);
}

}  // namespace uht::first_person
