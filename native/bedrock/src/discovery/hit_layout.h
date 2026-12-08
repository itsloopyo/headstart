// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "image_scan.h"

namespace uht::bedrock::discovery {

// Where a HitResult keeps what the mod reads of it, read off the game's own
// inlined HitResult(start, end) for a ray that hit nothing:
//   mov [out + Start], *start       12 bytes
//   ray stores to [out + Ray]       12 bytes, end - start
//   mov dword [out + Kind], Nothing
//   mov byte [out + Kind + 4], 0    the face
//   mov qword [out + Block], 0 / mov dword [out + Block + 8], 0
//   mov [out + Position], *end      12 bytes
struct HitLayout {
    std::uint32_t Start = 0;
    std::uint32_t Ray = 0;
    std::uint32_t Kind = 0;
    std::uint32_t Block = 0;
    std::uint32_t Position = 0;
    // The kind of a pick that hit nothing.
    std::int32_t Nothing = 0;

    bool operator==(const HitLayout&) const = default;
    // The bytes from the start of the HitResult that hold all five fields.
    std::size_t Bytes() const;
};

// The layout the inlined miss whose kind store, mov dword [out + disp8], imm32,
// starts at `at` in the `available` bytes of `code` writes, or nothing when
// the code there is not one.
std::optional<HitLayout> DecodeMissedHit(const unsigned char* code, std::size_t available, std::size_t at);

// What code does first with the HitResult a getter called through a vtable
// returns, at a call mov rax, [rax + Slot]; ... call [rip + guard]:
//   Kind:  mov dword [rax + Field], Value, which a pick that turns out to hit
//          nothing writes
//   Block: lea rdx, [rax + Field], the BlockPos argument of a call through the
//          vtable of another object, whose result is then read at +Value:
//          getBlock(pos), and the Block's BlockLegacy
struct HitUse {
    enum class What { Kind, Block };
    std::uint32_t Slot = 0;
    What Use = What::Kind;
    std::uint32_t Field = 0;
    std::uint32_t Value = 0;
};

// The use at `at` in the `available` bytes of `code`, where the vtable load
// starts, or nothing when the code there is not one of the two.
std::optional<HitUse> DecodeHitUse(const unsigned char* code, std::size_t available, std::size_t at);

struct HitEvidence {
    // Empty when no inlined miss reads as one, or two disagree.
    std::optional<HitLayout> Layout;
    std::vector<HitUse> Uses;
};

// Every inlined miss and every use in .text, in one pass.
HitEvidence ResolveHitEvidence(const ModuleImage& image);

// The layout, when the uses of the getter behind vtable slot `slot` agree with
// it: at least one stores Nothing at Kind and one looks up the block at Block,
// and no use of that slot reads either field elsewhere.
bool ConfirmHitLayout(const HitEvidence& evidence, std::uint32_t slot, HitLayout& out);

}  // namespace uht::bedrock::discovery
