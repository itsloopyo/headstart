// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// Guarded reads of the game's heap, which frees its objects when it likes.
namespace uht::evolution::memscan {

// The page is committed, readable and writable, and no stack's guard page:
// touching one would take the guard off another thread's stack.
bool Readable(std::uintptr_t a);

// The game frees its objects when it likes, so a page found readable may be
// gone by the time it is read.
bool Read(std::uintptr_t a, std::uint32_t& out);
bool ReadByte(std::uintptr_t a, std::uint8_t& out);

}  // namespace uht::evolution::memscan
