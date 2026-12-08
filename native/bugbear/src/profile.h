// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "profile_shared.h"

// A Bugbear game's profile. The engine layer finds the render camera, its view
// matrix update and the view manager by itself; the profile says which camera
// controller classes are gameplay, which engine values hold the head pose off,
// and the discovery recipe that finds each value.
namespace uht::bugbear::profile {

// A value read each frame: the module-relative address `root`, then for each
// hop the pointer there plus the hop. Truthy when nonzero, or when `truthy`
// names it. With `machine` set, `root` is an offset into the state machine
// object the function at that RVA was last called with (its second argument,
// taken by a hook on it), not into the module.
struct Chain {
    enum class Width { U8, U32 };
    std::uint32_t root = 0;
    std::vector<std::uint32_t> hops;
    Width width = Width::U8;
    std::vector<std::uint32_t> truthy;
    std::uint32_t machine = 0;

    bool operator==(const Chain&) const = default;
};

// Where the camera pipeline lives in one build. `renderCamera` is an offset in
// the view manager: the camera itself (embedded) or a pointer to it.
struct Pipeline {
    std::uint32_t viewManagerUpdate = 0;
    std::uint32_t updateViewMatrix = 0;
    std::uint32_t viewManager = 0;
    std::uint32_t renderCamera = 0;
    bool renderCameraIsPointer = false;
    std::uint32_t transform = 0;
    std::uint32_t activeController = 0;

    bool operator==(const Pipeline&) const = default;
};

// How discovery finds a value.
struct Recipe {
    enum class Kind {
        // The race state machine in a singleton: the countdown tick that steps
        // the phase from N to N+1 at the green light. Truthy in N and N+1.
        CountdownPhase,
        // The engine's SetPaused: the one function naming both events, whose
        // owner and state getters lead to the byte it compares and writes.
        PauseEvents,
        // A getter the engine keeps in its context's function table, named by
        // an assert that calls it ("c->bgCarCount()"): the slot that call goes
        // through, the one store of a leaf returning a static into that slot
        // (`mov eax, [static] ; ret`, or a byte load for a u8), and the static.
        ContextGetter,
        // A byte cleared beside the started flag a context getter returns
        // ("c->bgIsRaceStarted()"): of the other bytes the one function
        // clearing the started flag also clears, the one a single other
        // function sets to 1 and the rest of the code only reads.
        TeardownFlag,
        // A byte the engine sets from an event's argument: the one
        // `cmp r32, hash ; jne` on the event's name hash whose case goes on to
        // `setne byte [static]`.
        EventFlag,
        // The current state of one of the engine's compiled state machines:
        // the function the engine registers next to the machine's file name,
        // and the field its dispatcher passes as the state each call. Truthy
        // in the named states, which the engine knows by the FNV-1a hash of
        // the name.
        MachineState,
    };
    Kind kind = Kind::CountdownPhase;
    std::string singleton;            // CountdownPhase: the class, e.g. romu::GameplayState
    std::vector<std::string> events;  // PauseEvents: enter, exit
    std::string assertion;            // ContextGetter, TeardownFlag: the call as an assert spells it
    std::uint32_t event = 0;          // EventFlag: the event's name hash, as the engine compares it
    std::string machine;              // MachineState: the file the engine registers it under
    std::vector<std::string> states;  // MachineState: the states it is truthy in
};

// [head]: the player's driver turns neck and head with the tracked head. The
// rig is found through the class whose update builds its skin and the bone
// names its setup compares; the frame says which of the rig's model axes runs
// along the driver's forward, right and up.
struct Head {
    struct Axis {
        int index = 0;  // 0 x, 1 y, 2 z
        int sign = 1;
        bool operator==(const Axis&) const = default;
    };
    std::string driver;
    std::string neck, head;
    Axis forward, right, up;
};

// A gate's path names a value its recipe finds.
using Gate = uht::profile::BasicGate<std::string>;

struct Profile : uht::profile::Shared<std::string> {
    // Camera controllers, by C++ class name, that drive a view the head may
    // turn; any other active controller holds the pose off. Menu cameras are
    // named too, so the log can tell a menu from a class the profile has not met.
    std::vector<std::string> gameplayCameras;
    std::vector<std::string> menuCameras;
    // [view] held_cameras: the view manager allocates its cameras and holds
    // them by pointer, where by default it builds them in place.
    bool heldCameras = false;
    // The engine's pause, through the value named "paused".
    bool pausedGate = true;
    // [gates] paused_unreadable = "pass": a pause that does not read, or whose
    // recipe finds nothing on this build, is not a pause. Without it the first
    // holds the pose and the second stops discovery, as for any [[gate]].
    bool pausedPassesUnread = false;
    std::map<std::string, Recipe> recipes;
    std::optional<Head> head;
};

// Every value the profile reads each frame: each gate's, and "paused" with the
// pause gate on.
std::set<std::string> ValuesRead(const Profile& p);

// Whether every gate on the value lets the pose through when it does not read
// (unreadable = "pass"), the pause gate among them when it reads it, so a build
// where its recipe finds nothing still runs.
bool OnlyPassingGatesRead(const Profile& p, const std::string& value);

// The profile in `dir` whose [game] exe or also_exe names `exeName`. Throws when
// none does, or on a file that does not parse or names a key it does not know.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

Profile Parse(const std::string& text, const std::string& source);

}  // namespace uht::bugbear::profile
