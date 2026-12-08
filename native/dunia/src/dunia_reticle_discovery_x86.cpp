// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The weapon's reticle update in the 32-bit Dunia builds (dunia_reticle_discovery.h
// SiteX86). Found from the message dispatch at its end, then read instruction by
// instruction from its start, in the order the compiler laid it out in both of
// Far Cry 3 Blood Dragon's engine DLLs.

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "dunia_code_x86.h"
#include "dunia_pawn_camera_discovery.h"
#include "dunia_reticle_discovery.h"

namespace uht::dunia::reticle {
namespace {

using code::DecodeAt;

constexpr unsigned kEax = 0, kEcx = 1, kEdx = 2, kEsp = 4, kEbp = 5, kEsi = 6, kEdi = 7;

// The update runs about 0x4e0 bytes (FC3.dll 0x511063-0x511548), the
// dispatch this is found from about 0x3cc in.
constexpr std::size_t kMaxBack = 0x800;
constexpr std::size_t kMaxBody = 0x900;
// The message is built in the update's frame: the fields read lie within this
// many bytes of its start (0x20 in Blood Dragon).
constexpr std::int32_t kMaxMessage = 0x40;

struct Ins {
    std::uintptr_t at = 0;
    hde32s hs{};
};

// The function from `start` to its `ret 4`, or nothing when it does not end
// in one within reach.
std::vector<Ins> Body(const cameraunlock::memory::Memory& mem, std::uintptr_t start) {
    std::vector<Ins> out;
    for (std::uintptr_t at = start; at < start + kMaxBody;) {
        Ins i;
        i.at = at;
        if (!DecodeAt(mem, at, i.hs)) return {};
        at += i.hs.len;
        out.push_back(i);
        if (i.hs.opcode == 0xC2) return i.hs.imm.imm16 == 4 ? out : std::vector<Ins>{};
        if (i.hs.opcode == 0xC3) return {};
    }
    return {};
}

// The function from `start` to the `ret 8` the int3 padding after it ends,
// every ret on the way a `ret 8` too, or nothing when it does not end so
// within reach. Far Cry 3's own update returns early from inside.
std::vector<Ins> BodyToPadding(const cameraunlock::memory::Memory& mem, std::uintptr_t start) {
    std::vector<Ins> out;
    for (std::uintptr_t at = start; at < start + kMaxBody;) {
        Ins i;
        i.at = at;
        if (!DecodeAt(mem, at, i.hs)) return {};
        at += i.hs.len;
        out.push_back(i);
        if (i.hs.opcode == 0xC3 || i.hs.opcode == 0xCC || (i.hs.opcode == 0xC2 && i.hs.imm.imm16 != 8)) return {};
        if (i.hs.opcode != 0xC2) continue;
        std::uint8_t next = 0;
        if (!mem.Read(at, &next, 1)) return {};
        if (next == 0xCC) return out;
    }
    return {};
}

struct Mem {
    unsigned base = 0;
    std::int32_t disp = 0;
};

// `[base + disp]` with no index and no absolute address.
std::optional<Mem> Operand(const hde32s& hs) {
    if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3) return std::nullopt;
    unsigned base = hs.modrm_rm;
    if (base == 4) {
        if (!(hs.flags & F_SIB) || hs.sib_index != 4) return std::nullopt;
        base = hs.sib_base;
        if (hs.modrm_mod == 0 && base == 5) return std::nullopt;
    } else if (hs.modrm_mod == 0 && base == 5) {
        return std::nullopt;
    }
    Mem m{base, 0};
    if (hs.flags & F_DISP8) m.disp = static_cast<std::int8_t>(hs.disp.disp8);
    else if (hs.flags & F_DISP32) m.disp = static_cast<std::int32_t>(hs.disp.disp32);
    return m;
}

bool At(const std::optional<Mem>& m, unsigned base) { return m && m->base == base; }

// mov reg, [base+disp]
std::optional<std::int32_t> Load(const hde32s& hs, unsigned reg, unsigned base) {
    if (hs.opcode != 0x8B || hs.p_66 || hs.modrm_reg != reg) return std::nullopt;
    const auto m = Operand(hs);
    if (!At(m, base)) return std::nullopt;
    return m->disp;
}
// mov [base+disp], reg
std::optional<std::int32_t> Store(const hde32s& hs, unsigned reg, unsigned base) {
    if (hs.opcode != 0x89 || hs.p_66 || hs.modrm_reg != reg) return std::nullopt;
    const auto m = Operand(hs);
    if (!At(m, base)) return std::nullopt;
    return m->disp;
}
// mov to, from
bool MovReg(const hde32s& hs, unsigned to, unsigned from) {
    if (!(hs.flags & F_MODRM) || hs.modrm_mod != 3 || hs.p_66) return false;
    if (hs.opcode == 0x8B) return hs.modrm_reg == to && hs.modrm_rm == from;
    if (hs.opcode == 0x89) return hs.modrm_rm == to && hs.modrm_reg == from;
    return false;
}
bool TestSelf(const hde32s& hs, unsigned reg) {
    return hs.opcode == 0x85 && hs.modrm_mod == 3 && hs.modrm_reg == reg && hs.modrm_rm == reg;
}
bool Push(const hde32s& hs, unsigned reg) { return hs.opcode == 0x50 + reg; }
bool Pop(const hde32s& hs, unsigned reg) { return hs.opcode == 0x58 + reg; }
bool CallRel(const hde32s& hs) { return hs.opcode == 0xE8; }
std::uintptr_t Target(const Ins& i) { return i.at + i.hs.len + static_cast<std::int32_t>(i.hs.imm.imm32); }
// call [base+disp]
std::optional<std::int32_t> CallMem(const hde32s& hs, unsigned base) {
    if (hs.opcode != 0xFF || hs.modrm_reg != 2) return std::nullopt;
    const auto m = Operand(hs);
    if (!At(m, base)) return std::nullopt;
    return m->disp;
}
// lea ecx, [ebp+disp]
std::optional<std::int32_t> LeaEcxFrame(const hde32s& hs) {
    if (hs.opcode != 0x8D || hs.modrm_reg != kEcx) return std::nullopt;
    const auto m = Operand(hs);
    if (!At(m, kEbp)) return std::nullopt;
    return m->disp;
}
// movss [base+disp], xmm
std::optional<std::int32_t> MovssStore(const hde32s& hs, unsigned base) {
    if (hs.opcode != 0x0F || hs.opcode2 != 0x11 || hs.p_rep != 0xF3) return std::nullopt;
    const auto m = Operand(hs);
    if (!At(m, base)) return std::nullopt;
    return m->disp;
}
// movss xmm, [base+disp]: the register and the displacement
std::optional<std::pair<unsigned, std::int32_t>> MovssLoad(const hde32s& hs, unsigned base) {
    if (hs.opcode != 0x0F || hs.opcode2 != 0x10 || hs.p_rep != 0xF3) return std::nullopt;
    const auto m = Operand(hs);
    if (!At(m, base)) return std::nullopt;
    return std::pair{static_cast<unsigned>(hs.modrm_reg), m->disp};
}
// xorps xmm, [absolute]: a sign flip by a constant mask
bool XorpsConst(const hde32s& hs, unsigned xmm) {
    return hs.opcode == 0x0F && hs.opcode2 == 0x57 && !hs.p_66 && !hs.p_rep && hs.modrm_reg == xmm && hs.modrm_mod == 0 && hs.modrm_rm == 5;
}

// push r32, push imm, push [mem]
bool Pushes(const hde32s& hs) {
    return (hs.opcode >= 0x50 && hs.opcode <= 0x57) || hs.opcode == 0x68 || hs.opcode == 0x6A || (hs.opcode == 0xFF && hs.modrm_reg == 6);
}

// movss/movups/movaps [mem], xmm
bool SseStoreToMemory(const hde32s& hs) {
    return hs.opcode == 0x0F && (hs.opcode2 == 0x11 || hs.opcode2 == 0x29) && (hs.flags & F_MODRM) && hs.modrm_mod != 3;
}

// An instruction that writes its memory operand: a mov, an SSE store, or an
// and/or/add/sub with an immediate.
bool WritesMemory(const hde32s& hs) {
    if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3) return false;
    switch (hs.opcode) {
        case 0x88: case 0x89: case 0xC6: case 0xC7: return true;
        case 0x80: case 0x81: case 0x83: return hs.modrm_reg != 7;
        case 0x0F: return SseStoreToMemory(hs);
        default: return false;
    }
}

