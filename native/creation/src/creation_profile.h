// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "creation_discovery.h"
#include "profile_shared.h"

namespace uht::creation::profile {

// "gun_state", true while the player's gun state reads sighted (the
// [gun_state] recipe says how it is found), "iron_sights", true while the
// iron sights flag [iron_sights] finds is set, "camera_state", the class of the
// camera's current state, or a node of the
// player's skeleton: the first name is a node PlayerCharacter holds a pointer
// to, found at run time by reading its members, each later one a child of the
// one before, by name ("Camera.p-AttachLight").
struct Path {
    std::string root;
    std::vector<std::string> nodes;
};

// Starfield's sky: the function that copies the NiCamera into the camera the
// stars are drawn through runs before the camera update and is handed the view
// for its call (starfield-headtracking src/hooks/sky_hook.cpp). It is found as
// the one function called with the `skyClass` singleton and the camera a call
// on the `cameraClass` singleton returns (creation_code.h FindSkyCamera).
struct SkyCamera {
    std::string skyClass;
    std::string cameraClass;
};

// Starfield's ship weapons aim through a second NiCamera, in the ship's
// exterior space, which a conversion builds from the player's NiCamera while
// it may carry the head pose (starfield-headtracking src/hooks/aim_hook.cpp).
// The free-aim ray builder is the one reader of `aimReads`; the conversion is
// the one function called with, in r8, the NiCamera a virtual of a
// `cameraClass` singleton's member returns (creation_code.h FindCameraConvert).
struct ShipAim {
    std::vector<std::string> aimReads;
    std::string cameraClass;
    // A text only the GetPilot console command uses; its first call is the
    // ship's pilot (creation_code.h FindShipPilot), so only the ship the
    // player flies has its shots turned back.
    std::string pilotText;
};

// Starfield's ship lock-on: the target picker and the lock angle read the
// game's camera, which may hold the head's view, and are handed the clean one
// (starfield-headtracking src/hooks/aim_hook.cpp). The picker is the call of
// the one function using `targetingText` that copies the camera's forward and
// eye and hands them to its scorers; the lock angle is the function that asks
// the pilot of its ship first and then [ship_aim]'s camera class for the
// camera (creation_code.h FindTargetPicker, FindLockAngle).
struct ShipLock {
    std::string targetingText;
};

// A clip of a menu's Scaleform movie moved onto where the clean aim lands on
// the view for the movie's capture alone (starfield-headtracking
// src/ui/stock_reticle.cpp): Starfield's ship aim circle ([ship_reticle]) and
// its crosshair on foot ([hud_reticle]). The menu's movie and the movie's root
// are the members holding objects of `movieClass` and `rootClass`; the slots
// of theirs and the menu's it is moved through are read off the code
// (creation_code.h ScaleformSlots).
struct ShipReticle {
    std::string menu;
    std::string movieClass;
    std::string rootClass;
    std::string clip;
    std::vector<std::string> scaledBy;  // the clips whose scales lie between the movie's frame and the clip
    std::vector<std::string> beside;    // clips under the clip's parent moved by the same offset
    // [hud_reticle] only: the game hides the clip while the sights are up, and
    // in free look with a marker it is held up as the marker, at the marker's
    // opacity, for each capture (starfield-headtracking src/ui/stock_reticle.cpp
    // HoldAimMarker).
    bool marker = false;
    // [scope_reticle] only: children of the clip held where they are while the
    // clip moves (a scope's hold-breath prompt and its backing).
    std::vector<std::string> kept;
};

// Fallout 4's shots: the projectile launch builds a shot from the NiCamera's
// forward, and runs the auto-aim solver again first, which is found as the
// one reader of these settings (creation_code.h FindFire).
struct Fire {
    std::vector<std::string> autoAimReads;
};

// The crosshair clip moved through Scaleform's DisplayInfo from its own class's
// per-frame virtual, as Fallout 4 moves it itself: setting its _x does nothing
// there (fallout-4-headtracking src/hooks/crosshair_hook.cpp).
struct ReticleDisplay {
    std::string className;
    std::string clipClass;  // the class's member wrapping the crosshair's clip
    std::string movie;      // the HUD movie, whose load says how it is fitted to the window
    double stageWidth = 0;  // the HUD movie as authored
    double stageHeight = 0;
};

// Fallout 4's hit marker, a class of its own in the HUD, moved by the same
// DisplayInfo scope as [reticle_display]'s crosshair from its per-frame
// virtual. It stands where the last hit the player caused lands on the drawn
// view, less where it lands on the clean one, so with the pose off it is the
// game's own. The hit comes from `event`, which `sink` takes as a
// BSTEventSink; the impact is the float triple at `impactAt` in the event.
struct HitMarker {
    std::string className;
    std::string sink;
    std::string event;
    std::uint64_t impactAt = 0;
};

// The game's own crosshair, a clip in the HUD menu's Scaleform movie, moved
// onto where the clean aim lands, with the clips that sit beside it. The
// movie is only written from the HUD menu's message handler, which runs every
// frame the HUD is up (creation_code.h FindMenuMessage): GFx called from
// anywhere else crashed Skyrim (skyrim-special-edition-headtracking
// src/hooks/hud_menu_hook.cpp).
struct Reticle {
    std::string menu;            // RTTI class of the HUD menu
    std::string movie;           // the movie it loads, whose load says where it keeps the view
    std::string clip;            // the crosshair
    std::vector<std::string> beside;  // moved by the crosshair's offset
};

// A menu that holds the pose off while it is open and for holdAfterMs after it
// closes, told by the virtuals its class has the UI call as it goes on the
// menu stack and comes off (code::FindMenuStack; Fallout 4's Pip-Boy:
// fallout-4-headtracking src/game/game_state.cpp).
struct Menu {
    std::string className;
    int holdAfterMs = 0;
    std::string reason;
    // The game stops updating the camera while the menu is up (Fallout 4's
    // VATS), so the pose comes off the camera the moment it opens rather than
    // easing off over frames that never come.
    bool freezes = false;
    // The menu does not hold the pose: while it is up the sights are stock
    // sights, whatever the player's aim mode (PoseApplier::SetStockSights),
    // and count as up. For a scope's full-screen overlay, whose reticle sits
    // at the middle of the screen (fallout-4-headtracking src/core/mod.cpp
    // GetAimMode, TrackThroughScopes false).
    bool stockSights = false;
};

// Fallout 4's gun state, an [ads] aiming path: the Actor member is found as
// the one dword `readBy`'s virtuals compare as the gun state
// (creation_code.h FindGunState).
struct GunState {
    std::string readBy;
};

// Starfield's iron sights flag, an [ads] aiming path: the chain from the
// player's global to the flag is the one `readBy`'s virtuals read
// (creation_code.h FindSightsChain).
struct IronSights {
    std::string readBy;
};

// [collision]: the lean kept out of walls by the game's own world pick
// (creation_code.h FindCellPick), found from the console command whose
// failure text is `placeText`. The ray is cast on collision layer `layer`
// and stops only at bodies on `blockingLayers` (level geometry); any other
// body (an actor, the player's own, the camera's sphere, clutter) is passed
// through.
struct Collision {
    uht::profile::CollisionShared shared;
    std::string placeText;
    std::uint32_t layer = 0;
    std::vector<std::uint32_t> blockingLayers;
};

// [first_person_rig]: with the sights up, the lean across the aim rides the
// player's first-person skeleton (the arms, the weapon and the eye the camera
// is placed at all hang off it), so the sights stay on the eye wherever the
// head leans. The skeleton's root is the member `className` hands back in
// place of `baseClass`'s own 3D (creation_code.h FindFirstPersonRoot); it is
// carried only while the camera's state is `state`.
struct FirstPersonRig {
    std::string className;
    std::string baseClass;
    std::string state;
};

// [head]: the bone of the player's third-person skeleton that turns with the
// tracked head, by name. With `className` and `baseClass`, the skeleton is
// the reference's own 3D, found where `baseClass` keeps it in the code
// `className` hands back to (creation_code.h FindLoaded3D); without, where the
// layout knows it, or below the one PlayerCharacter member holding the bone.
struct Head {
    std::string bone;
    std::string className;
    std::string baseClass;
};

// Starfield's held weapon is drawn in a pass of its own through a narrower
// projection than the world's, so the head's turn on the camera would swing
// it past where the shots go. That pass is handed the camera turned and
// stretched so the weapon stays on the clean aim as the world pass shows it
// (starfield-headtracking src/hooks/weapon_hook.cpp). The pass builder and the
// NiCamera's submission are found in code (creation_code.h FindWeaponPass).
struct WeaponPass {
    std::string sceneClass;
    std::string cameraClass;
};

// A laser sight's beam is drawn with the world and the weapon by its own pass,
// so once the weapon pass is compensated the beam's start is moved to the
// weapon as that pass draws it (starfield-headtracking
// src/game/laser_beam.cpp). The beam update is found in code by the
// singleton of `cameraClass` it converts through (creation_code.h
// FindLaserBeam).
struct LaserSight {
    std::string cameraClass;
};

// [scene]: what the engine generation fixes by design: the world units in a
// metre. Each profile cites where its value was read.
struct Scene {
    double unitsPerMetre;
};

struct Profile : uht::profile::Shared<Path> {
    // [scene] axes: the order the engine stores a node's rotation in, which
    // discovery takes while the camera root sits too near its rest pose to
    // tell it (creation_discovery.h Discover); empty, the camera alone tells.
    std::optional<Orientation> axes;
    // The rest of [scene]; the backend refuses a profile without it.
    std::optional<Scene> scene;
    // The pose is held while the game is not in front or its cursor is up and
    // free (a menu), as every Bethesda mod in the fleet does.
    bool cursorGate = true;
    // Readers of these settings, found in code (creation_code.h
    // SettingReader): Skyrim's crosshair pick, void(CrosshairPickData*,
    // bhkWorld*, float* origin, float* direction), whose ray is what Activate
    // takes; Fallout 4's activation caster, void*(caster, cell, const float*
    // origin, const float* direction, int layer), cast from the NiCamera; and
    // the function whose member is the light the player carries (Fallout 4's
    // Pip-Boy light, or a power armor helmet's lamp), turned by a [[follow]]
    // of spot_light when it is a spot.
    std::vector<std::string> pickReads;
    std::vector<std::string> activateReads;
    std::vector<std::string> lightReads;
    // Starfield aims from the NiCamera after the frame is drawn from it: the
    // first call to the auto-aim solver's screen projection after a camera
    // update hands the NiCamera its clean world back
    // (starfield-headtracking src/hooks/aim_hook.cpp). The solver is the one
    // reader of these settings.
    std::vector<std::string> projectionReads;
    std::optional<SkyCamera> skyCamera;
    std::optional<ShipAim> shipAim;
    std::optional<ShipReticle> shipReticle;
    std::optional<ShipReticle> hudReticle;
    // A scope's full-screen overlay, moved onto where the clean aim lands
    // while the sights are up (starfield-headtracking src/ui/stock_reticle.cpp
    // CaptureScope).
    std::optional<ShipReticle> scopeReticle;
    std::optional<ShipLock> shipLock;
    std::optional<WeaponPass> weaponPass;
    std::optional<LaserSight> laserSight;
    std::optional<Reticle> reticle;
    std::optional<Fire> fire;
    std::optional<ReticleDisplay> reticleDisplay;
    std::optional<HitMarker> hitMarker;
    std::vector<Menu> menus;
    std::optional<Head> head;
    std::optional<GunState> gunState;
    std::optional<IronSights> ironSights;
    std::optional<Collision> collision;
    std::optional<FirstPersonRig> firstPersonRig;
    // [frame_rate] timer_clamp: the setting whose readers set the frame
    // timer's clamp (creation_code.h FindTimerFloor). The floor the timer
    // puts under a frame's milliseconds is lowered, so the game keeps real
    // time at any frame rate. Empty, the game's timer is left alone. It is
    // lowered only while the player's FrameRateUnlock is on.
    std::string timerClamp;
};

Profile Load(const std::wstring& dir, const std::wstring& exeName);

Profile Parse(const std::string& text, const std::string& source);

}  // namespace uht::creation::profile
