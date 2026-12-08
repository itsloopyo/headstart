// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "code.h"

// What the backend needs from CD Projekt's Aurora engine (The Witcher:
// Enhanced Edition's witcher.exe, 32-bit), found in the game's own code when
// it starts. The exe has no RTTI for its own classes, but it registers its
// classes with Lua through tolua++: each method is a name pushed beside a
// wrapper, and each wrapper calls the C++ method through the object's vtable.
// So the camera's virtual slots come from the wrappers registered under
// "CAurCamera", the camera's vtable is the one whose slots have the shapes
// those methods must have, and its fields are read out of the slots' code.
// No address or offset is fixed.
namespace uht::aurora::found {

namespace code = ::uht::lionhead::code;

// A tolua++ module's registrations: method name to the wrapper Lua calls.
using Module = std::map<std::string, std::uintptr_t>;

// A function the backend wraps, and how many dwords of arguments it takes
// off the stack (it is a member: `this` comes in ecx).
struct Member {
    std::uintptr_t at = 0;
    int args = 0;
};

// The engine's camera. It keeps a position and an orientation, and builds the
// projection from its FOV, aspect and planes and the view from the position
// and orientation every time it draws.
struct Camera {
    std::uintptr_t vtable = 0;
    // The units and conventions after each field are Odyssey's, taken over
    // and not yet seen in this game.
    std::int32_t position = 0;     // three floats, metres, Z up
    std::int32_t orientation = 0;  // a quaternion kept as w, x, y, z
    std::int32_t fov = 0;          // vertical, degrees
    std::int32_t aspect = 0;       // width over height
    std::int32_t nearPlane = 0;    // metres
    std::int32_t scene = 0;        // the scene the camera is in
    // The function that turns a position and an orientation into the view
    // matrix (cdecl(position*, orientation*)).
    std::uintptr_t viewFromPose = 0;
    // The camera's virtual members that build the view from its pose and
    // draw: each is posed for its duration.
    std::vector<Member> draws;
    // What the HUD and the mouse read the camera through, the virtual
    // members Lua's MapToScreen, MapFromScreen (two), MouseDir and HitCheck
    // call: each reads the camera's pose.
    std::vector<Member> reads;
    // The scene's hit check, the virtual member (this vtable offset) the
    // camera's HitCheck sends its ray through: thiscall(start x, y, z, end x,
    // y, z, float* impact, CHitInfo* query), the hit status back. With no
    // query record of its own the scene uses its default one.
    std::int32_t sceneHitCheck = 0;
    // The hit statuses for nothing met and the level's geometry met, the Lua
    // constants HITSTATUS_NOHIT and HITSTATUS_STATICGEOMETRY; any other is
    // an object. When they are not found hitWhy says why, and the lean is
    // not kept out of walls.
    int hitNone = 0, hitGeometry = 0;
    std::string hitWhy;
};

// A chain of fields: every offset but the last is a pointer followed, the
// last is where the value is.
using Path = std::vector<std::int32_t>;

// The client the game runs and what it says about play, as the Lua
// wrappers of CClientExoApp, CGuiInGame and CNWCModule read it.
struct Client {
    // The global holding the app manager, and where in it the client app is.
    std::uintptr_t manager = 0;
    std::int32_t app = 0;
    Path module;       // from the app: the module being played, 0 in the main menu
    Path pause;        // from the app: the pause flags byte, 0 while the game runs
    Path gui;          // from the app: the in-game GUI
    Path fullScreen;   // from the GUI: a byte, nonzero while a full screen panel is up
    Path deathMenu;    // from the GUI: nonzero while the death menu is up
    std::int32_t moduleCamera = 0;  // in the module: the camera the game is played through
    std::int32_t cutscene = 0;      // in the module: the cut scene type, an int (CST_*)
    // The cut scene types CST_NONE and CST_STANDARD, as the game registers
    // them with Lua. The others are CST_DIALOG_*, the conversations.
    int cutsceneNone = 0, cutsceneStandard = 0;
};

// The player's model, as Lua's GetPlayerCreature, CNWCObject's GetModel and
// CAurObject's GetPartPosition reach it.
struct Player {
    // CClientExoApp's GetPlayerCreature: thiscall(app), the creature back.
    std::uintptr_t creature = 0;
    // The creature's vtable offset of GetModel: thiscall(int index, bool),
    // the model (a CAurObject) back.
    std::int32_t model = 0;
    // The index of the creature's own body model, the Lua constant
    // NWCANIMBASE_CREATURE_BODY (0, what Lua's GetModel asks with no index,
    // gave none in the game).
    int body = 0;
    // The model's vtable offset of GetPartPosition: thiscall(const char*
    // part, float* position, float* orientation), nonzero when the model has
    // the part. The position is in the world: the game's own dialogue camera
    // aims at heads with it.
    std::int32_t partPosition = 0;
    // The model's vtable offset of SetPartScale: thiscall(const char* part,
    // float scale), an int back (Lua's SetPartScale hands it on as a number).
    // 0 is read as the part not scaled; only nonzero was seen in a run. A
    // part's scale carries to the parts under it. 0 when it was not found,
    // with `partScaleWhy` saying why: first person still draws, with nothing
    // hidden.
    std::int32_t partScale = 0;
    std::string partScaleWhy;
    // The model's vtable offsets of GetOrientation: thiscall(Quaternion* out),
    // out back; and SetOrientation: thiscall(Quaternion* out, Quaternion),
    // the quaternion passed by value, w x y z as the camera keeps one. 0 when
    // either was not found, with `orientationWhy` saying why.
    std::int32_t getOrientation = 0, setOrientation = 0;
    std::string orientationWhy;
};

// The camera mode the player picks with the game's camera keys, and how the
// game switches it.
struct CameraMode {
    // The int the game keeps the mode in, as it registers it with the console
    // under "g_cAuroraSettings.m_nCameraMode".
    std::uintptr_t setting = 0;
    // What Lua's SwitchCameraMode calls on CClientExoApp: thiscall(app, int
    // mode), a thunk that hands the call on to the client the app holds. It
    // stores the mode in `setting` and sets the module camera's follow
    // behaviour up for it.
    std::uintptr_t switchMode = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

struct Found {
    Camera camera;
    Client client;
    Part<Player> player;
    Part<CameraMode> cameraMode;
};

// The registrations of the tolua++ module `name` whose block registers `anchor`.
// Throws when there is none, or the block cannot be read.
Module Registrations(const code::Code& c, const std::string& name, const std::string& anchor);

// The vtable offset a wrapper calls its method through, the first
// `mov r, [r + offset]; call r` in it. Throws when there is none.
std::int32_t SlotOf(const code::Code& c, std::uintptr_t wrapper, const std::string& what);

// The dwords the thiscall or stdcall function at `fn` pops off the stack, read
// off the first return reached from its start (in address order, through
// unconditional jumps); -1 when none is reached before padding or an
// instruction that does not decode.
int PopsOf(std::uintptr_t fn);

// The whole number tolua++ registers as the Lua constant `name`. Each
// registration calls the same function, which `registrar` keeps once set.
// Throws when it is not registered once, or is not a whole number.
int LuaInt(const code::Code& c, const std::string& name, std::uintptr_t& registrar);

// Throws when the camera is not found: without it nothing can be posed.
Found Discover(const code::Code& c);

}  // namespace uht::aurora::found
