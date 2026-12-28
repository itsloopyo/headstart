// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <cstdint>

namespace uht::saber::gs {

// A hook at `at`, between two instructions of a function: while `*skip` is set the function goes on at `to`. No register and no
// flag that the next instruction reads is changed, so `at` has to begin with one that sets the flags or reads none. It throws
// where the hook cannot be made, and is to be enabled by its address like any other.
void MakeSkip(void* at, const void* to, const std::uint8_t* skip, const char* what);

}  // namespace uht::saber::gs
