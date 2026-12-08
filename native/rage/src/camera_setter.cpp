// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "camera_setter.h"

#include <hde/hde64.h>

#include <array>
#include <cstdio>
#include <map>
#include <set>

#include "image_scan.h"

namespace uht::rage {
namespace {

constexpr unsigned kRcx = 1, kRdx = 2, kR8 = 8;

std::string Hex(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "+0x%x", v);
    return b;
}

std::string Rva(std::uintptr_t at, std::uintptr_t base) {
    char b[24];
    std::snprintf(b, sizeof(b), "RVA 0x%llx", static_cast<unsigned long long>(at - base));
    return b;
}

std::string Offsets(const std::set<std::uint32_t>& offsets) {
    std::string s;
    for (std::uint32_t o : offsets) s += (s.empty() ? "" : ", ") + Hex(o);
    return s.empty() ? "none" : s;
}

// Offsets o where o, o + 0x10, o + 0x20 and o + 0x30 are all in `disps`.
std::set<std::uint32_t> FourRows(const std::set<std::uint32_t>& disps) {
    std::set<std::uint32_t> out;
    for (std::uint32_t d : disps)
        if (d % 16 == 0 && disps.count(d + 0x10) && disps.count(d + 0x20) && disps.count(d + 0x30)) out.insert(d);
    return out;
}

// One decoded instruction, with its ModRM fields widened by REX and its memory
// operand read when it is [base + disp] (no SIB, not rip-relative).
struct Insn {
    hde64s h{};
    std::uintptr_t next = 0;
    unsigned reg = 0, rm = 0;
    bool memory = false;  // a ModRM memory operand
    bool plain = false;   // ... of the form [rm + disp]
    std::int32_t disp = 0;
};

bool Decode(std::uintptr_t at, Insn& i) {
    i = {};
    const unsigned len = hde64_disasm(reinterpret_cast<const void*>(at), &i.h);
    if (i.h.flags & F_ERROR) return false;
    i.next = at + len;
    if (i.h.flags & F_MODRM) {
        i.reg = i.h.modrm_reg | (i.h.rex_r << 3);
        i.rm = i.h.modrm_rm | (i.h.rex_b << 3);
        i.memory = i.h.modrm_mod != 3;
        i.plain = i.memory && i.h.modrm_rm != 4 && !(i.h.modrm_mod == 0 && i.h.modrm_rm == 5);
        if (i.h.modrm_mod == 1) i.disp = static_cast<std::int8_t>(i.h.disp.disp8);
        if (i.h.modrm_mod == 2) i.disp = static_cast<std::int32_t>(i.h.disp.disp32);
    }
    return true;
}

// A full 16-byte move (movups/movaps, or the 66 forms), not movss/movsd:
// 0F 10 / 0F 28 load, 0F 11 / 0F 29 store.
bool VectorMove(const Insn& i, std::uint8_t movups, std::uint8_t movaps) {
    return i.h.opcode == 0x0F && (i.h.opcode2 == movups || i.h.opcode2 == movaps) && i.h.p_rep == 0;
}

// Whether `i` may leave rcx holding something else: a call (rcx is volatile),
// or an instruction whose destination is rcx.
bool WritesRcx(const Insn& i) {
    const std::uint8_t op = i.h.opcode;
    const bool modrm = (i.h.flags & F_MODRM) != 0;
    const bool rmIsRcx = modrm && !i.memory && i.rm == kRcx;
    const bool regIsRcx = modrm && i.reg == kRcx;
    if (op == 0xE8 || (op == 0xFF && (i.h.modrm_reg == 2 || i.h.modrm_reg == 3))) return true;
    if ((op == 0x59 || op == 0xB9) && !i.h.rex_b) return true;
    switch (op) {
        case 0x03: case 0x0B: case 0x13: case 0x1B: case 0x23: case 0x2B: case 0x33: case 0x8B: case 0x8D:
            return regIsRcx;
        case 0x01: case 0x09: case 0x11: case 0x19: case 0x21: case 0x29: case 0x31: case 0x89: case 0xC7:
        case 0xC1: case 0xD1: case 0xD3: case 0xFF:
            return rmIsRcx;
        case 0x81: case 0x83:
            return rmIsRcx && i.h.modrm_reg != 7;
        case 0xF7:
            return rmIsRcx && i.h.modrm_reg >= 2;
        case 0x87:
            return regIsRcx || rmIsRcx;
        case 0x0F: {
            const std::uint8_t op2 = i.h.opcode2;
            return regIsRcx &&
                   ((op2 >= 0x40 && op2 <= 0x4F) || op2 == 0xAF || op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF);
        }
        default:
            return false;
    }
}

// Whether `i` leaves the straight line: a jump of any kind or a return.
bool Branches(const Insn& i) {
    const std::uint8_t op = i.h.opcode;
    return op == 0xE9 || op == 0xEB || op == 0xC3 || op == 0xC2 || (op >= 0x70 && op <= 0x7F) ||
           (op == 0x0F && i.h.opcode2 >= 0x80 && i.h.opcode2 <= 0x8F) ||
           (op == 0xFF && (i.h.modrm_reg == 4 || i.h.modrm_reg == 5));
}

// Whether [at, at + n) is committed and readable: the decoder reads a
// function's bytes in place, up to 15 past its end.
bool Readable(std::uintptr_t at, std::size_t n) {
    std::size_t seen = 0;
    ForEachReadable(at, n, [&](const std::uint8_t* p, std::size_t len) {
        if (reinterpret_cast<std::uintptr_t>(p) == at + seen) seen += len;
    });
    return seen == n;
}

bool Readable(const FunctionRange& f) { return Readable(f.begin, f.end - f.begin + 15); }

// The offsets at which `f` stores, through rcx, all four rows of the matrix
// its `arg` register points at: row k loaded from [arg + 16k] into a register
// and stored from it at o + 16k, with only a shufps that keeps its own x and y
// in between. Every other instruction that writes the register forgets it,
// and nothing is taken once rcx may have changed. False when the function is
// not readable or does not decode; hde64 has no tables for SSSE3, SSE4 or VEX
// (0F 38, 0F 3A, C4, C5, 62), so one of those in a setter refuses.
bool RowsKept(const FunctionRange& f, unsigned arg, std::set<std::uint32_t>& out) {
    if (!Readable(f)) return false;
    std::array<int, 16> row;
    row.fill(-1);
    std::map<std::uint32_t, unsigned> stored;
    Insn i;
    for (std::uintptr_t at = f.begin; at < f.end; at = i.next) {
        if (!Decode(at, i)) return false;
        if (WritesRcx(i)) break;
        if (i.h.opcode != 0x0F || !(i.h.flags & F_MODRM)) continue;
        const std::uint8_t op = i.h.opcode2;
        if (VectorMove(i, 0x10, 0x28)) {
            if (i.memory)
                row[i.reg] = i.plain && i.rm == arg && i.disp >= 0 && i.disp <= 0x30 && i.disp % 16 == 0 ? i.disp / 16 : -1;
            else
                row[i.reg] = row[i.rm];
        } else if (VectorMove(i, 0x11, 0x29)) {
            if (!i.memory) {
                row[i.rm] = row[i.reg];
            } else if (i.plain && i.rm == kRcx && row[i.reg] >= 0 && i.disp >= 16 * row[i.reg]) {
                stored[static_cast<std::uint32_t>(i.disp - 16 * row[i.reg])] |= 1u << row[i.reg];
            }
        } else if (op == 0xC6 && i.h.p_66 == 0 && (i.h.imm.imm8 & 0x0F) == 0x04) {
            // shufps r, x, imm with lanes 0 and 1 r's own: the row as it was, its z and w from x.
        } else if (op == 0x11 || op == 0x13 || op == 0x17 || op == 0x29 || op == 0x2B || op == 0x7F || op == 0xD6) {
            // A store form (movss/movsd, movlps, movhps, movntps, movdqa/u, movq): its register is read; a register
            // operand is the one written.
            if (!i.memory) row[i.rm] = -1;
        } else {
            row[i.reg] = -1;
        }
    }
    for (const auto& [o, rows] : stored)
        if (rows == 0xF) out.insert(o);
    return true;
}

// Every direct call's target in `f`. False when the function is not readable
// or does not decode.
bool Calls(const FunctionRange& f, std::set<std::uintptr_t>& out) {
    if (!Readable(f)) return false;
    Insn i;
    for (std::uintptr_t at = f.begin; at < f.end; at = i.next) {
        if (!Decode(at, i)) return false;
        if (i.h.opcode == 0xE8) out.insert(i.next + static_cast<std::intptr_t>(static_cast<std::int32_t>(i.h.imm.imm32)));
    }
    return true;
}

// The 16-byte loads through rcx at the start of `f`, up to the first branch,
// call or write to rcx. False when the function is not readable or does not
// decode.
bool LoadsThroughRcx(const FunctionRange& f, std::set<std::uint32_t>& out) {
    if (!Readable(f)) return false;
    Insn i;
    for (std::uintptr_t at = f.begin; at < f.end; at = i.next) {
        if (!Decode(at, i)) return false;
        if (WritesRcx(i) || Branches(i)) return true;
        if (VectorMove(i, 0x10, 0x28) && i.plain && i.rm == kRcx && i.disp >= 0) out.insert(static_cast<std::uint32_t>(i.disp));
    }
    return true;
}

// movss [base + d], xmm (F3, REX optional, 0F 11, mod 10) anywhere in `f`.
bool StoresFloat(const FunctionRange& f, unsigned base, std::uint32_t d) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(f.begin);
    const std::size_t n = f.end - f.begin;
    for (std::size_t k = 0; k + 8 <= n; ++k) {
        if (p[k] != 0xF3) continue;
        std::size_t q = k + 1;
        unsigned rexB = 0;
        if ((p[q] & 0xF0) == 0x40) rexB = p[q++] & 1;
        if (q + 7 > n || p[q] != 0x0F || p[q + 1] != 0x11) continue;
        const std::uint8_t modrm = p[q + 2];
        if ((modrm & 0xC0) == 0x80 && static_cast<unsigned>(modrm & 7) == (base & 7) && rexB == (base >> 3) && U32(p + q + 3) == d) return true;
    }
    return false;
}

