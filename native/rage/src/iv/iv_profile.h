// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "profile_shared.h"

// A GTA IV profile. [natives] names the script commands the profile uses and
// gives each one's hash in this game; everything else names them. GTA IV's
// hashes match no published name list, so the names are what each native was
// seen to do. [online] lists the natives that read true in a multiplayer game:
// the backend never runs there (owner ruling of 2026-11-02, single player
// only). A [[gate]]'s path is a native that takes no arguments and returns a
// BOOL. [viewport] names the RTTI class of the game's CViewport; where it
// keeps its render viewport and that one's camera, projection and lens are read
// from the game's code (iv_discovery.h).
// [reticle] moves the game's crosshair onto the clean aim (iv_reticle.h).
// [collision] keeps a lean out of walls through the game's line test
// (iv_lean.h). [first_person] draws the view from the player's head
// (iv_first_person.h). [absent] light-follow says what the game lacks.
namespace uht::rage::iv::profile {

struct Viewport {
    std::string viewportClass;
};

// [reticle]: the shared distance_m, and line_flags, what the trace along the
// clean aim hits (the world line test's include flags).
struct Reticle : uht::profile::ReticleShared {
    std::uint32_t lineFlags = 0;
};

// [collision]: the shared enabled and radius_cm; line_flags, what the trace
// along the lean hits; in_vehicle, the native that reads whether a ped is in a
// vehicle, so the trace skips the player's vehicle there and the player's ped
// on foot.
struct Collision : uht::profile::CollisionShared {
    std::uint32_t lineFlags = 0;
    std::string inVehicle;
};

// [first_person]: bone_position names the native that reads a ped bone's world
// position, whose code leads to the bone matrix getter; head_bone is the head's
// bone tag; eye_m the eye's place from that bone (right, up, ahead, metres,
// level along the game camera's heading); near_clip_m the near plane while the eye is drawn; start_on
// whether first person is on at start. draw_under lists the game's camera types
// (the camera type getter) under which the eye is drawn, and yield_to the types that,
// anywhere in the game's camera tree, hand the view back to the game. A game
// whose camera tree the backend does not read (Max Payne 3) gives yield_while
// instead: natives in [natives] that hand the view back while any reads true.
// With no tree read, the eye is drawn under every camera that neither those
// natives nor a gate hold, so they must cover each camera that is not the
// player's; an empty list says the gates already do. A native a while_true
// gate reads already holds the view, and is refused here. strafe_task names
// the RTTI class of the player's on-foot move task: while the eye is drawn the
// backend holds it in the game's own strafe, with the body turned to the view
// (iv_body.h). Without it the body turns as the game turns it. follow_camera
// names the RTTI class of the camera that follows the player on foot, and
// needs strafe_task: while the eye is drawn the backend keeps that camera from
// panning as the player steps sideways (iv_body.h). Without it the camera
// turns as the game turns it.
struct FirstPerson {
    std::string bonePosition;
    std::uint32_t headBone = 0;
    double eyeM[3] = {};
    double nearClipM = 0;
    bool startOn = false;
    std::vector<std::uint32_t> drawUnder;
    std::vector<std::uint32_t> yieldTo;
    std::vector<std::string> yieldWhile;
    std::string strafeTask;
    std::string followCamera;
};

struct Profile : uht::profile::Shared<std::string> {
    std::map<std::string, std::uint32_t> natives;
    std::vector<std::string> online;
    Viewport viewport;
    std::optional<Reticle> reticle;
    Collision collision;
    std::optional<FirstPerson> firstPerson;
    // [ads] aiming as camera_type=<n>: the sights are up while any of these
    // camera types (the camera type getter) is in the game's camera tree.
    std::vector<std::uint32_t> adsCameraTypes;
    // [ads] aiming as aim_blend=<native>, alone: the sights are up while that
    // native says an aim camera is active and the active camera has blended
    // more than halfway toward its aimed framing (iv_discovery.h FindAimBlend,
    // read from the native's handler). "" when not.
    std::string adsAimBlend;
    // [absent] light-follow: what the game lacks that a light could follow the
    // head with; "" when the profile does not say.
    std::string lightAbsent;
};

// The camera type a path names as camera_type=<n>, or none when it names no
// camera type; throws on camera_type= with anything but 0 to 255 after it.
std::optional<std::uint32_t> CameraType(const std::string& path);

// The native a path names as aim_blend=<native>, or none when it is not that.
std::optional<std::string> AimBlendNative(const std::string& path);

Profile Parse(const std::string& text, const std::string& source);

// The profile for `exeName` in `dir`; throws when there is none.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::rage::iv::profile
