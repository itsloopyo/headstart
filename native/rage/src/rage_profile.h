// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "profile_shared.h"

// A RAGE game's profile. [natives] names the script commands the profile uses
// and gives each one's hash in this game; everything else names them, never the
// hash. [online] lists the natives that read true while the game is in an
// online session: the backend never runs there (owner ruling of 2026-11-02,
// single player only). A [[gate]]'s path is a native that takes no arguments
// and returns a BOOL or an int. [collision] names the line probe natives that
// keep a lean out of walls, or turns it off.
// [first_person] names a no-argument native that, called each frame, keeps the
// game's own first-person camera up; [hotkeys] first_person toggles it. active and
// back_cm, given together, draw that camera from further back (first_person_eye.h)
// while every no-argument native active names reads true, whoever switched it on.
// [script] tick names a native the game's scripts call, several times a frame:
// natives that act only for a running script are called from inside it.
// [head] names the natives that turn the player's head toward a point and let
// it go back to the game's look; they run from the script tick. [reticle]
// moves the game's own reticle onto where the clean aim lands in the drawn
// view; the function that places it is found in the game's code.
namespace uht::rage::profile {

// A synchronous line shape test and the native that reads its result.
struct LineProbe {
    std::string player;  // () -> Ped, skipped by the probe
    std::string start;   // (x1, y1, z1, x2, y2, z2, flags, ignore, options) -> handle
    std::string result;  // (handle, BOOL*, Vector3* end, Vector3* normal, Entity*) -> status
    std::int64_t flags = 0;
    std::int64_t options = 0;
};

struct FirstPerson {
    std::string force;
    std::string key;  // [hotkeys] first_person: this game's FirstPersonKey default where the fleet's clashes; empty follows Defaults.ini
    bool startOn = false;
    std::vector<std::string> active;  // () -> BOOL; empty with backCm 0
    double backCm = 0;
};

struct HeadLook {
    std::string player;    // () -> Ped
    std::string look;      // (ped, x, y, z, duration, flags, priority, p7)
    std::string clear;     // (ped)
    std::int64_t flags = 0;
    std::int64_t priority = 0;
};

struct Profile : uht::profile::Shared<std::string> {
    std::map<std::string, std::uint64_t> natives;
    std::vector<std::string> online;
    uht::profile::CollisionShared collision;
    std::optional<LineProbe> lineProbe;  // set whenever collision.enabled
    std::optional<FirstPerson> firstPerson;
    std::optional<HeadLook> headLook;
    std::optional<uht::profile::ReticleShared> reticle;
    std::string scriptTick;  // set whenever firstPerson or headLook is
};

Profile Parse(const std::string& text, const std::string& source);

// The profile for `exeName` in `dir`; throws when there is none, since the
// online guard has nothing to read without one.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::rage::profile