// How far into the object the message's constructor writes: a short
// function, no calls, every write through the `this` it is handed (ecx, or
// eax after `mov eax, ecx`), ending in `ret`. Nothing when it is not that.
std::optional<std::uint32_t> CtorExtent(const cameraunlock::memory::Memory& mem, std::uintptr_t ctor) {
    std::uint32_t extent = 0;
    bool eaxIsThis = false;
    std::uintptr_t at = ctor;
    for (int count = 0; count < 32; ++count) {
        hde32s hs{};
        if (!DecodeAt(mem, at, hs)) return std::nullopt;
        at += hs.len;
        if (hs.opcode == 0xC3) return extent;
        if (hs.opcode == 0xE8 || hs.opcode == 0xE9 || hs.opcode == 0xEB || hs.opcode == 0xC2 || (hs.opcode == 0xFF && (hs.modrm_reg == 2 || hs.modrm_reg == 4)))
            return std::nullopt;
        if (MovReg(hs, kEax, kEcx)) {
            eaxIsThis = true;
            continue;
        }
        if (!WritesMemory(hs)) continue;
        const auto o = Operand(hs);
        if (!o || o->disp < 0 || !(o->base == kEcx || (o->base == kEax && eaxIsThis))) return std::nullopt;
        const std::uint32_t width = (hs.opcode == 0x88 || hs.opcode == 0xC6 || hs.opcode == 0x80) ? 1 : hs.opcode == 0x0F ? 16 : 4;
        extent = std::max(extent, static_cast<std::uint32_t>(o->disp) + width);
    }
    return std::nullopt;
}

bool InReadonly(const cameraunlock::memory::ModuleMap& module, std::uintptr_t at) {
    for (const cameraunlock::memory::Range& r : module.readonly)
        if (r.Contains(at, 4)) return true;
    return false;
}

// The `mov eax, [eax+e]; mov edx, [eax]; lea ecx, [ebp+m]; push ecx;
// mov ecx, eax; call [edx+k]` the update ends its sends with, as bytes.
bool DispatchAt(const std::uint8_t* p) {
    return p[0] == 0x8B && p[1] == 0x40 && p[3] == 0x8B && p[4] == 0x10 && p[5] == 0x8D && p[6] == 0x4D && p[8] == 0x51 &&
           p[9] == 0x8B && p[10] == 0xC8 && p[11] == 0xFF && p[12] == 0x52;
}
constexpr std::size_t kDispatchSize = 14;

// Where in `body` the first instruction at or after index `from` matching `f` is.
template <class F>
std::optional<std::size_t> Find(const std::vector<Ins>& body, std::size_t from, std::size_t to, F f) {
    for (std::size_t i = from; i < std::min(to, body.size()); ++i)
        if (f(body[i])) return i;
    return std::nullopt;
}

constexpr std::size_t kChunk = 0x400000;

// Whether an instruction may leave register `r` changed. A call clobbers eax,
// ecx and edx. A byte register's write (al to bh) is counted against the
// register it is part of. The moves of esp by push, pop and call are not.
bool WritesReg(const hde32s& hs, unsigned r) {
    const std::uint8_t op = hs.opcode, op2 = hs.opcode2;
    const bool twoByte = op == 0x0F;
    const bool byteOp = twoByte ? (op2 >= 0x90 && op2 <= 0x9F) || op2 == 0xB0 || op2 == 0xC0
                                : op == 0x8A || op == 0x88 || op == 0x86 || op == 0xC6 || op == 0xFE || op == 0xC0 || op == 0xD0 ||
                                      op == 0xD2 || op == 0xF6 || op == 0x80 || op == 0x82 || (op < 0x40 && (op & 7) <= 2 && !(op & 1));
    const unsigned width = byteOp ? 3 : 7;
    const bool modrm = (hs.flags & F_MODRM) != 0;
    const bool regR = modrm && (hs.modrm_reg & width) == r && (width == 7 || r < 4);
    const bool rmR = modrm && hs.modrm_mod == 3 && (hs.modrm_rm & width) == r && (width == 7 || r < 4);
    if (twoByte) {
        if (op2 >= 0x90 && op2 <= 0x9F) return rmR;                // setcc
        if (op2 >= 0xC8 && op2 <= 0xCF) return op2 - 0xC8u == r;  // bswap
        if (op2 == 0xA2) return r <= 3;                            // cpuid
        if (op2 == 0x31) return r == kEax || r == kEdx;            // rdtsc
        if (op2 == 0xC7) return hs.modrm_mod == 3 ? rmR : r == kEax || r == kEdx;  // rdrand / rdseed, cmpxchg8b
        if (op2 == 0xB0 || op2 == 0xB1) return rmR || r == kEax;   // cmpxchg
        if (op2 == 0xC0 || op2 == 0xC1) return regR || rmR;        // xadd
        // shld / shrd, bts / btr / btc (0F BA /5 to /7 with an immediate),
        // movd r/m32, mm or xmm (F3 0F 7E is movq into an xmm).
        if (op2 == 0xA4 || op2 == 0xA5 || op2 == 0xAC || op2 == 0xAD || op2 == 0xAB || op2 == 0xB3 || op2 == 0xBB ||
            (op2 == 0xBA && hs.modrm_reg >= 5) || (op2 == 0x7E && !(hs.flags & F_PREFIX_REPX)))
            return rmR;
        return regR && (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF || op2 == 0xAF || (op2 >= 0x40 && op2 <= 0x4F) ||
                        op2 == 0xBC || op2 == 0xBD || op2 == 0xB8 || op2 == 0x2C || op2 == 0x2D || op2 == 0xC5 || op2 == 0x50 ||
                        op2 == 0xD7);
    }
    if (op == 0x58 + r || op == 0xB8 + r || op == 0x40 + r || op == 0x48 + r) return true;  // pop, mov r, imm32, inc, dec
    if (op >= 0x91 && op <= 0x97) return r == kEax || op - 0x90u == r;                     // xchg eax, r
    if (r < 4 && (op == 0xB0 + r || op == 0xB4 + r)) return true;                          // mov r8, imm8
    // The accumulator's own forms: add / or / adc / sbb / and / sub / xor al or
    // eax, imm (3C 3D are cmp), mov al or eax, moffs, cbw / cwde, lahf, xlat,
    // daa, das, aaa, aas, aam, aad. A8 and A9 are test al/eax, imm.
    if ((op < 0x3C && ((op & 7) == 4 || (op & 7) == 5)) || op == 0xA0 || op == 0xA1 || op == 0x98 || op == 0x9F || op == 0xD7 ||
        op == 0x27 || op == 0x2F || op == 0x37 || op == 0x3F || op == 0xD4 || op == 0xD5)
        return r == kEax;
    if (op == 0x99) return r == kEdx;                                // cdq
    if (op == 0x61) return true;                                     // popad
    if (op == 0xC9 || op == 0xC8) return r == kEsp || r == kEbp;     // leave, enter
    if (op == 0xE8 || (op == 0xFF && (hs.modrm_reg == 2 || hs.modrm_reg == 3))) return r == kEax || r == kEcx || r == kEdx;
    if (op >= 0xE0 && op <= 0xE2) return r == kEcx;                  // loop; jecxz (E3) only reads it
    if (op == 0xF6 || op == 0xF7) {
        if (hs.modrm_reg >= 4) return r == kEax || (op == 0xF7 && r == kEdx);  // mul, imul, div, idiv
        return rmR && hs.modrm_reg >= 2;                                       // not, neg; test writes nothing
    }
    // String instructions write esi and edi as each moves them, lods eax, and
    // ecx only when rep counts it down.
    const bool rep = (hs.flags & F_PREFIX_REP) != 0;
    if (op >= 0xA4 && op <= 0xA7) return (rep && r == kEcx) || r == kEsi || r == kEdi;  // movs, cmps
    if (op == 0xAA || op == 0xAB || op == 0xAE || op == 0xAF) return (rep && r == kEcx) || r == kEdi;  // stos, scas
    if (op == 0xAC || op == 0xAD) return (rep && r == kEcx) || r == kEsi || r == kEax;  // lods
    switch (op) {
        case 0x8B: case 0x8A: case 0x8D: case 0x02: case 0x03: case 0x0A: case 0x0B: case 0x12: case 0x13: case 0x1A: case 0x1B:
        case 0x22: case 0x23: case 0x2A: case 0x2B: case 0x32: case 0x33: case 0x69: case 0x6B: case 0xC4: case 0xC5:
            return regR;
        case 0x86: case 0x87: return regR || rmR;
        case 0x89: case 0x88: case 0x00: case 0x01: case 0x08: case 0x09: case 0x10: case 0x11: case 0x18: case 0x19: case 0x20:
        case 0x21: case 0x28: case 0x29: case 0x30: case 0x31: case 0xC6: case 0xC7: case 0x8C: case 0x8F:
        case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
            return rmR;
        case 0x80: case 0x81: case 0x82: case 0x83: return rmR && hs.modrm_reg != 7;
        case 0xFE: case 0xFF: return rmR && hs.modrm_reg <= 1;
        default: return false;
    }
}

