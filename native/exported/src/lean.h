// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/camera/lean_line_sweep.h>

#include "aim_marker_overlay.h"
#include "frame.h"
#include "game.h"
#include "pose_applier.h"

// The world query behind the lean clamp: a sphere swept out of line casts
// (core's LineSweepQuery), each cast the profile's [collision] call, with
// its arguments as the profile lays them out.
namespace uht::exported {

// The view a frame is drawn with, for a standoff sized from the near plane.
struct Frustum {
    double fovDeg = 0;  // 0 where it is not known
    bool vertical = false;
    double aspect = 0;  // the game window's width over its height; 0 where it is not known
};

class Lean {
public:
    // `nowMs` is the clock a kept aim trace is aged by.
    Lean(const BoundCollision& c, const frame::Map& map, std::function<std::uint64_t()> nowMs = [] { return GetTickCount64(); });

    // With a `game` argument, detours the call through `slot` to watch the
    // game's own aim traces; one Lean at a time. The next free slot.
    int Install(int slot);

    // The player's camera and its clean eye and look (not zero, of any
    // length), in the game's own units, as the [view] hook reads them each
    // frame: what tells the game's aim trace from its other calls. Another
    // camera (a level changed) lets go of the kept aim trace, whose objects
    // were the last level's.
    void Watch(std::uint64_t camera, const double eye[3], const double look[3]);

    // Inside the view hook, before the pose is computed. A cast answers
    // "could not run" while only_while reads 0 or does not read, an argument
    // path does not read, or no aim trace of the game's is kept. Where the
    // profile has a `game` argument or near_clip, a frame whose casts cannot
    // run, or whose near plane, FOV or window does not read, gets no lean at
    // all rather than one nothing checked (dying-light-headtracking
    // src/camera_hook.cpp ClampLeanAgainstWorld).
    void Begin(const Runtime& rt, const Frustum& frustum = {});

    uht::view::LeanQuery Query() { return {&Lean::Sweep, this}; }
    // This frame's standoff, in centimetres.
    float StandoffCm() const { return sweep_.settings.radius; }
    // The same [collision] call along the clean aim, for the free look marker.
    // Its faults are logged apart from the lean's.
    uht::view::AimCast Aim() { return {&Lean::AimCast, this}; }
    // The same along the clean aim, for the crosshair; logged apart again.
    uht::view::AimCast Crosshair() { return {&Lean::CrosshairCast, this}; }

private:
    static cameraunlock::camera::LineHit Cast(void* self, const cameraunlock::math::Vec3& start,
                                              const cameraunlock::math::Vec3& direction, float length);
    static cameraunlock::camera::LineHit AimCast(void* self, const cameraunlock::math::Vec3& start,
                                                 const cameraunlock::math::Vec3& direction, float length);
    static cameraunlock::camera::LineHit CrosshairCast(void* self, const cameraunlock::math::Vec3& start,
                                                       const cameraunlock::math::Vec3& direction, float length);
    // One cast for `who`, whose first fault is logged once with what `who`
    // does without the cast.
    cameraunlock::camera::LineHit CastFor(const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction,
                                          float length, bool& loggedFault, const char* who, const char* without);

    static cameraunlock::camera::LeanObstruction Sweep(void* self, const cameraunlock::math::Vec3& start,
                                                       const cameraunlock::math::Vec3& direction, float length);
    static std::uint64_t Watched(int slot, std::uint64_t* args);
    // Whether the game's call with `args` starts at the clean eye and runs
    // along the clean look, and how long it is.
    bool IsAimTrace(const std::uint64_t* args, float& length);
    void Keep(const std::uint64_t* args, float length);
    // The standoff for this frame, in centimetres; 0 where near_clip or the
    // frustum does not read.
    double StandoffFor(const Runtime& rt, const Frustum& frustum);

    const BoundCollision& c_;
    frame::Map map_;
    std::function<std::uint64_t()> nowMs_;
    std::size_t shape_ = 0;
    std::uintptr_t callAt_ = 0;  // past the detour once it is in
    cameraunlock::camera::LineSweep sweep_;
    bool ready_ = false;      // casts can run
    bool leanReady_ = false;  // and the standoff is known
    bool withholds_ = false;  // a frame whose lean cannot be checked gets none
    bool loggedWithheld_ = false;
    std::vector<std::uint64_t> pathValues_;  // by argument; this frame's, for Path arguments
    std::vector<std::uint64_t> gameValues_;  // by argument; the kept aim trace's, for Game arguments

    // Written in the [view] hook and the detour, which the game calls on any thread.
    SRWLOCK lock_ = SRWLOCK_INIT;
    bool haveView_ = false;
    std::uint64_t camera_ = 0;
    double eye_[3] = {}, look_[3] = {};
    struct Trace {
        bool have = false;
        std::vector<std::uint64_t> args;
        float length = 0;
        std::uint64_t atMs = 0;
    } kept_;

    std::atomic<bool> loggedKept_{false};
    bool loggedStale_ = false;
    bool loggedNoNear_ = false;
    bool loggedNearRadius_ = false;
    bool loggedFault_ = false;
    bool loggedAimFault_ = false;
    bool loggedCrosshairFault_ = false;
};

}  // namespace uht::exported
