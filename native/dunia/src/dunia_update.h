// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "dunia_frame.h"
#include "dunia_ray_discovery.h"
#include "dunia_state_discovery.h"
#include "dunia_vehicle_camera_discovery.h"
#include "pose_applier.h"

// The camera update (dunia_ray_discovery.h), detoured for what is read or done
// on the game's own camera thread: the lean's wall check and the sights.
//
// The wall check uses the world ray query the game's camera uses, swept as a
// sphere of line casts. The view is built on a thread the query is not safe on
// (far-cry-6-headtracking's notes: a cast from the render camera builder
// made the game exit), so the builder only asks: the camera update casts what
// the builder last asked for after it has run, and the builder takes that
// answer a frame later, moved by how far the eye has come along the lean since.
// While a vehicle's camera is in use nothing is cast and the lean is held at zero
// (dunia_vehicle_lean.h).
namespace uht::duniaupdate {

struct Options {
    // The wall check's sweep radius; none leaves the lean unchecked.
    std::optional<double> leanRadiusCm;
    // Whether the owner's sights byte is read; the query must have one.
    bool sights = false;
    // Whether the shot's line is traced for the crosshair (AskAim).
    bool aim = false;
    // Where the game's state is read, to tell a PvP round.
    std::optional<dunia::state::PvpRound> pvp;
    // The vehicle cameras whose update counts as the player's camera's.
    std::optional<dunia::vehicle::Cameras> vehicles;
};

// Why the vehicle cameras asked for do not count as play, or empty: the hook on
// their update did not take, and the player's camera is read without them.
std::string Install(const dunia::ray::Query& query, const Options& options);

// The wall check for the view being built: none when not installed.
view::LeanQuery Lean();

// How far the view just built leans, cm: what a vehicle's camera coming into use
// eases down from.
void NoteLean(float cm);

// Whether the camera update has run in the last second on a live camera with
// an owner, the player's camera, or on one of Options::vehicles.
bool PlayerCameraUpdating();

// Whether the player's camera last updated in a PvP round, or where the state
// did not read; false when Options::pvp is not given.
bool PvpRound();

// Whether the sights were up at the camera's last update; false when the
// update has not run lately (a menu, a load).
bool SightsUp();

// The shot's line, asked for by the view and traced by the camera update after
// it runs, with the same query and the player's collider left out: from `eye`
// along unit `forward` (metres, Dunia's frame) for `lengthM`. AimDistance is
// the last answer, the distance to the first thing hit or `lengthM` when
// nothing is; none when the update has not answered lately or the trace is not
// installed.
void AskAim(const dunia::frame::V3& eye, const dunia::frame::V3& forward, float lengthM);
std::optional<float> AimDistance();

}  // namespace uht::duniaupdate
