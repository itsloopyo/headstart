// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>

#include "config.h"
#include "creation_discovery.h"
#include "creation_profile.h"
#include "node_math.h"
#include "sights.h"
#include "ship_math.h"
#include "trackers.h"

// The head pose on the player camera's NiCamera. TESCamera::Update is shared
// by every camera, so the detour acts only for PlayerCamera's vtable; after
// the game has placed the camera, the NiCamera's world transform and the local
// that composes to it are written with the head pose. The camera root, which
// carries the body's aim, is never touched, and the game's own local is kept
// beside what was written so the pose never compounds.
namespace uht::creation::view {

// The camera a player who stands inside the game sees the HUD's panel by.
struct ThroughPanel {
    Transform at;
    std::array<float, 4> edges{};  // left, right, up and down
};

// The player camera as the last frame left it, for what must keep to the
// clean aim (the crosshair pick) or show it on the tracked view (the HUD).
struct Shot {
    bool valid = false;  // false until a frame was seen, and when the NiCamera went away
    Transform clean{};   // the game's own camera
    Transform view{};    // what was drawn: the clean camera unless the pose was on
    Orientation orientation = Orientation::AxesInColumns;
    double right = 0;    // frustum half-angle tangents
    double top = 0;
    std::optional<ThroughPanel> panel;  // what the game puts on its HUD goes by, in VR
};

Shot LastShot();

// The NiCamera's world transform turned to the clean camera for one call that
// aims from it (Fallout 4 builds a shot from the NiCamera's forward), under
// the lock the frame's own write takes, and put back by EndClean. The window
// is one call long: the render thread reads the NiCamera without this lock.
struct CleanSwap {
    std::uintptr_t node = 0;  // 0 when nothing was swapped
    std::uint8_t saved[0x40] = {};
};
void BeginClean(CleanSwap& s);
void EndClean(const CleanSwap& s);

// `bytes` of the player's NiCamera at `camera`, as a copy standing at the
// clean camera with its worldToCam rebased to match, inside a clean swap or out
// of one; false when `camera` is not
// the player's NiCamera or the layout has no worldToCam.
bool CleanCopy(std::uintptr_t camera, std::uint8_t* out, std::size_t bytes);

// The recent frame whose view or clean camera is nearest `rot`, a rotation
// the player's NiCamera held: Starfield converts it into its ship's exterior
// space at a point in the frame where it may hold an earlier frame's view, or
// the clean camera put back after the frame. The history is emptied by every
// frame that draws no view.
ship::Match MatchOf(const double rot[3][3]);

// Whether the [ads] aiming test reads the sights up now; false where the game
// has none. Any thread.
bool Aiming();
// How opaque the free look marker is drawn (PoseApplier::MarkerOpacity): 0
// outside free look with a marker, at the hip and before the first frame.
// Any thread.
float MarkerOpacity();

// The player's NiCamera as the last frame found it; 0 before that.
std::uintptr_t Node();

// The game's own local transform for the NiCamera at `node`, when the local
// it holds now is one a recent frame wrote over it (the head's pose); false
// when the pose was off for that frame or the game has placed the camera
// since. `written` is the local as it holds it.
bool OwnLocalOf(std::uintptr_t node, Transform& own, Transform& written);

// Puts the clean camera on the NiCamera at once, for a menu that stops the
// game updating it; `menu` names it in the log.
void DropPose(const char* menu);
// The game has set `node`'s edges anew, which it goes on doing while a menu has it frozen and the camera is not placed. Whether
// they were changed to those that the HUD's marks are looked up by, which is for such a menu alone, while VR is up. Those that are
// such edges already stay.
bool EdgesAreSet(std::uintptr_t node);

// A guarded write of a transform's rotation and translation as stored; false
// when the memory would not take it.
bool WriteTransform(std::uintptr_t at, const Transform& t, Storage s);

// Keeps the lean out of walls with creation_lean.h's query from the next
// frame on; never called where nothing found the game's world pick.
void KeepLeanOutOfWalls();

// `cleanFrom` is Starfield's auto-aim projection and `skyCamera` the function
// that copies the NiCamera into the sky's camera, both found in its code; 0
// elsewhere. `sights` is the [ads] aiming test (sights.h), empty for none.
// `rig`: creation_rig.h is installed, and with the sights up the lean across
// the aim rides the first-person skeleton instead of easing out.
void Install(const Discovery& discovery, const cameraunlock::memory::ModuleMap& map, uht::view::Trackers& trackers, const Config& config,
             profile::Profile gameProfile, std::uintptr_t cleanFrom, std::uintptr_t skyCamera, const sights::Test& sights, bool rig);

}  // namespace uht::creation::view
