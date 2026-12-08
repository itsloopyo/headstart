// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "profile_shared.h"

// A REDengine 3 game's profile. The backend finds the camera, the gates, the
// player and the trace in the game's code (discover.h), so a profile names
// nothing by path: it gives the game's defaults, the lean's standoff and the
// first-person eye.
namespace uht::red3::profile {

// [first_person] face_view_in and walk_ahead: the body and the view held the
// way a shooter's are (body.h).
struct FaceView {
    // face_view_in: the player's states, by the names IScriptable's
    // GetCurrentStateName gives ("Exploration", "CombatSteel"), in which the
    // body is turned to the view, moved the way the keys push, and the
    // camera's own turning is held off. In any other state the game keeps
    // both: on a horse, in a boat, swimming, in a dialogue.
    std::vector<std::string> states;
    // walk_ahead: the behaviour variable the game's locomotion script hands
    // the angle between the player's heading and the way the keys push every
    // time it runs. The body is held only while the script goes on setting
    // it, and the backend sets it to 0 after the script while the body is
    // held.
    std::string walkAhead;
};

// [first_person]: the eye at the player's head bone, on a key that swoops
// between it and the game's camera.
struct FirstPerson {
    // [right, up, ahead] from the head bone along the game camera's level heading.
    std::array<double, 3> eyeOffsetM{0, 0.05, 0.1};
    // The FOV from the eye, measured high; 0 keeps the game's.
    double fov = 0;
    double nearClipM = 0.05;
    // [hotkeys] first_person, where the fleet's key clashes with one of the game's.
    std::string key;
    std::optional<FaceView> faceView;
};

// [markers]: what the HUD pins to the world (markers.h).
struct Markers {
    // drawn_view_for: the script functions, by name, whose calls to
    // CCameraDirector.WorldVectorToViewRatio are answered through the drawn
    // view. The ones that place something on the HUD; a function that chooses
    // a target is left out and keeps the game's camera.
    std::vector<std::string> functions;
    // game_camera_inside: script functions inside whose calls, however deep,
    // those answers stay the game camera's: the ones that use a listed
    // function's answer to choose or steer and not to draw.
    std::vector<std::string> keptFunctions;
};

// The most game_camera_inside may name: every script call is checked against
// them.
constexpr std::size_t kMostKeptFunctions = 8;

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    uht::profile::CollisionShared collision;
    std::optional<FirstPerson> firstPerson;
    std::optional<Markers> markers;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`. Throws when there is none.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::red3::profile