// Every `call rel32` in the module's code that lands on `target`; nothing
// when some of the code cannot be read (a call there would go uncounted).
std::optional<std::vector<std::uintptr_t>> CallsTo(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t target,
                                                   std::vector<std::uint8_t>& buffer) {
    std::vector<std::uintptr_t> out;
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + 5, r.end - at);
            if (want < 5) continue;
            if (!mem.Read(at, buffer.data(), want)) return std::nullopt;
            const std::size_t limit = std::min<std::size_t>(kChunk, want - 4);
            for (std::size_t i = 0; i < limit; ++i) {
                if (buffer[i] != 0xE8) continue;
                std::int32_t rel = 0;
                std::memcpy(&rel, buffer.data() + i + 1, sizeof(rel));
                if (static_cast<std::uintptr_t>(static_cast<std::intptr_t>(at + i + 5) + rel) == target) out.push_back(at + i);
            }
        }
    }
    return out;
}

// Whether a dword in the module's constant data holds `value` (an entry of a
// vtable when `value` is a function); throws when some of it cannot be read.
bool InConstantData(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uint32_t value, std::vector<std::uint8_t>& buffer) {
    for (const cameraunlock::memory::Range& r : module.readonly) {
        for (std::uintptr_t at = r.begin & ~std::uintptr_t{3}; at + 4 <= r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk, r.end - at) & ~std::size_t{3};
            if (want < 4) continue;
            if (!mem.Read(at, buffer.data(), want)) throw std::runtime_error("the module's constant data cannot be read");
            for (std::size_t i = 0; i + 4 <= want; i += 4)
                if (std::memcmp(buffer.data() + i, &value, 4) == 0) return true;
        }
    }
    return false;
}

// The instructions from the start of the function `site` lies in up to and
// including it: the nearest start before it, after a ret, a `ret n` or int3
// padding, from where the instructions land on it, that `accept` takes.
template <class F>
std::vector<Ins> UpTo(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t site, std::size_t maxBack, F accept) {
    std::size_t span = maxBack + 3;
    for (const cameraunlock::memory::Range& r : module.code)
        if (r.Contains(site)) span = std::min<std::size_t>(span, site - r.begin);
    if (span <= 3) return {};
    std::vector<std::uint8_t> back(span);
    if (!mem.Read(site - span, back.data(), span)) return {};
    const std::uintptr_t from = site - span;
    for (std::size_t k = 1; k + 3 <= span; ++k) {
        const std::size_t at = span - k;
        if (!(back[at - 1] == 0xC3 || back[at - 1] == 0xCC || (back[at - 3] == 0xC2 && back[at - 1] == 0x00))) continue;
        std::vector<Ins> out;
        std::uintptr_t pos = from + at;
        for (Ins i; pos < site && DecodeAt(mem, pos, i.hs); pos += i.hs.len) {
            i.at = pos;
            out.push_back(i);
        }
        if (pos != site || !accept(from + at)) continue;
        Ins call;
        call.at = site;
        if (!DecodeAt(mem, site, call.hs)) return {};
        out.push_back(call);
        return out;
    }
    return {};
}

// The register ecx is copied into at the start, or none.
std::optional<unsigned> SelfOf(const std::vector<Ins>& b) {
    for (std::size_t i = 0; i < std::min<std::size_t>(b.size(), 12); ++i) {
        const hde32s& hs = b[i].hs;
        if (hs.opcode == 0x8B && hs.modrm_mod == 3 && hs.modrm_rm == kEcx && hs.modrm_reg != kEcx && hs.modrm_reg != kEbp && hs.modrm_reg != 4)
            return hs.modrm_reg;
    }
    return std::nullopt;
}

// The first ret read straight on from `start`: n for `ret n`, 0 for `ret`.
std::optional<std::uint16_t> RetOf(const cameraunlock::memory::Memory& mem, std::uintptr_t start, std::size_t reach) {
    hde32s hs{};
    for (std::uintptr_t at = start; at < start + reach && DecodeAt(mem, at, hs); at += hs.len) {
        if (hs.opcode == 0xC2) return hs.imm.imm16;
        if (hs.opcode == 0xC3) return std::uint16_t{0};
    }
    return std::nullopt;
}