// The perspective projections `f` builds: mov dword [base + o + 0x2c], -1.0
// (C7 /0, mod 10), with movss stores through the same base at o, o + 0x14,
// o + 0x28 and o + 0x38.
std::set<std::uint32_t> Perspectives(const FunctionRange& f) {
    std::set<std::uint32_t> out;
    const auto* p = reinterpret_cast<const std::uint8_t*>(f.begin);
    const std::size_t n = f.end - f.begin;
    for (std::size_t j = 1; j + 10 <= n; ++j) {
        const std::uint8_t modrm = p[j + 1];
        if (p[j] != 0xC7 || (modrm & 0xC0) != 0x80 || (modrm & 0x38) != 0 || (modrm & 7) == 4) continue;
        if (U32(p + j + 6) != 0xBF800000u) continue;
        const std::uint32_t disp = U32(p + j + 2);
        if (disp < 0x2c || (disp - 0x2c) % 16 != 0) continue;
        const unsigned base = (modrm & 7) | ((p[j - 1] & 0xF0) == 0x40 ? (p[j - 1] & 1) << 3 : 0);
        const std::uint32_t o = disp - 0x2c;
        if (StoresFloat(f, base, o) && StoresFloat(f, base, o + 0x14) && StoresFloat(f, base, o + 0x28) &&
            StoresFloat(f, base, o + 0x38))
            out.insert(o);
    }
    return out;
}

}  // namespace

