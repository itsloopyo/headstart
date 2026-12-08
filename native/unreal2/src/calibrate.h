// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "reflection.h"

// Measures the object layout of a running Unreal Engine 1 or 2 game. Every
// build keeps its names in one array whose first entries are the hard-coded
// property type names, keeps every object in one array, and declares
// UObject's own Outer, Name and Class as script
// properties of Core.Object. So the layout is measured on the objects
// themselves and then checked against those declarations, with no offset taken
// from a table: stock UE2 keeps a 4-byte FName and BioShock's engine an 8-byte one.
namespace uht::ue2 {

struct Span {
    std::uintptr_t begin = 0, end = 0;
};

struct Calibration {
    std::optional<Layout> layout;
    std::string why;
    // The engine has not made what calibration reads yet (a game still on its
    // splash screen); worth asking again.
    bool retry = false;
};

// Where the engine keeps its name array and its object array: the 12 bytes
// of each TArray where Core.dll exports them, else the pages of the executable
// Core is linked into that are writable now, searched for them.
Calibration Calibrate(const std::vector<Span>& names, const std::vector<Span>& objects);

}  // namespace uht::ue2
