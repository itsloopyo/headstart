// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <string>
#include <vector>

#include "frame_rate_scan.h"

// The frame-rate unlock (FrameRateUnlock, on by default). The game's timer
// update is replaced while the frame rate runs free (no iFPSClamp): the step
// is the time since the last frame from the performance counter, with no
// floor and no Sleep, and the game's cap kept; the physics step setting
// follows the frame so Havok steps every frame at the frame's own length,
// never longer than the game's setting. Everything else the update does, the
// game's own update still does: with the clamp set or the timer disabled, or
// on any other timer object. In New Vegas the other timers, updated in the same
// frames, count the main timer's frame instead of sleeping one out again, and
// slow motion eases in and out at its speed at 60 frames a second.
namespace uht::gamebryo::frame_rate {

// The shortest physics step the unlock sets. A frame shorter than half of it
// (above 2000 fps) gets no physics step, and Havok carries its time on.
constexpr float kShortestPhysicsStep = 0.001f;

// The physics step for a frame `seconds` long: the frame, between the shortest
// step and `gameStep`, the setting as the game had it.
inline float PhysicsStep(double seconds, float gameStep) {
    if (seconds >= gameStep) return gameStep;
    if (seconds <= kShortestPhysicsStep) return kShortestPhysicsStep;
    return static_cast<float>(seconds);
}

// The step the game's update would count for `seconds`, before the multiplier:
// no floor, the game's cap.
inline double Counted(double seconds, unsigned capMs) {
    const double cap = capMs / 1000.0;
    return seconds > cap ? cap : seconds;
}

// New Vegas eases the multiplier into and out of slow motion by a tenth of itself a frame, whatever the
// frame's length, and stops at its target. `before` is what the last frame left and `after` what this
// one was handed: a tenth's change goes as it would at 60 frames a second, and any other is the game's.
inline float Eased(float before, float after, double seconds) {
    const double ratio = before > 0.0f ? static_cast<double>(after) / before : 1.0;
    if (seconds >= 1.0 / 60 || (std::fabs(ratio - 1.1) > 1e-5 && std::fabs(ratio - 0.9) > 1e-5)) return after;
    return static_cast<float>(before * std::pow(ratio, seconds * 60));
}

// What is beside the game that already unlocks its frame rate: each of `mods`
// (paths relative to the game's folder) that exists, and each of the timer
// functions the game imports (GetTickCount, Sleep, QueryPerformanceCounter)
// whose import slot no longer leads into Windows. Empty when nothing is.
std::vector<std::string> OtherFrameRateMods(const std::wstring& gameDir, const std::vector<std::string>& mods);

// Replaces the timer's update as described above and logs it. Throws when the
// hook cannot be made.
void Install(const Timer& timer);

}  // namespace uht::gamebryo::frame_rate
