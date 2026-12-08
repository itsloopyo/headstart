// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "image.h"

// What the backend needs from a Naughty Dog engine exe, read from its own code
// at load, with no per-build addresses.
//
// The engine draws each frame from a copy of the render camera that the job
// preparing the render frame takes: the job copies screen 0's render camera
// into a new one and keeps it in the frame's parameters, and everything the
// render does (the cull among it) reads that copy, while the game goes on
// reading the global one. The job is found by the name its assert gives
// ("void __cdecl PrepareRenderFrameJob(class FrameParams *)"); the copy is the
// call whose result it stores into the frame's parameters, at an offset eight
// bytes short of where it stores screen 1's copy. The render camera's own
// matrix update reads that offset (the frame's camera's position is the
// default origin of camera-relative rendering), which finds it, and its first
// lines give the camera's layout: the origin it stores, the position it reads,
// the three axis rows it reads below the position, and the projection it hands
// the projection's builder.
namespace uht::nd::found {

// The render camera's layout, as offsets into it.
struct Layout {
    std::uint32_t origin = 0;      // the origin camera-relative rendering is measured from (four floats)
    std::uint32_t left = 0;        // the three axis rows, then the position, four floats each
    std::uint32_t up = 0;
    std::uint32_t dir = 0;
    std::uint32_t position = 0;
    std::uint32_t projection = 0;  // the projection matrix, rows of four floats
};

// The player's camera manager and the camera on top of its stack, as
// CameraManager::IsAnimated reads them: manager + stack is the stack's list
// head, head + first its first node, which names the camera's process by a
// pointer (node + handle, then + process) and an id (node + handleId) that the
// process holds at + processId while the handle is live; the process's type is
// at + type, and isA(type, name hash) says whether it is or derives from the
// class whose name hashes to it. IsAnimated walks it holding the manager's
// lock, at manager + lockAt, taken and given back by lock and unlock, each
// handed (lock, file, line, function) for the engine's lock tracking.
struct CameraStack {
    std::uint32_t getManager = 0;  // CameraManager::GetPtr: the player's manager, or null
    std::uint32_t isA = 0;         // (type, 64-bit FNV-1a of a class name) -> bool
    std::uint32_t stack = 0, first = 0, handle = 0, handleId = 0, process = 0, processId = 0, type = 0;
    std::uint32_t lock = 0, unlock = 0, lockAt = 0;
    std::uint32_t lockFile = 0, lockLine = 0, lockFunction = 0;  // the strings' RVAs, and the line
};

// The game's clock, as PostRenderCameraFinalized reads it: component(index, 0)
// + delta is the frame's game time step.
struct Clock {
    std::uint32_t cameraFinalized = 0;  // PostRenderCameraFinalized(job data), once a frame after the camera is final
    std::uint32_t getComponent = 0;     // EngineComponents' getter: (index, 0) -> component
    std::uint32_t index = 0;
    std::uint32_t delta = 0;
};

// Where the HUD draws the reticle. The game keeps the reticle's place as offsets from the middle of a 1920 x 1080
// screen; one function sums them and scales the sum onto the HUD's canvas, (centre + offsets) * scale, and is the
// only reader of the "Disable Reticle Sway" debug switch that scales by a constant alone. The shot is aimed through
// the same sum taken onto the screen by another of its readers. Its callers in functions the read-only data points
// at are the HUD's reticle widgets placing themselves (in 1.6.10721.0105, ten functions of the Hud2 reticle classes'
// tables of virtual functions); the four it has besides are called directly, one of them near
// PlayerThrowObjectController::UpdateAutoTarget, and are left alone.
struct Reticle {
    std::uint32_t canvas = 0;  // (reticle's place, float out[2]) -> out
    float centreX = 0, centreY = 0, scale = 0;
    std::uint32_t swaySwitch = 0;           // the "Disable Reticle Sway" switch, which both places read
    std::vector<std::uint32_t> hudReturns;  // where the HUD's calls to it return to
    // The ray through the reticle, (reticle's place, out) -> out: it copies the render camera onto its stack,
    // unprojects the reticle's place on the screen through it and keeps the ray's start, the camera's position, at
    // out + shotOrigin and its direction at out + shotDirection. Eight functions call it in 1.6.10721.0105. Another
    // caller of the place on the screen copies the camera the same way and keeps the direction alone, which no origin
    // moves. 0 when it was not found, and `shotRayMissing` says why.
    std::uint32_t shotRay = 0;
    std::uint32_t shotOrigin = 0, shotDirection = 0;
    std::string shotRayMissing;
    // Each of the reticle widgets hands its place on the canvas, taken onto its layout's units, to its layout's
    // set-position function, `place`, in the first call after the place that loads rcx from the widget; the layout
    // is at widget + layoutAt, and the calls return to placeReturns. A widget is drawn through an offscreen layer
    // while its byte at + layerFlag holds layerBit, as the search for the nearest layered widget in the function the
    // exe names "Gui2::Widget::GetClipPrimitives" (its own string) tests. ReticleCircle is one: moved off its place,
    // its box shows a black shape that is not the reticle. `place` is 0 when this was not found, and `layerMissing` says why.
    std::uint32_t place = 0;
    std::vector<std::uint32_t> placeReturns;
    std::uint32_t layoutAt = 0;
    std::uint32_t layerFlag = 0;
    std::uint8_t layerBit = 0;
    std::string layerMissing;
};

// The engine's collision cast job, run start to finish on one probe as CharacterWallHandIK::FreeSpaceCheck runs it:
// clear `bytes` of it, construct it, set its table of virtual functions, open it for probes and hits, write each
// probe's start (its w the sphere's radius, 0 for a ray) and end and its filter, kick it and wait for it; it ran when
// its flags hold `done`, and then each probe's hit count and first hit's fraction of the way from start to end are
// read; close gives its memory back. The filter is the one the
// third-person camera's aim probe is cast with, made by that probe's settings function (CameraControlStrafe::
// KickAimTargetPointJob's call that builds a filter), whose result holds three floats, how far ahead of the eye the
// probe starts, its length and its radius, all metres, and the filter at + settingsFilter, which filterDone ends.
struct Cast {
    std::uint32_t bytes = 0;
    std::uint32_t construct = 0;    // (job)
    std::uint32_t vtable = 0;
    std::uint32_t open = 0;         // (job, probes, hits per probe, flags, client, 0, 0)
    std::uint32_t kick = 0;         // (job, file, line, function, 0)
    std::uint32_t wait = 0;         // (job)
    std::uint32_t close = 0;        // (job)
    std::uint32_t filterDone = 0;   // (filter)
    std::uint32_t settings = 0;     // (out, player or null) -> out
    std::uint32_t settingsFilter = 0;
    std::vector<std::uint32_t> settingsFloats;  // start, length, radius
    std::uint32_t openFlags = 0, client = 0;  // what the camera's aim probe opens its job with
    std::uint32_t flags = 0, done = 0, probeCount = 0;
    std::uint32_t probes = 0, filters = 0, hitCounts = 0, hits = 0, hitBytes = 0, hitT = 0;
    std::uint32_t probeBytes = 0, filterBytes = 0;
    std::uint32_t filtersEnd = 0;  // where the job keeps the end of its probes' filters
};

struct Found {
    std::uint32_t prepareJob = 0;      // the job that prepares the render frame
    std::uint32_t copyCall = 0;        // its call to the render camera's copy for screen 0
    std::uint32_t copy = 0;            // the render camera's copy: (destination, source) -> destination
    std::uint32_t frameCamera = 0;     // where the frame's parameters keep the copy
    std::uint32_t updateMatrices = 0;  // the render camera's matrix update: (camera, origin or null)
    std::uint32_t globalPosition = 0;  // screen 0's global render camera's position
    Layout layout;
    CameraStack cameras;
    Clock clock;
    std::uint32_t cameraBytes = 0;     // past every field the copy reads or writes
    // The getter of the render camera the last frame was drawn from, and where it returns to in the job, which
    // copies that camera into the frame's last-frame matrices and checks it against this frame's for a still camera.
    std::uint32_t previousCamera = 0;
    std::vector<std::uint32_t> previousCameraReturns;
    Reticle reticle;
    Cast cast;
    // () -> the player, or null: the getter the script function player-ik-look-at calls before it reaches into the
    // player, which the aim probe's settings are built for.
    std::uint32_t player = 0;
    // The player's look-at IK, as player-ik-look-at reaches it: the controller at player + controller, and its
    // request, (controller, priority, chain, const float target[4], seconds, rate, mode), at its table + request.
    // `glance` is what the controller's own idle glance asks with; when it was not found, `glanceMissing` says why.
    struct LookAt {
        std::uint32_t controller = 0, request = 0;
        struct Ask {
            std::uint32_t priority = 0, chain = 0;
            std::uint8_t mode = 0;
            float rate = 0;
        };
        std::optional<Ask> glance;
        std::string glanceMissing;
    } lookAt;
    // The table of flashlights (count slots of slotBytes from table): each light's direction at + direction, and the
    // bit the script's override sets at + flags. A slot names its flashlight by a handle at + handle; the player's
    // flashlight is always slot playerSlot. The job that prepares a frame copies the whole table into memory it keeps
    // in the frame's parameters at + frameCopy, and kicks the job that gathers the frame's lights from that copy,
    // collector, with the frame's parameters as its first argument.
    // The collector draws a slot while its state byte, masked with drawnMask, reads drawn; when that test was not
    // found, `drawnMissing` says why.
    struct Flashlights {
        std::uint32_t table = 0, slotBytes = 0, count = 0, flags = 0, direction = 0, frameCopy = 0, collector = 0;
        std::uint32_t handle = 0, playerSlot = 0;
        struct Drawn {
            std::uint8_t mask = 0, value = 0;
        };
        std::optional<Drawn> drawn;
        std::string drawnMissing;
    } flashlights;
    // An object's joints: animOf(object) returns its animation data (the field at + anim), indexOf(object, name
    // hash) a joint's index (negative for none), and locatorOf(animation data + cache, index) that joint's locator
    // in the world, its position (four floats) then its turn as a quaternion.
    struct Joints {
        std::uint32_t animOf = 0, anim = 0, indexOf = 0, cache = 0, locatorOf = 0;
    } joints;
    // The move controller's step that settles which way the player faces as she moves: (controller, a, float, const
    // float facing[4] or null), nothing on the stack. It faces her along the facing it is handed when it is handed
    // one, and otherwise works one out itself.
    std::uint32_t moveFacing = 0;
};

// FNV-1a, 64-bit: the engine's hash of a name.
std::uint64_t NameHash(const char* name);

// Throws, saying which step failed and why, when anything is missing or ambiguous.
Found Discover(const Image& image);

std::string Hex(std::uint64_t v);

}  // namespace uht::nd::found