// The weapon slot's update and the component's update above it
// (SiteX86::slotUpdate, component): why not, or nothing when both are read.
std::optional<std::string> ReadHolders(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::set<std::uintptr_t>& called, SiteX86& s,
                                       std::vector<std::uint8_t>& buffer) {
    // The slot's update: the update's one caller, a called function that
    // hands the update the `this` it was handed.
    const auto calls = CallsTo(mem, module, s.update, buffer);
    if (!calls) return std::string("some of the module's code cannot be read, so the update's callers cannot be counted");
    const std::vector<std::uintptr_t>& intoUpdate = *calls;
    if (intoUpdate.size() != 1) return std::to_string(intoUpdate.size()) + " calls to the update, not the one from the weapon slot";
    const std::vector<Ins> c = UpTo(mem, module, intoUpdate[0], 0x200, [&](std::uintptr_t at) { return called.count(at) != 0; });
    if (c.empty()) return std::string("the update's caller does not read from a called start");
    const auto cSelf = SelfOf(c);
    if (!cSelf || std::any_of(c.begin(), c.end() - 1, [](const Ins& i) { return WritesReg(i.hs, kEcx); }))
        return std::string("the update's caller does not hand it its own `this`");
    s.slotUpdate = c.front().at;

    // The component's update: the slot update's one caller, a vtable entry
    // ending in `ret 8`: mov r, ecx ... mov ecx, [r+slot] ... call slotUpdate;
    // mov ecx, r; call ownerGetter.
    const auto slotCalls = CallsTo(mem, module, s.slotUpdate, buffer);
    if (!slotCalls) return std::string("some of the module's code cannot be read, so the weapon slot's callers cannot be counted");
    const std::vector<std::uintptr_t>& intoSlot = *slotCalls;
    if (intoSlot.size() != 1) return std::to_string(intoSlot.size()) + " calls to the weapon slot's update, not the one from its component";
    std::vector<Ins> d;
    try {
        d = UpTo(mem, module, intoSlot[0], 0x200, [&](std::uintptr_t at) { return InConstantData(mem, module, static_cast<std::uint32_t>(at), buffer); });
    } catch (const std::runtime_error& e) {
        return std::string(e.what());
    }
    if (d.empty()) return std::string("the weapon slot's update is not called from a vtable entry");
    const auto dSelf = SelfOf(d);
    if (!dSelf) return std::string("the weapon slot's caller keeps no `this`");
    std::optional<std::size_t> slotLoad;
    for (std::size_t i = 0; i + 1 < d.size(); ++i)
        if (WritesReg(d[i].hs, kEcx)) slotLoad = Load(d[i].hs, kEcx, *dSelf) ? std::optional<std::size_t>(i) : std::nullopt;
    if (!slotLoad || *Load(d[*slotLoad].hs, kEcx, *dSelf) < 0) return std::string("the weapon slot is not a field of its caller's `this`");
    std::array<Ins, 2> after{};
    std::uintptr_t at = d.back().at + d.back().hs.len;
    for (Ins& i : after) {
        i.at = at;
        if (!DecodeAt(mem, at, i.hs)) return std::string("the weapon slot's caller does not read on");
        at += i.hs.len;
    }
    if (!MovReg(after[0].hs, kEcx, *dSelf) || !CallRel(after[1].hs) || Target(after[1]) != s.ownerGetter)
        return std::string("the weapon slot's caller does not ask its own `this` for the owner after it");
    if (RetOf(mem, d.front().at, 0x200) != std::uint16_t{8}) return std::string("the weapon slot's caller does not end in `ret 8`");
    s.component = d.front().at;
    s.slotField = static_cast<std::uint32_t>(*Load(d[*slotLoad].hs, kEcx, *dSelf));
    return std::nullopt;
}

}  // namespace

