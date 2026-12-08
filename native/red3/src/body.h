// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "discover.h"
#include "profile.h"

// First person's body and view, held the way a shooter's are (the profile's
// [first_person] face_view_in).
//
// Left to itself the game turns the player to face the way the keys push and
// walks him forward: its locomotion script hands the moving agent the world
// heading to move along (the camera's heading turned by the keys) and the
// behaviour graph the angle between that and his own heading, and the graph
// turns him. Under an eye at his head that spins the body round on A, D and S.
//
// While the view is from the eye and the player is in one of the profile's
// states, the backend keeps one request with the game's own movement
// adjustor, as the scripts' own CustomLockMovement and SetCustomRotation do
// (CR4Player): it replaces the animation's turn with a turn to the view's
// heading, and lays the animation's movement along the heading the keys ask
// for. So he faces the view and moves the way the keys push. The scripts ask
// the behaviour graph for a sidestep or a walk back only facing a target in a
// fight and in the crossbow's aim, so his legs go on playing the walk or run
// ahead while he moves sideways or backwards.
//
// The body is the game's again whenever the adjustor holds a request that is
// not the backend's, and for a second after: the scripts ask for their own to
// steer the body through an attack, a dodge or a climb. It is the game's too
// whenever the scripts' own locomotion (the one that sets the profile's
// walk_ahead variable every time it runs) is not what moves him.
//
// None of this has been seen in a running game: it is written from the
// game's scripts and the natives' code.
//
// The camera's own turning is held off for the same time: the scripts' calls
// to the pivot rotation controller's SetDesiredHeading and SetDesiredPitch
// (the interior camera swinging behind him, the sprint, the combat and the
// sign cameras) are stepped over, and the camera's automatic centring is kept
// off, so only the mouse or the look stick turns the view.
namespace uht::red3::body {

// Hooks the natives it stands in for. False, with nothing hooked, when the
// running game's script handlers do not read as they were found.
bool Install(const found::Body& body, const found::Player& player, const profile::FaceView& faceView);

// Once a frame from the camera calculation:
// `eyeDrawn` while the view is from the player's eyes, `viewYaw` the game
// camera's own yaw in degrees.
void Frame(std::uintptr_t gameObject, bool eyeDrawn, double viewYaw);

#ifdef UHT_DEV_INPUT
// What the hold is doing now, for the rig's log.
std::string Describe();
#endif

}  // namespace uht::red3::body
