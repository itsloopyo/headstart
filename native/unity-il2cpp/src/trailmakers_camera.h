// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <string>

#include "body.h"
#include "first_person.h"
#include "member_path.h"
#include "once_log.h"
#include "profile.h"
#include "runtime.h"
#include "trailmakers_switch.h"
#include "unity_engine.h"
#include "unity_math.h"

// [[module]] unity.trailmakers.camera: Trailmakers' own first-person cameras, on
// foot and in a seat, put on and taken off with first person, so [first_person]
// eye = "game" draws from them and the game's mouse look, seat look and controls
// stay the game's. The seat's camera is picked by its index without the game's
// SetCameraIndex, which would save it as the player's preference.
//
// The game hides the whole character in first person; the hook on
// TrailMakersCharacter_Client.ShouldVisibilityBeSuppressed keeps the player's own
// drawn. On foot the eye is taken to the character's head, and the body is drawn
// facing the view. The character walks on the server, which slows it by how far it
// faces from its way, so its own facing is left alone.
//
// The hooked and called methods and the written fields are found by name at
// startup; one that is missing throws, and first person is off with the reason.
namespace uht::unity {

class TrailmakersCamera {
public:
    TrailmakersCamera(Runtime& rt, Engine& engine, Body& body, const profile::TrailmakersCamera& section, const Runtime::Roots& roots);

    // Main thread, once a frame, with the game's camera as it stands and what holds first
    // person back. The game's cameras change on its next update.
    void Frame(FirstPerson& firstPerson, const std::string& held, const Vector3& camera, const Quaternion& facing);
    // The game draws its first-person camera.
    bool AtEye() const { return atEye_; }
    // First person was just put on and the game has not drawn it yet.
    bool Taking() const { return taking_; }
    // It was put on by the player, not by a gate letting go: the camera flies in.
    bool Swoops() const { return swoops_; }
    // Where the eye is while AtEye().
    const Vector3& Eye() const { return eye_; }
    // The character's head as last read: the swoop is flown around it, so it keeps up with a vehicle.
    const Vector3& Head() const { return headAt_; }
    // The game gets its cameras and the body back for good (the backend failed).
    void Release();

private:
    // Null where the path does not read; a member the game lacks is logged once.
    il::Object* Read(const MemberPath& path);
    bool True(const MemberPath& path);
    double Number(const MemberPath& path);
    trailmakers::Native ReadNative();
    // Where a controller is in the seat's list of cameras, or -1.
    int IndexOf(const MemberPath& controller);
    void SetFoot(bool on);
    void FootInSeat(bool seated, bool on);
    void SetSeat(int index);
    void Invoke(const il::Method* m, il::Object* self, void* argument, const char* what);
    void Fade(const il::Method* fade, il::Object* controller);
    void Add(il::Object* controller);
    // The game's OnCameraIndexChanged, which its camera hint shows: the seat's camera, or 0 and 1 on foot.
    void RaiseIndex(int index);
    void Say(const std::string& why);

    Runtime& rt_;
    Engine& engine_;
    Body& body_;
    const profile::TrailmakersCamera& section_;
    const Runtime::Roots& roots_;

    MemberPath character_, movement_, inSeat_, swimming_, zeroG_, footCam_, mesh_, head_;
    MemberPath controlled_, firstPersonness_;
    MemberPath seats_, seat_, locked_, controllers_, seatCam_, chaseCam_, indexChanged_;
    const il::Method* add_;
    const il::Method* fadeIn_;
    const il::Method* fadeOut_;
    std::size_t footMode_;
    std::size_t seatIndex_;

    trailmakers::Switch switch_;
    // This frame's CharacterMovement_Client and VehicleCameraSystem.
    il::Object* walker_ = nullptr;
    il::Object* system_ = nullptr;
    // The walker whose on-foot camera is faded out while it sits, its switch left as it was.
    il::Object* footFaded_ = nullptr;
    bool wanted_ = false;
    bool wasHeld_ = true;
    bool atEye_ = false;
    bool swoops_ = false;
    bool taking_ = false;
    unsigned long long takeUntil_ = 0;
    // The player got in or out of a seat at the eye: the view stays at the head until the game's camera is there.
    const void* place_ = nullptr;
    bool moving_ = false;
    Vector3 eye_{};
    Vector3 headAt_{};
    std::string said_;
    OnceLog once_;
};

}  // namespace uht::unity