std::optional<SiteX86> ReadSiteX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t start) {
    const std::vector<Ins> b = Body(mem, start);
    if (b.size() < 40) return std::nullopt;
    const std::size_t n = b.size();
    SiteX86 s;
    s.update = start;

    // The weapon: the register ecx is copied into near the start.
    std::optional<unsigned> self;
    for (std::size_t i = 0; i < std::min<std::size_t>(n, 24) && !self; ++i)
        if (b[i].hs.opcode == 0x8B && b[i].hs.modrm_mod == 3 && b[i].hs.modrm_rm == kEcx && b[i].hs.modrm_reg != kEcx) self = b[i].hs.modrm_reg;
    if (!self || *self == kEbp || *self == 4) return std::nullopt;
    const unsigned w = *self;

    // mov ecx, [w+owner]; call getter; mov [ebp+x], eax; test eax, eax
    std::optional<std::size_t> got;
    std::int32_t ownerLocal = 0;
    for (std::size_t i = 0; i + 3 < n && !got; ++i) {
        const auto field = Load(b[i].hs, kEcx, w);
        if (!field || !CallRel(b[i + 1].hs) || !TestSelf(b[i + 3].hs, kEax)) continue;
        const auto local = Store(b[i + 2].hs, kEax, kEbp);
        if (!local || *local >= 0 || *field < 0) continue;
        s.ownerField = static_cast<std::uint32_t>(*field);
        s.ownerGetter = Target(b[i + 1]);
        ownerLocal = *local;
        got = i + 3;
    }
    if (!got || !module.InCode(s.ownerGetter)) return std::nullopt;

    // cmp byte [w+flag], 0
    const auto flagAt = Find(b, *got, n, [&](const Ins& i) {
        return i.hs.opcode == 0x80 && i.hs.modrm_reg == 7 && i.hs.imm.imm8 == 0 && At(Operand(i.hs), w);
    });
    if (!flagAt || Operand(b[*flagAt].hs)->disp < 0) return std::nullopt;
    s.flag = static_cast<std::uint32_t>(Operand(b[*flagAt].hs)->disp);

    // mov eax, [ebp+x]; ...; mov r, [eax+controller]; test r, r; ...;
    // mov eax, [r]; mov ecx, r; call [eax+v]; mov ecx, eax; call toCharacter;
    // ...; push eax; call asPlayer; pop ecx
    std::optional<std::size_t> chainEnd;
    for (std::size_t i = *flagAt; i + 1 < n && !chainEnd; ++i) {
        if (Load(b[i].hs, kEax, kEbp) != ownerLocal) continue;
        for (std::size_t j = i + 1; j < std::min(n, i + 8) && !chainEnd; ++j) {
            const unsigned r = b[j].hs.modrm_reg;
            const auto controller = b[j].hs.opcode == 0x8B ? Load(b[j].hs, r, kEax) : std::nullopt;
            if (!controller || r == kEax || r == kEcx || r == kEbp || r == 4) continue;
            const auto call = Find(b, j + 1, j + 8, [&](const Ins& x) { return CallMem(x.hs, kEax).has_value(); });
            if (!call || !TestSelf(b[j + 1].hs, r) || !MovReg(b[*call - 1].hs, kEcx, r) || Load(b[*call - 2].hs, kEax, r) != 0) continue;
            if (std::any_of(b.begin() + j + 1, b.begin() + *call, [](const Ins& x) { return Pushes(x.hs); })) continue;
            if (*call + 2 >= n || !MovReg(b[*call + 1].hs, kEcx, kEax) || !CallRel(b[*call + 2].hs)) continue;
            const auto push = Find(b, *call + 3, *call + 8, [&](const Ins& x) { return Push(x.hs, kEax); });
            if (!push || *push + 2 >= n || !CallRel(b[*push + 1].hs) || !Pop(b[*push + 2].hs, kEcx)) continue;
            s.controller = static_cast<std::uint32_t>(*controller);
            s.controllerCall = static_cast<std::uint32_t>(*CallMem(b[*call].hs, kEax));
            s.toCharacter = Target(b[*call + 2]);
            s.asPlayer = Target(b[*push + 1]);
            chainEnd = *push + 2;
        }
    }
    if (!chainEnd || !module.InCode(s.toCharacter) || !module.InCode(s.asPlayer) || s.controller > 0x1000 || s.controllerCall > 0x400 ||
        (s.controllerCall & 3))
        return std::nullopt;

    // The first send: lea ecx, [ebp+m]; call ctor ... mov [ebp+m], vtable ...
    // the dispatch. Its x and y are what was loaded, the y one sign-flipped,
    // from the weapon's place.
    std::optional<std::size_t> ctorAt;
    std::int32_t m = 0;
    for (std::size_t i = *chainEnd; i + 1 < n && !ctorAt; ++i) {
        const auto lea = LeaEcxFrame(b[i].hs);
        if (!lea) continue;
        // The call may come a few SSE stores after the lea (Blood Dragon
        // keeps x and y aside between them); nothing else may come between.
        std::size_t call = i + 1;
        while (call < std::min(n, i + 5) && SseStoreToMemory(b[call].hs)) ++call;
        if (call >= n || !CallRel(b[call].hs)) continue;
        const auto vt = Find(b, call + 1, call + 24, [&](const Ins& x) {
            return x.hs.opcode == 0xC7 && x.hs.modrm_reg == 0 && At(Operand(x.hs), kEbp) && Operand(x.hs)->disp == *lea;
        });
        if (!vt) continue;
        const std::uintptr_t vtable = b[*vt].hs.imm.imm32;
        if (!InReadonly(module, vtable)) continue;
        ctorAt = call;
        m = *lea;
        s.messageCtor = Target(b[call]);
        s.messageVtable = vtable;
    }
    if (!ctorAt || !module.InCode(s.messageCtor)) return std::nullopt;
    const std::optional<std::uint32_t> ctorWrites = CtorExtent(mem, s.messageCtor);
    if (!ctorWrites) return std::nullopt;

    // The y the first send carries: movss xmm, [w+y]; xorps xmm, [mask]
    // before the message is made.
    std::optional<std::int32_t> yField;
    for (std::size_t i = *chainEnd; i + 1 < *ctorAt && !yField; ++i) {
        const auto load = MovssLoad(b[i].hs, w);
        if (load && XorpsConst(b[i + 1].hs, load->first)) yField = load->second;
    }
    if (!yField || *yField < 4) return std::nullopt;
    s.place = static_cast<std::uint32_t>(*yField - 4);
    const auto storedInWeapon = [&](std::int32_t at) {
        return std::any_of(b.begin(), b.end(), [&](const Ins& x) { return MovssStore(x.hs, w) == at; });
    };
    if (!storedInWeapon(*yField - 4) || !storedInWeapon(*yField)) return std::nullopt;

    // From the message to its dispatch: the two floats stored into it, the
    // entity id copied in, and the call.
    const auto lea2 = Find(b, *ctorAt + 1, n, [&](const Ins& x) { return LeaEcxFrame(x.hs) == m; });
    if (!lea2 || *lea2 < 4 || *lea2 + 3 >= n) return std::nullopt;
    const std::size_t d = *lea2;
    if (!Push(b[d + 1].hs, kEcx) || !MovReg(b[d + 2].hs, kEcx, kEax) || !CallMem(b[d + 3].hs, kEdx) || Load(b[d - 1].hs, kEdx, kEax) != 0)
        return std::nullopt;
    const auto dispatcher = Load(b[d - 2].hs, kEax, kEax);
    if (!dispatcher || *dispatcher <= 4) return std::nullopt;
    s.dispatcher = static_cast<std::uint32_t>(*dispatcher);
    s.dispatchCall = static_cast<std::uint32_t>(*CallMem(b[d + 3].hs, kEdx));
    // mov ecx, [eax]; mov [ebp+id], ecx; mov ecx, [eax+4]; mov [ebp+id+4], ecx
    if (d < 6 || Load(b[d - 6].hs, kEcx, kEax) != 0 || Load(b[d - 4].hs, kEcx, kEax) != 4) return std::nullopt;
    const auto id0 = Store(b[d - 5].hs, kEcx, kEbp), id1 = Store(b[d - 3].hs, kEcx, kEbp);
    if (!id0 || !id1 || *id1 != *id0 + 4 || *id0 <= m || *id0 + 8 > m + kMaxMessage) return std::nullopt;
    s.messageId = static_cast<std::uint32_t>(*id0 - m);
    // mov eax, [ebp+x]; mov eax, [eax+entity] between the message and the id copy
    std::optional<std::int32_t> entity;
    for (std::size_t i = *ctorAt + 1; i + 1 < d - 6 && !entity; ++i)
        if (Load(b[i].hs, kEax, kEbp) == ownerLocal) entity = Load(b[i + 1].hs, kEax, kEax);
    if (!entity || *entity < 0) return std::nullopt;
    s.entity = static_cast<std::uint32_t>(*entity);
    // movss [ebp+xy], ..; movss [ebp+xy+4], .. inside the message
    std::set<std::int32_t> floats;
    for (std::size_t i = *ctorAt + 1; i < d; ++i)
        if (const auto at = MovssStore(b[i].hs, kEbp); at && *at >= m && *at + 4 <= m + kMaxMessage) floats.insert(*at);
    std::optional<std::int32_t> xy;
    for (const std::int32_t f : floats)
        if (!xy && floats.count(f + 4) && f != *id0 && f != *id0 + 4) xy = f;
    if (!xy) return std::nullopt;
    s.messageXy = static_cast<std::uint32_t>(*xy - m);
    s.messageSize = std::max(s.messageXy + 8, s.messageId + 8);
    if (*ctorWrites > s.messageSize) return std::nullopt;
    // Between the ctor and the dispatch, the message gets its vtable, the id
    // and x and y, and nothing else the hook would leave out.
    for (std::size_t i = *ctorAt + 1; i < d; ++i) {
        const auto o = Operand(b[i].hs);
        if (!At(o, kEbp) || o->disp < m || o->disp >= m + kMaxMessage || !WritesMemory(b[i].hs)) continue;
        const std::int32_t at = o->disp;
        if (at != m && at != *id0 && at != *id0 + 4 && at != *xy && at != *xy + 4) return std::nullopt;
    }

    // The flag goes back down before the update returns.
    const bool cleared = std::any_of(b.end() - std::min<std::size_t>(n, 12), b.end(), [&](const Ins& i) {
        return i.hs.opcode == 0xC6 && i.hs.modrm_reg == 0 && i.hs.imm.imm8 == 0 && At(Operand(i.hs), w) &&
               Operand(i.hs)->disp == static_cast<std::int32_t>(s.flag);
    });
    if (!cleared) return std::nullopt;
    return s;
}

