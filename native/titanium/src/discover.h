// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/memory/pe_image.h>

// What the backend needs from Radical Entertainment's Titanium engine
// (Prototype 2's prototype2engine.dll), found in the engine's own code: the
// classes by their RTTI names, functions by the shape of the instructions
// around them, the Lua natives the game's scripts call by the names they are
// registered under. No address or field offset is fixed: each is read out of
// the image through the instruction or vtable it sits in, so the game and the
// offline scan (tools/titanium_scan.cpp) find the same. The class names in
// these comments (pure3d::Camera, proto::CameraManager, engine::NISGameState,
// proto::FEHudTargeting, engine::FEHudVariable and the rest) are the module's
// own RTTI names.
namespace uht::titanium::found {

// The render camera, pure3d::Camera: what the game hands the renderer to draw
// and cull the world from.
struct Camera {
    std::uint32_t vtable = 0;  // RVA of pure3d::Camera's vtable
    // The camera's world matrix (four rows of four floats: right, up, ahead,
    // then the eye with 1) and the view, its inverse, the same way round. The
    // culling frustum is the camera's own planes taken through the world matrix.
    std::uint32_t world = 0, view = 0;
    // The horizontal FOV, radians, and the near plane, metres: the fields the
    // engine's own reflection reads for Camera's HFOVDegrees and NearPlane.
    std::uint32_t hfov = 0, nearPlane = 0;
    // pure3d::Camera's SetFOV, thiscall(camera, horizontal FOV in radians),
    // ret 4: it keeps the FOV and, for a perspective camera (the byte at
    // +ortho is 0), sets the tangents of half the view across (tan of half
    // the FOV) and down (that over the aspect at +aspect), the vertical FOV,
    // and the frustum's planes from them, all between +hfov and +view. The
    // projection divides by the two tangents (Hud's discovery checks it).
    std::uint32_t setFov = 0;
    std::uint32_t ortho = 0, aspect = 0, tanAcross = 0, tanDown = 0;
};
// The most bytes the lens (+hfov up to +view) may take.
constexpr std::uint32_t kMostLens = 0x80;

// The frame's hand-over of the game's camera to the viewport the renderer
// draws: thiscall(cinematographer's viewport handle, camera, cull camera or
// null for the same, a flag, a float), which copies the two into the
// viewport's own two cameras (pure3d::Camera's copy, twice in a row). Posed
// for its length, the viewport draws and culls from the head while the
// camera the game reads stays clean.
struct Handover {
    std::uint32_t function = 0;  // RVA
    std::uint32_t copy = 0;      // RVA of pure3d::Camera's copy
};

// proto::CameraManager, the object the game's camera natives (cm_*) are bound
// to: a global holds it, and its first field is a set of bits, one per kind
// of camera that is active.
struct CameraManager {
    std::uint32_t global = 0;  // RVA of the global holding it
    std::uint32_t flags = 0;   // offset of the bits in it
    // The bit each native tests: cm_IsGameCameraActive, cm_IsDramaticCameraActive,
    // cm_IsScriptedCameraActive, cm_IsFramerCamActive.
    int game = -1, dramatic = -1, scripted = -1, framer = -1;
};

// The game's states (engine::GameState: the game itself, the pause menu, the
// main menu, a cinematic, a movie and the rest), each in a table by its id,
// and the ids of those running, in the order they were pushed, the last on
// top. Found through nis_IsNISGameStateActive, which asks the state machine
// for the NIS state's status by pushing its id. The status function scales
// the id by the table's stride and adds the table's global to it, then loads
// the running ids' global and looks the id up among them.
struct GameStates {
    std::uint32_t table = 0;    // RVA of the global holding the table
    std::uint32_t stride = 0;   // bytes per entry; the state object is its first field
    std::uint32_t running = 0;  // RVA of the global holding the running ids ({first, last})
    std::uint32_t nis = 0;      // the id of engine::NISGameState, the in-engine cinematic
    std::uint32_t inGame = 0;   // RVA of proto::InGameState's vtable: play
};

// One of the HUD's aim reticles: a movie clip whose _y the game sets from
// the weapon's or vehicle's FEDisplayBehaviour (vehicleReticulePosY) and
// whose _x it never sets. Found by the clip's "<path>._y" text, pushed once,
// in its element's constructor, which then builds a HUD variable at +y in
// the element from it.
struct Reticle {
    std::string path;            // "_level0.mcAnchor.manualTargetHUD"
    std::uint32_t element = 0;   // offset of the element in proto::FEHudTargeting
    std::uint32_t y = 0;         // offset of its _y variable in the element
    // Offset of its _x variable in the element, 0 for a clip whose _x the
    // game leaves where the movie put it, across the middle.
    std::uint32_t x = 0;
};

// proto::FEHudTargeting, the HUD that shows the gun's and the vehicle's
// reticles, and engine::FEHudVariable, through which the HUD sets a value in
// its Scaleform movie: the variable keeps the value and its path, and its
// flush queues the movie's SetVariable when the value changed or when asked.
//
// The reticles' elements are built by FEHudTargeting's constructor, each at
// its offset in it. Two small functions put the stage in screen terms, one
// across and one down: each multiplies a coordinate by a units global and,
// when asked, takes an offset global off it, the globals the engine sets for
// the window's aspect. The one down is called by one function per reticle
// (its _y from the display behaviour), and those two by FEHudTargeting's
// showing of the reticles, which its per-frame update calls.
struct Hud {
    std::uint32_t update = 0;    // RVA: thiscall(FEHudTargeting, state, float), ret 8
    std::uint32_t variable = 0;  // RVA: FEHudVariable's number constructor, thiscall(this, path, float), ret 8
    std::uint32_t set = 0;       // RVA: thiscall(variable, a 24-byte Scaleform value), ret 18h
    std::uint32_t value = 0;     // offset of the variable's Scaleform value, the address set takes first
    std::uint32_t flush = 0;     // RVA: thiscall(variable, bool even unchanged), ret 4
    // RVAs of the float globals: the stage units across and down the whole
    // screen, and the stage's offset from the screen's left and top edge.
    std::uint32_t across = 0, down = 0, left = 0, top = 0;
    Reticle weapon, vehicle;
    // The reticle of the aimed powers (mcSwitchReticule), whose _x and _y
    // FEHudTargeting keeps itself and sets from a point on the screen: its
    // constructor sets up "<path>._x" and "._y" as variables at their
    // offsets in FEHudTargeting.
    Reticle powers;
    // The lock-on markers, placed from points the targeting projected through
    // the clean camera, 0 to 1 across and down the screen. The floating lock:
    // thiscall(FEHudTargeting, x, y, locked), ret 0Ch, a caller of the point
    // scaling that adds the weapon reticle's element offset to its `this`.
    // The lock target's bracket: thiscall(FEHudTargeting's lock-on part,
    // state, flag, float), ret 0Ch, the caller of the point scaling that the
    // update calls, reading the point from the state at +x and +y.
    std::uint32_t floatingLock = 0, lockTarget = 0;
    std::uint32_t markerX = 0, markerY = 0;
};

// The local player, through script functions the game registers under their
// names: the name's text is pushed once, just after the function's address
// is pushed or stored into a closure. Each takes the player's
// handle (a 16-bit slot and a 16-bit generation) by value.
struct Player {
    std::uint32_t local = 0;  // RVA: go_GetLocalPlayer, cdecl(handle* out), returns out
    std::uint32_t joint = 0;  // RVA: go_GetJointPosition, cdecl(float out[3], handle, joint name), returns out
    std::uint32_t inVehicle = 0;  // RVA: go_IsInVehicle, cdecl(handle), returns bool
    std::uint32_t dead = 0;       // RVA: go_IsDead, cdecl(handle), returns bool
};

// The firearm move's strafe: its update works out the heading the body turns to (the camera's, for the
// player) and then steps the body's heading towards it at a turn rate.
struct Strafe {
    std::uint32_t step = 0;  // RVA: the heading step, thiscall(this, float dt, float target, float* out), ret 0Ch
    std::uint8_t handle = 0;  // the offset of the action's object handle (slot, then serial)
};

// The chase camera (proto::ChaseCamera). On foot it turns by itself: it
// swings round behind a player who runs while the mouse is still, adds
// look-ahead angles to the view, and turns away from walls close beside a
// player above a speed.
struct Chase {
    std::uint32_t update = 0;     // RVA: its update, thiscall(this, frame, message), ret 8
    std::uint16_t frameMessage = 0;  // the message's low word on the per-frame call
    std::uint32_t lookAhead = 0;  // RVA: its look-ahead, thiscall(this, actor), ret 4
    std::uint32_t sinceLook = 0;  // offset of the seconds since the last look input (the swing waits on it)
    std::uint32_t tunables = 0;   // offset of its ChaseCameraTunables pointer
    std::uint32_t wallSpeed = 0;  // offset in the tunables of the speed above which walls turn it
    std::uint32_t aheadYaw = 0, aheadPitch = 0;  // offsets of the look-ahead angles it adds to the view
};

// The player's pose, to hide joints in first person the way the game's
// consumes shrink them: each joint's scale is the skeleton's rest scale times a
// factor, written into the pose as it builds its matrices.
struct HeadHide {
    std::uint32_t rebuild = 0;     // RVA: the core pose's matrix build, thiscall(core), plain ret
    std::uint32_t jointIndex = 0;  // RVA: cdecl(object, const u64* name hash), returns the joint's index or 0FFFFh
    std::uint32_t hash = 0;        // RVA: the name hash, cdecl(text, u32 seed low, u32 seed high), returns u64
    std::uint32_t component = 0;   // RVA: an object's component by name hash, thiscall(object, const u64* hash), ret 4
    std::uint32_t poseName = 0;    // RVA of the "pose" component's name hash the joint index looks up
    std::uint32_t handles = 0;     // RVA of the pointer to the handle table's pointer (8 bytes a slot, the object first)
    std::uint8_t generation = 0;   // offset of a handle slot's u16 generation
    std::uint32_t poseVtable = 0;  // RVA of pure3d::Pose's vtable
    std::uint32_t destroy = 0;     // RVA: ~Pose, thiscall(pose), plain ret, which the Pose's deleting destructor calls
    std::uint8_t poseInComponent = 0;  // offset of the pose object in the "pose" component
    // Offsets in the pose object: its skeleton, the per-joint scales (16 bytes
    // each), the build's dirty and layout bytes, the core pose; in the core
    // pose its joint count (its +0 points at the skeleton's core, whose +0 is
    // the skeleton's joint count); in the skeleton: the rest scales and the
    // u16 parent of each joint.
    std::uint8_t skeleton = 0, scales = 0, dirty = 0, layout = 0, core = 0, coreCount = 0, restScales = 0, parents = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

struct Found {
    Camera camera;
    Handover handover;
    Part<CameraManager> cameras;
    Part<GameStates> states;
    Part<Hud> hud;
    Part<Player> player;
    Part<Strafe> strafe;
    Part<Chase> chase;
    Part<HeadHide> headHide;
};

// Throws when the camera or the hand-over is not found: without them the pose
// cannot be put on safely.
Found Discover(const cameraunlock::memory::pe::Image& image);

}  // namespace uht::titanium::found
