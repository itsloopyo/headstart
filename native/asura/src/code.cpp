// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "code.h"

#include <stdexcept>

#include <cameraunlock/memory/x86_decode.h>

namespace uht::asura::code {

namespace {

constexpr std::size_t kRead = 16;

}  // namespace

std::optional<Va> Insn::Absolute() const {
    if (!Memory()) return std::nullopt;
#ifdef _WIN64
    if (base != kRip) return std::nullopt;
    return next + static_cast<Va>(static_cast<std::intptr_t>(disp));
#else
    if (base != kNone || index != kNone) return std::nullopt;
    return static_cast<Va>(static_cast<std::uint32_t>(disp));
#endif
}

// Throws nothing: the frame split reads every return address on the game's
// stack through it once a frame, and must not raise an exception per slot.
std::optional<Insn> TryDecode(const Image& image, Va at) {
    if (!image.InCode(at) || !image.InImage(at, kRead)) return std::nullopt;
    cameraunlock::memory::Insn c;
#ifdef _WIN64
    const auto where = static_cast<std::uint32_t>(at - image.Base());
    // What hde64 calls an error stays refused, as it always has been: VEX,
    // whose operands discovery cannot see (vvvv is a register read), the 0F 38
    // and 0F 3A maps, and the opcodes invalid in 64-bit mode. Discovery's walks
    // stop there.
    if (!cameraunlock::memory::DecodeX64(static_cast<const std::uint8_t*>(image.Ptr(at)), kRead, where, c) || c.hde64_error)
        return std::nullopt;
#else
    const auto where = static_cast<std::uint32_t>(at);
    if (!cameraunlock::memory::DecodeX86(static_cast<const std::uint8_t*>(image.Ptr(at)), kRead, where, c)) return std::nullopt;
#endif
    Insn i;
    i.at = at;
    i.next = at + c.len;
    i.opcode = c.opcode;
    // The byte after 0x0F: the 0F 38 and 0F 3A maps are named by it.
    i.opcode2 = c.map == 2 ? 0x38 : c.map == 3 ? 0x3A : c.opcode2;
    i.rexW = c.rex_w;
    i.prefix66 = c.opsize16;
    i.prefixF3 = c.rep == 0xF3;
    i.prefixF2 = c.rep == 0xF2;
    i.modrm = c.has_modrm;
    if (i.modrm) {
        i.mod = c.mod;
        i.reg = c.reg;
        i.rm = c.rm;
        i.base = c.base;
        i.index = c.index;
        i.disp = static_cast<std::int32_t>(c.disp);
    } else if ((i.opcode >= 0x50 && i.opcode <= 0x5F) || (i.opcode >= 0xB8 && i.opcode <= 0xBF) ||
               (i.opcode >= 0x91 && i.opcode <= 0x97)) {
        i.reg = (i.opcode & 7) | (c.rex_b ? 8 : 0);
    }
    if (c.relative) {
        // Core's target is in the 32 bits `where` is in; the distance is exact in them.
        i.target = i.next + static_cast<Va>(static_cast<std::intptr_t>(static_cast<std::int32_t>(c.target - (where + c.len))));
    } else {
        i.hasImm = c.has_imm;
        i.imm = c.imm;
        i.immRaw = c.imm_raw;
    }
    return i;
}

Insn Decode(const Image& image, Va at) {
    if (!image.InCode(at) || !image.InImage(at, kRead)) throw std::runtime_error("no code at " + source::Hex(at));
    const std::optional<Insn> i = TryDecode(image, at);
    if (!i) throw std::runtime_error("code at " + source::Hex(at) + " does not decode");
    return *i;
}

}  // namespace uht::asura::code
