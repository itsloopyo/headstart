// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include <cameraunlock/memory/pe_image.h>

// What the backend needs from the Odyssey engine (Star Wars: Knights of the
// Old Republic's swkotor.exe), found in the game's own code: the exe has no
// RTTI, so everything is reached from what it imports by name (GLU32's
// gluPerspective, OPENGL32's glMultMatrixf) and the error strings it carries,
// then through the calling and field shapes of the code around them. No
// address or field offset is fixed: they are read from the image, through
// the instruction shapes and vtable slots each finder names.
namespace uht::odyssey::found {

// The engine's camera: one draws each scene (the area, and the 3D models some
// menus show), with its pose kept as a position and an orientation and the
// projection rebuilt from these fields every time it draws.
struct Camera {
    // The camera's draw, a virtual: thiscall(camera). It sets the projection
    // from the FOV and planes, builds the view from the position and the
    // orientation, makes the cull's frustum from the same two, then draws the
    // scene. Posed for its duration, the camera draws and culls from the head.
    std::uint32_t draw = 0;
    std::uint32_t position = 0;     // three floats, metres, Z up
    std::uint32_t orientation = 0;  // a quaternion kept as w, x, y, z
    std::uint32_t fov = 0;          // vertical, degrees
    std::uint32_t nearPlane = 0;    // metres
    // The scene the camera draws (`mov eax, [esi + scene]; test eax, eax` at
    // the draw's start: a camera with none draws nothing).
    std::uint32_t scene = 0;
    // The camera's own viewport size, two ints; both 0 and the draw takes its
    // aspect from the GL viewport it finds set.
    std::uint32_t viewportWidth = 0, viewportHeight = 0;
    // What the HUD and the mouse read the camera through, virtuals of the
    // same class: the projection of a world point to the screen (thiscall,
    // five dwords: the output, the point and a flag), the turn of a screen
    // point into a world direction (three dwords) and the pick of what lies
    // under a screen point (four dwords). The target reticle is placed through the
    // first; clicks go through the last, which calls the second.
    std::uint32_t project = 0, unproject = 0, pick = 0;
    // The byte offset in the scene's vtable of its segment query:
    // thiscall(scene, start, end, three floats each, then the hit point's out
    // and the result's), 0 for nothing, 1 for a model, 2 for the area's geometry.
    std::uint32_t ray = 0;
};

// CExoInput's input classes, by the names keymap.2da's columns give them.
// The game reads each column by name and sets the bit of its class in a
// mask (`push "ICPC"; ...; or [esi + mask], 1`), so a class is the bit its
// name sets.
struct InputClasses {
    int pc = -1, miniGame = -1, gui = -1, dialog = -1, freeLook = -1, movie = -1;
};

// The client the game runs: the app's manager is a global, its client a
// member, the client's working part a member of that, and in it the input
// class the client asks the input layer for each frame.
struct Client {
    std::uint32_t manager = 0;  // RVA of the global holding the app manager
    std::uint32_t client = 0;   // offset of the client in the manager
    std::uint32_t internal = 0; // offset of the client's working part in the client
    std::uint32_t inputClass = 0;
    InputClasses classes;
};

// The game's own free look, which puts the camera at a node of the
// creature's model ("FreeLookHook", a dummy at the eyes the free look mode
// asks the model for): a camera mode keeps the model it follows and the
// camera it drives, and the model answers where a named node is in the world.
struct Look {
    std::uint32_t modelInMode = 0;   // offset of the followed model in a camera mode
    std::uint32_t cameraInMode = 0;  // offset of the driven camera's second interface in a camera mode
    // The model's node lookup: thiscall(model, name, float position[3],
    // float orientation[4]) at this vtable offset, nonzero when it has the node.
    std::uint32_t node = 0;
    // Offset in the camera of the camera mode driving it: the camera's
    // second interface keeps it, set through a camera virtual (`add ecx, 4;
    // jmp` a setter storing it).
    std::uint32_t modeInCamera = 0;
};

// The head look-at a creature turns its head with, in play and in conversations:
// a virtual of the model (thiscall(model, target model, target node name,
// own bone name, arc across, arc up and down in degrees, a rate, the longest
// reach), building a controller kept in the model), and the virtual after it,
// which stops that controller. The controller asks its target node for the
// point to look at through the node's virtual `nodeWorld`
// (thiscall(node, float position[3], float orientation[4]), both in and out).
struct Head {
    // The most vtable slots the backend's own target node fills.
    static constexpr std::uint32_t kMostNodeSlots = 16;
    std::uint32_t lookAt = 0;              // byte offset in the model's vtable; the stop is the slot after
    std::uint32_t builder = 0;             // RVA of the look-at the model's vtable must hold there
    std::uint32_t controllerInModel = 0;   // offset of the controller in the model
    std::uint32_t controllerVtable = 0;    // RVA of the vtable the look-at gives the controller it builds
    std::uint32_t stoppedInController = 0; // offset of the byte the controller's stop sets
    std::uint32_t targetInController = 0;  // offset of the target node in the controller
    std::uint32_t nodeWorld = 0;           // byte offset of the node's world-point virtual
    std::uint32_t children = 0;            // offset of the model's attached models (a creature's head hangs off its body)
    std::uint32_t childCount = 0;          // offset of their count
};

// The game's numbers for the kinds of object a lean is kept out of, and the
// item a creature holds. The script command GetObjectType turns the game's
// number into the OBJECT_TYPE_* value nwscript.nss declares, by a jump table
// switch over the number whose cases each load the value; in Steam build 4143502 item 6, placeable 9 and
// door 10 (read off the switch at +0x13C66F).
struct ObjectTypes {
    int item = -1, placeable = -1, door = -1;
};
// The OBJECT_TYPE_* values nwscript.nss declares.
struct ScriptObjectTypes {
    int creature = 0, item = 0, door = 0, placeable = 0;
};

// The scene's objects, for what its segment query misses (it did not meet a
// closed door in rig run k6): the scene's list of models, the model's virtual answering the object type of
// what owns it, and each model's place, turn (w x y z) and its own box in
// its frame, min and max, three floats each.
struct Solids {
    std::uint32_t models = 0, count = 0;       // in the scene
    std::uint32_t ownerType = 0;               // byte offset in the model's vtable
    std::uint32_t position = 0, orientation = 0;
    std::uint32_t boxMin = 0, boxMax = 0;
    ObjectTypes types;
};

// The keys and the mouse as the game reads them, for first person's shooter
// controls. Every keymap action's value (-1 to 1 for a pair of keys) is read
// through one getter, thiscall(keymap, action, 0) with the float in st0; the
// camera's turn reads CameraRotateLeft/Right (A and D) through it, the move
// reads ActionUp/Down (W and S) and ActionLeft/Right (Z and C). The camera
// turns with the mouse's sideways movement while the right button's switch,
// XOR the options' Mouse Look bit, is on.
struct Controls {
    // The actions keymap.2da numbers ActionLeft/Right and CameraRotateLeft/Right.
    std::uint32_t moveSideways = 0, cameraRotate = 0;
    std::uint32_t keymapValue = 0;   // RVA of the getter
    std::uint32_t mouseLookHeld = 0; // RVA of the int the right button sets and clears
    // The options: [[[manager] + client] + optionsInClient] + optionsInGame,
    // whose byte at `mouseLookByte` holds the Mouse Look bit `mouseLookBit`.
    std::uint32_t optionsInClient = 0, optionsInGame = 0;
    std::uint32_t mouseLookByte = 0;
    std::uint8_t mouseLookBit = 0;
    // RVAs of the camera's updates for camera options 0 and 2, which turn the
    // camera after the player (2's takes one argument). Option 1's leaves the
    // turn to the player.
    std::uint32_t followUpdate = 0, followUpdateWithArg = 0;
    // RVA of the camera mode's pitch turn, thiscall(mode, float turn),
    // which the camera's update calls once a frame with the mouse's vertical
    // movement as the game reads it (the input's counts over 100, held to -1..1,
    // up positive) times the Mouse Sensitivity option's 10 to 55 (taken as
    // degrees, view.cpp MousePitch), signed by a global, 1 in Steam build
    // 4143502's image (FindMousePitch).
    std::uint32_t mousePitch = 0;
};

// A model's parts: what each of its MDL nodes draws through, a tree from the
// model's root part. A part keeps its MDL node, whose first u16 is the node's
// type flags as the MDL file stores them, and its child parts as an array and
// a count. The render queues call a part's draw through its vtable, after the
// setup slot before it; the shadow pass goes through another slot.
struct Parts {
    std::uint32_t root = 0;      // offset of the root part in a model
    std::uint32_t node = 0;      // offset of the MDL node in a part
    std::uint32_t children = 0;  // offset of the child parts in a part
    std::uint32_t childCount = 0;
    std::uint32_t draw = 0;      // byte offset of the draw in a part's vtable: thiscall(part, one dword)
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

struct Found {
    Camera camera;
    Client client;
    Part<Look> look;
    Part<Head> head;
    Part<Solids> solids;
    Part<Controls> controls;
    Part<Parts> parts;
};

// Throws when the camera or the client is not found: without either the pose
// cannot be put on safely.
Found Discover(const cameraunlock::memory::pe::Image& image, const std::filesystem::path& gameDir);
// The head look-at alone, as Discover finds it; throws with what is missing.
Head FindHead(const cameraunlock::memory::pe::Image& image);
// The object types alone, as Discover finds them; throws with what is missing.
ObjectTypes FindObjectTypes(const cameraunlock::memory::pe::Image& image, const ScriptObjectTypes& script);
// nwscript.nss's OBJECT_TYPE_* values, from the game in `gameDir`.
ScriptObjectTypes ReadScriptObjectTypes(const std::filesystem::path& gameDir);
// The scene's objects alone, as Discover finds them; throws with what is missing.
Solids FindSolids(const cameraunlock::memory::pe::Image& image, const ObjectTypes& types);
Controls FindControls(const cameraunlock::memory::pe::Image& image, const Client& client, const std::filesystem::path& gameDir);
// The camera mode's pitch turn alone, as FindControls finds it; throws with what is missing.
std::uint32_t FindMousePitch(const cameraunlock::memory::pe::Image& image);
// A model's parts alone, as Discover finds them; throws with what is missing.
Parts FindParts(const cameraunlock::memory::pe::Image& image);
// The input classes alone, as FindClient finds them; throws with what is missing.
InputClasses FindInputClasses(const cameraunlock::memory::pe::Image& image);

}  // namespace uht::odyssey::found
