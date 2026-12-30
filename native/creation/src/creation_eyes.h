// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include "creation_code.h"
#include "creation_discovery.h"
#include "node_math.h"
#include "vr/standing.h"

// 3D and VR: the function that draws the player's view of the world is called twice in a frame, with the camera where each
// eye is. The game has moved the world on by then and draws its menus afterwards, so both happen once, and the menus go
// into a layer of their own (stereo::SplitD3D11). Nothing of the game is hooked until the player has 3D or VR on.
namespace uht::creation::eyes {

// Where a player who stands inside the game has their eyes in a frame, in the game's own space and units.
struct Standing {
    std::array<Lens, 2> eyes;
    Transform clean;
    // The same eyes in cm and the shared axes, and the clean eye and the way it is aimed.
    std::array<headset::Place, 2> places;
    cameraunlock::unreal::FVector from, way;
    // The same way with its sides, and where the head is.
    cameraunlock::unreal::FQuat4d turn;
    cameraunlock::unreal::FVector head;
    double times = 1;  // that the game's scope magnifies, 1 while the player looks through none
};

// The game thread, from the player camera's update. Whether VR is up, in which case the frame is drawn for the headset.
bool HeadsetUp();
// As a frame's camera is placed, once: waits for the headset's next frame. Where the head is in it, or null for a frame
// that is flat.
const vr::View* FrameBegins();
// What the frame is to be drawn from. Without it a frame is flat while VR is up.
void Stand(const Standing& standing);
// Whether the player stands inside the game in this frame, or did in the last while this one is not placed yet.
bool Inside();
// For a view that is flat while VR is up: the edges `edges` would be in the game's window, where the engine has cut them to
// the headset's picture. None where it has not.
std::optional<std::array<float, 4>> WindowsEdges(const std::array<float, 4>& edges);
// Whether the view being drawn now, the arms' included, has a lens' edges. The thread that draws only.
bool ThroughLens();
// The shape of the game's picture, across over up.
double Shape();

// What was found of the engine for the eyes. `history` is left out where it was not, for the reason beside it.
struct Found {
    code::EyePasses passes;
    code::DrawSignals signals;
    std::optional<code::SightLists> sight;  // these three only where the picture is brought to the back buffer after the drawing
    std::uint32_t search = 0, sightTeller = 0;  // 0 where not found
    std::optional<code::HudCalls> hud;
    std::optional<code::History> history;
    std::string noHistory;
    std::optional<std::array<std::uint32_t, 2>> lightGrids;  // Skyrim's volumetric light
    std::optional<code::LightShafts> lightShafts;            // Fallout 4's
    code::ScreenSize screen;
    std::optional<code::LightTiles> lightTiles;  // Fallout 4's
    std::optional<code::MovieViews> movies;
    std::optional<code::MenuCameras> menuCameras;  // Fallout 4's
    std::uint32_t frameLock = 0;  // 0 where the game has none
};

// Once per process. `screenUnits` is how far off, in the game's units, what sits on the screen is.
void Install(const Layout& layout, Orientation orientation, const Found& found, std::uintptr_t base, double screenUnits, const std::wstring& settingsFile);

}  // namespace uht::creation::eyes
