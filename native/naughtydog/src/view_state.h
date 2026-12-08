// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "camera_classes.h"
#include "cast.h"
#include "discover.h"
#include "nd_math.h"
#include "pose_applier.h"
#include "profile.h"
#include "steady_clock.h"
#include "swoop.h"

// What the view's detours share (view.h): the state Install fills, and the
// steps one file's detour calls in another.
namespace uht::nd::view {

using CopyFn = void*(__fastcall*)(void* dst, const void* src);
using UpdateFn = void(__fastcall*)(void* camera, const float* origin);
using GetManagerFn = std::uint8_t*(__fastcall*)();
using IsAFn = bool(__fastcall*)(const void* type, std::uint64_t hash);
using GetComponentFn = std::uint8_t*(__fastcall*)(int index, int);
using FinalizedFn = void(__fastcall*)(std::uint64_t job);
using LockFn = void(__fastcall*)(void* lock, const char* file, std::uint32_t line, const char* function);
using PreviousFn = void*(__fastcall*)();
using CanvasFn = float*(__fastcall*)(const void* place, float* out);
using ShotRayFn = void*(__fastcall*)(const void* place, std::uint8_t* out);
using PlaceFn = void*(__fastcall*)(std::uint8_t* layout, const float* place);
struct Unlayered {
    const std::uint8_t* widget;
    std::uintptr_t type;
};
using PlayerFn = void*(__fastcall*)();
using CollectFn = std::uint64_t(__fastcall*)(std::uint8_t* frame, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t);
using AnimOfFn = std::uint8_t*(__fastcall*)(const void* object);
using JointIndexFn = std::int32_t(__fastcall*)(const void* object, std::uint64_t nameHash);
using JointLocatorFn = const float*(__fastcall*)(std::uint8_t* cache, std::uint32_t index);
// The move controller's facing step (discover.h).
using MoveFacingFn = void*(__fastcall*)(void* controller, void* a, float b, const float* facing);

// The last frame's render camera, before and after the head pose, for the HUD to place the reticle by, with how far
// down the clean aim the camera's aim probe, cast again on that frame, met something: infinity for nothing within
// aimReach, and aimRead false when the cast did not run. While the frame is drawn from the player's eyes, the shot
// is aimed from the eye too: `clean` is the game's view moved there, and fromEye says so, with where the eye is from
// the game's camera along its level heading, to its right and up.
struct FrameView {
    bool posed = false;
    Camera clean, drawn;
    double m00 = 0, m11 = 0;
    bool aimRead = false;
    double aimMetres = 0, aimReach = 0;
    bool fromEye = false;
    double eyeAhead = 0, eyeRight = 0, eyeUp = 0;
};

struct State {
    std::unique_ptr<uht::view::PoseApplier> applier;
    found::Layout layout;
    CopyFn copy = nullptr;
    UpdateFn update = nullptr;
    bool loggedFirst = false;
    std::atomic<bool> failed{false};
    std::atomic<bool> posing{false};
    std::string lastHeld;
    found::CameraStack cameras;
    GetManagerFn getManager = nullptr;
    IsAFn isA = nullptr;
    LockFn lock = nullptr;
    LockFn unlock = nullptr;
    const char* lockFile = nullptr;
    const char* lockFunction = nullptr;
    GetComponentFn getComponent = nullptr;
    found::Clock clock;
    FinalizedFn finalized = nullptr;
    std::uint64_t classHashes[std::size(kCameraClasses)] = {};
    // Written once a frame on the game's side, after its camera is final.
    std::mutex sceneLock;
    std::string camera;  // the top camera's classes, or why there is none
    // The walk the name above was built from, so a frame whose walk answers the same builds none.
    bool cameraWalked = false;
    Top cameraTop = Top::Fault;
    std::uint64_t cameraClasses = 0;
    // Why the pose is held off by what the game's side last read, "" when it applies, and whether the player aims.
    std::string held = "the game has not finished a frame's camera yet";
    bool aiming = false;
    cast::Settings aim;  // the camera's aim probe, as built for the player this frame
    bool hadPlayer = false;
    bool clockStopped = false;
    bool clockRead = false;
    std::atomic<bool> finalizedFailed{false};
    // The frame's render camera as drawn, this frame's and the last, each kept by the game's own copy.
    std::uint8_t* drawn = nullptr;
    std::uint8_t* lastDrawn = nullptr;
    std::uint64_t framesDrawn = 0;
    // The job that took the last copy, by its fiber, which names a job on whichever thread it runs.
    std::atomic<void*> drawingJob{nullptr};
    // The clean direction and position rows of the last two frames' cameras, as the game made them.
    std::uint8_t cleanRows[2][32] = {};
    std::atomic<bool> loggedNotLast{false};
    PreviousFn previous = nullptr;
    std::vector<std::uintptr_t> previousReturns;
    found::Reticle reticle;
    CanvasFn canvas = nullptr;
    std::vector<std::uintptr_t> hudReturns;
    std::mutex viewLock;
    FrameView view;
    // The drawn picture's width over its height (PictureShape), from every frame, posed or not.
    std::atomic<double> pictureShape{0};
    std::atomic<bool> reticleFailed{false};
    // The ray the game aims through the reticle, started at the eye while the frame is drawn from it; null when it
    // was not found.
    ShotRayFn shotRay = nullptr;
    std::uint32_t shotOrigin = 0, shotDirection = 0;
    std::atomic<bool> shotFromEye{false};
    // The widgets' layout placement, hooked for the reticles' calls to it, which return to placeReturns.
    PlaceFn place = nullptr;
    std::vector<std::uintptr_t> placeReturns;
    // The reticle widgets taken off their offscreen layer while moved, by address and virtual table.
    std::mutex layerLock;
    std::vector<Unlayered> unlayered;
    std::atomic<bool> loggedUnlayered{false}, loggedLayered{false};
    std::atomic<bool> loggedReticle{false};
    std::unique_ptr<cast::Caster> caster;
    // Pose's copy of aim, assigned each frame into the room it already has, and the answer its casts fill.
    cast::Settings poseAim;
    cast::Answer castAnswer;
    PlayerFn player = nullptr;
    double leanRadius = 0;  // metres
    bool leanFailed = false;
    std::size_t mostLeanHits = 0;
    found::Found::LookAt lookAt;
    found::Found::Flashlights flashlights;
    CollectFn collect = nullptr;
    // The view each of the last few frames was posed with, by the frame's copy of the render camera, under viewLock.
    struct PosedFrame {
        const std::uint8_t* camera = nullptr;
        Camera clean, drawn;
        bool lit = false;
    } posedFrames[4];
    std::uint64_t posedFrameNext = 0;
    bool turnLight = false;
    std::atomic<int> lightState{-1};
    std::atomic<bool> lightFailed{false};
    std::atomic<bool> loggedLight{false};
    std::atomic<bool> lightFound{true};
    std::atomic<std::uint64_t> lightLoggedAt{0};
    std::uint32_t frameCamera = 0;
    // First person: the eye at the player's head joint, read on the game's side under sceneLock.
    std::optional<profile::FirstPerson> firstPerson;
    AnimOfFn animOf = nullptr;
    JointIndexFn jointIndex = nullptr;
    JointLocatorFn jointLocator = nullptr;
    std::uint32_t jointCache = 0;
    std::uint64_t eyeJointHash = 0;
    std::atomic<bool> firstPersonOn{false};
    std::atomic<bool> firstPersonFailed{false};
    bool eyeJointRead = false;
    bool eyeJointTried = false;
    V3 eyeJoint;
    std::string eyeJointWhy;
    uht::flight::Flight flight;
    bool fromEye = false;
    // The body faces the view: the clean view's level heading while the frame is drawn from the eye, written by the
    // frame's pose and read by the detour on the move controller's facing step, under facingLock.
    bool faceView = false;
    MoveFacingFn moveFacing = nullptr;
    std::mutex facingLock;
    bool facingSet = false;
    double facingAtMs = 0;
    float facing[4] = {};
    bool turnHead = false;
    bool headTurning = false;
    std::atomic<bool> headFailed{false};
    std::atomic<bool> aimWasRead{true};
    std::atomic<std::uint64_t> reticleLoggedAt{0};
    std::uint64_t leanLoggedAt = 0;
    std::string lastLeanSaid;
};
extern State* g;

// How often a line that repeats in play (the reticle, the flashlight's turn, a lean held off a wall) is written: each is
// a disk write, so a release build writes one a minute, and a rig build often enough to follow a run.
#ifdef UHT_DEV_INPUT
inline constexpr std::uint64_t kReticleLogMs = 2000, kLightLogMs = 1000, kLeanLogMs = 1000;
#else
inline constexpr std::uint64_t kReticleLogMs = 60000, kLightLogMs = 60000, kLeanLogMs = 60000;
#endif

inline float* Row(std::uint8_t* camera, std::uint32_t offset) { return reinterpret_cast<float*>(camera + offset); }

inline V3 Read(std::uint8_t* camera, std::uint32_t offset) {
    const float* r = Row(camera, offset);
    return {r[0], r[1], r[2]};
}

template <class T>
T At(const std::uint8_t* p, std::uint32_t offset) {
    T v;
    std::memcpy(&v, p + offset, sizeof(v));
    return v;
}

// Whether the pose is held off by what the game's side last read.
bool HeldOff();

// On the game's side after its camera is final: the character's head turned to look where the drawn view
// does, or let go back to the game with `why`.
void SayHead(bool turning, double degrees, const char* why);
void TurnHead(std::uint8_t* player);

// The joint the first-person eye sits at, by name, as get-joint-locator takes one. The player's
// skeleton has no joint named "head"; the game's own code asks for "heada" and "headb", and headb more often.
inline constexpr char kEyeJoint[] = "headb";
// On the game's side: the player's eye joint, read while first person is on.
void ReadEyeJoint(const std::uint8_t* player);
// In the frame's pose: where the frame is drawn from before the head pose (true when not the game's camera).
bool FirstPersonFrame(const Camera& clean, double fov, Vec3& location, Rot& rotation);

// In the frame's pose: the heading the body is to face, the `clean` view's while the frame is `fromEye`, and none
// while it is not.
void SetBodyFacing(bool fromEye, const Camera& clean);
// The detour on the move controller's facing step.
void* __fastcall MoveFacing(void* controller, void* a, float b, const float* facing);

// The lean's wall check, a LeanQuery's cast with the aim probe's settings as its context.
cameraunlock::camera::LeanObstruction LeanCast(void* context, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction,
                                               float maxDistance);

// How far down the clean view the aim probe meets something this frame (false when it did not run),
// and the detour on where the HUD places the reticle.
bool AimDistance(const cast::Settings& aim, const Camera& clean, double& metres);
float* __fastcall ReticleOnCanvas(const void* place, float* out);
// The detour on the ray the game aims through the reticle.
void* __fastcall ShotRay(const void* place, std::uint8_t* out);
// The detour on the widgets' layout placement.
void* __fastcall ReticlePlaced(std::uint8_t* layout, const float* place);

// The detour on the job that gathers the frame's lights.
std::uint64_t __fastcall Collect(std::uint8_t* frame, std::uint64_t a2, std::uint64_t a3, std::uint64_t a4, std::uint64_t a5);

}  // namespace uht::nd::view
