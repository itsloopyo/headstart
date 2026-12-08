// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_discovery.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <vector>

#include "dunia_code.h"
#include "hde/hde64.h"

namespace uht::dunia {
namespace {

// `setne al; mov [rdx+0x20], eax`: the builder stores whether the source camera
// is anything but a perspective one into the render camera, early on. SETcc
// ignores the ModRM reg field, and Far Cry New Dawn's FC_m64.dll
// writes this setne as 0F 95 D0 (reg 2) where a compiler writes 0F 95 C0, so
// any reg field is taken.
constexpr std::size_t kAnchorSize = 6;
bool AnchorAt(const std::uint8_t* p) {
    return p[0] == 0x0F && p[1] == 0x95 && (p[2] & 0xC7) == 0xC0 && p[3] == 0x89 && p[4] == 0x42 && p[5] == 0x20;
}
// Calls `found` with the offset of each anchor that starts in data[0, n).
template <typename F>
void EachAnchor(const std::uint8_t* data, std::size_t n, F&& found) {
    for (std::size_t i = 0; i + kAnchorSize <= n; ++i)
        if (data[i] == 0x0F && AnchorAt(data + i)) found(i);
}

// How far before the anchor the function may start (0x1e in Far Cry 4, 0x3b
// in Far Cry 5, 0x4a in Far Cry 6) and how much of it is read.
constexpr std::size_t kMaxPrologue = 0x100;
constexpr std::size_t kBodyBytes = 0x400;

bool Padding(std::uint8_t b) { return b == 0xCC || b == 0xC3 || b == 0x90; }

using Regs = std::uint16_t;  // a bit per general register, rax = 0 .. r15 = 15
constexpr Regs Bit(unsigned r) { return static_cast<Regs>(1u << r); }

struct Operand {
    bool memory = false;  // a plain [base + disp]
    Regs addressed = 0;   // the registers in any memory operand's address
    unsigned base = 0;
    std::int32_t disp = 0;
};

// The r/m operand. Only [base + disp] is `memory`; an indexed or RIP-relative
// one names its registers in `addressed` alone.
Operand RmOperand(const hde64s& hs) {
    Operand o;
    if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3) return o;
    unsigned base = hs.modrm_rm;
    if (base == 4) {
        if (!(hs.flags & F_SIB)) return o;
        const bool noBase = hs.modrm_mod == 0 && hs.sib_base == 5;
        if (!noBase) o.addressed |= Bit(hs.sib_base | (hs.rex_b << 3));
        if (hs.sib_index != 4 || hs.rex_x) {
            o.addressed |= Bit(hs.sib_index | (hs.rex_x << 3));
            return o;
        }
        if (noBase) return o;
        base = hs.sib_base;
    } else if (hs.modrm_mod == 0 && base == 5) {
        return o;  // rip-relative
    }
    o.memory = true;
    o.base = base | (hs.rex_b << 3);
    o.addressed = Bit(o.base);
    if (hs.flags & F_DISP8) o.disp = static_cast<std::int8_t>(hs.disp.disp8);
    else if (hs.flags & F_DISP32) o.disp = static_cast<std::int32_t>(hs.disp.disp32);
    return o;
}

unsigned RegField(const hde64s& hs) { return hs.modrm_reg | (hs.rex_r << 3); }
unsigned RmReg(const hde64s& hs) { return hs.modrm_rm | (hs.rex_b << 3); }

}  // namespace

std::uintptr_t StartBefore(const cameraunlock::memory::Memory& mem, std::uintptr_t hit, std::size_t maxBack) {
    // The window back from the hit, cut to what reads: a function near the
    // start of a section has less before it.
    std::size_t span = maxBack + 2;
    std::vector<std::uint8_t> bytes(span);
    while (span > 2 && !mem.Read(hit - span, bytes.data(), span)) span = span > 18 ? span - 16 : 2;
    if (span <= 2) return 0;
    bytes.resize(span);
    maxBack = span - 2;
    const std::uintptr_t from = hit - span;
    for (std::size_t back = 1; back <= maxBack; ++back) {
        const std::size_t at = bytes.size() - back;  // index of the candidate start
        if (!(bytes[at - 1] == 0xCC || bytes[at - 1] == 0xC3) || !Padding(bytes[at - 2])) continue;
        // The instructions from here have to land on the anchor exactly.
        std::size_t pos = at;
        while (pos < bytes.size()) {
            hde64s hs{};
            std::array<std::uint8_t, 16> ins{};
            if (!mem.Read(from + pos, ins.data(), ins.size())) return 0;
            if (hde64_disasm(ins.data(), &hs) == 0 || (hs.flags & F_ERROR)) break;
            pos += hs.len;
        }
        if (pos == bytes.size()) return from + at;
    }
    return 0;
}

