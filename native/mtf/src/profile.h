// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "profile_shared.h"

// An MT Framework game's profile. A path names a class of the game's own
// registry and the fields under it by the names the class gives them
// ("uPlayer.mHp"); the backend resolves each at runtime from the class's
// createProperty, so nothing in a profile is an address.
namespace uht::mtf::profile {

struct Path {
    std::string text;
};

// The root an [ads] aiming path names for the [reticle]'s own crosshair
// sprites ("crosshair.mIsDisp"): truthy while any of them, as the HUD last
// built them, reads truthy in that field.
inline constexpr const char* kCrosshairRoot = "crosshair";

// The root a path names for the player the viewport's camera belongs
// to ([first_person] follow finds it): "player.action(<class>)" or
// "player.status(<action class>, ..., !<action class>)".
inline constexpr const char* kPlayerRoot = "player";

// The action classes a "player.status(...)" path names: the bit looked for is
// one every class of `set` sets and no class of `clear` (those with a '!').
struct StatusActions {
    std::vector<std::string> set, clear;
    static bool Is(const std::string& path);
    // Throws std::invalid_argument on any other text.
    static StatusActions Parse(const std::string& path);
};

// [first_person.controls]: first person played as a first-person shooter
// (fps_controls.h). The play camera, a `camera` unit, keeps a sub-camera of
// class `angles` inside it that the mouse turns at once, while the camera
// the game draws eases after it. Where the sub-camera looks is either its
// `yaw` (radians, the world yaw atan2(x, z)) and `pitch` (`pitchDeg` degrees
// a unit, up positive) fields, or the line from its `lookFrom` to its
// `lookAt` vector fields; one of the two. Right after the play camera's move
// (found in its code, fps_find.h), which takes `moveArgs` dwords on the
// stack, the camera is put at the eye looking there. `turnBody` turns the
// player to face it while he stands, for a game that leaves him facing
// elsewhere.
struct FirstPersonControls {
    std::string camera;
    int moveArgs = 0;
    std::string angles;
    std::string yaw;
    std::string pitch;
    double pitchDeg = 0;
    std::string lookFrom;
    std::string lookAt;
    bool turnBody = false;
};

// [first_person]: the eye on a joint of the model the game's camera follows
// (uCameraBase.mpTarget). MT Framework's joints have no names, only the
// numbers the model's file gives them, so `bone` and `hide` are numbers.
struct FirstPerson {
    int bone = -1;
    // A unit class (uPlayer) whose live unit nearest the camera's line of
    // sight is followed while the camera's mpTarget holds no model, as in
    // Resident Evil 5's play; empty follows mpTarget only.
    std::string follow;
    // [right, up, ahead] from the joint along the camera's level heading.
    std::array<double, 3> eyeOffsetM{0, 0.1, 0.1};
    // The FOV from the eye, measured high (uCamera.mFov); 0 keeps the game's.
    double fov = 0;
    double nearClipM = 0.05;
    bool startOn = false;
    // Joints shrunk to nothing while the view is from the eye, and every joint under them.
    std::vector<int> hide;
    // [hotkeys] first_person, where the fleet's key clashes with one of the game's.
    std::string key;
    // Nothing when the section is absent: the view then looks where the
    // game's own camera looks.
    std::optional<FirstPersonControls> controls;
};

// [reticle]: the game's own crosshair moved onto the shot. Its pieces are
// cSprites named `sprites` (or that and a number), or the cIdParts a unit of
// class `parts` lays it out with; one of the two. How far the shot travels
// is read from a live `shooter` unit: from its field `hit` (a position the
// class registers) when given, else from the shot's trace the object keeps,
// found by its shape (reticle_find.h FindTrace). `eased_anchor` (sprites
// only): the HUD may lay the sprites out from its own projection of the aim
// through the drawn view, eased, which the move then takes back out
// (reticle_find.h FindCockpit).
// `gui` (64-bit games): the crosshair is a HUD unit of one of these classes
// (or a class under one), moved whole by its uCoord.mPos on the canvas the
// rect field `canvas` ("<class>.<field>") gives (gui_reticle.h); no shooter.
struct Reticle {
    std::vector<std::string> gui;
    std::string canvas;
    std::string sprites;
    std::string parts;
    std::string shooter;
    std::string hit;
    bool easedAnchor = false;
};

// [head]: the neck and head joints (joint numbers, as [first_person] bone)
// of the player first person follows, turned by the head pose after the game
// has posed the skeleton, with every joint under them. `models`, when set,
// names the unit class of the models attached to that player (their
// uCoord.mpParent is the player) that carry joints with the same numbers of
// their own, which are turned with the player's.
struct Head {
    int neck = -1;
    int head = -1;
    std::string models;
};

// [players]: the camera system's first `viewports` viewports are one local
// player each, in order, and each is turned by that player's tracker.
struct Players {
    int viewports = 1;
};

struct Profile : uht::profile::Shared<Path> {
    Players players;
    std::optional<FirstPerson> firstPerson;
    std::optional<Reticle> reticle;
    std::optional<Head> head;
    // [collision]: the lean kept out of walls by the camera's own wall check (lean.h).
    uht::profile::CollisionShared collision;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// The profile in `dir` whose [game] exe or also_exe names `exeName`. Throws when none does.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::mtf::profile
