// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "crosshair_offset.h"
#include "discovery.h"
#include "eyes_discovery.h"
#include "eyes_math.h"

// 3D, and the player inside the game with a VR headset on: CViewRender's RenderView is called once for each eye, the right
// one first and with none of the HUD, and the game's own state is that of the left one after. The engine draws on a
// thread of its own that is behind the game's, so what is to be done between two of its pictures is queued with its calls.
// Nothing of the game is hooked for this until the player has 3D or VR on.
namespace uht::respawn::eyes {

struct Found {
    EyesFound client;
    MaterialsFound materials;
    ElementsFound elements;
};

// What the main view is built from, and how the backend that builds it is asked for it again.
struct Game {
    // Builds the main view once more, for `pass`.
    std::function<void(const Pass& pass)> buildAgain;
};

// How a main view is to be drawn.
enum class How { Once, Deep, Inside };

// The thread that builds the main view, before it does: what the player has on. `world` is whether the level is one to be
// drawn twice, and `plays` whether the player is in it with no menu over it.
How Begin(bool world, bool plays);

struct Aim {
    double reach = 0;  // how far along the clean aim what it hits is, inches
    double times = 1;  // how much the game magnifies what the player looks at through a scope
    bool cross = true;
    bool mark = true;  // the game would let the player aim here
};
// After Begin said Deep, with the head pose in `frame`: what the main view is to be built for. Nothing for one drawn once.
std::optional<Pass> BeginDeep(const FramePose& frame, const Aim& aim);
// Where the eyes of a player inside the game are from the clean camera, in cm: how far over it with no lean, by how much of that
// the player has set, and what makes of a place and a lean from it how far that goes before a wall.
struct Stand {
    using FVector = ::cameraunlock::unreal::FVector;
    std::function<double(const FVector& from, double playersCm)> up;
    std::function<FVector(const FVector& from, const FVector& lean)> stopLean;
    std::function<double(const FVector& from)> over;
};
// The same after Inside, from the clean camera, and the way the player's head faces in the game.
struct Inside {
    Pass pass;
    Rot head;
};
std::optional<Inside> BeginInside(const Vec3& origin, const Rot& angles, const Aim& aim, const Stand& stand);

// The picture that is being drawn is one the crosshair is left out of. The thread that builds the main view.
bool WithoutCrosshair();

// Where a point of the world goes on the HUD, while the player is inside the game. Any thread.
std::optional<OnScreen> OnPanel(const Vec3& point);

// Once per process.
void Install(const RenderFound& render, const Found& found, const Game& game, const std::wstring& settingsFile);

}  // namespace uht::respawn::eyes