std::uintptr_t StartAfterNopBefore(const cameraunlock::memory::Memory& mem, std::uintptr_t hit, std::size_t maxBack) {
    // The nops that end on their last byte: nop dword [rax+rax*1+0] (with any
    // 66 or 2e prefixes in front), nop dword [rax+0], nop dword [rax+rax*1+0]
    // short, nop dword [rax+0] short, nop dword [rax], and the one-byte nop.
    static const std::vector<std::vector<std::uint8_t>> kNopEnds = {
        {0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00}, {0x0F, 0x1F, 0x80, 0x00, 0x00, 0x00, 0x00},
        {0x0F, 0x1F, 0x44, 0x00, 0x00}, {0x0F, 0x1F, 0x40, 0x00}, {0x0F, 0x1F, 0x00}, {0x90}};
    for (std::uintptr_t start = (hit - 1) & ~std::uintptr_t{15}; start + maxBack >= hit && start > 16; start -= 16) {
        std::array<std::uint8_t, 8> before{};
        if (!mem.Read(start - before.size(), before.data(), before.size())) return 0;
        const bool afterNop = std::any_of(kNopEnds.begin(), kNopEnds.end(), [&](const std::vector<std::uint8_t>& nop) {
            return std::equal(nop.begin(), nop.end(), before.end() - static_cast<std::ptrdiff_t>(nop.size()));
        });
        if (!afterNop) continue;
        std::uintptr_t pos = start;
        while (pos < hit) {
            hde64s hs{};
            std::array<std::uint8_t, 16> ins{};
            if (!mem.Read(pos, ins.data(), ins.size())) return 0;
            if (hde64_disasm(ins.data(), &hs) == 0 || (hs.flags & F_ERROR)) break;
            pos += hs.len;
        }
        if (pos == hit) return start;
    }
    return 0;
}

