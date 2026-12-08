// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "code_shapes.h"

#include <cstring>
#include <map>
#include <set>

#include "code_reading.h"

namespace uht::hpl3 {
namespace {

using code::Bytes;
using code::Displacement;
using code::Head;
using code::Insn;
using code::kVolatile;
using code::OpcodeRegister;
using code::RegField;
using code::Rel32Target;
using code::RmField;

// [rcx + d] (or [rcx]) as the memory operand, no index.
std::optional<std::uint32_t> RcxDisp(const hde64s& h) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3 || h.modrm_rm != 1 || h.rex_b) return std::nullopt;
    const std::int64_t d = Displacement(h);
    if (d < 0) return std::nullopt;
    return static_cast<std::uint32_t>(d);
}

// One instruction of `shape` reading [rcx + d], then a return.
std::optional<std::uint32_t> OneInsnGetter(const cameraunlock::memory::Memory& mem, std::uintptr_t fn, bool (*shape)(const hde64s&)) {
    const std::vector<Insn> h = Head(mem, fn, 2);
    if (h.size() != 2 || !shape(h[0].h) || h[1].h.opcode != 0xC3) return std::nullopt;
    return RcxDisp(h[0].h);
}

}  // namespace

std::optional<std::uint32_t> FloatGetterOffset(const cameraunlock::memory::Memory& mem, std::uintptr_t fn) {
    return OneInsnGetter(mem, fn, [](const hde64s& h) {
        return h.opcode == 0x0F && h.opcode2 == 0x10 && h.p_rep == 0xF3 && RegField(h) == 0;
    });
}

std::optional<std::uint32_t> AddressGetterOffset(const cameraunlock::memory::Memory& mem, std::uintptr_t fn) {
    return OneInsnGetter(mem, fn, [](const hde64s& h) { return h.opcode == 0x8D && h.rex_w && RegField(h) == 0; });
}

std::optional<std::uint32_t> PointerGetterOffset(const cameraunlock::memory::Memory& mem, std::uintptr_t fn) {
    return OneInsnGetter(mem, fn, [](const hde64s& h) { return h.opcode == 0x8B && h.rex_w && RegField(h) == 0; });
}

std::optional<std::uint32_t> IntGetterOffset(const cameraunlock::memory::Memory& mem, std::uintptr_t fn) {
    return OneInsnGetter(mem, fn, [](const hde64s& h) { return h.opcode == 0x8B && !h.rex_w && RegField(h) == 0; });
}

std::optional<std::uintptr_t> ObjectLastTarget(const cameraunlock::memory::Memory& mem, std::uintptr_t fn, int args) {
    // Which incoming argument each register holds: rcx, rdx, r8, r9 start as
    // arguments 0 to 3, everything else as nothing.
    constexpr int kArgReg[4] = {1, 2, 8, 9};
    int holds[16];
    for (int& h : holds) h = -1;
    for (int i = 0; i < 4; ++i) holds[kArgReg[i]] = i;
    for (const Insn& i : Head(mem, fn, 12)) {
        const hde64s& h = i.h;
        if (h.opcode == 0xE9) {
            for (int a = 0; a + 1 < args; ++a)
                if (holds[kArgReg[a + 1]] != a) return std::nullopt;
            if (holds[kArgReg[0]] != args - 1) return std::nullopt;
            return Rel32Target(i);
        }
        // mov r, r (either encoding), 64-bit, or 32-bit for an enum argument.
        if ((h.opcode != 0x8B && h.opcode != 0x89) || !(h.flags & F_MODRM) || h.modrm_mod != 3) return std::nullopt;
        const int reg = RegField(h), rm = RmField(h);
        const int to = h.opcode == 0x8B ? reg : rm;
        const int from = h.opcode == 0x8B ? rm : reg;
        holds[to] = holds[from];
    }
    return std::nullopt;
}

std::optional<std::uint32_t> MemberAddressTaken(const cameraunlock::memory::Memory& mem, std::uintptr_t fn) {
    std::set<int> self = {1};
    for (const Insn& i : Head(mem, fn, 40)) {
        const hde64s& h = i.h;
        // A call leaves nothing in the volatile registers; a mov of an
        // immediate overwrites its register.
        if (h.opcode == 0xE8)
            for (const int r : kVolatile) self.erase(r);
        if (h.opcode >= 0xB8 && h.opcode <= 0xBF) self.erase(OpcodeRegister(h));
        if (!(h.flags & F_MODRM) || !h.rex_w) continue;
        const int rm = RmField(h);
        if (h.modrm_mod == 3) {
            // mov dst, src in either encoding.
            if (h.opcode == 0x8B && self.count(rm)) self.insert(RegField(h));
            if (h.opcode == 0x89 && self.count(RegField(h))) self.insert(rm);
            continue;
        }
        if (h.opcode != 0x8D || h.modrm_rm == 4 || (h.modrm_mod == 0 && h.modrm_rm == 5) || !self.count(rm)) continue;
        const std::int64_t d = Displacement(h);
        if (d < 0) return std::nullopt;
        return static_cast<std::uint32_t>(d);
    }
    return std::nullopt;
}

