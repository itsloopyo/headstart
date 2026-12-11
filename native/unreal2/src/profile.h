// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "path.h"
#include "profile_shared.h"

// A game's profile for the Unreal Engine 1 and 2 backend: the shared sections
// (native/common profile_shared.h) with paths walked through reflection, plus
// what only these engines need. The engine's own pause and view target are
// gated without one; a profile adds the game's own state, by reflected name.
namespace uht::ue2 {

using Gate = profile::BasicGate<Path>;
using Follow = profile::BasicFollow<Path>;
using Ads = profile::BasicAds<Path>;
using Zoom = profile::BasicZoom<Path>;

// The lean is kept out of the walls by the engine's own trace, a box of
// radius_cm swept from the clean eye.
struct Collision : profile::CollisionShared {};

// [[follow]] hook = "Class.Function": while that script function runs through
// ProcessEvent on an object of Class, the follow's component, a rotator
// property the function aims a light by, is turned by the light multiplier
// times the head's turn, and put back after.
struct FollowHook {
    std::string cls, function;
};

// [reticle]: the game's crosshair, moved each posed frame onto where the
// clean aim lands in the drawn view. Exactly one of:
// window: an Unreal Engine 1 Extension window (Deus Ex's DeusExHUD.cross),
// centred in its parent through the window's own ConfigureChild.
// material: the material the HUD draws the crosshair with on the Canvas
// (POSTAL 2's pawn.Weapon.ReticleTexture); every tile Engine.dll's
// UCanvas::DrawTile draws with it is shifted by the aim's offset from the
// centre of the canvas.
// flash_clip: a clip of a gameswf movie (BioShock's HUD), the FlashMovie
// object named flash_movie, moved through the movie's own set_variable to
// (flash_x, flash_y), where the movie places it, plus the aim's offset in the
// picture the scene node draws, laid on the screen by how the movie reports it
// is displayed (reticle_flash.cpp). The clip's units are stage pixels, or with
// flash_height, that many down the movie's displayed height.
struct FlashClip {
    std::string movie, clip;
    // 0 when the clip's units are stage pixels.
    double x = 0, y = 0, height = 0;
    // flash_also: another clip of the movie that marks the aim (BioShock 2's
    // research camera), resting at (flash_also_x, flash_also_y) and moved as
    // far as the first; empty when there is none.
    std::string also;
    double alsoX = 0, alsoY = 0;
};

struct Reticle {
    std::optional<FlashClip> flash;
    std::optional<Path> window;
    std::optional<Path> material;
    profile::ReticleShared shared;
};

// [head]: the player's head bone (and its neck, which takes a share of the
// turn), turned each posed frame by the head's turn off the clean view
// through the game's own Actor.SetBoneRotation(BoneName, BoneTurn, Space,
// Alpha). Seen wherever the game draws the player's own mesh: a third-person
// view, a mirror. `space` is the Space argument that turns the bone about the
// pawn's axes in this game.
// actor instead of bone: the head is an actor of its own attached to the
// body (POSTAL 2's P2MoCapPawn.myHead on the neck bone); its RelativeRotation
// is turned, and the body's bones are left alone (turning the neck there
// turns the shoulders and arms too). `axes`: what the bone's (or the
// attached actor's) own pitch, yaw and roll take of the head's turn, each 1
// pitch, 2 yaw or 3 roll, negative to turn it the other way; a skeleton's
// bone frames need not line up with the view's.
struct Head {
    std::string bone, neck;
    std::optional<Path> actor;
    int space = 0;
    int axes[3] = {1, 2, 3};
};

struct Profile : profile::Shared<Path> {
    bool pausedGate = true;
    bool viewTargetGate = true;
    // Centimetres to one Unreal unit. Epic's convention for these engines is
    // 16 units to the foot; a profile gives the game's own scale.
    double cmPerUnit = 1.905;
    // [view] scene_node = "camera": the view is taken where the executable
    // makes a plain FCameraSceneNode, not its FPlayerSceneNode, for a game that
    // draws its world through the first (BioShock Remastered).
    bool cameraSceneNode = false;
    // [view] weapon_matrices = "apart": the two-FOV scene node keeps the held
    // weapon's view and projection and not the one times the other (BioShock 2
    // of 2010). Unsaid, a node without that product holds the head pose.
    bool weaponApart = false;
    // [ads] above: the sights are up while an aiming path reads a number over
    // this, for a game that keeps -1 at the hip and 0 at its first zoom
    // (BioShock 2's CurrentZoomLevel), where truthy says the opposite.
    std::optional<double> adsAbove;
    Collision collision;
    std::vector<FollowHook> followHooks;  // one for each of follows, in order
    std::optional<Reticle> reticle;
    // [[worn]] actor: actors that are part of the player's head (BioShock 2's
    // diving helmet) or of the HUD drawn as a mesh in front of the eye
    // (BioShock Remastered's compass), placed by the game from the clean view.
    // Each posed frame they are moved and turned with the head, to keep their
    // place in the drawn view. pass = "weapon": the actor is drawn in the held
    // weapon's pass of a two-FOV scene node, so it keeps its place in that pass
    // as this backend turns it (player_view.cpp, AfterSceneNode).
    struct Worn {
        Path actor;
        bool weaponPass = false;
    };
    std::vector<Worn> worn;
    std::optional<Head> head;
};

// Whether `v`, read from an [ads] aiming path, says the sights are up.
bool SightsUp(const Value& v, const std::optional<double>& above);

// Parses one profile's text; `source` names it in errors.
Profile Parse(const std::string& text, const std::string& source);

// The profile for `exeName`: `dir`\<exe stem>.toml, else the one in `dir`
// whose [game] exe or also_exe names it, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::ue2