std::optional<CameraSetter> FindCameraSetter(std::uintptr_t imageBase, std::size_t imageSize,
                                             const std::vector<FunctionRange>& functions, std::string& why) {
    // Every displacement each function stores an xmm register at through rcx:
    // movaps or movups [rcx+disp32], xmm (0F 29 or 0F 11, mod 10, rm rcx).
    std::map<std::uintptr_t, std::set<std::uint32_t>> stores;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> jumps;  // (from, to)
    ForEachReadable(imageBase, imageSize, [&](const std::uint8_t* p, std::size_t n) {
        for (std::size_t i = 0; i + 7 <= n; ++i) {
            const auto at = reinterpret_cast<std::uintptr_t>(p + i);
            if (p[i] == 0xE9) jumps.emplace_back(at, at + 5 + Rel32(p + i + 1));
            if (p[i] != 0x0F || (p[i + 1] != 0x11 && p[i + 1] != 0x29) || (p[i + 2] & 0xC7) != 0x81) continue;
            if (const FunctionRange* f = Containing(functions, at)) stores[f->begin].insert(U32(p + i + 3));
        }
    });
    std::map<std::uintptr_t, const FunctionRange*> storesRows;
    for (const auto& [begin, disps] : stores)
        if (!FourRows(disps).empty()) storesRows[begin] = Containing(functions, begin);
    std::vector<CameraSetter> found;
    std::string unread;
    std::set<std::pair<std::uintptr_t, std::uintptr_t>> pairs;
    for (const auto& [from, to] : jumps) {
        const FunctionRange* f = Containing(functions, from);
        if (!f || f->begin == to || !storesRows.count(f->begin) || !storesRows.count(to)) continue;
        if (!pairs.insert({f->begin, to}).second) continue;
        std::set<std::uint32_t> previous, camera;
        if (!RowsKept(*f, kR8, previous) || !RowsKept(*storesRows.at(to), kRdx, camera)) {
            unread += (unread.empty() ? "" : ", ") + Rva(f->begin, imageBase);
            continue;
        }
        if (previous.size() == 1 && camera.size() == 1) found.push_back({f->begin, to, *camera.begin(), *previous.begin()});
    }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " of " + std::to_string(pairs.size()) +
              " functions that store four rows through rcx and jump to another that does keep the rows of their matrix "
              "arguments (r8, then rdx) at one offset each; the setter is exactly one" +
              (unread.empty() ? "" : " (not decoded: " + unread + ")");
        return std::nullopt;
    }
    return found[0];
}

