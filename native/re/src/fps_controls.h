// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/re_engine/scene.h>

#include "first_person.h"
#include "gate.h"
#include "look.h"
#include "player.h"
#include "profile.h"
#include "rt/rt.h"

// [first_person.controls]: first person played like a first-person shooter.
// After the game's LateUpdateBehavior has placed its camera each frame, while
// the view is drawn from the eye:
//
// - The view turns by the mouse counts the engine read this frame
//   (via.hid.MouseDevice), times what the game turns its own camera by for one
//   count, which is learnt from the game as it plays, so the game's mouse speed
//   and invert options hold but its easing does not. A gamepad's right stick
//   turns it by what the game itself turned its camera.
// - The player camera controller's yaw and pitch take the view's, and the
//   camera it placed, the main camera controller's, and the camera itself are
//   put at the eye looking along the view. This is meant to have the game move
//   the player and aim from the eye along the view, with none of the
//   third-person camera's shoulder offset, wall push or recentring; the log
//   says whether the game's camera came back where it was put.
// - The body is turned to face the view while it stands still under the
//   first of the profile's controllers. Once it moves its facing is the
//   game's and is left alone: [first_person] turn_body draws it facing the
//   view then (first_person.h), told here each frame where the view looks
//   and whether the body is the player's.
//
// How the controller's angle fields map onto its camera is learnt the same way:
// from the fields and the camera while it is still. Until the mapping and the
// mouse speed are known, the view turns with the game's camera as it did before.
namespace uht::re {

class FpsControls {
public:
    // Where the game's primary camera and its transform are this frame; false
    // while there is none.
    using CameraResolver = bool (*)(void* ctx, void*& camera, void*& transform);

    // Finds every method and field it reads and writes. Throws naming what the
    // game does not have.
    FpsControls(Player& player, FirstPerson& firstPerson, const profile::FirstPersonControls& section, rt::Scene& scene,
                CameraResolver camera);
    ~FpsControls();
    FpsControls(const FpsControls&) = delete;
    FpsControls& operator=(const FpsControls&) = delete;

    // Whether the frame being drawn is from the eye with nothing holding the
    // view: the controls act on the next frame while it is. Game thread.
    void SetDrawn(bool drawn) { drawn_ = drawn; }

private:
    static void AfterLateUpdate();
    // Step, with anything it throws turning the controls off; a fault reading
    // or writing the game leaves that frame to the game.
    void StepGuarded();
    void Step(void* ctx);

    // The mouse sources the engine keeps, in the order they are trusted.
    static constexpr int kSources = 3;
    struct Reading {
        float yaw = 0, pitch = 0;
        float rotation[4] = {};
        bool controllable = true;
        float mouse[kSources][2] = {};
        float stick[2] = {};
    };
    // A camera's via.vec3 and via.Quaternion fields, by offset.
    struct Places {
        std::vector<int> positions, rotations;
    };
    // One controller type: where its fields are, and what has been learnt of
    // it, since each controller turns its camera its own way.
    struct Controller {
        const rt::Type* type = nullptr;
        int yaw = -1, pitch = -1, controllable = -1;
        Places places;
        // The main camera controller's field on this controller, or -1.
        int main = -1;
        // How its angle fields map onto its camera, learnt while the camera is
        // still.
        look::AngleMap yawMap{10.0};
        look::AngleMap pitchMap{4.0};
        Reading still{};
        int stillFrames = 0;
        bool sampled = false;
        bool saidMap = false;
        bool saidWaiting = false;
        std::array<look::MouseScale, kSources> yawScale{}, pitchScale{};
        int source = -1;
        bool saidPitchScale = false;
    };
    // Reads the controller and the devices. False on a fault.
    bool Read(void* ctx, void* object, const Controller& c, Reading& out) const;
    void Sample(Controller& c, const Reading& r);
    // Turns the view by this frame's mouse or stick, in world degrees.
    void Turn(Controller& c, const Reading& r, double now, double seconds);
    // The main camera controller this frame, or null.
    void* Main(void* ctx, void* object, const Controller& c) const;
    // Whether the game's camera came back where the view put it last frame,
    // read while nothing turns the view; logged once.
    void CheckFollowed(void* ctx, void* transform, const Reading& r, double now);
    // The view goes back to the game's camera, for `why` (one of Why), said
    // the first time it does for that reason.
    enum class Why { NotPlayerCamera, NotDrawn, Taken, Switching, NotLearnt, Faulted, Count };
    void Leave(Why why);
    // A call or write into the game that faulted, said once for each `what`.
    void Fault(const char* what);
    // The player's root turned toward the view while it stands.
    void TurnBody(void* ctx, double viewYaw, double seconds);
    // The profile's held_component answers that something holds the body, or
    // could not be asked.
    bool Held(void* ctx);
    void Say(const char* what);

    using Static = void* (*)(void* ctx);
    using PointGetter = void* (*)(void* out, void* ctx, void* self);
    using VecSetter = void (*)(void* ctx, void* self, const void* value);
    using BoolGetter = bool (*)(void* ctx, void* self);
    using Find = void* (*)(void* ctx, void* self, void* type);

    Player* player_;
    FirstPerson* firstPerson_;
    profile::FirstPersonControls section_;
    rt::Scene* scene_;
    CameraResolver camera_;
    Gate controller_;
    std::vector<Controller> controllers_;
    // The main camera controller's field on the singleton, or -1, and the
    // camera fields on it.
    int mainOnSingleton_ = -1;
    Places mainPlaces_;

    Static mouseDevice_ = nullptr, padDevice_ = nullptr;
    std::array<PointGetter, kSources> mouseSource_{};
    PointGetter stickR_ = nullptr;
    PointGetter getPosition_ = nullptr, getRotation_ = nullptr;
    VecSetter setPosition_ = nullptr, setRotation_ = nullptr;
    Find getComponent_ = nullptr;
    BoolGetter switching_ = nullptr;
    const rt::Type* heldType_ = nullptr;
    BoolGetter held_ = nullptr;

    bool drawn_ = false;
    bool active_ = false;
    // Whether the body is the player's this frame: the first controller has
    // the camera, controllable and not switching, nothing holds him, and no
    // [[first_person.turn_body_unless]] check holds.
    bool bodyFree_ = false;
    double lastMs_ = 0;
    double lastMouseMs_ = -1e9;

    // The controller object the view was last written to, and the view in
    // world degrees, which carries across a change of controller.
    void* object_ = nullptr;
    double viewYawDeg_ = 0, viewPitchDeg_ = 0;
    // What was written to the controller's fields last, as the floats written.
    float wroteYaw_ = 0, wrotePitch_ = 0;
    float wroteRotation_[4] = {};
    // A controller whose write faulted is left to the game.
    void* faulted_ = nullptr;
    std::array<bool, static_cast<int>(Why::Count)> saidLeave_{};
    std::vector<std::string> saidFaults_;
    bool saidTakeover_ = false;
    // The last frame any mouse source moved.
    double lastAnyMouseMs_ = -1e9;
    // Frames the game's camera was read against the view, and the furthest apart.
    int followedFrames_ = 0;
    double followedWorst_ = 0;

    // The body: where its root stood last frame, to tell standing from moving.
    float lastRoot_[3] = {};
    bool haveRoot_ = false;
    bool saidBody_ = false;
    bool saidEye_ = false;
};

}  // namespace uht::re
