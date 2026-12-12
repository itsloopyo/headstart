// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>

#include "head_look.h"
#include "scan.h"

// Where L.A. Noire keeps what the backend reads and writes, read off the
// game's own code in LANoire.exe at load: the functions, the globals, and the
// field offsets out of the instructions that use them. Nothing here hooks or
// writes; each Find throws std::runtime_error naming what it looked for when
// the code is not as it was, and the part that needs it is turned off.
namespace uht::bondi::layout {

constexpr char kOnFootClass[] = ".?AVUnconstrainedMovementSystem@@";
constexpr char kHeadLookAtNodeClass[] = ".?AVHeadLookAtNode@TB@@";

// The camera the frame is drawn from, read off SetCamera and the three calls
// it makes: the copy of a Camera, the view rebuild and the projection rebuild.
struct Camera {
    std::uint8_t* setCamera = nullptr;
    std::uint8_t* renderFrame = nullptr;
    std::uintptr_t cameraManager = 0;
    std::uintptr_t engineCameraManager = 0;
    // The bytes of a Camera SetCamera reads, rounded up to the 16 the struct is aligned to.
    std::size_t size = 0;
    std::size_t view = 0, projection = 0, world = 0;
    std::size_t fov = 0, aspect = 0, nearPlane = 0, farPlane = 0, proj11 = 0;
    // The CameraManager's camera stack end; the mode on top is the pointer before it.
    std::size_t stackEnd = 0;
};
// The most of a Camera the backend copies; a game whose Camera is bigger is refused.
constexpr std::size_t kCameraCapacity = 0x200;
Camera FindCamera(const scan::Image& image);

// The player's body, head, controls and the camera's swing, for first person.
struct FirstPerson {
    scan::Actors actors;
    // The actor's attach point at its eyes, and the animation group that strafes.
    int attachEye = 0, strafeGroup = 0;
    // The actor flags' bit that draws the hat.
    std::uint8_t hatDrawn = 0;
    void* attach = nullptr;
    std::uint32_t holder = 0, rows = 0, renderRows = 0, flags = 0, drawable = 0;
    std::uint32_t headParts = 0, headShown = 0, faceShown = 0, data = 0, headPart = 0;
    std::uint32_t partComponent = 0, overrideComponent = 0;
    std::uint32_t holderFirst = 0, holderEnd = 0, holderVisible = 0, holderExtra = 0, holderExtraSlot = 0;
    std::uint32_t forced = 0, groups = 0, current = 0, strafeMap = 0;
    std::uint8_t** handles = nullptr;
    // The handle table's entries, and in each the reference count and the object.
    std::uint32_t tableEntries = 0, entryStride = 0, entryCount = 0, entryObject = 0;
    std::uint32_t groupMovement = 0, groupParent = 0;
    void* reselect = nullptr;
    std::uint8_t* draw = nullptr;
    std::uint32_t shadowPass = 0;
    std::uint8_t* chooseMap = nullptr;
    std::uint8_t* pullAround = nullptr;
    std::uint8_t*** cameraManager = nullptr;
    std::uint32_t follow = 0, direction = 0, followSource = 0, followRan = 0;
    std::uint32_t movementSystem = 0, turning = 0, moveFlags = 0, idleFacing = 0;
};
FirstPerson FindFirstPerson(const scan::Image& image);

// TB::HeadLookAtNode: where the actor keeps it, its update, its fields and
// the states its update switches on.
struct Head {
    scan::Actors actors;
    std::uint32_t nodeAt = 0;
    std::uint8_t* update = nullptr;
    std::uint32_t target = 0, strength = 0, state = 0;
    head::NodeStates states;
};
Head FindHead(const scan::Image& image);

// The camera's sphere cast and the result its camera caller hands it.
struct Sweep {
    std::uint8_t* cast = nullptr;
    int filter = 0, flag = 0;
    std::uint32_t contact = 0, hit = 0;
    // Fields the game's caller sets to -1 before every cast; every other byte it sets is 0.
    std::uint32_t unset[2] = {};
    // The last byte the game's callers set or read, plus one.
    std::uint32_t extent = 0;
};
// The result buffer the backend hands the cast; a result reaching past it is refused.
constexpr std::size_t kSweepResultCapacity = 0x80;
Sweep FindSweep(const scan::Image& image);

// TorchSystem's aim and the state its update switches on.
struct Torch {
    scan::Actors actors;
    std::uint32_t rows = 0;
    std::uint8_t* aim = nullptr;
    // The system's actor, its constraint (no aim without one) and the actor's
    // aim target (likewise).
    std::uint32_t actor = 0, constraint = 0, actorAimed = 0;
    std::uint32_t state = 0;
    int lit = 0;
};
Torch FindTorch(const scan::Image& image);

// The frame clock: the delta the game steps by, the tick length it calls, the
// main loop's call of it and the pacing gate.
struct Clock {
    std::uint8_t* delta = nullptr;
    std::uint8_t* tick = nullptr;
    std::uint8_t* loopCall = nullptr;
    std::uint8_t* gate = nullptr;
    std::uintptr_t deviceGlobal = 0;
    // The graphics device's refresh rate, which every frame delta divides by.
    std::uint32_t deviceRate = 0;
    std::uint32_t appTicks = 0;
};
Clock FindClock(const scan::Image& image);

// The aiming reticle's draw (ESI = the reticle, no stack arguments): the UI
// global, the UI's get-size virtual (a byte offset into its vtable) and the
// reticle's sway, which the draw scales and adds to the screen's centre.
struct Reticle {
    std::uint8_t* draw = nullptr;
    void** ui = nullptr;
    std::uint32_t getSize = 0;
    std::uint32_t swayX = 0, swayY = 0, swayScale = 0;
};
Reticle FindReticle(const scan::Image& image);

constexpr char kTextSettingClass[] = ".?AV?$Setting@VAString@@@@";

// The game's resolution setting, the options it lists, and the calls its
// options page makes to change it.
struct Resolution {
    // The settings object's global, and the list of settings in it.
    std::uintptr_t settings = 0;
    std::uint32_t registry = 0;
    // __thiscall(list, name), and the setting's name.
    void* find = nullptr;
    const char* name = nullptr;
    // The setting's value, whether the command line stands over it, and its
    // options' begin and end.
    std::uint32_t value = 0, overridden = 0, options = 0, optionsEnd = 0;
    // The virtual that sets the value waiting to be applied (a byte offset).
    std::uint32_t setPending = 0;
    // __stdcall(setting, value) adds an option; __cdecl(begin, end) sorts them.
    void* add = nullptr;
    void* sort = nullptr;
    // Applies every waiting value. EDI = the settings object.
    void* commit = nullptr;
    // The DXGI_MODE_DESCs the game read: the array's global and its count's.
    std::uintptr_t modes = 0, modeCount = 0;
};
Resolution FindResolution(const scan::Image& image);

}  // namespace uht::bondi::layout
