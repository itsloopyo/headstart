// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include "creation_discovery.h"

// Starfield's ship lock-on with the head turned. The target picker copies the
// forward and eye of the game's camera, which may hold the head's view, and
// rates each candidate against them; the lock angle, which holds or lets go
// of a lock, reads them from the camera Camera::Manager hands it. Both are
// given the clean camera instead (starfield-headtracking src/hooks/aim_hook.cpp
// PickWithCleanAim, ScoreWithCleanAim, ScoreSpaceWithCleanAim and
// GetShipLockCamera), so lock-on picks and keeps what the ship's nose points
// at, never where the head looks.
//
// Where the clean camera is not known, or a pick may have rated targets along
// the head's view, lock-on fails closed: the pick is undone and the target the
// caller holds is handed back, and the angle is the last one measured clean
// for that target, or the target is taken as off the nose.
namespace uht::creation::ship_lock {

// Addresses in the running module (creation_code.h FindTargetPicker and
// FindLockAngle).
struct Code {
    // uintptr(result*, flags), handing back result, a pointer to one dword
    std::uintptr_t pick = 0;
    // the global whose object holds the picker's camera at `member`
    std::uintptr_t global = 0;
    std::uint64_t member = 0;
    // uintptr(context*, ...): context[eyeSlot] and context[forwardSlot] point
    // at the picker's copies
    struct Scorer {
        std::uintptr_t fn = 0;
        int eyeSlot = -1;
        int forwardSlot = -1;
    };
    std::vector<Scorer> scorers;
    // Where each call of the picker returns to, and the dword global that
    // caller keeps the picked target in.
    struct Caller {
        std::uintptr_t ret = 0;
        std::uintptr_t global = 0;
    };
    std::vector<Caller> callers;
    // The globals the picker writes, put back when a pick is undone.
    struct Store {
        std::uintptr_t global = 0;
        std::uint8_t bytes = 0;
    };
    std::vector<Store> stores;
    // float(ship, target)
    std::uintptr_t angle = 0;
    // NiCamera*(Camera::Manager*), where the lock angle's call of it returns
    // to, and how much of that camera the angle reads
    std::uintptr_t camera = 0;
    std::uintptr_t cameraReturn = 0;
    std::size_t cameraSpan = 0;
};

// Throws unless the camera's axes are stored as rows (its forward is the
// first stored row), or when a detour does not go in, after taking out the
// ones that did. Needs the ship's aim installed (creation_ship.h), whose
// conversions it matches the cameras against.
void Install(const Layout& layout, Orientation orientation, const Code& code);

}  // namespace uht::creation::ship_lock
