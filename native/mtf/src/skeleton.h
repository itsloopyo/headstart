// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <vector>

// A uModel's skeleton, found in the model's object by its shape, since no
// field the class registers names it. The model holds a pointer to an array
// of uModel::Joint, each starting with one of Joint's vtables, a fixed stride
// apart; each joint holds its world matrix, a 4x4 of floats whose last column
// is (0, 0, 0, 1); and the model holds a pointer to a table of 256 bytes, one
// for each joint number the model's file gives (MT Framework's bone ids), that
// is the index of the joint with that number or 0xFF where none has it.
//
// Resident Evil 5's Chris (re5dx9.exe, read 2026-11-06): 138 joints 0x90
// apart, the world matrix 0x50 into each, the array at model+0x318 and the
// table at model+0x31C; joint number 3 is the neck and 4 the head, at the
// base of the skull.
// Resident Evil 6's Leon (BH6.exe, read 2026-11-08): 45 joints 0xA0 apart in
// the body model (the head is a model of its own), the world matrix 0x10 into
// each, the array at model+0x394; the parent is the byte at +0x91, the joint
// number at +0x93, and numbers 3 and 4 are again the neck and the head.
namespace uht::mtf::skeleton {

struct Skeleton {
    std::uintptr_t model = 0;
    std::uintptr_t joints = 0;
    std::uint32_t stride = 0;
    std::uint32_t count = 0;
    // Where a joint's world matrix is in it.
    std::uint32_t matrixAt = 0;
    std::uintptr_t numbers = 0;
};

// Where a world matrix's translation row is in it.
inline constexpr std::uint32_t kTranslationAt = 48;

// How far into a model and into a joint the search looks.
inline constexpr std::uint32_t kModelSpan = 0x1000, kMostStride = 0x200, kMostJoints = 255;

// The skeleton of the model at `model`, or nothing when its object holds none
// of this shape. `jointVtables` are uModel::Joint's and its subclasses'.
std::optional<Skeleton> Find(std::uintptr_t model, const std::set<std::uintptr_t>& jointVtables);

// The index of the joint with number `number`, or nothing when the model has none.
std::optional<std::uint32_t> IndexOf(const Skeleton& s, int number);

// The joint's world position (its matrix's translation), in the world's
// centimetres; false when unreadable or not finite.
bool WorldPosition(const Skeleton& s, std::uint32_t index, double out[3]);

// Each joint's parent index, -1 for a root, read from the byte in each joint
// that holds it: the one byte of the joint where the first joint has none
// (0xFF), every other joint's parent comes before it, few are roots, and each
// joint is within kParentReachCm of its parent. Only where no byte reads that
// way, up to kMostTrailingRoots roots at the end of the array, fewer than the
// joints before them, are not counted: Monster Hunter: World's hunter has 116
// joints 0xC0 apart, the parent at +0xA4, and the last five are roots, one at
// the head and one at the world's origin (MonsterHunterWorld.exe, read
// 2026-11-12). The bytes
// after the vtable up to kParentHead are looked at first (Resident Evil 5
// keeps it there), the rest of the joint only when none of those reads that
// way (Resident Evil 6).
// Nothing when no byte, or more than one in the bytes looked at, reads that
// way. A parent always comes before its children, as the model's file orders
// them.
inline constexpr std::uint32_t kParentHead = 0x10, kMostRoots = 4, kMostTrailingRoots = 8;
inline constexpr double kParentReachCm = 100.0;
std::optional<std::vector<int>> Parents(const Skeleton& s);

// The joint's object.
inline std::uintptr_t Joint(const Skeleton& s, std::uint32_t index) { return s.joints + std::uintptr_t{index} * s.stride; }

}  // namespace uht::mtf::skeleton
