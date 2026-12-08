// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// [frame_rate]: the game's frame timer and its physics step, found in a copy
// of the mapped image by what the code does with them, never by address.
//
// Fallout 3's frame timer counts whole milliseconds from GetTickCount, which
// moves in steps of about 15.6 ms, and a frame shorter than its floor (10 ms)
// is held there with Sleep and counted as the floor. The timer is the object
// whose clamp the clamp setting's reader writes (0 for none);
// its update is the method called on it that bounds the step between the
// floor and a cap and sleeps out the rest of a short frame.
//
// The physics step setting (fMaxTime:HAVOK) is the fixed step the Havok
// scheduler steps by: a frame shorter than half of it gets no physics step.
// The game's own timer never counts less than its floor, so that takes frames
// the unlock counts at their own length (under 8 ms at the game's 0.016).
namespace uht::gamebryo::frame_rate {

struct Timer {
    // Absolute addresses in the running image.
    std::uint32_t timer = 0;       // the timer object the main loop updates
    std::uint32_t update = 0;      // its update: void __thiscall (timer, GetTickCount())
    std::uint32_t multiplier = 0;  // the global time multiplier the update scales the step by
    std::uint32_t physicsStep = 0; // the physics step setting's float value
    std::uint32_t floorMs = 0;     // the shortest frame the update counts, and sleeps up to
    std::uint32_t capMs = 0;       // the longest frame it counts
};

// The update's fields, as its code reads and writes them (checked by Find):
// +0x00 byte  a disable count; while above 0 the step is 0
// +0x04 float the clamped frame length in milliseconds, 0 when the frame rate runs free
// +0x0C float the step, seconds times the multiplier, which the game reads
// +0x10 u32   milliseconds since the timer started, which the game reads
// +0x14 u32   the GetTickCount the timer started at
// +0x19 byte  set when no millisecond passed since the last frame
constexpr std::uint32_t kDisabled = 0x00, kClamp = 0x04, kStep = 0x0C, kElapsedMs = 0x10, kStartTick = 0x14,
                        kNoTimePassed = 0x19;

// `clampSetting` and `stepSetting` are settings' full names
// ("iFPSClamp:General", "fMaxTime:HAVOK"), and `settingValue` is where a
// setting keeps its value (Layout::settingValue). False with `why` set when
// anything is missing, not the only candidate, or not of the shape described above.
bool Find(const std::uint8_t* image, std::size_t size, std::uint32_t base, const std::string& clampSetting,
          const std::string& stepSetting, std::uint32_t settingValue, Timer& out, std::string& why);

}  // namespace uht::gamebryo::frame_rate