namespace {

// The value register `r` holds at instruction `i` when the last instruction
// before it, read straight on, that writes it is `or r, -1` (-1) or
// `xor r, r` (0); nothing otherwise.
std::optional<std::int32_t> ConstantIn(const std::vector<Ins>& b, std::size_t i, unsigned r) {
    while (i-- > 0) {
        const hde32s& hs = b[i].hs;
        if (!WritesReg(hs, r)) continue;
        if (hs.opcode == 0x83 && hs.modrm_mod == 3 && hs.modrm_reg == 1 && hs.modrm_rm == r && hs.imm.imm8 == 0xFF) return -1;
        if ((hs.opcode == 0x33 || hs.opcode == 0x31) && hs.modrm_mod == 3 && hs.modrm_reg == r && hs.modrm_rm == r) return 0;
        return std::nullopt;
    }
    return std::nullopt;
}

// One send of the message in Far Cry 3's own form, its vtable stored at
// instruction `v`: what the message holds and where it goes.
struct StackSend {
    std::int32_t m = 0;  // the message, esp-relative
    std::uint32_t id = 0, xy = 0, allOnes = 0, entity = 0, dispatcher = 0, dispatchCall = 0;
    bool operator==(const StackSend& o) const {
        return id == o.id && xy == o.xy && allOnes == o.allOnes && entity == o.entity && dispatcher == o.dispatcher && dispatchCall == o.dispatchCall;
    }
};

// mov ecx, [eax]; mov [esp+id], ecx; mov edx, [eax+4]; mov [esp+id+4], edx;
// mov eax, [eax+dispatcher]; mov edx, [eax]; mov edx, [edx+k];
// lea ecx, [esp+M]; push ecx; mov ecx, eax; call edx
// after the vtable's store at `v`, with only the message's fields written
// between the window's start and the call, each a constant 0 or -1 but the
// id, x and y.
std::optional<StackSend> ReadStackSend(const std::vector<Ins>& b, std::size_t v) {
    const std::size_t n = b.size();
    const auto vt = Operand(b[v].hs);
    if (!At(vt, kEsp)) return std::nullopt;
    StackSend s;
    s.m = vt->disp;
    const auto lea = Find(b, v + 1, v + 16, [&](const Ins& x) { return x.hs.opcode == 0x8D && x.hs.modrm_reg == kEcx && At(Operand(x.hs), kEsp); });
    if (!lea || *lea < v + 8 || *lea + 3 >= n || Operand(b[*lea].hs)->disp != s.m) return std::nullopt;
    const std::size_t d = *lea;
    const bool callsEdx = b[d + 3].hs.opcode == 0xFF && b[d + 3].hs.modrm_mod == 3 && b[d + 3].hs.modrm_reg == 2 && b[d + 3].hs.modrm_rm == kEdx;
    if (!Push(b[d + 1].hs, kEcx) || !MovReg(b[d + 2].hs, kEcx, kEax) || !callsEdx) return std::nullopt;
    const auto call = Load(b[d - 1].hs, kEdx, kEdx);
    const auto dispatcher = Load(b[d - 3].hs, kEax, kEax);
    if (!call || *call < 0 || (*call & 3) || Load(b[d - 2].hs, kEdx, kEax) != 0 || !dispatcher || *dispatcher <= 4) return std::nullopt;
    s.dispatchCall = static_cast<std::uint32_t>(*call);
    s.dispatcher = static_cast<std::uint32_t>(*dispatcher);
    // The id: two dwords of the entity block, through any register.
    const unsigned r0 = b[d - 7].hs.modrm_reg, r1 = b[d - 5].hs.modrm_reg;
    if (Load(b[d - 7].hs, r0, kEax) != 0 || Load(b[d - 5].hs, r1, kEax) != 4 || r0 == kEax || r1 == kEax) return std::nullopt;
    const auto id0 = Store(b[d - 6].hs, r0, kEsp), id1 = Store(b[d - 4].hs, r1, kEsp);
    if (!id0 || !id1 || *id1 != *id0 + 4 || *id0 <= s.m || *id0 + 8 > s.m + kMaxMessage) return std::nullopt;
    s.id = static_cast<std::uint32_t>(*id0 - s.m);
    // The block: the last write of eax before the id is read, `mov eax, [q+entity]`.
    std::optional<std::int32_t> entity;
    for (std::size_t i = d - 7; i-- > 0 && i + 24 > d;) {
        if (!WritesReg(b[i].hs, kEax)) continue;
        if (b[i].hs.opcode == 0x8B && b[i].hs.modrm_reg == kEax) {
            const auto o = Operand(b[i].hs);
            if (o && o->base != kEsp && o->disp >= 0 && o->disp < 0x100) entity = o->disp;
        }
        break;
    }
    if (!entity) return std::nullopt;
    s.entity = static_cast<std::uint32_t>(*entity);
    // Every write into the message from a few before the vtable's store up to
    // the call.
    std::set<std::int32_t> floats;
    std::set<std::int32_t> ones;
    for (std::size_t i = v >= 10 ? v - 10 : 0; i < d; ++i) {
        const hde32s& hs = b[i].hs;
        const auto o = Operand(hs);
        if (!At(o, kEsp) || o->disp < s.m || o->disp >= s.m + kMaxMessage || !WritesMemory(hs)) continue;
        const std::int32_t at = o->disp;
        if (i == v || at == *id0 || at == *id0 + 4) continue;
        if (MovssStore(hs, kEsp)) {
            floats.insert(at);
            continue;
        }
        std::optional<std::int32_t> value;
        if (hs.opcode == 0xC7 || hs.opcode == 0xC6) value = hs.opcode == 0xC7 ? static_cast<std::int32_t>(hs.imm.imm32) : static_cast<std::int8_t>(hs.imm.imm8);
        else if (hs.opcode == 0x89) value = ConstantIn(b, i, hs.modrm_reg);
        if (!value || (*value != 0 && *value != -1) || (*value == -1 && hs.opcode != 0x89 && hs.opcode != 0xC7)) return std::nullopt;
        if (*value == -1) ones.insert(at);
        else ones.erase(at);
    }
    if (ones.size() > 1) return std::nullopt;
    if (!ones.empty()) {
        const std::int32_t at = *ones.begin() - s.m;
        if (at % 4 || at + 4 > kMaxMessage) return std::nullopt;
        s.allOnes = static_cast<std::uint32_t>(at);
    }
    std::optional<std::int32_t> xy;
    for (const std::int32_t f : floats)
        if (!xy && floats.count(f + 4)) xy = f;
    if (!xy || floats.size() != 2) return std::nullopt;
    s.xy = static_cast<std::uint32_t>(*xy - s.m);
    return s;
}

}  // namespace

