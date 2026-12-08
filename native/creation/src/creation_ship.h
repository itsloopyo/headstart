// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>

#include "creation_discovery.h"
#include "ship_math.h"

// Starfield's ship weapons aim through a second NiCamera in the ship's
// exterior space, which the game converts from the player's NiCamera while
// that may carry the head pose; their shots then follow the head. Each
// conversion of the player's camera is kept with the head turn of the frame
// it came from, and the free-aim ray builder, for the ship the player flies,
// is handed a copy of the exterior camera turned back by it
// (starfield-headtracking src/hooks/aim_hook.cpp, src/game/ship_aim.h).
namespace uht::creation::ship {

// Addresses in the running module (creation_code.h FindCameraConvert,
// SettingReader, FindShipPilot, CameraReadSpan).
struct Code {
    // void(context, cell, NiCamera* source, float parent[3][4])
    std::uintptr_t convert = 0;
    // bool(context, NiCamera*, const float screen[2], ship, weapon, const
    // float muzzle[3], float range, float* out)
    std::uintptr_t aim = 0;
    // Actor*(ship), the ship's pilot, without a reference kept
    std::uintptr_t pilot = 0;
    // the global the player character is kept in
    std::uintptr_t player = 0;
    // how many bytes of its camera the ray builder reads
    std::size_t cameraSpan = 0;
};

// Throws unless the camera's axes are stored as rows, which the conversion
// assumes, and the ray's reads fit a copy; a detour that does not go in takes
// the other out again.
void Install(const Layout& layout, Orientation orientation, const Code& code);

// Takes both detours out again, for when the aim circle cannot follow them.
void Uninstall(const Code& code);

// Where a camera the game aims or targets through stands with the head turn
// taken out: the player's NiCamera, matched against the frames drawn, or the
// ship's exterior camera, matched against the conversions kept (and failing
// that the newest one, `loose`, with the nearest `error`).
enum class Standing {
    Unread,       // its transform does not read
    OwnUnturned,  // the player's NiCamera, holding no frame's head-turned view
    Unconverted,  // no conversion of the player's view in the last 250 ms
    Clean,        // it holds the clean view already
    Turned,       // `clean` is where it stands without the head turn
};
Standing Stand(std::uintptr_t at, Transform& held, Transform& clean, bool& loose, double& error);

// The frame whose clean camera the shots go along now, for the aim circle;
// false when they go along the view the game holds (no recent conversion, no
// frame drew the head, or the last shot could not be aimed clean), and the
// circle should stay where the game puts it.
bool CircleAim(Pair& frame);

}  // namespace uht::creation::ship
