// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "profile_shared.h"
#include "vr/glass_profile.h"

// A game's profile for the Source backend: the shared sections, with paths
// written as networked properties of an entity, plus what only Source has.
//
// Source games share executables (hl2.exe runs Half-Life 2, Portal and most
// mods), so a profile is picked by the game's mod folder, the one its
// client.dll loads from: profiles\<mod>.toml, else the profile whose
// [game] mod or also_mod names it.
namespace uht::source {

// An entity's networked property: a root entity and the property names down
// to the value, as its RecvTables name them ("local.m_lifeState"). "local" is
// the local player and "weapon" the one it holds (its m_hActiveWeapon). A name
// is looked for in the entity's table and every table nested in it; a nested
// table named on the way ("local.m_Local.m_iHideHUD") narrows where the next
// is looked for, and a handle named on the way goes on from the entity it
// holds ("local.m_hVehicle.m_nSpeed"). A handle read last is 1 while it holds
// an entity other than the local player, else 0. The root "engine" is the
// engine client instead, with one property after it, one of kEngineProps, and
// "rules" the game rules, with one of kRulesProps.
struct Path {
    std::string text;
    std::string root;
    std::vector<std::string> props;
};

// The roots a path may start from.
inline constexpr const char* kRoots[] = {"local", "weapon", "engine", "rules"};

// engine.max_clients: the player slots of the server the game is on, 1 alone.
inline constexpr const char* kEngineProps[] = {"max_clients"};

// rules.player_controlled_zombies: 1 while the game mode lets people play the
// infected (Left 4 Dead's versus and scavenge), else 0; the client's own
// CTerrorGameRules::HasPlayerControlledZombies (FindPlayerControlledZombies).
// A game without that function fails at load when a profile names it.
inline constexpr const char* kRulesProps[] = {"player_controlled_zombies"};

// Whether `path` is read off an entity (local or weapon), not the engine or
// the game rules.
bool OnEntity(const Path& path);

Path ParsePath(const std::string& text);

using Gate = profile::BasicGate<Path>;
using Follow = profile::BasicFollow<Path>;
using Ads = profile::BasicAds<Path>;
using Zoom = profile::BasicZoom<Path>;

// A profile with a [[follow]], or a class or view_near [[gate]], is refused:
// the flashlight is the one light Source's player carries and [flashlight]
// multiplier is this game's default LightMultiplier, and the classes and views
// those gates read are not read here.
struct Profile : profile::Shared<Path> {
    std::vector<std::string> mods;  // [game] mod, then also_mod
    // Holds the pose off while the game UI (the main menu and the pause menu)
    // is up. On unless the profile turns it off.
    bool gameUiGate = true;
    // Holds the pose off while vgui shows the mouse cursor: a panel that takes
    // the mouse is open over play (Garry's Mod's spawn and context menus).
    // Off unless the profile turns it on, as a game may show the cursor in play.
    bool cursorGate = false;
    profile::CollisionShared collision;
    // [collision] entities: the lean is stopped by every entity but the local
    // player (doors, NPCs, props that move) as well as by the world and static
    // props. Off unless the profile turns it on.
    bool leanHitsEntities = false;
    profile::ReticleShared reticle;
    // [reticle] marker: the game draws no crosshair of its own (INFRA), so
    // while the head has turned the view off the aim the backend draws a small
    // mark through the game's own HUD surface, from the crosshair panel's
    // Paint, where the clean aim lands: what use and pick up act on.
    bool marker = false;
    // [stereo]: 3D.
    struct Stereo {
        double screenM = 1;  // how far off what sits on the screen itself is
        std::string off;     // why this game is not drawn in 3D; empty where it is
    } stereo;
    // [vr]: the player inside the game with a VR headset on.
    struct Vr : profile::BasicGlass<Path> {
        double scale = 1;  // how many of the game's metres the player's own makes
        // A bool of the held weapon's, without which the game does not draw a scope of its own over the whole picture and blur
        // what is round it. In the headset the glass is up while this is true, and stands in for that scope and the weapon.
        std::optional<Path> ownScope;
        std::string off;
    } vr;
};

// The mod the client.dll at `clientPath` belongs to: it loads from
// <game>/<mod>/bin, in Garry's Mod's 64-bit build from
// <game>/garrysmod/bin/win64, and in Vampire: The Masquerade - Bloodlines from
// <game>/Vampire/cl_dlls. Throws when it is in none of them.
std::string ModOfClient(const std::wstring& clientPath);

// The profile for the mod folder `mod`: <mod>.toml, else the one whose [game]
// mod or also_mod names it with its product and files holding for the exe
// (uht::profile::ProductAndFilesHold), as Headstart picks it. Throws when two
// both name it, when the one chosen names eac or battleye in [game] anticheat
// (uht::profile::RefuseAntiCheat), and on a file that does not parse or names
// a key, kind or root it does not know.
Profile Load(const std::wstring& dir, const std::string& mod,
             const std::function<profile::ExeFacts()>& exe = profile::RunningExe);

Profile Parse(const std::string& text, const std::string& source);

// One read of a path: its value, or why it did not read. `missing` is set
// when a name in the path is not a property of the entity it was looked for
// on; a path with no entity to read (no player, no weapon in hand) is not
// missing, it has nothing to read this frame.
struct Reading {
    std::optional<double> value;
    bool missing = false;
    std::string why;
};
using ReadPath = std::function<Reading(const Path&)>;

// Why the pose is held off, empty when it applies: out of a game, or by the
// profile's [[gate]] list read through `read`.
std::string HeldBy(const Profile& profile, bool inGame, const ReadPath& read);

// Whether any of `paths` reads non-zero.
bool AnyTruthy(const std::vector<Path>& paths, const ReadPath& read);
// Whether there are any and all of them do.
bool AllTruthy(const std::vector<Path>& paths, const ReadPath& read);
// Whether the player looks through glass: all of `glass`, or a scope of the game's own.
bool LooksThrough(const Profile::Vr& vr, const ReadPath& read);
// Takes out of `vr` what reads a property that `known` says this client has not, and returns those paths.
std::vector<std::string> DropUnknownGlass(Profile::Vr& vr, const std::function<bool(const std::string& name)>& known);

}  // namespace uht::source