std::optional<SiteX86> ReadSiteStackX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t start, std::uintptr_t vtable) {
    if (!InReadonly(module, vtable)) return std::nullopt;
    const std::vector<Ins> b = BodyToPadding(mem, start);
    if (b.size() < 40 || !Push(b[0].hs, kEbp) || !MovReg(b[1].hs, kEbp, kEsp)) return std::nullopt;
    const std::size_t n = b.size();
    SiteX86 s;
    s.update = start;
    s.stackWeapon = true;

    // The weapon, kept in a register the calls leave alone: mov w, [ebp+8].
    std::optional<unsigned> self;
    for (std::size_t i = 2; i < std::min<std::size_t>(n, 12) && !self; ++i)
        if (b[i].hs.opcode == 0x8B && Load(b[i].hs, b[i].hs.modrm_reg, kEbp) == 8) self = b[i].hs.modrm_reg;
    if (!self || !(*self == 3 || *self == 6 || *self == 7)) return std::nullopt;
    const unsigned w = *self;
    for (std::size_t i = 0; i + 1 < n; ++i)
        if (WritesReg(b[i].hs, w) && !(b[i].hs.opcode == 0x8B && Load(b[i].hs, w, kEbp) == 8) && !Pop(b[i].hs, w)) return std::nullopt;

    // The owner's entity: mov a, [w+owner]; mov c, [a+block]; mov e, [c+entity].
    std::optional<std::size_t> chain;
    for (std::size_t i = 0; i + 2 < n && !chain; ++i) {
        const unsigned a = b[i].hs.modrm_reg, c = b[i + 1].hs.modrm_reg, e = b[i + 2].hs.modrm_reg;
        const auto owner = b[i].hs.opcode == 0x8B ? Load(b[i].hs, a, w) : std::nullopt;
        const auto block = b[i + 1].hs.opcode == 0x8B ? Load(b[i + 1].hs, c, a) : std::nullopt;
        const auto entity = b[i + 2].hs.opcode == 0x8B ? Load(b[i + 2].hs, e, c) : std::nullopt;
        if (!owner || !block || !entity || *owner < 0 || *block < 0 || *entity < 0 || a == w || c == w || e == w) continue;
        s.ownerField = static_cast<std::uint32_t>(*owner);
        s.ownerBlock = static_cast<std::uint32_t>(*block);
        s.ownerEntity = static_cast<std::uint32_t>(*entity);
        chain = i + 2;
    }
    if (!chain) return std::nullopt;

    // cmp byte [w+flag], 0 after it; mov byte [w+flag], 0 before the end.
    const auto flagAt = Find(b, *chain, n, [&](const Ins& i) {
        return i.hs.opcode == 0x80 && i.hs.modrm_reg == 7 && i.hs.imm.imm8 == 0 && At(Operand(i.hs), w);
    });
    if (!flagAt || Operand(b[*flagAt].hs)->disp < 0) return std::nullopt;
    s.flag = static_cast<std::uint32_t>(Operand(b[*flagAt].hs)->disp);
    const bool cleared = std::any_of(b.end() - std::min<std::size_t>(n, 12), b.end(), [&](const Ins& i) {
        return i.hs.opcode == 0xC6 && i.hs.modrm_reg == 0 && i.hs.imm.imm8 == 0 && At(Operand(i.hs), w) &&
               Operand(i.hs)->disp == static_cast<std::int32_t>(s.flag);
    });
    if (!cleared) return std::nullopt;

    // Every send of the message, all alike.
    std::optional<StackSend> send;
    std::optional<std::size_t> firstSend;
    for (std::size_t i = *flagAt; i < n; ++i) {
        const hde32s& hs = b[i].hs;
        if (hs.opcode != 0xC7 || hs.modrm_reg != 0 || hs.imm.imm32 != static_cast<std::uint32_t>(vtable) || !At(Operand(hs), kEsp)) continue;
        const auto one = ReadStackSend(b, i);
        if (!one || (send && !(*one == *send))) return std::nullopt;
        send = one;
        if (!firstSend) firstSend = i;
    }
    if (!send || send->dispatcher != s.ownerEntity) return std::nullopt;
    s.messageVtable = vtable;
    s.messageId = send->id;
    s.messageXy = send->xy;
    s.messageAllOnes = send->allOnes;
    s.messageSize = std::max(s.messageXy + 8, s.messageId + 8);
    s.entity = send->entity;
    s.dispatcher = send->dispatcher;
    s.dispatchCall = send->dispatchCall;

    // The y the first send carries: movss xmm, [w+y]; then within three
    // instructions xorps xmm, [mask].
    std::optional<std::int32_t> yField;
    for (std::size_t i = *flagAt; i < *firstSend && !yField; ++i) {
        const auto load = MovssLoad(b[i].hs, w);
        if (!load) continue;
        for (std::size_t j = i + 1; j < std::min(*firstSend, i + 5); ++j)
            if (XorpsConst(b[j].hs, load->first)) yField = load->second;
    }
    if (!yField || *yField < 4) return std::nullopt;
    s.place = static_cast<std::uint32_t>(*yField - 4);
    const auto storedInWeapon = [&](std::int32_t at) {
        return std::any_of(b.begin(), b.end(), [&](const Ins& x) { return MovssStore(x.hs, w) == at; });
    };
    if (!storedInWeapon(*yField - 4) || !storedInWeapon(*yField)) return std::nullopt;
    return s;
}

namespace {

// Every `call rel32` target in the module: a start the shape alone found (a
// C3 or CC byte inside an instruction reads like a ret before it) is a
// function only if the module calls it.
std::set<std::uintptr_t> CalledStarts(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::vector<std::uint8_t>& buffer) {
    std::set<std::uintptr_t> called;
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + 5, r.end - at);
            if (want < 5 || !mem.Read(at, buffer.data(), want)) continue;
            const std::size_t limit = std::min<std::size_t>(kChunk, want - 4);
            for (std::size_t i = 0; i < limit; ++i) {
                if (buffer[i] != 0xE8) continue;
                std::int32_t rel = 0;
                std::memcpy(&rel, buffer.data() + i + 1, sizeof(rel));
                const std::uintptr_t to = static_cast<std::uintptr_t>(static_cast<std::intptr_t>(at + i + 5) + rel);
                if (module.InCode(to)) called.insert(to);
            }
        }
    }
    return called;
}

// The function `anchor` lies in, as `read` reads it from its start: the
// starts before the anchor, closest first, after a ret, a `ret n` or int3
// padding, from where the instructions land on it, that the module calls.
// The window back from the anchor is cut at the start of its code range and
// to what reads. Counts the starts read in `starts`.
template <class F>
auto ReadFrom(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::set<std::uintptr_t>& called, std::uintptr_t anchor, std::size_t& starts, F read)
    -> decltype(read(anchor)) {
    std::size_t span = kMaxBack + 3;
    for (const cameraunlock::memory::Range& r : module.code)
        if (r.Contains(anchor)) span = std::min<std::size_t>(span, anchor - r.begin);
    std::vector<std::uint8_t> back(span);
    while (span > 3 && !mem.Read(anchor - span, back.data(), span)) span = span > 19 ? span - 16 : 3;
    if (span <= 3) return std::nullopt;
    const std::uintptr_t from = anchor - span;
    for (std::size_t k = 1; k + 3 <= span; ++k) {
        const std::size_t at = span - k;
        const bool afterRet = back[at - 1] == 0xC3 || back[at - 1] == 0xCC || (back[at - 3] == 0xC2 && back[at - 1] == 0x00);
        if (!afterRet) continue;
        std::uintptr_t pos = from + at;
        hde32s hs{};
        while (pos < anchor && DecodeAt(mem, pos, hs)) pos += hs.len;
        if (pos != anchor || !called.count(from + at)) continue;
        ++starts;
        if (auto s = read(from + at)) return s;
    }
    return std::nullopt;
}

std::string RvaText(std::uintptr_t at, std::uintptr_t base) {
    char hex[20];
    std::snprintf(hex, sizeof(hex), "%llx", static_cast<unsigned long long>(at - base));
    return hex;
}