namespace {

// hde64 decodes no three-byte opcode (0F 38 and 0F 3A), and Far Cry 6's
// builder holds blendvps (66 0F 38 14, FC_m64d3d12.dll 0x5876c3). Each is
// decoded as the two-byte opcode with the same operands, 0F 10 (ModRM) and
// 0F 70 (ModRM and an imm8), one byte shorter, and kept as 0F 38 or 0F 3A.
// None of them writes a pointer the builder's walk follows. 0 when the bytes
// do not decode.
unsigned Disasm(const std::uint8_t* p, hde64s& hs) {
    if (hde64_disasm(p, &hs) != 0 && !(hs.flags & F_ERROR)) return hs.len;
    std::size_t at = 0;
    while (at < 4 && (p[at] == 0x66 || p[at] == 0xF2 || p[at] == 0xF3 || p[at] == 0x2E || p[at] == 0x3E || p[at] == 0x26 || p[at] == 0x64 ||
                      p[at] == 0x65 || p[at] == 0x36 || p[at] == 0x67))
        ++at;
    if ((p[at] & 0xF0) == 0x40) ++at;
    if (p[at] != 0x0F || (p[at + 1] != 0x38 && p[at + 1] != 0x3A)) return 0;
    std::array<std::uint8_t, 16> two{};
    std::memcpy(two.data(), p, at + 1);
    two[at + 1] = p[at + 1] == 0x38 ? 0x10 : 0x70;
    std::memcpy(two.data() + at + 2, p + at + 3, two.size() - at - 2);
    const std::uint8_t op2 = p[at + 1];
    if (hde64_disasm(two.data(), &hs) == 0 || (hs.flags & F_ERROR)) return 0;
    hs.opcode2 = op2;
    hs.len = static_cast<std::uint8_t>(hs.len + 1);
    return hs.len;
}

// How many bytes an instruction's memory operand reads, rounded up where the
// form is not one listed: a longer copy only costs bytes.
std::int32_t ReadWidth(const hde64s& hs) {
    const unsigned op = hs.opcode;
    if (op != 0x0F) {
        if (op == 0x8A || op == 0x88 || op == 0x38 || op == 0x3A || op == 0x84 || op == 0xF6 || op == 0xC6 || op == 0x80) return 1;
        if (op >= 0xD8 && op <= 0xDF) return 16;  // x87, up to a ten-byte real
        if (op == 0xFF && hs.modrm_reg >= 2) return 8;  // call, jmp or push through memory
        return hs.rex_w ? 8 : hs.p_66 ? 2 : 4;
    }
    const unsigned op2 = hs.opcode2;
    if (op2 == 0xB6 || op2 == 0xBE) return 1;
    if (op2 == 0xB7 || op2 == 0xBF) return 2;
    const bool scalar = op2 == 0x10 || op2 == 0x11 || op2 == 0x2A || op2 == 0x2C || op2 == 0x2D || op2 == 0x2E || op2 == 0x2F ||
                        (op2 >= 0x51 && op2 <= 0x5F && op2 != 0x5B) || op2 == 0xC2;
    if (hs.p_rep == 0xF3) return scalar ? 4 : op2 == 0x7E || op2 == 0xE6 ? 8 : 16;
    if (hs.p_rep == 0xF2) return scalar || op2 == 0x12 ? 8 : 16;
    if (op2 == 0x12 || op2 == 0x13 || op2 == 0x16 || op2 == 0x17 || (hs.p_66 && op2 == 0xD6)) return 8;
    if (hs.p_66 && (op2 == 0x6E || op2 == 0x7E)) return hs.rex_w ? 8 : 4;
    if (!hs.p_66 && (op2 == 0x2E || op2 == 0x2F)) return 4;  // ucomiss, comiss
    if (hs.p_66 && (op2 == 0x2E || op2 == 0x2F)) return 8;   // ucomisd, comisd
    return 16;
}

// The general registers an instruction writes, besides a register copy or a
// lea, which the builder's walk follows itself. What it does not know is not
// a write: a register taken for the source camera that is not one any more
// only makes the copy longer.
Regs Written(const hde64s& hs) {
    const unsigned op = hs.opcode;
    const bool modrm = hs.flags & F_MODRM;
    const Regs reg = modrm ? Bit(RegField(hs)) : Regs{0};
    const Regs rm = modrm && hs.modrm_mod == 3 ? Bit(RmReg(hs)) : Regs{0};
    const Regs named = Bit((op & 7) | (hs.rex_b << 3));
    if (op == 0x0F) {
        const unsigned op2 = hs.opcode2;
        if (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF || op2 == 0xAF || (op2 >= 0x40 && op2 <= 0x4F) || op2 == 0x50 ||
            op2 == 0xC5 || op2 == 0xD7 || op2 == 0xBC || op2 == 0xBD || op2 == 0xB8 || op2 == 0x2C || op2 == 0x2D)
            return reg;
        if ((op2 >= 0x90 && op2 <= 0x9F) || (hs.p_66 && op2 == 0x7E)) return rm;
        if (op2 >= 0xC8 && op2 <= 0xCF) return Bit((op2 & 7) | (hs.rex_b << 3));  // bswap
        if (op2 == 0xA2 || op2 == 0x31) return Bit(0) | Bit(1) | Bit(2) | Bit(3);  // cpuid, rdtsc
        return 0;
    }
    if (op < 0x38 && (op & 7) < 4) return (op & 2) ? reg : rm;
    if (op < 0x38 && ((op & 7) == 4 || (op & 7) == 5)) return Bit(0);
    if (op == 0x63 || op == 0x69 || op == 0x6B || op == 0x8A || op == 0x8C) return reg;
    if (op == 0x86 || op == 0x87) return reg | rm;
    if ((op == 0x89 || op == 0x8B) && hs.modrm_mod == 3) return op == 0x89 ? rm : reg;
    if (op == 0x88 || op == 0xC6 || op == 0xC7 || op == 0xC0 || op == 0xC1 || (op >= 0xD0 && op <= 0xD3) || op == 0xFE) return rm;
    if ((op == 0x80 || op == 0x81 || op == 0x83) && hs.modrm_reg != 7) return rm;
    if ((op == 0xF6 || op == 0xF7) && hs.modrm_reg >= 2) return hs.modrm_reg >= 4 ? Regs(Bit(0) | Bit(2)) : rm;
    if (op == 0xFF && hs.modrm_reg <= 1) return rm;
    if ((op >= 0x58 && op <= 0x5F) || (op >= 0xB0 && op <= 0xBF)) return named;
    if (op >= 0x91 && op <= 0x97) return Bit(0) | named;
    if (op == 0x98 || op == 0xA1) return Bit(0);
    if (op == 0x99) return Bit(2);
    if ((op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF)) return Bit(0) | Bit(1) | Bit(6) | Bit(7);  // string operations
    return 0;
}

constexpr unsigned kArgRegs[] = {1, 2, 8, 9};  // rcx, rdx, r8, r9

// How far into the source camera the function at `fn` reads, handed `reg`
// pointing `from` bytes into it: the setters the builder hands forward and up
// read 12 bytes (Far Cry 6 FC_m64d3d12.dll 0x4331a0), the getter it hands the
// source to reads two floats (Primal FCPrimal.exe 0x3ba1f60, +0x24 times
// +0xc), and a function that takes floats overwrites the rcx the builder left
// the source in before it reads it (Far Cry 4 FC64.dll 0x234340). Reads are
// followed until the register is overwritten or the function returns; none
// when the register is copied, stored, or still holds the source at a call or
// a jump.
std::optional<std::int32_t> ArgReadEnd(const cameraunlock::memory::Memory& mem, std::uintptr_t fn, unsigned reg, std::int32_t from) {
    constexpr std::size_t kLeafBytes = 0x100;
    std::vector<std::uint8_t> body(kLeafBytes + 16, 0xCC);
    if (!mem.Read(fn, body.data(), kLeafBytes)) return std::nullopt;
    std::int32_t end = from;
    for (std::size_t pos = 0; pos < kLeafBytes;) {
        hde64s hs{};
        if (Disasm(body.data() + pos, hs) == 0) return std::nullopt;
        pos += hs.len;
        const unsigned op = hs.opcode;
        if (op == 0xC3) return end;
        if (op == 0xE8 || op == 0xE9 || op == 0xEB || (op >= 0x70 && op <= 0x7F) || (op == 0x0F && hs.opcode2 >= 0x80 && hs.opcode2 <= 0x8F) ||
            (op == 0xFF && hs.modrm_reg >= 2 && hs.modrm_reg <= 5) || (op >= 0x50 && op <= 0x57 && ((op & 7) | (hs.rex_b << 3)) == reg))
            return std::nullopt;
        const Operand rm = RmOperand(hs);
        if (!rm.memory && (rm.addressed & Bit(reg))) return std::nullopt;
        if (rm.memory && rm.base == reg && op != 0x8D) end = std::max(end, from + rm.disp + ReadWidth(hs));
        const bool modrm = hs.flags & F_MODRM;
        if ((op == 0x8B || op == 0x8D) && modrm && RegField(hs) == reg) {
            if (rm.memory && rm.base == reg) return std::nullopt;
            return end;
        }
        if (op == 0x89 && modrm && hs.modrm_mod == 3 && RmReg(hs) == reg) return end;
        if ((op == 0x89 && modrm && RegField(hs) == reg) || (op == 0x8B && modrm && hs.modrm_mod == 3 && RmReg(hs) == reg)) return std::nullopt;
        if (Written(hs) & Bit(reg)) return std::nullopt;
    }
    return std::nullopt;
}

// Whether an instruction sets the flags a following setne reads.
bool WritesFlags(const hde64s& hs) {
    const unsigned op = hs.opcode;
    if (op == 0x0F) {
        const unsigned op2 = hs.opcode2;
        return op2 == 0x2E || op2 == 0x2F || op2 == 0xAF || op2 == 0xBC || op2 == 0xBD || op2 == 0xB8 || op2 == 0xA3 || op2 == 0xAB ||
               op2 == 0xB3 || op2 == 0xBA || op2 == 0xBB || op2 == 0xA4 || op2 == 0xA5 || op2 == 0xAC || op2 == 0xAD || op2 == 0xB0 ||
               op2 == 0xB1 || op2 == 0xC0 || op2 == 0xC1 || op2 == 0xC7;
    }
    if (op < 0x40 && (op & 7) < 6) return true;
    return op == 0x69 || op == 0x6B || (op >= 0x80 && op <= 0x85) || op == 0xA8 || op == 0xA9 || op == 0xC0 || op == 0xC1 ||
           (op >= 0xD0 && op <= 0xD3) || op == 0xF6 || op == 0xF7 || op == 0x9D || op == 0x9E ||
           ((op == 0xFE || op == 0xFF) && hs.modrm_reg <= 1) || (op >= 0xA6 && op <= 0xA7) || (op >= 0xAE && op <= 0xAF);
}

// A write that leaves no trace of what the register held: a load, a constant,
// a zeroing, a pop.
bool Overwrites(const hde64s& hs) {
    const unsigned op = hs.opcode;
    if (op == 0x0F) {
        const unsigned op2 = hs.opcode2;
        return op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF || op2 == 0x2C || op2 == 0x2D || op2 == 0x50 ||
               op2 == 0xD7 || (op2 >= 0x90 && op2 <= 0x9F) || (hs.p_66 && op2 == 0x7E);
    }
    const bool self = (hs.flags & F_MODRM) && hs.modrm_mod == 3 && RegField(hs) == RmReg(hs);
    return op == 0x8A || op == 0x8B || op == 0x63 || op == 0x89 || (op >= 0x58 && op <= 0x5F) || (op >= 0xB0 && op <= 0xBF) ||
           (op == 0xC7 && hs.modrm_mod == 3) || (op == 0xC6 && hs.modrm_mod == 3) || op == 0x98 || op == 0x99 ||
           ((op == 0x31 || op == 0x33 || op == 0x29 || op == 0x2B) && self);
}

// The register an instruction reads besides its destination, where both are
// registers: `add rax, rcx` hands rcx's value on in rax.
std::optional<unsigned> RegSource(const hde64s& hs) {
    if (!(hs.flags & F_MODRM) || hs.modrm_mod != 3 || RegField(hs) == RmReg(hs)) return std::nullopt;
    const unsigned op = hs.opcode;
    if (op < 0x40 && (op & 7) < 4 && (op & 0x38) != 0x38) return (op & 2) ? RmReg(hs) : RegField(hs);
    if (op == 0x0F && (hs.opcode2 == 0xAF || (hs.opcode2 >= 0x40 && hs.opcode2 <= 0x4F))) return RmReg(hs);
    if (op == 0x69 || op == 0x6B) return RmReg(hs);
    return std::nullopt;
}

}  // namespace

