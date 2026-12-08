// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/x64_analysis.h>

// Everything the No Man's Sky backend uses, found in the game's own code by
// its RTTI and the shape of the code that uses it, so a patch moves nothing by
// hand. After no-mans-sky-headtracking src/camera/build_resolver.cpp, whose
// rules reproduced every build it pinned; where a rule leaned on a constant a
// patch has since changed (the commit gate's byte, 0x4FF until the November
// 2026 update and 0x603 after), it reads that constant from the code instead.
namespace uht::nms {

using cameraunlock::diagnostics::Fail;
using cameraunlock::memory::pe::Image;

// The instruction just after the engine writes a camera behaviour's frame into
// its camera, with the register that holds that camera there.
struct CommitSite {
    std::uint32_t rva = 0;
    int cameraReg = -1;  // encoding order, rax = 0
    std::string behaviour;
};

// Where the camera manager keeps its cameras: the live accessor returns
// `manager + second` when the selector byte is non-zero, else `manager + first`.
struct Cameras {
    std::uint32_t selector = 0;
    std::uint32_t first = 0;
    std::uint32_t second = 0;
};

// The engine's own "another explorer is here" count: a slot in
// [begin, end) of the globals block counts when the byte `connected` into what
// it points at is at least `atLeast`.
struct Players {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    std::uint32_t connected = 0;
    std::uint8_t atLeast = 0;
    bool operator==(const Players&) const = default;
};

// Where the NGui toolkit keeps what the crosshair reads and moves. In an
// element: its parent, its data block, and its children's count and array.
// In the data block: the element's 16-character name, its hidden byte, and its
// layout, a position and a size each a percentage of the parent's where its
// byte says so (discovery_ngui.cpp).
struct NGuiLayout {
    std::uint32_t parent = 0, data = 0, childCount = 0, children = 0;
    std::uint32_t name = 0, hidden = 0;
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    std::uint32_t positionRelative = 0, widthRelative = 0, heightRelative = 0;
    bool operator==(const NGuiLayout&) const = default;
};

// How the toolkit's render sizes the canvas a gui is laid out on, read off the
// render (discovery_match.h CanvasRuleOf): the gui's own size when its byte
// `customFlag` is set, two floats at `customSize`; else, when its byte
// `screenFlag` is set, the size `sizeFn(globals block + sizeArg, float[2])`
// writes (RVA 0x2E013D0 on the 2026-12-03 Steam build, reticle_layout.h
// Canvas); else the fixed size the render writes itself (1920 x 1080).
struct CanvasRule {
    std::uint32_t customFlag = 0, customSize = 0;
    std::uint32_t screenFlag = 0;
    std::uint32_t sizeFn = 0;  // RVA
    std::uint32_t sizeArg = 0;
    float fixedWidth = 0, fixedHeight = 0;
    bool operator==(const CanvasRule&) const = default;
};

// The HUD's crosshair: the gui UI\HUD\HUDCROSSHAIR.MXML is loaded into, drawn
// through the toolkit's render (`render`) from one call that returns to `ret`.
struct Crosshair {
    std::uint32_t render = 0;
    std::uint32_t ret = 0;
    std::uint32_t gui = 0;  // the gui's offset in the HUD
    NGuiLayout layout;
    CanvasRule canvas;
};

// The graphics manager's render size: two ints the engine's own projection
// divides, width by height.
struct RenderSize {
    std::uint32_t width = 0, height = 0;
};

// The player and the game's own "the ship the player is in" getter: the ship
// is null on foot.
struct Ship {
    std::uint32_t player = 0;  // offset in the globals block
    std::uint32_t getter = 0;  // RVA
    bool operator==(const Ship&) const = default;
};

// The player's torch. Each frame the engine eases a direction toward the
// camera's (over the player globals' TorchFollowCameraTime) and keeps it in
// the player at `direction`; the torch update then loads that direction into
// two registers and lays the beam out from them, relative to the body. `at` is
// the instruction just after the second load, where the registers hold the
// direction and nothing has been worked out from it yet, and another holds the
// up the beam is laid out against, loaded from the player at `upField`.
struct Torch {
    std::uint32_t update = 0;     // the torch update's RVA
    std::uint32_t at = 0;         // RVA
    std::uint32_t direction = 0;  // offset in the player
    int registers[2] = {-1, -1};  // xmm numbers
    int up = -1;                  // xmm number
    std::uint32_t upField = 0;    // offset in the player
};

// The up the explorer walks on, and whether they have one. The body's up is
// the second row of the body's transform in the player (`bodyUp`); the
// character's state is an int at `state` in the character, which is
// [[player + holder] + character]. A state in `noHorizon` (death, a full-body
// animation, the two spacewalks) has no walking horizon
// (no-mans-sky-headtracking src/core/game_state.cpp:522-554 GetWalkingUp, which
// read +0x148, +0x10, +0x214 and +0x320 on the 2026-09-17 Steam build).
struct Walking {
    std::uint32_t holder = 0, character = 0, state = 0;
    std::uint32_t bodyUp = 0;
    std::vector<std::int32_t> noHorizon;
    bool operator==(const Walking&) const = default;
};

// The camera the renderer culls with. Each frame the play state copies the
// live camera's drawn rows (camera + renderRows) to `drawn` in itself and the
// camera's own rows (camera + 0, the block the commit stops writing while the
// game's FreezeCulling debug option is on) to `cull`, then hands both to the
// graphics manager's view, which culls with the second. `at` is the first
// instruction of the state's own test of whether the two are one camera, just
// before that hand-over; `stateReg` holds the state there.
struct CullView {
    std::uint32_t at = 0;
    int stateReg = -1;
    std::uint32_t drawn = 0;
    std::uint32_t cull = 0;
};

struct Resolved {
    // RVA of the pointer to the game's globals block, which holds the camera
    // manager and everything the gates read.
    std::uint32_t globals = 0;
    std::uint32_t manager = 0;  // the camera manager's offset in the block
    Cameras cameras;
    // A camera's field of view (degrees, the camera's own field) and the rows
    // the renderer projects from, from the camera; the global the field is
    // scaled by (the player's FOV setting arrives there). The field is dropped
    // when the rest of the game's code does not bear it out (ConfirmFovField).
    std::optional<std::uint32_t> fovField;
    std::uint32_t renderRows = 0;
    std::uint32_t fovScale = 0;
    // RVA of the pointer to the graphics manager, whose render size the
    // engine's own projection divides by.
    std::uint32_t graphics = 0;
    std::optional<RenderSize> renderSize;
    std::vector<CommitSite> commits;
    // What a gate or the crosshair reads; each is empty where its step failed,
    // with the reason in `notes`.
    std::optional<std::uint32_t> menuPage;  // int, offset in the block
    std::optional<Players> players;
    std::optional<Ship> ship;
    std::optional<Crosshair> crosshair;
    std::optional<Torch> torch;
    std::optional<Walking> walking;
    std::optional<CullView> cullView;
    // RVAs of the application states' vtables, by class name.
    std::vector<std::pair<std::string, std::uint32_t>> states;
    // RVA of the application state machine's current state, where the game's
    // own code found it.
    std::optional<std::uint32_t> stateSlot;
    std::vector<std::string> notes;
};

struct Resolution {
    std::optional<Resolved> found;
    std::string why;
};

// The camera manager, the projection helper's FOV and rows, and the commit
// sites are required; the rest leaves only what reads it off.
Resolution Resolve(const Image& img);

// The application state a profile's in_play reads as play.
inline constexpr const char* kPlayState = "cGcApplicationSimulationState";

}  // namespace uht::nms