std::optional<std::uint32_t> FindProjection(std::uintptr_t imageBase, std::size_t imageSize,
                                            const std::vector<FunctionRange>& functions, const CameraSetter& setter,
                                            std::string& why) {
    const FunctionRange* current = Containing(functions, setter.current);
    std::set<std::uintptr_t> calls;
    if (!current || !Calls(*current, calls)) {
        why = "the camera setter at " + Rva(setter.current, imageBase) + " is not a function the backend can read";
        return std::nullopt;
    }
    if (calls.size() != 1) {
        why = "the camera setter at " + Rva(setter.current, imageBase) + " calls " + std::to_string(calls.size()) +
              " functions; the projection is read from the one that rebuilds the viewport's matrices";
        return std::nullopt;
    }
    const std::uintptr_t rebuild = *calls.begin();
    const FunctionRange* rebuildRange = Containing(functions, rebuild);
    std::set<std::uint32_t> loads;
    if (!rebuildRange || rebuildRange->begin != rebuild || !LoadsThroughRcx(*rebuildRange, loads)) {
        why = "the camera setter's one call, to " + Rva(rebuild, imageBase) + ", is not a function the backend can read";
        return std::nullopt;
    }
    const std::set<std::uint32_t> read = FourRows(loads);
    std::set<std::uintptr_t> callers;
    ForEachReadable(imageBase, imageSize, [&](const std::uint8_t* p, std::size_t n) {
        for (std::size_t i = 0; i + 5 <= n; ++i) {
            if (p[i] != 0xE8) continue;
            const auto at = reinterpret_cast<std::uintptr_t>(p + i);
            if (at + 5 + Rel32(p + i + 1) != rebuild) continue;
            if (const FunctionRange* f = Containing(functions, at)) callers.insert(f->begin);
        }
    });
    std::set<std::uint32_t> built, both;
    std::string unread;
    for (std::uintptr_t begin : callers) {
        const FunctionRange& f = *Containing(functions, begin);
        if (!Readable(f.begin, f.end - f.begin)) {
            unread += (unread.empty() ? "" : ", ") + Rva(begin, imageBase);
            continue;
        }
        for (std::uint32_t o : Perspectives(f)) built.insert(o);
    }
    for (std::uint32_t o : built)
        if (read.count(o)) both.insert(o);
    if (both.size() != 1) {
        why = "the viewport rebuild at " + Rva(rebuild, imageBase) + " reads four rows at " + Offsets(read) + " and its " +
              std::to_string(callers.size()) + " callers build perspective projections at " + Offsets(built) +
              "; the projection is the one offset in both" +
              (unread.empty() ? "" : " (callers not readable: " + unread + ")");
        return std::nullopt;
    }
    return *both.begin();
}

}  // namespace uht::rage
