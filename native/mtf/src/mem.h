// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "mtf_math.h"

// The game's memory read and written under SEH: an object the game freed a
// moment ago, or a page it never mapped, reads as false rather than faulting
// the game.
namespace uht::mtf::mem {

bool ReadU32(std::uintptr_t at, std::uint32_t& out);

// The size of a pointer in the game, which is the backend's own.
inline constexpr std::uintptr_t kPtr = sizeof(void*);

// A pointer of the game's.
bool ReadPtr(std::uintptr_t at, std::uintptr_t& out);

// A float, false when it is not finite.
bool ReadF(std::uintptr_t at, float& out);

// Three floats, false when one is not finite.
bool ReadV3(std::uintptr_t at, V3& out);
bool WriteV3(std::uintptr_t at, const V3& v);

// Three floats written with no guard, into a field read a moment before: a
// fault here is a bug, and is left to fault.
inline void StoreV3(std::uintptr_t at, const V3& v) {
    float* f = reinterpret_cast<float*>(at);
    f[0] = static_cast<float>(v.x);
    f[1] = static_cast<float>(v.y);
    f[2] = static_cast<float>(v.z);
}

// A 4x4 of floats, false when one is not finite.
bool ReadMatrix(std::uintptr_t at, std::array<float, 16>& out);
bool WriteMatrix(std::uintptr_t at, const std::array<float, 16>& m);

// A steady clock in milliseconds.
double NowMs();

}  // namespace uht::mtf::mem
