// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/memory/msvc_rtti.h>

// What the backend needs from REDengine 3, found in the game's own code: the
// classes by their RTTI, the script natives by the names their class builders
// register them under, and fields by the code that reads them. Nothing is a
// fixed address or offset; all of it is RVAs and offsets read from the image,
// so the game and the offline scan (tools/red3_scan.cpp) find the same.
namespace uht::red3::found {

// A script native: void(context, stack frame*, result*). `adjust` is
// what the builder's member pointer adds to the object before the call.
struct Native {
    std::uint32_t rva = 0;
    std::int32_t adjust = 0;
};

// The render camera: the position Vector at +0, then these.
struct Camera {
    std::uint32_t rotation = 0;  // EulerAngles: roll, pitch, yaw, degrees
    std::uint32_t fov = 0;       // vertical, degrees
    std::uint32_t aspect = 0;
    std::uint32_t nearPlane = 0;
    // The last frame's data: a valid byte at its +0, the frame time (a float,
    // LastFrame), then the previous view the motion blur and the reprojection
    // work from.
    std::uint32_t lastFrame = 0;
};

struct View {
    // The game's IViewportHook camera calculation, CR4Game's, which
    // the backend hooks: (IViewportHook* this, IViewport*, render camera&).
    std::uint32_t calc = 0;
    // Where IViewportHook sits in the game object.
    std::uint32_t hookInGame = 0;
    // The render camera's copy assignment, which rebuilds its matrices.
    std::uint32_t copy = 0;
    Camera camera;
    // From the hook's this: the free camera flag (a byte) and the active world's handle.
    std::uint32_t freeCamera = 0, activeWorld = 0;
    // The CCameraDirector in the world.
    std::uint32_t director = 0;
    // What the director fills a camera's last frame data with:
    // (data*, float frame time, const render camera* last frame's camera).
    std::uint32_t lastFrameSet = 0;
    // Where a THandle's block keeps its object, as the calculation reads the
    // active world through its handle.
    std::uint32_t handleObject = 0;
};

struct Gates {
    // In the game object: the pause count (an int, CGame.IsPaused) and the
    // non-gameplay scene flag (a byte, CGame.IsCurrentlyPlayingNonGameplayScene).
    std::uint32_t paused = 0, nonGameplayScene = 0;
    // CGame.IsBlackscreen, called.
    Native blackscreen;
    // In the director (CCameraDirector.GetTopmostCameraObject): its camera
    // stack's entries and their count. The topmost is the last; each entry
    // keeps the camera's handle block at +8.
    std::uint32_t stack = 0, stackCount = 0;
    // CCustomCamera's vtable: the camera the game plays from, on foot, on
    // horseback and in a boat. No class derives from it.
    std::uint32_t customCamera = 0;
};

struct Player {
    // CCommonGame.player, a handle in the game object.
    std::uint32_t handle = 0;
    // CActor.GetAliveFlag's byte in the actor.
    std::uint32_t alive = 0;
    // IScriptable.GetCurrentStateName, called.
    Native stateName;
    // The names pool's getter and CName's constructor from text.
    std::uint32_t namesPool = 0, nameCreate = 0;
};

struct Head {
    // CActor.GetHeadBoneIndex, called.
    Native headBone;
    // The entity's virtual GetBoneWorldMatrix(bone, Matrix&), the slot
    // CEntity.GetBoneWorldMatrixByIndex calls: its offset in the vtable.
    std::uint32_t boneMatrixSlot = 0;
};

struct Trace {
    // CWorld.StaticTrace's physics world in the world, and the offset in its
    // vtable of the static trace it calls.
    std::uint32_t physics = 0, slot = 0;
    // The collision group table: the global that points at it, where its
    // CNames and their count sit in it, and the two CName globals the native
    // takes as its groups when the script names none.
    std::uint32_t groups = 0, groupNames = 0, groupCount = 0;
    std::uint32_t defaultGroup[2] = {};
    // The result the native hands the trace, as it sets it up: its size, the
    // RVA of the 32 bytes it starts with, the qword it sets to -1 (the rest is
    // zero), and where the trace leaves the hit's position and normal.
    std::uint32_t resultSize = 0, resultStart = 0, resultUnset = 0, hitPosition = 0, hitNormal = 0;
};
// The most the backend sets up for a trace result.
constexpr std::uint32_t kMostTraceResult = 0x100;

// The script VM as far as the backend passes a native its parameters: a
// native reads each one by running the handler of the code byte at the
// frame's code pointer, looked up in a table of 256.
struct Script {
    // The handlers' table, in the image's data; the game fills it as it starts.
    std::uint32_t opcodes = 0;
    // The handler of a name constant: it copies the four bytes after the code
    // byte to the parameter, which passes a float, a name or a movement
    // adjustment ticket alike.
    std::uint32_t copyFour = 0;
};

// What holds the player's body on the first-person view (body.h).
struct Body {
    Script script;
    // CActor.GetMovingAgentComponent's pointer in the actor; in that component
    // its CMovementAdjustor (GetMovementAdjustor), the speed scripts ask of it
    // (SetGameplayRelativeMoveSpeed) and the world heading they ask it to move
    // along (SetGameplayMoveDirection).
    std::uint32_t movingAgent = 0, adjustor = 0, moveSpeed = 0, moveDirection = 0;
    // The adjustor's requests (CMovementAdjustor.GetRequest): the array, its
    // count, a request's size and where a request keeps its name.
    std::uint32_t requests = 0, requestCount = 0, requestSize = 0, requestName = 0;
    // CMovementAdjustor's natives. All but the first two take the ticket
    // CreateNewRequest( name ) gives.
    Native createRequest, cancelByName, continuous, dontEnd, replaceRotation, rotateTo, maxRotationSpeed, lockMovement;
    // CEntity.SetBehaviorVariable( name, float, optional bool ), and
    // CMovingAgentComponent.SetGameplayMoveDirection( float ), which keeps the
    // heading at moveDirection.
    Native setBehaviorVariable, setMoveDirection;
    // ICustomCameraPivotRotationController.SetDesiredHeading and
    // SetDesiredPitch( float, optional float ), and
    // CCustomCamera.SetAllowAutoRotation( bool ) with the byte it sets in the camera.
    Native setDesiredHeading, setDesiredPitch, setAllowAutoRotation;
    std::uint32_t allowAutoRotation = 0;
};

// What the HUD's world positions go through. CCameraDirector's
// WorldVectorToViewRatio native and the projection it calls:
// bool(director, const Vector* position, float* x, float* y). A script
// function's stack frame keeps its function at `frameFunction`, and a
// function its name at `functionName`. `run` is what runs a script function's
// code: bool(function, context, parameters, result).
struct Markers {
    Native viewRatio;
    // The projection, and WorldVectorToViewRatio's call to it.
    std::uint32_t project = 0, projectCall = 0;
    std::uint32_t run = 0;
    std::uint32_t frameFunction = 0, functionName = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

// Where the camera's last frame data keeps its frame time.
struct LastFrame {
    std::uint32_t time = 0;
};

struct Found {
    View view;
    Part<LastFrame> lastFrame;
    Gates gates;
    Part<Player> player;
    Part<Head> head;
    Part<Trace> trace;
    Part<Body> body;
    Part<Markers> markers;
};

// Throws when the view or the gates are not found: without either the pose
// cannot be put on safely.
Found Discover(const cameraunlock::memory::pe::Image& image, const cameraunlock::memory::pe::Rtti& rtti);

}  // namespace uht::red3::found
