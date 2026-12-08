// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "profile_shared.h"

// An HPL3 game's profile. The engine-level gates, the camera and the lean
// collision need none: they come from what every HPL3 game registers. A profile
// adds the game's own state by script function name, its crosshair sprites and
// its carried lights.
namespace uht::hpl3 {

// Where a profile reads something from.
//   player.<Method>, camera.<Method>, viewport.<Method>, map.<Method>:
//     a script method of the player, the rendered camera, the game viewport or
//     the current map that takes no arguments and returns bool, int or float.
//   <Group>.<Function>: a global script function with no arguments, by the
//     group its listing gives it (cLux.GetFootageModeActive is cLux_GetFootageModeActive).
//   config.<Level>.<Key>: a number in the player's own settings file, read
//     through cLux_GetUserConfig().GetFloat as the game's scripts read it
//     (config.Gameplay.FOV is Amnesia: Rebirth's FOV slider, in degrees).
//   light.<Name>: a light carried within reach of the eye whose name matches
//     Name, with * matching any run of characters.
// Any path but a light's may end in "== <number>", which reads 1 while the
// value equals the number and 0 otherwise, so a state id can say when the
// sights are up.
struct Path {
    enum class Root { Player, Camera, Viewport, Map, Global, Config, Light };
    Root root = Root::Player;
    std::string owner;  // the class or global group the method belongs to
    std::string name;   // the method, or the light's name pattern
    std::string level, key;        // a config path's section and setting
    std::optional<double> equals;  // "== <number>"
    std::string text;
};

Path ParsePath(const std::string& text);

// Whether `name` matches `pattern`, where * matches any run of characters.
// Case is ignored, as the engine ignores it: the Bunker's lantern script finds
// its light SpotLight_noshadows as "Spotlight_noshadows".
bool NameMatches(std::string_view pattern, std::string_view name);

struct Reticle : profile::ReticleShared {
    // The crosshair's sprite files, by pattern; every one is moved onto the aim.
    std::vector<std::string> sprites;
    // The crosshair is also, or only, a GUI element drawn on the game HUD with
    // its middle at the HUD's middle (SOMA's script/player/Player.hps:402-411,
    // cLux_GetGameHudSet().DrawGfx(cross, centre - image size / 2)); such an
    // element is moved onto the aim.
    bool centredGui = false;
};

// The character's own head, turned with the tracked head for the length of the
// game viewport's draw, so its shadow and reflection look where the view does.
// `body` names the body entity, with * standing for the number the game
// appends to it (the Amnesia games create PlayerBody_<n>); `neck` and `bone`
// are its neck and head bones, the neck taking `neck_share` of the turn.
struct Head {
    std::string body;
    std::string neck;
    std::string bone;
    double neckShare = 0.4;
};

struct Profile : profile::Shared<Path> {
    // What every HPL3 game's own crosshair is drawn under: the player is
    // active, the game is not paused, and the viewport shows the player's own
    // camera. Each is on unless the profile turns it off.
    bool playerActiveGate = true;
    bool pausedGate = true;
    bool playerCameraGate = true;
    profile::CollisionShared collision;
    std::optional<Reticle> reticle;
    std::optional<Head> head;
    // [zoom] base_unit: what the base path reads, radians (the camera's own
    // unit, the default) or degrees (a settings slider).
    bool zoomBaseDegrees = false;
    // [absent] <feature> = "<what the game does not have>": the off line for a
    // feature the game itself lacks, in its own terms.
    std::map<std::string, std::string> absent;
};

Profile Parse(const std::string& text, const std::string& source);

// profiles\<exe stem>.toml, else the profile naming the exe, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::hpl3
