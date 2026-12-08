// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "code.h"
#include "image.h"

// What the backend reads in a Volition game's own code, by the game's own
// strings and the shape of the code that uses them. Nothing is pinned to a
// build.
namespace uht::volition {

using source::Image;
using source::Va;

// The game's one camera, globals side by side: the position the frame is
// drawn from, the orientation it is drawn at as three rows (right, up and
// forward) `rowBytes` apart, and the FOV drawn at, each with the value it is
// heading to kept beside it. Its debug print ("Submode info", the camera's
// state for the developers) reads the two FOVs side by side. The camera's
// step that commits the heading values copies the heading position into the
// drawn one with a 16-byte move, then the three heading rows into the drawn
// ones (a loop in The Third, one move each in IV), then stores the drawn FOV
// worked out from the heading one; every address here is read off those
// moves.
struct Camera {
    Va position = 0;
    Va right = 0;
    std::uint32_t rowBytes = 0;
    Va fov = 0;
    Va Up() const { return right + rowBytes; }
    Va Forward() const { return right + 2 * rowBytes; }
    bool operator==(const Camera&) const = default;
};

// The HUD's reticle. Each frame the game puts the reticle's screen position in
// the HUD's "sr2_local_player_frequent_weapon" data item: x is half the
// screen's width plus one offset, y half its height less the other and less
// a lift the update works out from the FOV, all in pixels. Each offset comes
// from a getter the HUD's update alone calls, so placing the reticle is
// answering those two. The y the update ends with is then handed to a
// converter to the HUD's own units, which is how the backend reads the lift:
// in The Third the first call after the x offset's getter that comes straight
// after a push of eax, in IV the second call after it with ecx loaded from
// the stack just before. The update runs only while the HUD is up: not under
// the pause menu.
struct Reticle {
    Va update = 0;  // the HUD's per-frame update of the item
    Va updateEnd = 0;
    Va offsetX = 0, offsetY = 0;
    Va width = 0, height = 0;  // the screen size the HUD adds half of, as ints
    Va convertY = 0;           // the converter the final y is handed to
    Va convertYReturn = 0;     // where that call returns to in the update
};

// What hands the camera to the renderer. In The Third one function copies the
// camera's position and orientation into a render view; each function that
// calls it sets up one view for the frame, on the game's main thread, before
// the render thread draws the frame (the main view and a second one, read in
// a running game 2026-11-12). IV has no such copy (viewCopy stays 0): one
// function sets up the frame's views. Posing the camera for the length of
// each setup poses what is drawn and culled, and nothing else.
struct Scene {
    Va viewCopy = 0;
    std::vector<Va> setups;
};

// Whether play is going on, asked of the game's own checks:
//   whether a cutscene plays or is exiting, two functions that read the
//     cutscene player's state (10 to 13, and 13 and above, in The Third); the
//     exiting one is what the script function cutscene_check_exiting asks;
//   the local player, a global holding the player's character, which the
//     caller of the HUD's reticle update compares each player with (The
//     Third) or which a getter character_is_dead asks returns (IV);
//   whether a character is dead, the first function the script function
//     character_is_dead asks, which takes the character.
// A script function is found by its name, stored into a table the game builds
// on the stack with its function in the next slot.
struct Play {
    Va cutsceneState = 0;
    Va cutscenePlaying = 0;  // bool __cdecl()
    Va cutsceneExiting = 0;  // bool __cdecl()
    Va localPlayer = 0;      // the local player's character
    Va characterDead = 0;    // bool __cdecl(character)
};

struct Found {
    Camera camera;
    Reticle reticle;
    Scene scene;
    Play play;
};

// Each throws when what it looks for is not found.
Camera FindCamera(const Image& image);
Reticle FindReticle(const Image& image);
Scene FindScene(const Image& image, const Camera& camera);
Play FindPlay(const Image& image, const Reticle& reticle);
Found Discover(const Image& image);

// The code that names `va`: x86, every instruction with it as an immediate or
// an absolute address; x64, every instruction whose RIP-relative operand
// lands on it.
std::vector<asura::code::Insn> Naming(const Image& image, Va va);

// The function holding `at`: the 64-bit build reads the exception directory;
// the 32-bit one walks back to the int3 padding before it, which also places a
// function nothing names.
Va EntryOf(const Image& image, Va at);

// The instructions of a function from `entry` up to `limit` bytes or its
// first int3 padding, decoded straight through.
std::vector<asura::code::Insn> Linear(const Image& image, Va entry, std::uint32_t limit);

}  // namespace uht::volition