std::optional<CameraLayout> ReadBuilder(const cameraunlock::memory::Memory& mem, std::uintptr_t start) {
    std::vector<std::uint8_t> body(kBodyBytes + 16, 0xCC);
    if (!mem.Read(start, body.data(), kBodyBytes)) return std::nullopt;
    // Which registers point into the source camera, and how far into it: rcx
    // at its start on entry. The render camera comes in rdx.
    struct State {
        std::array<std::optional<std::int32_t>, 16> at{};
        Regs out = 0;
    };
    State s;
    s.at[1] = 0;
    s.out = Bit(2);
    auto& at = s.at;
    Regs& out = s.out;
    const auto drop = [&](Regs r) {
        for (unsigned i = 0; i < 16; ++i)
            if (r & Bit(i)) at[i].reset();
        out = static_cast<Regs>(out & ~r);
    };
    const auto sourceRegs = [&] {
        Regs r = 0;
        for (unsigned i = 0; i < 16; ++i)
            if (at[i]) r |= Bit(i);
        return r;
    };
    // The walk goes through the bytes in order. Each forward jump inside the
    // body leaves its registers at its target, joined with what reaches the
    // target from before it; a register pointing at two places there refuses.
    std::map<std::size_t, State> pending;
    const auto join = [](State& into, const State& from) {
        for (unsigned i = 0; i < 16; ++i) {
            if (!from.at[i]) continue;
            if (into.at[i] && *into.at[i] != *from.at[i]) return false;
            into.at[i] = from.at[i];
        }
        into.out |= from.out;
        return true;
    };
    std::size_t furthest = 0;  // the furthest forward jump target in the body
    bool reached = true;       // whether the previous instruction falls through
    std::optional<std::int32_t> lastSrcLoad, compared, kind, eye;
    std::vector<std::int32_t> leas;
    std::int32_t srcEnd = 0;  // one past the last source byte the builder or its leaves read
    const auto noteRead = [&](std::int32_t end) { srcEnd = std::max(srcEnd, end); };
    // Every register pointing into the source camera at a call or the tail
    // jump goes to a function that only reads through it.
    const auto handedOn = [&](const hde64s& hs, std::uintptr_t next) {
        const bool direct = hs.opcode == 0xE8 || hs.opcode == 0xE9;
        const std::uintptr_t target = direct ? code::Follow(mem, next + static_cast<std::int32_t>(hs.imm.imm32)) : 0;
        for (const unsigned r : kArgRegs) {
            if (!at[r]) continue;
            const std::optional<std::int32_t> end = direct ? ArgReadEnd(mem, target, r, *at[r]) : std::nullopt;
            if (!end) return false;
            noteRead(*end);
        }
        return true;
    };
    bool ended = false;
    for (std::size_t pos = 0; pos < kBodyBytes;) {
        if (const auto p = pending.find(pos); p != pending.end()) {
            if (!reached) {
                s = p->second;
                compared.reset();
            } else if (!join(s, p->second)) {
                return std::nullopt;
            }
            pending.erase(p);
        }
        reached = true;
        hde64s hs{};
        if (Disasm(body.data() + pos, hs) == 0) return std::nullopt;
        pos += hs.len;
        const unsigned op = hs.opcode;
        const bool twoByte = op == 0x0F;
        const Operand rm = RmOperand(hs);
        const bool fromSrc = rm.memory && at[rm.base].has_value();
        const std::int32_t srcAt = fromSrc ? *at[rm.base] + rm.disp : 0;
        // An indexed read through the source, or the source as an index, is
        // a read of a size nothing here counts.
        if (!rm.memory && (rm.addressed & sourceRegs())) return std::nullopt;

        if (fromSrc && op != 0x8D) noteRead(srcAt + ReadWidth(hs));
        const bool shortJump = op == 0xEB || (op >= 0x70 && op <= 0x7F);
        const bool nearJcc = twoByte && hs.opcode2 >= 0x80 && hs.opcode2 <= 0x8F;
        const std::int64_t rel = shortJump ? static_cast<std::int8_t>(hs.imm.imm8) : static_cast<std::int32_t>(hs.imm.imm32);
        const std::int64_t target = static_cast<std::int64_t>(pos) + rel;
        const bool inBody = (shortJump || nearJcc || op == 0xE9) && target > 0 && target < static_cast<std::int64_t>(kBodyBytes);
        if (inBody) {
            if (target > static_cast<std::int64_t>(pos)) {
                const auto t = static_cast<std::size_t>(target);
                if (!join(pending[t], s)) return std::nullopt;
                furthest = std::max(furthest, t);
            }
            reached = !(op == 0xEB || op == 0xE9);
            continue;
        }
        if (shortJump || nearJcc) return std::nullopt;  // a branch out of the body
        if (op == 0xC3) {
            if (pos > furthest) {
                ended = true;
                break;
            }
            reached = false;
                        continue;
        }
        const bool call = op == 0xE8 || (op == 0xFF && hs.modrm_reg == 2);
        const bool tail = op == 0xE9 || (op == 0xFF && hs.modrm_reg == 4);
        if (call || tail) {
            if (!handedOn(hs, start + pos)) return std::nullopt;
            if (tail) {
                // The tail call that finishes the render camera; a jump before
                // up is handed on ends the walk short.
                if (pos > furthest) {
                    ended = leas.size() >= 2;
                    break;
                }
                reached = false;
                                continue;
            }
            drop(Bit(0) | Bit(1) | Bit(2) | Bit(8) | Bit(9) | Bit(10) | Bit(11));
            compared.reset();
            continue;
        }
        // The source camera stored, pushed, exchanged or worked into another
        // register would be read past what the copy holds.
        if (!twoByte && op == 0x89 && rm.memory && at[RegField(hs)]) return std::nullopt;
        if (!twoByte && op >= 0x50 && op <= 0x57 && at[(op & 7) | (hs.rex_b << 3)]) return std::nullopt;
        if (!twoByte && (op == 0x86 || op == 0x87) && (at[RegField(hs)] || (hs.modrm_mod == 3 && at[RmReg(hs)]))) return std::nullopt;
        if (!twoByte && op >= 0x91 && op <= 0x97 && (at[0] || at[(op & 7) | (hs.rex_b << 3)])) return std::nullopt;
        if (const std::optional<unsigned> from = RegSource(hs); from && at[*from]) return std::nullopt;

        // Register copies carry the arguments along.
        if (!twoByte && (op == 0x8B || op == 0x89) && hs.modrm_mod == 3 && hs.rex_w) {
            const unsigned dst = op == 0x8B ? RegField(hs) : RmReg(hs);
            const unsigned from = op == 0x8B ? RmReg(hs) : RegField(hs);
            const std::optional<std::int32_t> fromAt = at[from];
            const bool fromOut = out & Bit(from);
            drop(Bit(dst));
            at[dst] = fromAt;
            if (fromOut) out |= Bit(dst);
            continue;
        }
        if (!twoByte && op == 0x8D) {
            const unsigned dst = RegField(hs);
            drop(Bit(dst));
            if (fromSrc && hs.rex_w) {
                at[dst] = srcAt;
                if (dst == 2) leas.push_back(srcAt);
            }
            continue;
        }
        if (!twoByte && op == 0x8B) {
            if (fromSrc) lastSrcLoad = srcAt;
            drop(Bit(RegField(hs)));
            continue;
        }
        // cmp dword [src + k], r32 / imm: the projection kind the anchor's
        // setne reads (`cmp dword [rcx], eax` in Far Cry 4 FC64.dll 0x247726,
        // Far Cry 5, 6 and Primal). Anything else that sets the flags is what
        // setne would read.
        if (!twoByte && (op == 0x39 || op == 0x3B || ((op == 0x81 || op == 0x83) && hs.modrm_reg == 7)) && fromSrc && !hs.rex_w && !hs.p_66) {
            compared = srcAt;
            continue;
        }
        if (WritesFlags(hs)) compared.reset();
        if (twoByte && hs.opcode2 == 0x95 && hs.modrm_mod == 3 && !kind) {
            if (!compared) return std::nullopt;
            kind = compared;
        }
        // movsd / movss xmm, [src + disp]
        if (twoByte && hs.opcode2 == 0x10 && (hs.p_rep == 0xF2 || hs.p_rep == 0xF3) && fromSrc) {
            lastSrcLoad = srcAt;
            continue;
        }
        // The eye's first component going into the render camera: mov [out+0x1f0], r32
        // or movsd/movss [out+0x1f0], xmm.
        const bool store = (!twoByte && op == 0x89) || (twoByte && hs.opcode2 == 0x11 && (hs.p_rep == 0xF2 || hs.p_rep == 0xF3));
        if (store && rm.memory && (out & Bit(rm.base)) && rm.disp == static_cast<std::int32_t>(kRenderEye) && !eye) {
            if (!lastSrcLoad || *lastSrcLoad <= 0) return std::nullopt;
            eye = *lastSrcLoad;
        }
        // add or sub a constant moves a pointer along the source; any other
        // change to it but a plain overwrite is a pointer nothing here follows.
        const Regs written = Written(hs);
        Regs stepped = 0;
        for (unsigned r = 0; r < 16; ++r) {
            if (!(written & Bit(r)) || !at[r]) continue;
            if (!twoByte && (op == 0x81 || op == 0x83) && hs.modrm_mod == 3 && hs.rex_w && RmReg(hs) == r &&
                (hs.modrm_reg == 0 || hs.modrm_reg == 5)) {
                const std::int32_t by = op == 0x83 ? static_cast<std::int8_t>(hs.imm.imm8) : static_cast<std::int32_t>(hs.imm.imm32);
                at[r] = *at[r] + (hs.modrm_reg == 0 ? by : -by);
                stepped |= Bit(r);
                continue;
            }
            if (!Overwrites(hs)) return std::nullopt;
        }
        drop(static_cast<Regs>(written & ~stepped));
    }
    if (!ended || !kind || !eye || leas.size() < 2) return std::nullopt;
    CameraLayout layout;
    layout.eye = static_cast<std::uint32_t>(*eye);
    layout.forwardAt = static_cast<std::uint32_t>(leas[0]);
    layout.upAt = static_cast<std::uint32_t>(leas[1]);
    layout.kind = static_cast<std::uint32_t>(*kind);
    layout.fov = kHorizontalFov;
    layout.copied = static_cast<std::uint32_t>(srcEnd);
    if (*kind < 0 || layout.upAt != layout.forwardAt + 0xc || layout.eye + 0xc > layout.forwardAt || layout.fov + 4 > layout.copied)
        return std::nullopt;
    return layout;
}

