// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <string>

#include "profile_shared.h"

// A MAX-FX profile. A path is one of what the backend reads for itself:
//
//   camera         the classes of the level camera being drawn, for a class gate
//   focus          the classes of the mode with the input focus (X_ModeSwitch's
//                  getModeWithInputFocus, in X_ModesMFC.dll), for a class gate
//   camera.zoomed  1 while the tangent of half the camera's field of view is
//                  under 0.85 of the one it has been drawn at longest
//                  (view.cpp, kZoomedTangentFraction)
//   export:<dll>!<decorated name>
//                  what a static member exported by the game's DLL gives,
//                  one taking nothing and giving a bool
namespace uht::maxfx::profile {

struct Path {
    enum class Kind { Camera, Focus, CameraZoomed, Export };
    Kind kind = Kind::Camera;
    std::wstring module;
    std::string symbol;
    std::string text;
};

Path ParsePath(const std::string& text);

struct Profile : uht::profile::Shared<Path> {
    // [absent] <feature> = "<what the game does not have>", by feature
    // (kAbsent in profile.cpp).
    std::map<std::string, std::string> absent;
    uht::profile::CollisionShared collision;
    // [level_camera] held_by: the class of the object the level camera's
    // P_Camera is kept in, found by its RTTI before the camera.
    std::string levelCameraHeldBy = "X_LevelRuntimeCamera";
    // [widescreen] enabled: the level camera's picture is drawn at the
    // screen's shape, with its height's angle kept, where the game draws it
    // at 4:3 and stretches it.
    bool widescreen = false;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::maxfx::profile
