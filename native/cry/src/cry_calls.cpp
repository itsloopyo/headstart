// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_calls.h"

#include <array>

namespace uht::cry::calls {
namespace {

using Regs = std::array<Val, 16>;

bool Known(const Val& v) { return v.kind != Val::Kind::Unknown; }

void Spoil(Regs& regs) {
    for (const int r : kVolatileRegs) regs[r] = {};
}

void Forget(Regs& regs, const hde64s& h) {
    const std::uint32_t written = Writes(h);
    for (int r = 0; r < 16; ++r)
        if ((written >> r) & 1) regs[r] = {};
}

// The object a loaded pointer was read off, as that object's own Val.
Val ObjectOf(const Val& loaded) { return {loaded.objKind, loaded.objOf, loaded.objOff}; }

// `add reg, imm` and `sub reg, imm`, 64-bit, on a register: its number and the
// signed amount.
std::optional<std::pair<int, std::int32_t>> AddImm(const hde64s& h) {
    if (!h.rex_w || h.modrm_mod != 3 || (h.opcode != 0x83 && h.opcode != 0x81)) return std::nullopt;
    const std::int32_t imm = h.opcode == 0x83 ? static_cast<std::int8_t>(h.imm.imm8) : static_cast<std::int32_t>(h.imm.imm32);
    if (h.modrm_reg == 0) return std::pair{RmField(h), imm};
    if (h.modrm_reg == 5) return std::pair{RmField(h), -imm};
    return std::nullopt;
}

}  // namespace

std::optional<std::vector<Call>> Calls(const Module& m, std::uintptr_t fn, int count) {
    Regs regs{};
    for (const int r : {kRcx, kRdx, kR8, 9}) regs[r] = {Val::Kind::Arg, r};
    std::vector<Call> out;
    std::uintptr_t at = fn;
    for (int k = 0; k < count; ++k) {
        Insn insn;
        if (!Decode(At(m.code, at, 16), at, insn)) return std::nullopt;
        const hde64s& h = insn.h;
        const std::uintptr_t next = at + h.len;
        if (OneByte(h, 0xC3) || OneByte(h, 0xC2) || OneByte(h, 0xCC)) return out;
        if (OneByte(h, 0xE9) || OneByte(h, 0xEB)) {
            const std::optional<std::uintptr_t> to = JumpTarget(insn);
            if (!to || *to <= at || !m.module.InCode(*to)) return out;
            at = *to;
            continue;
        }
        const bool call = IndirectCall(h);
        const bool tail = OneByte(h, 0xFF) && h.modrm_reg == 4;
        if (call || tail) {
            const std::optional<MemRef> slot = BaseDisp(h);
            const bool listed =
                slot && regs[slot->base].kind == Val::Kind::Loaded && regs[slot->base].off + slot->disp >= 0;
            if (listed)
                out.push_back({at, h.len, static_cast<std::uint32_t>(regs[slot->base].off + slot->disp), ObjectOf(regs[slot->base]),
                               regs[kRcx], regs[kRdx]});
            if (tail) return out;
            Spoil(regs);
            if (listed) regs[kRax] = {Val::Kind::Result, static_cast<std::int64_t>(out.size() - 1)};
            at = next;
            continue;
        }
        if (OneByte(h, 0xE8)) {
            Spoil(regs);
            at = next;
            continue;
        }
        // cdqe keeps what rax stands for: a 32-bit result widened.
        if (OneByte(h, 0x98)) {
            at = next;
            continue;
        }
        if (const auto mov = MovRegReg(h)) {
            regs[mov->first] = regs[mov->second];
            at = next;
            continue;
        }
        // mov r32, r32: an integer handed on, such as an entity id or an
        // index. A pointer cut to 32 bits is no longer one.
        if (!h.rex_w && h.modrm_mod == 3 && (OneByte(h, 0x8B) || OneByte(h, 0x89)) && !h.p_66) {
            const int dst = OneByte(h, 0x8B) ? RegField(h) : RmField(h), src = OneByte(h, 0x8B) ? RmField(h) : RegField(h);
            const Val v = regs[src];
            regs[dst] = (v.kind == Val::Kind::Arg || v.kind == Val::Kind::Result) && v.off == 0 ? v : Val{};
            at = next;
            continue;
        }
        if (h.rex_w && OneByte(h, 0x8B)) {
            const int dst = RegField(h);
            if (const std::optional<std::uintptr_t> global = RipTarget(insn)) {
                regs[dst] = {Val::Kind::Global, static_cast<std::int64_t>(*global)};
                at = next;
                continue;
            }
            if (const std::optional<MemRef> src = BaseDisp(h)) {
                const Val from = regs[src->base];
                regs[dst] = {Val::Kind::Loaded, static_cast<std::int64_t>(at), 0, from.kind, from.of, from.off + src->disp};
                if (!Known(from)) regs[dst].objKind = Val::Kind::Unknown;
                at = next;
                continue;
            }
        }
        if (h.rex_w && OneByte(h, 0x8D) && !RipTarget(insn)) {
            const int dst = RegField(h);
            if (const std::optional<MemRef> src = BaseDisp(h); src && Known(regs[src->base])) {
                Val v = regs[src->base];
                v.off += src->disp;
                regs[dst] = v;
                at = next;
                continue;
            }
        }
        if (const auto add = AddImm(h); add && Known(regs[add->first])) {
            regs[add->first].off += add->second;
            at = next;
            continue;
        }
        Forget(regs, h);
        at = next;
    }
    return std::nullopt;
}

}  // namespace uht::cry::calls
