// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "profile_shared.h"

// An Asura game's profile. A path names the game's own script state by the
// name its GUI scripts and console use (script.h):
//   var.u8:Player.InScope        a variable, read as a byte
//   var.i32:<name>, var.f32:<name>
//   fn:Frontend.InGame.IsInCutscene   a script function, asked for its answer
// A gate holds while its path reads as the kind says; an unreadable path is
// a profile naming something the game does not register, which throws at load.
namespace uht::asura::profile {

struct Path {
    enum class Kind { Var, Fn };
    enum class Type { U8, I32, F32 };
    Kind kind = Kind::Var;
    Type type = Type::U8;
    std::wstring name;
    std::string text;  // as the profile wrote it
};

Path ParsePath(const std::string& text);

struct Reticle : uht::profile::ReticleShared {
    // A variable the game's HUD reads to show its crosshair, set to 0 while the
    // view is posed and put back as the next update starts.
    std::optional<Path> hide;
};

struct Profile : uht::profile::Shared<Path> {
    // [reticle]: Headstart's marker goes where the clean aim lands.
    std::optional<Reticle> reticle;
    // [motion_blur] enabled: the variable that turns the game's motion blur
    // on, held at 0 while the head moves fast, since the game blurs a head
    // move as it would a turn of its own camera.
    std::optional<Path> motionBlur;
    // [absent]: what the game does not have, by feature line name.
    std::string headAbsent, lightAbsent, firstPersonAbsent;
};

Profile Parse(const std::string& text, const std::string& source);
// The profile for `exeName` in `dir`; throws when there is none.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::asura::profile
