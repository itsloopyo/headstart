// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/rendering/hud_frame.h>

#include "profile_shared.h"

// A CryEngine game's profile. CryEngine has no reflection to name game state
// by, so a [[gate]] or [ads] path is the name of a value: one the engine gives,
// or one a [values] recipe tells discovery how to find (cry_game.h). What the
// game's own code does by name (a crosshair, a light, a reticle, a tracked
// call) is found from the names the profile gives (cry_named.h). [[follow]]
// and [zoom] base are refused.
namespace uht::cry::profile {

using Path = std::string;
using Gate = uht::profile::BasicGate<Path>;

// Values the engine itself gives, found by discovery on any build:
// `multiplayer` is gEnv->bMultiplayer, `paused` IGameFramework::IsGamePaused and
// `cutscene` IViewSystem::IsPlayingCutScene and `dead` the client actor's
// IsDead (cry_framework.cpp FindCutscene, FindDead). `health` is the client
// actor's IActor::GetHealth, an integer, and `weapon_zoomed` whether its current
// weapon is zoomed (cry_actor.h FindHealth, FindZoomed). `menu` is CryEngine 1's
// IGame::IsInMenu (Far Cry, src/cry1), which the later engines do not have;
// in CryEngine 1, `multiplayer` is IGame::IsMultiplayer. CryEngine 1 keeps the
// rest of its play state in Lua, which [values] recipe = "lua" reads.
inline constexpr const char* kEngineValues[] = {"multiplayer", "paused", "cutscene", "dead", "menu", "health", "weapon_zoomed"};
bool IsEngineValue(const std::string& name);

// The values `g` reads: its path, then its unless and its unless_any values.
std::vector<Path> Reads(const Gate& g);

// Whether `g` holds the pose off while its path reads `v`. A class or
// view_near gate, which a CryEngine profile refuses, never does.
bool HoldsAt(const Gate& g, double v);

// [hud_cursor]: the game's own HUD crosshair (cry_game.h HudCursor), found
// from the names the HUD looks its crosshair elements up by. Of the calls that
// hand the cursor setter one of them, those that pass one of `modes` as the
// placement mode place a crosshair; the others are left alone.
struct HudCursorRecipe {
    std::vector<std::string> elements;
    std::vector<std::uint32_t> modes;
    // Of the elements, the ones that say no more than where the aim is. Inside a VR headset the aim mark in each eye says that, at the
    // distance of what is aimed at, and these are put away.
    std::vector<std::string> dots;
};

// [values.<name>] with recipe = "expansion_state": whether the player's actor
// expansion of class `expansion` is in a state that answers the query
// `state`'s class answers with code of its own (Warhorse's shooting
// expansion: a bow drawn, a crossbow reloading). Both are classes as MSVC's
// RTTI decorates them, so `wh::entitymodule::C_ActorShootingExpansion` is
// `C_ActorShootingExpansion@entitymodule@wh`.
//
// [values.<name>] with recipe = "lua" and expression: CryEngine 1's (Far Cry,
// src/cry1) only. The value is the Lua 4 expression evaluated in the game's own
// script system once a frame, before the frame is drawn: a number is itself,
// nil reads 0 and anything else 1, and a frame whose evaluation fails reads as
// unreadable. The game keeps most of its play state in its scripts, such as
// the zoom (`ZoomView.active`) and the player's health (`_localplayer.cnt`).
struct Recipe {
    std::string expansion;
    std::string state;
    std::string lua;  // the expression, for recipe = "lua"
};

// [light] component and brightness: a light worn on the head (cry_head_light.h),
// found from the name its component class is registered under and the name of
// the property whose handler hands each live one over (cry_named.h
// FindHeadLight).
struct HeadLightRecipe {
    std::string component;
    std::string brightness;
};

// [flash_reticle]: a reticle drawn by a Flash movie, moved onto where the clean
// aim lands, found from the name of the movie function that places it and the
// console variable holding its height (cry_named.h FindFlashReticle). `stage` is
// the movie's stage, [width, height] in any unit, and `scale` how it is laid over
// the screen (hud_scale_names.h), both as measured in the game at more than one
// screen shape.
struct FlashReticleRecipe {
    std::string function;
    std::string yVariable;
    ::cameraunlock::rendering::HudSpace stage;
};

// [view] tracked: a function run with the head pose in the view camera, such as
// a HUD update that projects world markers before Render, `callers` single
// callers up from the one function that names `name` (cry_named.h
// FindTrackedCall). What it calls that reads the view camera itself, such as
// an aim pick, is handed the game's own camera back. Both are called through
// detours that pass on four integer or pointer arguments and return rax, so the
// recipe must not name a function that takes floats or stack arguments or
// returns a float.
struct TrackedRecipe {
    std::string name;
    int callers = 0;
};

// [hud_projection]: the HUD elements placed over a point of the world (Kingdom
// Come: Deliverance II's speech over a speaker's head) are placed through the
// renderer's ProjectToScreen, which projects through the view camera as the
// game set it whenever it is called outside ISystem::Render. A call to it from
// a function of one of these classes is answered through the view the last
// frame was drawn through, so the element lands over its point in the picture;
// every other caller (the interaction pick, combat's target choice) keeps the
// game's own view (cry_hud_projection.h). Each is a class as MSVC's RTTI
// decorates it, as in [values] recipes.
struct HudProjectionRecipe {
    std::vector<std::string> classes;
};

// [[cvar]]: a console variable held at `value`, or at what the variable
// `follow` reads, while head tracking is on, and given the game's own value
// back when tracking goes off. With `once` it is set the first frame the
// camera is in a level and then left to the game, so the game's own changes
// to it (a book read close up narrowing the FOV) still happen. With `fov` the
// followed value is a vertical FOV in degrees and is held as GameFov draws it,
// at the same tangent ratio the view is drawn at against the game's own: a lens
// of the game's own (Prey's weapon) kept matching the world's. With `eyes` it is
// held while the game is drawn for two eyes instead, whether tracking is on or
// not: "both" in 3D and VR, "vr" in VR alone.
enum class Eyes { Flat, Stereo, Vr };
struct CVarHold {
    std::string name;
    std::optional<double> value;
    std::string follow;
    bool once = false;
    bool fov = false;
    Eyes eyes = Eyes::Flat;  // the least it is held for; Flat goes by tracking
};

// Whether a hold that is not a `once` one holds now: `fovScale` is as crycvars::Update has it, `eyes` what the game is drawn for.
bool Holds(const CVarHold& hold, bool tracking, double fovScale, Eyes eyes);

// What a hold gives back, now that the variable reads `now` and `wrote` is what the hold last left it at. A setting that is held
// for the eyes is the player's to change meanwhile. What a hold for tracking gives back is what it found.
float Saved(const CVarHold& hold, bool holding, float saved, float wrote, float now);

// The largest CCamera the backend keeps copies of (KCD2's is 0x310).
inline constexpr std::uint32_t kMaxCameraSize = 0x400;

// [body]: the first-person body drawn hung off the eye (Prey's space suit)
// turns with the head while its origin is nearer than `nearM` below the eye,
// until it is farther than `farM`, and the head's yaw is its own while it
// does. Where the module has no camera-space body render it stands aside.
// With or without [body], a camera-space body render discovery finds is handed
// the game's own camera while the head pose is in the view camera, or the body
// it places on the view would turn with the head twice.
struct BodyTurn {
    float nearM = 0;
    float farM = 0;
};

// [magnetism]: the console variables that size the interaction magnetism's
// screen box (cry_pass.h FindMagnetismTest). The box test projects through
// the last frame drawn, so it is handed each point as it sat in front of the
// game's own camera.
struct Magnetism {
    std::string width;
    std::string height;
};

struct Profile : uht::profile::Shared<Path> {
    // Holds the pose off while the OS cursor is up, which is how both fleet Cry
    // mods tell a menu from play.
    bool cursorGate = true;
    // [head]: whether the player's head follows the tracked view where
    // discovery finds the player's look IK, and how far out along the view its
    // look target is put.
    bool headLook = true;
    float headDistanceM = 5.0f;
    std::optional<HudCursorRecipe> hudCursor;
    std::optional<HudProjectionRecipe> hudProjection;
    // [view] pass_info: the head pose goes into a copy of the view camera
    // handed to the render pass, never into the camera the game reads
    // (cry_game.h Pass).
    bool passInfo = false;
    // [view] occlusion_prep: the coverage buffer prep the 3D engine runs ahead
    // of Render is handed a copy of the view camera with the head pose in it,
    // and Render draws that same pose (cry_game.h Game::occlusionPrep).
    bool occlusionPrep = false;
    std::optional<TrackedRecipe> tracked;
    std::optional<Magnetism> magnetism;
    std::optional<HeadLightRecipe> headLight;
    std::optional<FlashReticleRecipe> flashReticle;
    std::map<std::string, Recipe> recipes;
    std::optional<BodyTurn> body;
    std::vector<CVarHold> cvars;
    // [stereo] off: why the game is not drawn for two eyes.
    std::string stereoOff;
    // [collision] enabled and radius_cm: the lean is kept out of walls by a
    // sphere of the physical world's ray queries (cry_lean.h). The radius must
    // exceed the camera's near clip.
    uht::profile::CollisionShared collision;
};

Profile Parse(const std::string& text, const std::string& source);

// The profile uht::profile::Find picks for `exeName` (both Kingdom Come games
// run KingdomCome.exe; one's ProductName is KCD and the other's KCD2), or the
// engine defaults, which hold the pose off in a multiplayer session.
Profile Load(const std::wstring& dir, const std::wstring& exeName,
             const std::function<uht::profile::ExeFacts()>& exe = uht::profile::RunningExe);

}  // namespace uht::cry::profile
