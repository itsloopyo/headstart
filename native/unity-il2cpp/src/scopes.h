// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <exception>
#include <functional>
#include <string>
#include <vector>

#include "profile.h"
#include "runtime.h"
#include "scope_abi.h"
#include "unity_math.h"

// [[scope]]: a game method that runs with the camera clean or tracked for its
// duration, or (head_direction) returns where the head looks; the Mono host's
// Runtime/Scopes.cs. [reticle] pointer is one more: the method runs with a
// screen position field of its instance holding where the aim lands. Each
// method's compiled code is detoured as soon as its type is loaded. The detour
// forwards the first eight arguments as they came, floats and doubles among the
// first four in their XMM registers, which takes every method with at most eight
// in all, the MethodInfo and a hidden return pointer counted. Refused, naming the
// method (scope_abi.h): more than eight; a struct return with a float among the
// first four (where it lands depends on the struct's size); and a float among the
// first four of a head_direction or pointer scope. What the scope put on or took
// off is put back by a destructor, so a game exception thrown through the method
// cannot leave it. A tracked one with each_eye waits while the player is inside a VR
// headset, and RunWaiting runs it with the camera at each eye.
namespace uht::unity {

struct ScopeTarget {
    // The cameras the pose is on right now.
    std::function<std::vector<il::Object*>()> applied;
    std::function<void(il::Object*)> apply;
    std::function<void(il::Object*)> undo;
    // The camera a tracked scope puts the pose on: null while no pose is drawn or it is on already.
    std::function<il::Object*()> tracked;
    // Inside a VR headset, before the eyes are drawn: the camera sees what the player does (Vr::LookIn), until
    // lookAway. False, and nothing changed, at any other time.
    std::function<bool(bool onHud)> lookIn;
    std::function<void()> lookAway;
    // lookAway for a clean scope that one of those runs: what is answered has the camera see it again. Null where it
    // does not.
    std::function<std::function<void()>()> lookAside;
    // Where the tracked view looks, in the world; false while no pose is drawn.
    std::function<bool(Vector3&)> forward;
    // Where the clean aim lands in the tracked view, in screen pixels from the bottom
    // left; false while the game's own pointer position stands.
    std::function<bool(float&, float&)> aimPoint;
    // A throw from any of these while a scope runs stops the backend.
    std::function<void(const std::exception&)> fail;
};

class Scopes {
public:
    Scopes(Runtime& rt, const profile::Profile& profile, const Runtime::Roots& roots, ScopeTarget target);

    // Detours the scopes whose types have loaded since the last try; once a second.
    void Update();

    // True while a clean or tracked scope's method runs: the camera holds that scope's view,
    // not the frame's, so the frame tick waits for the next call (Canvas.ForceUpdateCanvases
    // inside a scoped method raises SendWillRenderCanvases early).
    static bool Running();

    // Whether each_eye methods wait for RunWaiting from here on.
    static void Wait(bool wait);
    static bool Waits();
    // Whether, while they do not wait, they run as the game calls them and are kept for RunWaiting to run once more.
    static void Repeat(bool repeat);
    // Runs what waits: for an eye, which `centreLens` is given with, or, in a frame that is not drawn for the eyes after
    // all, for the game's own camera with the pose and field of view it is drawn with.
    // What a method throws is said once and ends that call alone, as in the game's own frame. The middle of an eye's
    // picture is not where the eye looks: at an eye `centreLens` is asked for a lens that is centred there while one
    // that fills_view runs, and for the eye's own again after it.
    void RunWaiting(const std::function<void(bool centred)>& centreLens = {});
    static bool HasWaiting();
    void ForgetWaiting();

private:
    void Hook(const profile::Scope& s, il::Class* type);
    // What the metadata says of one overload, for ClassifyScope.
    ScopedMethod Describe(const il::Method* m) const;
    std::size_t PointerOffset(const profile::Scope& s, il::Class* type) const;

    Runtime& rt_;
    profile::Scope pointer_;
    const Runtime::Roots& roots_;
    std::vector<const profile::Scope*> pending_;
    std::vector<std::string> waiting_;
    unsigned long long nextTry_ = 0;
};

}  // namespace uht::unity