std::vector<std::uint32_t> RaisedBytes(const cameraunlock::memory::Memory& mem, std::uintptr_t fn) {
    std::set<std::uint32_t> out;
    // Each register that holds the camera, at its distance from the camera's
    // start: SOMA's setters store through rbx after `mov rbx, rcx`, or through
    // rcx after `add rcx, 0x238`.
    std::map<int, std::int64_t> self = {{1, 0}};
    for (const Insn& i : Head(mem, fn, 64)) {
        const hde64s& h = i.h;
        // A jump hands on to another function, whose stores are not this one's.
        if (h.opcode == 0xE9 || h.opcode == 0xEB || h.opcode == 0xCC) break;
        if (h.opcode == 0xE8) {
            for (const int r : kVolatile) self.erase(r);
            continue;
        }
        if (h.opcode >= 0xB8 && h.opcode <= 0xBF) {
            self.erase(OpcodeRegister(h));
            continue;
        }
        if (!(h.flags & F_MODRM)) continue;
        const int rm = RmField(h);
        const bool plainMemory = h.modrm_mod != 3 && h.modrm_rm != 4 && !(h.modrm_mod == 0 && h.modrm_rm == 5);
        if (h.modrm_mod == 3) {
            const auto copy = [&](int dst, int src) {
                if (const auto it = self.find(src); it != self.end() && h.rex_w) self[dst] = it->second;
                else self.erase(dst);
            };
            if (h.opcode == 0x8B) copy(RegField(h), rm);
            else if (h.opcode == 0x89) copy(rm, RegField(h));
            else if ((h.opcode == 0x81 || h.opcode == 0x83) && self.count(rm) && h.rex_w &&
                     (h.modrm_reg == 0 || h.modrm_reg == 5)) {
                const std::int64_t imm = h.opcode == 0x81 ? static_cast<std::int32_t>(h.imm.imm32)
                                                          : static_cast<std::int8_t>(h.imm.imm8);
                self[rm] += h.modrm_reg == 0 ? imm : -imm;
            } else if (h.opcode == 0x81 || h.opcode == 0x83 || h.opcode == 0x01 || h.opcode == 0x09 ||
                       h.opcode == 0x21 || h.opcode == 0x29 || h.opcode == 0x31) {
                self.erase(rm);
            } else if (h.opcode == 0x03 || h.opcode == 0x0B || h.opcode == 0x23 || h.opcode == 0x2B || h.opcode == 0x33) {
                self.erase(RegField(h));
            }
            continue;
        }
        if (h.opcode == 0x8D) {
            if (const auto it = self.find(rm); plainMemory && it != self.end() && h.rex_w) self[RegField(h)] = it->second + Displacement(h);
            else self.erase(RegField(h));
            continue;
        }
        if (h.opcode == 0x8B) {
            self.erase(RegField(h));
            continue;
        }
        if ((h.opcode != 0xC6 && h.opcode != 0xC7) || h.modrm_reg != 0 || !plainMemory) continue;
        const auto base = self.find(rm);
        if (base == self.end()) continue;
        const std::int64_t d = base->second + Displacement(h);
        if (d < 0) continue;
        std::uint64_t imm;
        int width;
        if (h.opcode == 0xC6) imm = h.imm.imm8, width = 1;
        else if (h.p_66) imm = h.imm.imm16, width = 2;
        else imm = h.imm.imm32, width = 4;
        for (int b = 0; b < width; ++b)
            if ((imm >> (8 * b)) & 0xFF) out.insert(static_cast<std::uint32_t>(d + b));
    }
    return {out.begin(), out.end()};
}

std::uintptr_t Forwarded(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t fn) {
    const std::vector<Insn> h = Head(mem, fn, 8);
    std::uintptr_t target = 0;
    int transfers = 0;
    for (const Insn& i : h) {
        if (i.h.opcode == 0xE8 || i.h.opcode == 0xE9) {
            ++transfers;
            target = Rel32Target(i);
        }
    }
    return transfers == 1 && module.InCode(target) ? target : fn;
}

std::vector<std::uintptr_t> CallersOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t fn) {
    std::vector<std::uintptr_t> out;
    for (const cameraunlock::memory::Range& r : module.code) {
        const std::vector<std::uint8_t> b = Bytes(mem, r);
        for (std::size_t i = 0; i + 5 <= b.size(); ++i) {
            if (b[i] != 0xE8) continue;
            std::int32_t rel;
            std::memcpy(&rel, &b[i + 1], 4);
            if (r.begin + i + 5 + static_cast<std::int64_t>(rel) == fn) out.push_back(r.begin + i);
        }
    }
    return out;
}

}  // namespace uht::hpl3
