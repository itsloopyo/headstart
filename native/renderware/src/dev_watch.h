// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

// Dev builds only (UHT_DEV_INPUT): hardware data breakpoints on the game's
// threads, to find the code that reads or writes a value without reading the
// executable. A peek line "watch <hex address> <1|2|4> <w|rw> <ms>" sets one;
// up to four lines run together for the longest of their times.
namespace uht::rw::dev::watch {

// Runs the watches and returns the report: each instruction that touched a
// watched value (the address after it), how often, the frames it touched it
// in, and the return addresses above it on the stack with the call each one
// returns from. With `sequence`, the order of the hits within two frames,
// with the frame's Present, BeginScene and vertex shader constant uploads.
std::string Run(const std::vector<std::string>& lines, bool sequence);

// Called from the device hooks while a watch runs.
void Event(int kind, unsigned detail);
constexpr int kPresent = 8, kBeginScene = 9, kVsConstants = 10;

}  // namespace uht::rw::dev::watch
