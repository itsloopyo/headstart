// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include <cameraunlock/memory/msvc_rtti.h>

// What the backend needs from Volition's CTG engine as Saints Row (2022)
// ships it, found in the game's code by its RTTI, the names its UI scripts
// call functions by, and the shape of the code around them. Nothing is a fixed
// address: all of it is RVAs read from the image, so the game and the offline
// scan (tools/ctg_scan.cpp) find the same, in the DirectX 11 and DirectX 12
// builds alike.
namespace uht::ctg::found {

// The render library's camera (rl_camera), which the frame is drawn from. The
// game's own camera is a block of globals the game plays by; once a frame
// `sync` hands the camera it is called with to `copy`, which writes:
//   +0x10, +0x20, +0x30  the orientation, three rows of four floats
//   +0x40                the position: the block's fixed-point position less a
//                        floating origin, scaled by the copy to floats (taken
//                        as metres, as the Volition games before it keep them)
// and then sets `dirtyBits` in the dword at `dirty`, which tells the camera's
// bounds to be built again from them. The rows are only copied when all three
// are finite. `copy` has other callers that fill other cameras once.
//
// The game keeps two rl_cameras, and SaintsRow.exe calls the sync with each
// every frame: one from the main loop, beside the frame counter, and one from
// jobs that hand its frustum on (read off the exe). Both are copied from the one
// camera block, so the head pose is put on every kept camera the copy is handed.
// Posing only the one the sync is called with straight after its load
// (mov rcx, [global]; call sync) left the drawn frame unchanged in a run.
struct RenderCamera {
    static constexpr std::uint32_t kRow0 = 0x10, kRowBytes = 0x10, kPosition = 0x40;
    // The camera block's position: three ints in fixed point, which the copy scales by HudCamera::scale less the
    // floating origin (the HUD's fill copies it to the same offset).
    static constexpr std::uint32_t kBlockPosition = 0x200;
    std::uint32_t vtable = 0;
    // The function that makes an rl_camera (it sets the FOV at +0x250 to 45)
    // and the globals the game keeps the ones it makes in.
    std::uint32_t make = 0;
    std::vector<std::uint32_t> globals;
    std::uint32_t sync = 0, copy = 0;
    std::uint32_t dirty = 0, dirtyBits = 0;
    // The game's orientation rows, three of four floats from `rows`, which the
    // copy hands on only when x, y and z of each are finite.
    std::uint32_t rows = 0;
    // The game's camera block `copy` reads, and its FOV in degrees: a float
    // global the copy clamps to the float at `fovClamp`, and an override that
    // replaces it while it is above 0.
    std::uint32_t block = 0, fov = 0, fovOverride = 0, fovClamp = 0;
};

// The game's state, read where the functions its UI scripts call read it.
struct Gates {
    // gml_is_game_paused: an int global, paused while above 0.
    std::uint32_t pausedFn = 0, paused = 0;
    // cinematic_is_playing: a pointer global; playing while it is set and the
    // byte its +8 points at is not 0.
    std::uint32_t cinematicFn = 0, cinematic = 0;
    // cell_photo_mode_is_active: a byte global, photo mode while not 0.
    std::uint32_t photoFn = 0, photo = 0;
};

// The HUD's camera: the projection that places world markers (objective and
// object indicators, captions, the phone camera's targets) fills a camera of
// its own (`fill`): the camera block's position and rows copied to the same
// offsets, then, when the local player has one, the player's own camera entry
// over them. Either way it is the clean view, so markers ride the face unless
// that camera carries the head pose.
struct HudCamera {
    static constexpr std::uint32_t kPosition = 0x200, kRow0 = 0x210;
    std::uint32_t fill = 0;
    // What the copy scales the block's fixed-point position by to floats.
    double scale = 0;
};

struct Found {
    RenderCamera camera;
    Gates gates;
    HudCamera hud;
};

// What first person reads: the local player and its head bone. Both found by
// the shape of the functions, each matched once in SaintsRow.exe and
// SaintsRow_DX12.exe (read 2026-11-24):
//   player(slot): the player's transform entry, slot 0 for the local player,
//     or null: sub rsp, 28h; call <the local user record's handle>; ... and the
//     callee reads the record pointer the UI script function
//     gml_get_local_player reads.
//   bone(int32 world[3] out, float rows[12] out or null, entry, bone name):
//     the named bone's world position in the camera block's fixed point (the
//     ints at the block's +0x200), true when the bone is there.
// The bone is "head", as the game's own 34 calls to it name it.
struct Player {
    std::uint32_t record = 0;
    std::uint32_t player = 0;
    std::uint32_t bone = 0;
    std::uint32_t headName = 0;
};

// The game's own strafe: component_game_avatar::update_weapon_ready(avatar, ready, force) sets the animation
// parameter "Strafe Bool" on the player's character, which the game holds on while a weapon is ready and clears
// on a timer after (force) or when the weapon goes down. `weaponReady` is the one function that names itself so
// in its log string; `avatarOf`(object) is the game's lookup of an object's avatar component (type 0x86).
struct Strafe {
    std::uint32_t weaponReady = 0;
    std::uint32_t avatarOf = 0;
};

// What hides the player's head pieces from the eye alone. The game draws a character as several
// rl_multi_mesh_instances (the body, the outfit, the face, the hair, a hat...), each skinned in its own bind
// space with the feet at 0 and y up. Once a frame `submit`(instance, ...) hands an instance to every view that
// sees it, a bit per view in a 64-bit mask the scene keeps for it ([[instance + maskOwner] + maskArray][index],
// index the int at instance + maskIndex, -1 for none). The camera the frame is drawn from owns two of those bits,
// whose numbers the renderer ([[instance + scene] + renderer]) keeps as ints at +mainBit and +secondBit, next to
// each other; the player's parts carry other bits as well. Clearing the camera's two bits for the call takes the
// instance out of the drawn view (rig run sr-fix s4, 2026-11-25: the player's parts gone from the view with both
// cleared, a flat shape of him left with only the first cleared).
// Every offset is read off the submit's own code, the same in SaintsRow.exe and SaintsRow_DX12.exe: the scene,
// mask index, renderer, mask owner, mask array and second bit from the displacements at fixed places in its
// opening, the main bit from the next 32-bit load off the renderer after them, the instance's position from the
// vector load the scene's origin is subtracted from (in the render camera's floats; rig run sr-fix s4: the player's
// parts 1.39 m below the head bone read through the render camera), and its meshes, one per level of detail
// ([instance + lods][n]), with the mesh data read off the mesh it picks.
struct MultiMesh {
    std::uint32_t submit = 0;
    std::uint32_t scene = 0, maskIndex = 0, renderer = 0, maskOwner = 0, maskArray = 0, secondBit = 0, mainBit = 0;
    std::uint32_t position = 0, lods = 0, meshData = 0;
    // The mesh data's bind-space bounding box: the lowest corner's x, y, z floats, then the highest's (read in rig
    // run sr-fix s4: the face, hair and helmet start at y 1.62 to 1.71, the base body and outfit at 0).
    static constexpr std::uint32_t kBoxMin = 0x30, kBoxMax = 0x40;
};

// The game's own way of moving its crosshair, built for Tobii's eye tracking. `send`(float x, float y) hands the
// HUD script's eyetracking_set_reticle_offset the offset, which it sets as the anchor of the reticle's base group
// (and of the hit marker at a third less): HUD units from the screen's centre, y down, (0, 0) the centre. The game
// calls it from `compute`, which projects a world point through the camera block (its world-to-screen function,
// whose clip space it shrinks by the screen's shape over the canvas's below `narrowBelow`) and scales it to a
// canvas of `canvasWidth` x `canvasHeight` HUD units, widened to the screen's shape above `wideAbove` and heightened
// below `narrowBelow`; the screen's size is the two ints at `screenWidth` and `screenHeight`. `compute` is called
// with a tracker in use from `frame`, the game state's per-frame function, which the backend hooks so the offset is
// handed over on the thread the game hands its own over on. Read off SaintsRow.exe and SaintsRow_DX12.exe
// (2026-12-04 install): the same code in both.
struct Reticle {
    std::uint32_t send = 0, compute = 0, frame = 0;
    std::uint32_t screenWidth = 0, screenHeight = 0;
    float canvasWidth = 0, canvasHeight = 0, narrowBelow = 0, wideAbove = 0;
    // What the projected y is scaled by with the canvas height; the x is scaled by half the canvas width.
    float yScale = 0;
};

// Each throws saying what was not found.
RenderCamera FindRenderCamera(const cameraunlock::memory::pe::Image& image);
Gates FindGates(const cameraunlock::memory::pe::Image& image);
HudCamera FindHudCamera(const cameraunlock::memory::pe::Image& image, const RenderCamera& camera);
Found Discover(const cameraunlock::memory::pe::Image& image);
Player DiscoverPlayer(const cameraunlock::memory::pe::Image& image);
Strafe DiscoverStrafe(const cameraunlock::memory::pe::Image& image);
MultiMesh DiscoverMultiMesh(const cameraunlock::memory::pe::Image& image);
Reticle DiscoverReticle(const cameraunlock::memory::pe::Image& image, const RenderCamera& camera);

}  // namespace uht::ctg::found
