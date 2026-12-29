// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// [frame_rate]: the game's frame timer and its physics step, found in a copy
// of the mapped image by what the code does with them, never by address.
//
// The frame timer of Fallout 3 and New Vegas counts whole milliseconds from
// GetTickCount, which moves in steps of about 15.6 ms, and a frame shorter than
// its floor (10 ms) is held there with Sleep and counted as the floor. The
// timer is the object whose clamp the clamp setting's reader writes (0 for
// none); its update is the method called on it that bounds the step between the
// floor and a cap and sleeps out the rest of a short frame.
//
// Fallout 3's reader stores the clamp into the timer itself, and the main loop
// calls the update on it. New Vegas hands the setting to a method of the timer
// that stores it, and its main loop calls a method that asks GetTickCount and
// then calls the update. New Vegas also puts the update on timers of its menus
// and HUD, once a frame and more, on its main thread and its AI threads, and each
// of those sleeps out a short frame again.
//
// The physics step setting (fMaxTime:HAVOK) is the fixed step the Havok
// scheduler steps by: a frame shorter than half of it gets no physics step.
// The game's own timer never counts less than its floor, so that takes frames
// the unlock counts at their own length (under 8 ms at the game's 0.016).
namespace uht::gamebryo::frame_rate {

// Where the update keeps what it reads and writes in the timer (checked by Find):
// +0x00 is in both games a byte, the disable count; while above 0 the step is 0.
constexpr std::uint32_t kDisabled = 0x00;
struct Fields {
    std::uint32_t clamp = 0;         // float: the clamped frame length in milliseconds, 0 when the frame rate runs free
    std::uint32_t step = 0;          // float: the step, seconds times the multiplier, which the game reads
    std::uint32_t realStep = 0;      // float: the step before the multiplier; 0 where the timer keeps none
    std::uint32_t elapsedMs = 0;     // u32: milliseconds since the timer started, which the game reads
    std::uint32_t startTick = 0;     // u32: the GetTickCount the timer started at
    std::uint32_t noTimePassed = 0;  // byte: set when no millisecond passed since the last frame
};
constexpr Fields kFallout3Fields{0x04, 0x0C, 0, 0x10, 0x14, 0x19};
constexpr Fields kNewVegasFields{0x04, 0x0C, 0x10, 0x14, 0x18, 0x1D};

struct Timer {
    // Absolute addresses in the running image.
    std::uint32_t timer = 0;       // the timer object the main loop updates
    std::uint32_t update = 0;      // its update: void __thiscall (timer, GetTickCount())
    std::uint32_t multiplier = 0;  // the global time multiplier the update scales the step by
    std::uint32_t physicsStep = 0; // the physics step setting's float value
    std::uint32_t floorMs = 0;     // the shortest frame the update counts, and sleeps up to
    std::uint32_t capMs = 0;       // the longest frame it counts
    bool othersEachFrame = false; // the game updates other timers too in the frames it draws
    bool easesEachFrame = false;   // the game eases the multiplier by a tenth ahead of each update
    Fields fields;
};

// `clampSetting` and `stepSetting` are settings' full names
// ("iFPSClamp:General", "fMaxTime:HAVOK"), and `settingValue` is where a
// setting keeps its value (Layout::settingValue). False with `why` set when
// anything is missing, not the only candidate, or not of the shape described above.
bool Find(const std::uint8_t* image, std::size_t size, std::uint32_t base, const std::string& clampSetting,
          const std::string& stepSetting, std::uint32_t settingValue, Timer& out, std::string& why);

}  // namespace uht::gamebryo::frame_rate
