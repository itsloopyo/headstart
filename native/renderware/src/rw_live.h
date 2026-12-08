// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "rw_find.h"
#include "rw_profile.h"
#include "rw_types.h"

// The game's values a profile names, read where its [[find]] shapes placed
// them. Every read checks the pages first; a value that cannot be read reads
// as nothing.
namespace uht::rw::live {

// The values to read, and the names the shapes found in the game's code.
void Set(std::map<std::string, profile::ValueSpec> values, find::Names found);

// The first capture `value` lies at that the shapes did not find, or its mask
// when that keeps no bits of the read; empty when all is found.
std::string Missing(const std::string& value);

// Where `name` lies now; 0 when a capture it lies at was not found, a hop
// reads null or a page is not there.
std::uintptr_t AddressOf(const std::string& name);
// The function a capture names; 0 when it was not found.
std::uintptr_t FunctionAddress(const std::string& name);
// What a capture holds (an offset, a constant), when it was found.
std::optional<std::uint32_t> Capture(const std::string& name);

// The value as a number (floats as they are, pointers as integers).
std::optional<double> Number(const std::string& name);
// A path's truth: non-zero, or one of the numbers it lists.
std::optional<bool> Truth(const profile::Path& path);

// True when any of the paths reads true.
bool AnyTruthy(const std::vector<profile::Path>& paths);
// True when every path reads true (and so when there are none).
bool AllTruthy(const std::vector<profile::Path>& paths);

// The reason of the first gate in the profile that holds the pose off now,
// or empty when none does.
std::string HeldBy(const profile::Profile& profile);

// A float value's address, when it can be written.
float* WritableFloat(const std::string& name);

// The profile with each part that reads a value or calls a function the
// shapes did not find taken out, each with a log line; `off` gets, for each
// shared feature taken out, why. A gate keeps its place and does what its
// `unreadable` says. Throws when the [camera] frame path's own values or
// functions were not found: there is no view without them.
profile::Profile Usable(const profile::Profile& p, std::map<std::string, std::string>& off);

// The fields the usable profile's [layout] keys found, for SetLayout.
Layout LayoutOf(const profile::Profile& usable);

// True once a live check failed; the hooks then only put back what they wrote.
bool Failed();
void Reject(const std::string& reason);

}  // namespace uht::rw::live
