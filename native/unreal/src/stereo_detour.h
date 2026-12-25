// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

namespace uht::eyes {

// Puts `detour` into the code of a function that is called by its address, still switched off. Answers what calls the function
// past it: `round`, where the detour is there already.
std::uintptr_t DetourInPlace(std::uintptr_t function, void* detour, std::uintptr_t round, const char* name);

// Answers why it was not switched, or nothing.
std::string SwitchInPlace(std::uintptr_t function, bool on, const char* name);

}  // namespace uht::eyes