constexpr char kEventName[] = "COffsetReticulePositionEvent";

// Far Cry 3's own form (SiteX86::stackWeapon): from the message class's type
// getter to its vtable, to its stores on the stack (`mov dword [esp+d],
// vtable`), to the function each lies in.
ResultX86 DiscoverStackX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::vector<std::uint8_t>& buffer) {
    ResultX86 r;
    const pawn::ClassResultX86 cls = pawn::FindClassX86(mem, module, kEventName);
    if (!cls.found) {
        r.why = cls.why;
        return r;
    }
    const auto vtable = static_cast<std::uint32_t>(cls.found->vtable);
    // C7 04 24 imm32, C7 44 24 d8 imm32, or C7 84 24 d32 imm32
    constexpr std::size_t kStore = 11;
    std::vector<std::uintptr_t> stores;
    for (const cameraunlock::memory::Range& range : module.code) {
        for (std::uintptr_t at = range.begin; at < range.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + kStore, range.end - at);
            if (want < kStore) continue;
            if (!mem.Read(at, buffer.data(), want)) {
                r.why = "the module's code cannot be read";
                return r;
            }
            const std::size_t limit = std::min<std::size_t>(kChunk, want - kStore + 1);
            for (std::size_t i = 0; i < limit; ++i) {
                const std::uint8_t* p = buffer.data() + i;
                if (p[0] != 0xC7 || p[2] != 0x24) continue;
                if ((p[1] == 0x04 && std::memcmp(p + 3, &vtable, 4) == 0) || (p[1] == 0x44 && std::memcmp(p + 4, &vtable, 4) == 0) ||
                    (p[1] == 0x84 && std::memcmp(p + 7, &vtable, 4) == 0))
                    stores.push_back(at + i);
            }
        }
    }
    const std::set<std::uintptr_t> called = CalledStarts(mem, module, buffer);
    std::set<std::uintptr_t> found;
    std::size_t starts = 0;
    for (const std::uintptr_t store : stores)
        if (const auto s = ReadFrom(mem, module, called, store, starts, [&](std::uintptr_t at) { return ReadSiteStackX86(mem, module, at, vtable); }))
            found.insert(s->update);
    if (found.size() != 1) {
        char why[260];
        std::snprintf(why, sizeof(why),
                      "%zu functions send %s the way the weapon's reticle update does, not one (%zu stores of its vtable on the stack, %zu called "
                      "function starts read)",
                      found.size(), kEventName, stores.size(), starts);
        r.why = why;
        return r;
    }
    r.found = ReadSiteStackX86(mem, module, *found.begin(), vtable);
    if (!r.found) r.why = "the weapon's reticle update read differently the second time (the code changed while it was read)";
    return r;
}

}  // namespace

ResultX86 DiscoverX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    std::vector<std::uint8_t> buffer(kChunk + kDispatchSize);
    std::vector<std::uintptr_t> anchors;
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + kDispatchSize, r.end - at);
            if (want < kDispatchSize || !mem.Read(at, buffer.data(), want)) continue;
            const std::size_t limit = std::min<std::size_t>(kChunk, want - kDispatchSize + 1);
            for (std::size_t i = 0; i < limit; ++i)
                if (buffer[i] == 0x8B && DispatchAt(buffer.data() + i)) anchors.push_back(at + i);
        }
    }
    const std::set<std::uintptr_t> called = anchors.empty() ? std::set<std::uintptr_t>{} : CalledStarts(mem, module, buffer);
    std::set<std::uintptr_t> found;
    std::size_t starts = 0;
    for (const std::uintptr_t anchor : anchors)
        if (const auto s = ReadFrom(mem, module, called, anchor, starts, [&](std::uintptr_t at) { return ReadSiteX86(mem, module, at); }))
            found.insert(s->update);
    ResultX86 r;
    if (found.empty()) {
        // Far Cry 3's own FC3.dll calls no constructor for the message.
        ResultX86 stack = DiscoverStackX86(mem, module, buffer);
        if (stack.found) return stack;
        char why[480];
        std::snprintf(why, sizeof(why),
                      "no weapon update sends the player's entity the crosshair's place (%zu dispatches, %zu called function starts read; %s)",
                      anchors.size(), starts, stack.why.c_str());
        r.why = why;
        return r;
    }
    if (found.size() > 1) {
        r.why = std::to_string(found.size()) + " functions send the crosshair's place the way the weapon's reticle update does";
        return r;
    }
    std::optional<SiteX86> s = ReadSiteX86(mem, module, *found.begin());
    if (!s) {
        r.why = "the weapon's reticle update read differently the second time (the code changed while it was read)";
        return r;
    }
    if (const auto why = ReadHolders(mem, module, called, *s, buffer)) {
        r.why = "the weapon's reticle update at RVA 0x" + RvaText(s->update, module.base) + ": " + *why;
        return r;
    }
    r.found = s;
    return r;
}

std::vector<std::string> DescribeX86(const SiteX86& s, std::uintptr_t base) {
    const auto rva = [&](std::uintptr_t a) { return static_cast<unsigned long long>(a - base); };
    if (s.stackWeapon) {
        char a[260], b[260];
        std::snprintf(a, sizeof(a),
                      "reticle: the weapon's reticle update RVA 0x%llx, (weapon, dt) on the stack, scripted flag +0x%x, place +0x%x; the weapon's "
                      "owner's entity is [[[weapon+0x%x]+0x%x]+0x%x]",
                      rva(s.update), s.flag, s.place, s.ownerField, s.ownerBlock, s.ownerEntity);
        std::snprintf(b, sizeof(b),
                      "reticle: the message vtable RVA 0x%llx made in place, 0x%x bytes, -1 at +0x%x, id +0x%x, x y +0x%x; sent to the "
                      "player's pawn+0x%x +0x%x vfunc +0x%x",
                      rva(s.messageVtable), s.messageSize, s.messageAllOnes, s.messageId, s.messageXy, s.entity, s.dispatcher, s.dispatchCall);
        return {a, b};
    }
    char a[260], b[260], c[260];
    std::snprintf(a, sizeof(a),
                  "reticle: the weapon's reticle update RVA 0x%llx, scripted flag +0x%x, place +0x%x, owner from +0x%x through RVA 0x%llx",
                  rva(s.update), s.flag, s.place, s.ownerField, rva(s.ownerGetter));
    std::snprintf(b, sizeof(b), "reticle: a player is owner+0x%x vfunc +0x%x, RVA 0x%llx, RVA 0x%llx", s.controller, s.controllerCall,
                  rva(s.toCharacter), rva(s.asPlayer));
    std::snprintf(c, sizeof(c),
                  "reticle: the message RVA 0x%llx vtable RVA 0x%llx, 0x%x bytes, id +0x%x, x y +0x%x; sent to owner+0x%x +0x%x vfunc +0x%x",
                  rva(s.messageCtor), rva(s.messageVtable), s.messageSize, s.messageId, s.messageXy, s.entity, s.dispatcher, s.dispatchCall);
    char d[260];
    std::snprintf(d, sizeof(d), "reticle: called from the weapon slot's update RVA 0x%llx, that from the weapon component's update RVA 0x%llx on +0x%x",
                  rva(s.slotUpdate), rva(s.component), s.slotField);
    return {a, b, c, d};
}

}  // namespace uht::dunia::reticle
