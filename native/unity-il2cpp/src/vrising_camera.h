// SPDX-License-Identifier: LicenseRef-Headstart AND MIT
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "profile.h"
#include "runtime.h"
#include "unity_engine.h"
#include "unity_math.h"
#include "vrising_users.h"

// [[module]] unity.vrising.camera: V Rising's own top-down camera taken to the
// vampire's eyes, so [first_person] eye = "game" draws from it, after ModernCamera
// (github.com/v-rising/ModernCamera, MIT, Hooks/TopdownCameraSystem_Hook.cs and
// Behaviours/FirstPersonCameraBehaviour.cs). The game's camera code keeps running
// and places the camera itself: the zoom held at nothing, the pitch opened to
// straight up and down, the look-at point raised and moved ahead to the eyes. The
// mouse turns it as if the game's rotate-camera button were held, the cursor is
// hidden and locked, and the game's own aim (CursorPosition) is taken from the
// middle of the view, so abilities go where the view looks. A HUD menu or the
// escape menu gives the cursor back. Outside first person the module moves the
// cursor's aim onto what is under the cursor in the drawn (tracked) view.
//
// Every hook is found by type and method name when the backend starts; one that
// is missing throws, and first person is off with the reason.
namespace uht::unity {

class VRisingCamera {
public:
    VRisingCamera(Runtime& rt, Engine& engine, const profile::VRisingCamera& section, const Runtime::Roots& roots);
    ~VRisingCamera();

    // Main thread, once a frame: whether first person is switched on, and what the
    // cursor shows. The game's camera goes to the eye on the game's next update.
    void Frame(bool firstPerson, int frame);
    // True once the game's camera has been at the eye for a whole frame.
    bool AtEye() const { return atEye_; }
    // True from first person being wanted until the game's camera has been at the eye for
    // a whole frame (the frame it jumps there included).
    bool Taking() const { return taking_; }
    // The game gets its camera, input and cursor back for good (the backend failed).
    void Release();
    // Main thread: the local vampire's GameObject ($vrising_character), or null.
    il::Object* Character();
    // A HUD menu or the escape menu open, for the gate; empty when none is.
    std::string MenuOpen() const;

    // The drawn view this frame, for the cursor's aim outside first person; `on` false
    // while no head pose is drawn.
    struct Views {
        bool on = false;
        Vector3 cleanEye{}, trackedEye{};
        Quaternion clean{0, 0, 0, 1}, tracked{0, 0, 0, 1};
        // The game's vertical FOV, and the one the view is drawn at (GameFov; the game's own when 0).
        float verticalFov = 0;
        float drawnVerticalFov = 0;
    };
    void SetViews(const Views& v) { views_ = v; }

    // $vrising_alone: true (boxed) while the server's user list reads and the player is
    // the one user connected on it; null otherwise, so a gate's unless holds. Read once
    // every kUsersEvery frames, logged when it changes.
    Value Alone();

    // Where the game's own aim landed this frame (CursorPosition.WorldPosition), in
    // first person; false while the game has not aimed through the module.
    bool AimPoint(Vector3& out) const;

    // The hooks' state, read from the game's threads.
    struct Shared;

private:
    void HookGame();
    void Hook(const char* type, const char* method, int params, void* detour, void** original);
    void SetCursor(bool locked);
    void ResolveUsers();
    vrising::ServerUsers ReadUsers();

    Runtime& rt_;
    Engine& engine_;
    const Runtime::Roots& roots_;

    // The character's model.
    std::unique_ptr<MemberPath> hybridPath_;
    il::Class* mapClass_ = nullptr;
    const il::Method* tryGetValue_ = nullptr;
    std::string characterLogged_;

    // The screen, the cursor and the menus.
    const il::Method* screenWidth_ = nullptr;
    const il::Method* screenHeight_ = nullptr;
    const il::Method* setLockState_ = nullptr;
    const il::Method* setVisible_ = nullptr;
    const il::Method* activeAndEnabled_ = nullptr;
    bool cursorTaken_ = false;
    int lockBefore_ = 0;

    // Where the game's camera is on its way to the eye, by the frame.
    bool atEye_ = false;
    bool taking_ = false;
    bool released_ = false;
    int appliedSince_ = -1;
    int wantedSince_ = -1;
    int rotateMissedLogged_ = 0;
    int jobSeen_ = -1;
    int jobSeenFrame_ = -1;
    Views views_;

    // The server's user list: the client world, its EntityManager, the chat system's
    // accessor for the UserInfoBuffer singleton, and UserInfoUtility.TryGetInfoAtIndex.
    std::string usersOff_;
    std::unique_ptr<MemberPath> worldPath_, chatPath_;
    const il::Method* entityManager_ = nullptr;
    const il::Method* infoAtIndex_ = nullptr;
    std::size_t accessorOffset_ = 0;
    std::size_t connectedOffset_ = 0;
    std::size_t platformOffset_ = 0;
    std::unique_ptr<MemberPath> selfPath_;
    std::uint64_t self_ = 0;
    il::Object* true_ = nullptr;
    vrising::ServerUsers users_;
    int usersFrame_ = -1000000;
    std::string usersLogged_;
};

}  // namespace uht::unity
