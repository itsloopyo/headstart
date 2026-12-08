// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "lt.h"
#include "profile_shared.h"

// A LithTech game's profile. The camera, the pause and player-view gates and
// the lean collision come from the engine and need none: a profile adds what
// only the game's own code knows, its crosshair's class, its carried light,
// the node names of the player's head, and gates on its console variables.
namespace uht::lithtech {

// Where a profile reads something from.
//   console.<Name>: a console variable, as a number.
//   light.carried: the player's carried light, as [light] lays it out
//     ([[follow]] only).
//   flash.<path>: an ActionScript value of the HUD movie [flash] reaches, as
//     a number (true is 1), the path from _root or _global.
//   engine.game_mode: F.E.A.R.'s ILTClient::GetGameMode, the mode the engine
//     started its game in (STARTGAME_NORMAL is single player; a host or a
//     client of another's server is multiplayer), or GAMEMODE_NONE with no
//     game running. The numbers are each build's own.
//   view.zoomed: 1 while the view is drawn narrower than the zoom reference
//     (frame.h Zoomed), as a scope or raised sights draw it, else 0;
//     unreadable before the reference is known. Not for [zoom] base, which
//     is that reference.
struct Path {
    enum class Root { Console, Light, Flash, Engine, View };
    Root root = Root::Console;
    std::string name;
    std::string text;
};

Path ParsePath(const std::string& text);

struct Reticle : profile::ReticleShared {
    // F.E.A.R.: the crosshair HUD item's class, as its RTTI names it
    // (CHUDCrosshair). Its centre is the one float pair on it holding the
    // screen's centre.
    std::string className;
    // F.E.A.R. 2: the crosshair is a clip of the HUD movie [flash] reaches,
    // moved by its _x and _y; this is its path from _root.
    std::string clip;
    bool Flash() const { return !clip.empty(); }
};

// F.E.A.R. 2's HUD is a Scaleform movie. The game code hands it each frame to
// a small function of its own that reads the ActionScript global
// `movieGlobal` off it, which is where the backend reaches the movie.
struct FlashMovie {
    std::string movieGlobal;
};

// The player's carried light (a torch). The engine's object queries do not
// report lights (FindObjectsInBox gave none within 6 m in a lit F.E.A.R.
// corridor), so it is read off the game's own objects, which name the engine
// light objects of its beam. It follows the head at the player's
// LightMultiplier. Offsets are bytes on the light object, read off the game
// code at load, which fills them in here: FindFearLight in F.E.A.R. and
// FindFear2Light in F.E.A.R. 2, with FindEffectLayout in both.
//
// F.E.A.R.: the one `owner` object the game code reaches holds a pointer to a
// `class` object, both found by their RTTI names.
// F.E.A.R. 2: the game code has no RTTI, so the profile names no class. Each
// light object is handed to the game's own update of it every frame, the
// function that sets its engine lights' transforms in a loop over `count`
// handles `stride` apart, which is how the backend finds it; the player's is
// the one `player` leads back to.
struct CarriedLight {
    std::string owner;
    std::string className;
    bool noRtti = false;        // F.E.A.R. 2's: no owner or class to find it by
    std::uint32_t follows = 0;  // F.E.A.R.: the object it follows, which must be the camera drawn
    // F.E.A.R. 2: pointer offsets from the light object that lead back to it
    // for the player's own light and nowhere else: [[light + p0] + p1] + p2.
    std::vector<std::uint32_t> player;
    std::uint32_t on = 0;       // a bool
    std::uint32_t lights = 0;   // the first engine light handle
    std::uint32_t stride = 0;   // from one light handle to the next
    std::uint32_t count = 0;    // how many of them the beam uses, a uint32
    std::uint32_t max = 0;      // the most there can be

    // The ClientFX effect the light runs, whose lights are turned for the draw
    // with the handles above. `instance` is the light's pointer to the running
    // CClientFXInstance and `list` the instance's effect list head. An effect
    // whose type number (a uint32 at `typeOffset`) is `type` holds an engine
    // light handle at `light`. A type number is compared rather than a class
    // name, since the effect module is built without RTTI. All five are read
    // off the game code and the effect module's code at load.
    struct Effect {
        std::uint32_t instance = 0;
        std::uint32_t list = 0;
        std::uint32_t typeOffset = 0;
        std::uint32_t type = 0;
        std::uint32_t light = 0;
    };
    Effect effect;
};

// The character's own head, turned with the tracked head for the length of the
// frame's draw: the shadow and anything else that shows the player's body see
// it. The body is the model whose `socket` sits at the eye.
struct Head {
    std::string socket;
    std::string neck;
    std::string head;
    double neckShare = 0.4;
};

struct Profile : profile::Shared<Path> {
    // The engine's own reasons to hold the pose off, each on unless the profile
    // turns it off: the simulation clock is stopped (the pause menu), and the
    // camera being drawn is away from the player object (a cutscene camera).
    bool pausedGate = true;
    bool playerViewGate = true;
    double playerViewCm = 150.0;
    profile::CollisionShared collision;
    std::optional<Reticle> reticle;
    std::optional<FlashMovie> flash;
    std::optional<CarriedLight> light;
    std::optional<Head> head;
};

Profile Parse(const std::string& text, const std::string& source);

// Calls `visit(path)` on every path the profile reads a value through, in
// order: each gate's own path, its unless and unless_any, then [ads] aiming
// and [zoom] base.
template <class Visit>
void ForEachRead(const Profile& p, Visit visit) {
    for (const auto& gate : p.gates) {
        visit(gate.path);
        for (const Path& u : gate.unless) visit(u);
        for (const Path& u : gate.unlessAny) visit(u);
    }
    if (p.ads)
        for (const Path& a : p.ads->aiming) visit(a);
    if (p.zoom.base) visit(*p.zoom.base);
}

// Whether the profile holds the pose off in anything but single player by the
// engine's game mode, strictly enough to stand in for a missing
// IsMultiplayerExe: a pvp gate `unless_equals` on engine.game_mode that
// blocks when unreadable, has no `unless` or `unless_any` to lift it, and
// lets through a mode other than `gameModeNone` (the menus, where no game runs).
bool HoldsOutsideSinglePlayer(const Profile& p, std::int32_t gameModeNone);

// Throws when the profile reads what this engine's executable does not give:
// a console variable or the game mode in F.E.A.R. 2's engine, the game mode
// where GetGameMode was not recognised. The expansions' engine (no
// IsMultiplayerExe in Extraction Point, a stub answering false in Perseus
// Mandate; FearLayout::expansion) runs single player and multiplayer alike, so
// where the profile gates player fights at all it must HoldsOutsideSinglePlayer.
void CheckFits(const Profile& p, lt::Generation generation, const lt::FearLayout& fear);

// profiles\<exe stem>.toml, else the profile naming the exe, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::lithtech
