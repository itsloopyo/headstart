// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <cameraunlock/memory/x86_decode.h>

#include "image.h"

// The instruction shapes discovery matches in the game's code, and the walks
// back through a function that say what set a register. Shared by the
// discovery steps (discover_*.cpp); not part of discover.h.
namespace uht::nd::found {

using ::cameraunlock::memory::Insn;

inline constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRbx = 3, kRsp = 4, kRbp = 5, kRsi = 6, kRdi = 7, kR8 = 8, kR9 = 9;

// The frame's parameters are a large object; what the job keeps in them is well into it.
inline constexpr std::int64_t kFrameFieldAtLeast = 0x1000;

inline bool IsCall(const Insn& i) { return i.opcode == 0xE8 && i.relative; }
inline bool IsJe(const Insn& i) { return (i.opcode == 0x74 || (i.opcode == 0x0F && i.map == 1 && i.opcode2 == 0x84)) && i.relative; }

// mov qword ptr [base + disp], src
inline bool IsStoreQword(const Insn& i, int src) {
    return i.opcode == 0x89 && i.rex_w && i.HasMemory() && i.base != Insn::kRip && i.index == Insn::kNone && i.reg == src;
}

// mov dst, qword ptr [base + disp]
inline bool IsLoadQword(const Insn& i, int dst, int base, std::int64_t disp) {
    return i.opcode == 0x8B && i.rex_w && i.reg == dst && i.IsMem(base) && i.disp == disp;
}

inline bool IsTestSelf(const Insn& i, int r) { return i.opcode == 0x85 && i.rex_w && i.has_modrm && i.mod == 3 && i.reg == r && i.rm == r; }

// A 16-byte vector load into xmm`x` (vmovups, vmovaps, vmovdqu, vmovdqa).
inline bool IsVecLoad(const Insn& i, int x) {
    return i.vex && i.map == 1 && (i.opcode2 == 0x10 || i.opcode2 == 0x28 || i.opcode2 == 0x6F) && i.HasMemory() && i.reg == x;
}

// A 16-byte vector store of xmm`x` (vmovups, vmovaps, vmovdqu, vmovdqa).
inline bool IsVecStore(const Insn& i, int x) {
    return i.vex && i.map == 1 && (i.opcode2 == 0x11 || i.opcode2 == 0x29 || i.opcode2 == 0x7F) && i.HasMemory() && i.reg == x;
}

inline bool IsLea(const Insn& i, int dst) { return i.opcode == 0x8D && i.rex_w && i.HasMemory() && i.reg == dst; }

inline bool IsNonVolatile(int r) { return r == kRbx || r == kRbp || r == kRsi || r == kRdi || r >= 12; }

inline bool IsZeroing(const Insn& i, int reg) {
    return !i.vex && (i.opcode == 0x33 || i.opcode == 0x31) && i.has_modrm && i.mod == 3 && i.reg == reg && i.rm == reg;
}

// Whether `i` sets `reg` outright: `lea reg, [...]`, `mov reg, r64` or `mov reg32, imm32`.
bool Sets(const Insn& i, int reg);

// Whether `i` may change `reg`: anything naming it other than as an address, a store's source, or a compare's
// or test's operand, and the one-byte forms that name it in the opcode (pop, xchg with rax).
bool MayWrite(const Insn& i, int reg);

// The instruction before `k` that sets `reg` (Sets), stepping over instructions that only read it, and over
// calls when `reg` is one a call keeps. Nothing when anything else may change it first.
std::optional<std::size_t> SetterOf(const std::vector<Insn>& code, std::size_t k, int reg);

// The register a 64-bit `mov r64, r64` writes.
std::optional<int> MovDestination(const Insn& i);

// The register `mov reg, src` copies, when `i` is one.
std::optional<int> CopiedFrom(const Insn& i, int reg);

// The RIP-relative address `reg` holds at `call`, set straight by a lea or copied from a register a lea set.
std::optional<std::uint32_t> RipArg(const std::vector<Insn>& code, std::size_t call, int reg);

// The 32-bit immediate a `mov r32, imm` before `k` puts in `reg`, with nothing between changing it.
std::optional<std::uint32_t> ImmediateIn(const std::vector<Insn>& code, std::size_t k, int reg);
// The 32-bit immediate a `mov dword [rsp + disp], imm` before `k` stores at [rsp + `disp`], with nothing between
// storing there.
std::optional<std::uint32_t> ImmediateStoredAt(const std::vector<Insn>& code, std::size_t k, std::int64_t disp);

// The one function whose code holds a RIP-relative reference to the NUL-ended string `text`. Throws for none or
// several.
std::uint32_t OnlyFunctionNaming(const Image& image, const char* text);

}  // namespace uht::nd::found