namespace {

// Where the function holding an anchor starts: after int3 or ret padding, or,
// in code laid out with multi-byte nops between functions (New Dawn's
// FC_m64.dll puts the builder at 0x7b9fcc0 after
// 66 66 66 66 2e 0f 1f 84 00..), after a nop. Either can be wrong: int3s
// further back may belong to an earlier function whose bytes decode through
// to the anchor, and a prologue instruction ending in 0x90 (lea rbp,
// [rsp-0x70] is 48 8d 6c 24 90) can look like a nop before a 16-byte
// boundary inside the function. So the closer one that has the builder's
// shape is the start.
std::optional<Discovery> BuilderAt(const cameraunlock::memory::Memory& mem, std::uintptr_t anchor, std::set<std::uintptr_t>& starts) {
    std::uintptr_t candidates[2] = {StartBefore(mem, anchor, kMaxPrologue), StartAfterNopBefore(mem, anchor, kMaxPrologue)};
    if (candidates[0] < candidates[1]) std::swap(candidates[0], candidates[1]);
    for (const std::uintptr_t s : candidates) {
        if (!s) continue;
        starts.insert(s);
        if (const auto layout = ReadBuilder(mem, s)) return Discovery{s, *layout};
    }
    return std::nullopt;
}

}  // namespace

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    constexpr std::size_t kChunk = 0x400000;
    std::vector<std::uint8_t> buffer(kChunk + kAnchorSize);
    std::set<std::uintptr_t> starts;
    std::map<std::uintptr_t, Discovery> builders;
    std::size_t anchors = 0;
    const auto onAnchor = [&](std::uintptr_t anchor) {
        ++anchors;
        if (const auto d = BuilderAt(mem, anchor, starts)) builders.emplace(d->builder, *d);
    };
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + kAnchorSize - 1, r.end - at);
            if (!mem.Read(at, buffer.data(), want)) {
                // A protected or uncommitted stretch: read it page by page and
                // skip only what fails.
                for (std::uintptr_t page = at; page < at + want; page += 0x1000) {
                    std::size_t n = std::min<std::size_t>(0x1000 + kAnchorSize - 1, r.end - page);
                    std::vector<std::uint8_t> p(n);
                    if (!mem.Read(page, p.data(), n)) {
                        // The next page may be the one that fails.
                        n = std::min<std::size_t>(0x1000, r.end - page);
                        if (!mem.Read(page, p.data(), n)) continue;
                    }
                    EachAnchor(p.data(), n, [&](std::size_t i) { onAnchor(page + i); });
                }
                continue;
            }
            EachAnchor(buffer.data(), want, [&](std::size_t i) { onAnchor(at + i); });
        }
    }
    std::vector<Discovery> found;
    for (const auto& [start, d] : builders) found.push_back(d);
    Result result;
    if (found.size() == 1) {
        result.found = found.front();
        return result;
    }
    char why[160];
    if (found.empty())
        std::snprintf(why, sizeof(why), "no render camera builder (%zu anchors, %zu function starts, none with its shape)", anchors,
                      starts.size());
    else
        std::snprintf(why, sizeof(why), "%zu functions have the render camera builder's shape, which is one too many", found.size());
    result.why = why;
    return result;
}

std::vector<std::string> Describe(const Discovery& d, std::uintptr_t base) {
    char line[256];
    if (!d.x86) {
        std::snprintf(line, sizeof(line),
                      "discovery: render camera builder at RVA 0x%llx, source camera kind +0x%x, eye +0x%x, forward +0x%x, up +0x%x, 0x%x "
                      "bytes read",
                      static_cast<unsigned long long>(d.builder - base), d.layout.kind, d.layout.eye, d.layout.forward(), d.layout.up(),
                      d.layout.size());
        return {line};
    }
    std::snprintf(line, sizeof(line),
                  "discovery: 32-bit render camera builder at RVA 0x%llx, arguments source %u, render %u, viewport %u (%s); source camera "
                  "kind +0x%x, eye +0x%x, forward +0x%x, up +0x%x, fov +0x%x, 0x%x bytes read",
                  static_cast<unsigned long long>(d.builder - base), d.args.source, d.args.render, d.args.viewport,
                  d.args.viewportInts ? "ints" : "floats", d.layout.kind, d.layout.eye, d.layout.forward(), d.layout.up(), d.layout.fov,
                  d.layout.size());
    return {line};
}

}  // namespace uht::dunia
