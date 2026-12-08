// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#include "hde/hde64.h"
#include <cameraunlock/memory/memory_view.h>

// What discovery and the registration scan read x64 code with.
namespace uht::hpl3::code {

struct Insn {
    std::uintptr_t at = 0;
    hde64s h{};
};

inline constexpr int kRcx = 1, kRdx = 2, kRsp = 4, kRbp = 5;
// What a call leaves undefined under the Microsoft x64 convention: rax, rcx, rdx, r8 to r11.
inline constexpr int kVolatile[] = {0, 1, 2, 8, 9, 10, 11};

// The ModRM byte's reg field and its rm field as a register, REX bits included.
inline int RegField(const hde64s& h) { return h.modrm_reg | (h.rex_r << 3); }
inline int RmField(const hde64s& h) { return h.modrm_rm | (h.rex_b << 3); }

// The register a `mov r, imm` (B8+r) writes.
inline int OpcodeRegister(const hde64s& h) { return (h.opcode & 7) | (h.rex_b << 3); }

// A memory operand's displacement, sign-extended; zero for mod 0. Not for a
// RIP-relative operand, nor for mod 0 with a SIB base of rbp.
inline std::int64_t Displacement(const hde64s& h) {
    return h.modrm_mod == 0   ? 0
           : h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8)
                              : static_cast<std::int32_t>(h.disp.disp32);
}

// Where a `call rel32` or `jmp rel32` goes.
inline std::uintptr_t Rel32Target(const Insn& i) {
    return i.at + i.h.len + static_cast<std::int64_t>(static_cast<std::int32_t>(i.h.imm.imm32));
}

// A RIP-relative memory operand's address.
inline std::optional<std::uintptr_t> RipTarget(const Insn& i) {
    const hde64s& h = i.h;
    if (!(h.flags & F_MODRM) || h.modrm_mod != 0 || h.modrm_rm != 5) return std::nullopt;
    return i.at + h.len + static_cast<std::int64_t>(static_cast<std::int32_t>(h.disp.disp32));
}

// Up to `max` instructions from `fn`, stopping after a return; fewer where the
// bytes stop decoding.
inline std::vector<Insn> Head(const cameraunlock::memory::Memory& mem, std::uintptr_t fn, int max) {
    constexpr std::size_t kSpan = 0x100;
    std::vector<Insn> out;
    // hde64 may look up to 15 bytes past an instruction's start.
    std::uint8_t b[kSpan + 16];
    std::memset(b, 0xCC, sizeof(b));
    if (!mem.Read(fn, b, kSpan)) {
        // The function may sit at the end of the readable code.
        for (std::size_t i = 0; i < kSpan; ++i)
            if (!mem.Read(fn + i, b + i, 1)) break;
    }
    for (std::size_t i = 0; i < kSpan && static_cast<int>(out.size()) < max;) {
        Insn insn{fn + i, {}};
        const unsigned len = hde64_disasm(b + i, &insn.h);
        if (!len || (insn.h.flags & F_ERROR)) break;
        out.push_back(insn);
        i += len;
        if (insn.h.opcode == 0xC3) break;
    }
    return out;
}

// The bytes of `r`, a page that cannot be read left as zeros.
inline std::vector<std::uint8_t> Bytes(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::Range& r) {
    std::vector<std::uint8_t> out(r.end - r.begin);
    constexpr std::size_t kPage = 0x1000;
    for (std::size_t at = 0; at < out.size(); at += kPage) {
        const std::size_t n = std::min(kPage, out.size() - at);
        if (!mem.Read(r.begin + at, out.data() + at, n)) std::fill_n(out.data() + at, n, std::uint8_t{0});
    }
    return out;
}

// Every place in the code that may be a RIP-relative operand, with the address
// it would point at: a byte scan, so it also visits bytes that are not an
// instruction's ModRM. `b` holds `r`'s bytes. A ModRM byte with no immediate
// after it ends its instruction four bytes on, as every read of a constant does.
template <class F>
void EachRipReference(const cameraunlock::memory::Range& r, const std::vector<std::uint8_t>& b, F f) {
    for (std::size_t i = 0; i + 5 <= b.size(); ++i) {
        if ((b[i] & 0xC7) != 0x05) continue;
        std::int32_t disp;
        std::memcpy(&disp, &b[i + 1], 4);
        f(r.begin + i, r.begin + i + 5 + static_cast<std::int64_t>(disp));
    }
}

}  // namespace uht::hpl3::code
