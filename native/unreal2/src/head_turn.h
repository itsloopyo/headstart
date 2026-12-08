// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "frame.h"

// [head]: the player's own head turned by how far the pose turned the view
// off the clean one (profile.h, Head): its head bone, and its neck's share,
// through the pawn's SetBoneRotation, or the head actor attached to the body
// through its RelativeRotation. A head that cannot be turned turns off the
// head, not the pose.
namespace uht::ue2::head_turn {

// A posed frame. False when the profile has no [head] or the head is off for
// the session, so the frame did not reach it.
bool Turn(std::uintptr_t controller, const FRotator& clean, const FRotator& drawn);

// A frame that did not reach the head: one still turned is handed back to the
// game. `actor` is the actor the frame is drawn for, 0 for none.
void HandBack(std::uintptr_t actor);

// A new level loads a new pawn: the head is found again.
void LevelChanged();

#ifdef UHT_DEV_INPUT
// Dev builds: this turn in place of the pose's; nothing for the pose's again.
void DevTurn(const std::optional<FRotator>& turn);
// Dev builds: the Space argument SetBoneRotation is called with from now on.
void DevSpace(int space);
#endif

}  // namespace uht::ue2::head_turn
