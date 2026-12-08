// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "walk_x64.h"

#include <algorithm>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <hde/hde64.h>

namespace uht::source {
namespace x64 {

int Insn::Width() const {
    if (opcode == 0x88 || opcode == 0xC6 || opcode == 0x8A) return 1;
    if (prefix66) return 2;
    return rexW ? 8 : 4;
}

Insn Decode(const Image& image, Va at) {
    hde64s h{};
    const unsigned len = hde64_disasm(image.Ptr(at), &h);
    if (h.flags & F_ERROR) throw std::runtime_error("code at " + Hex(at) + " does not decode");
    Insn i;
    i.at = at;
    i.next = at + len;
    i.opcode = h.opcode;
    i.opcode2 = h.opcode2;
    i.rexW = h.rex_w != 0;
    i.prefix66 = (h.flags & F_PREFIX_66) != 0;
    i.prefixF3 = h.p_rep == 0xF3;
    i.modrm = (h.flags & F_MODRM) != 0;
    if (i.modrm) {
        i.mod = h.modrm_mod;
        i.reg = h.modrm_reg | (h.rex_r << 3);
        i.rm = h.modrm_rm | (h.rex_b << 3);
        if (i.mod != 3) {
            if (h.modrm_rm == 4) {
                const bool noBase = h.sib_base == 5 && i.mod == 0;
                i.base = noBase ? Insn::kNone : h.sib_base | (h.rex_b << 3);
                const int index = h.sib_index | (h.rex_x << 3);
                i.index = index == 4 ? Insn::kNone : index;
            } else if (h.modrm_rm == 5 && i.mod == 0) {
                i.base = Insn::kRip;
            } else {
                i.base = i.rm;
            }
            if (h.flags & F_DISP8) i.disp = static_cast<std::int8_t>(h.disp.disp8);
            else if (h.flags & F_DISP32) i.disp = static_cast<std::int32_t>(h.disp.disp32);
        }
    } else if ((i.opcode >= 0x50 && i.opcode <= 0x5F) || (i.opcode >= 0xB0 && i.opcode <= 0xBF) || (i.opcode >= 0x91 && i.opcode <= 0x97)) {
        i.reg = (i.opcode & 7) | (h.rex_b << 3);
        // Without a REX prefix B4..B7 move into ah, ch, dh and bh.
        if (i.opcode >= 0xB4 && i.opcode <= 0xB7 && !(h.flags & F_PREFIX_REX)) i.reg = i.opcode & 3;
    }
    if (h.flags & F_IMM64) {
        i.hasImm = true;
        i.imm = static_cast<std::int64_t>(h.imm.imm64);
    } else if (h.flags & F_IMM32) {
        i.hasImm = true;
        i.imm32 = h.imm.imm32;
        i.imm = static_cast<std::int32_t>(h.imm.imm32);
    } else if (h.flags & F_IMM16) {
        i.hasImm = true;
        i.imm = h.imm.imm16;
    } else if (h.flags & F_IMM8) {
        i.hasImm = true;
        i.imm = static_cast<std::int8_t>(h.imm.imm8);
    }
    return i;
}

}  // namespace x64

namespace {

using x64::Insn;

constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRsp = 4, kR8 = 8, kR9 = 9;

// What a register is known to hold, for the calls a method makes on its own
// object: `this`, its vtable, or one of the vtable's entries.
struct Tag {
    enum Kind : std::uint8_t { Unknown, This, Vtable, Entry } kind = Unknown;
    std::uint32_t slot = 0;
};

// One path's state through a function.
struct State {
    Tag tag[16];
    bool written[16] = {};               // written on this path before any read
    std::optional<std::int64_t> rsp = 0;  // rsp minus the entry's rsp, while known
    std::optional<std::int64_t> alias[16];  // a register holding the entry's rsp plus this
    std::optional<std::int64_t> constant[16];
};

int SlotOf(int reg) {
    switch (reg) {
        case kRcx: return 0;
        case kRdx: return 1;
        case kR8: return 2;
        case kR9: return 3;
        default: return -1;
    }
}

void Forget(State& s, int reg) {
    s.tag[reg] = {};
    s.alias[reg].reset();
    s.constant[reg].reset();
    if (reg != kRsp) s.written[reg] = true;
}

// Rax, rcx, rdx and r8 to r11 do not survive a call.
void Call(State& s) {
    for (int r : {0, 1, 2, 8, 9, 10, 11}) Forget(s, r);
}

// Two-byte opcodes whose ModRM.reg names an XMM or MMX register.
bool VectorOp(std::uint8_t op2) {
    return (op2 >= 0x10 && op2 <= 0x17) || (op2 >= 0x28 && op2 <= 0x2F) || (op2 >= 0x50 && op2 <= 0x7F) || op2 == 0xC2 || op2 == 0xC4 ||
           op2 == 0xC5 || op2 == 0xC6 || op2 >= 0xD0 || op2 == 0x38 || op2 == 0x3A;
}

class Walker {
public:
    Walker(const Image& image, Va entry, std::uint32_t limit) : image_(image), lo_(entry), hi_(entry + limit) {}

    Walk Run() {
        State start;
        start.tag[kRcx] = {Tag::This};
        std::vector<std::pair<Va, State>> todo{{lo_, start}};
        std::set<Va> seen;
        while (!todo.empty()) {
            auto [at, s] = std::move(todo.back());
            todo.pop_back();
            while (at >= lo_ && at < hi_ && image_.InCode(at)) {
                if (!seen.insert(at).second) break;
                const Insn i = x64::Decode(image_, at);
                if (i.next > w_.end) w_.end = i.next;
                const std::optional<Va> branch = Step(s, i);
                if (branch && *branch >= lo_ && *branch < hi_) todo.emplace_back(*branch, s);
                if (stop_) {
                    stop_ = false;
                    break;
                }
                at = i.next;
            }
        }
        return w_;
    }

private:
    void ReadReg(const State& s, int reg) {
        const int slot = SlotOf(reg);
        if (slot >= 0 && !s.written[reg]) w_.slots = std::max(w_.slots, slot + 1);
    }

    // The address the memory operand names reads its base and index; a read
    // of the caller's stack past the home space is an argument.
    void Address(const State& s, const Insn& i, bool readsMemory) {
        if (i.base >= 0 && i.base < 16) ReadReg(s, i.base);
        if (i.index >= 0) ReadReg(s, i.index);
        if (!readsMemory || i.index >= 0 || i.base < 0 || i.base >= 16) return;
        std::optional<std::int64_t> from;
        if (i.base == kRsp) from = s.rsp;
        else from = s.alias[i.base];
        if (!from) return;
        const std::int64_t offset = *from + i.disp;
        if (offset >= 0x28) w_.slots = std::max(w_.slots, 4 + static_cast<int>((offset - 0x28) / 8) + 1);
    }

    void Write(State& s, int reg) { Forget(s, reg); }

    // r/m read (and maybe written) as a general operand.
    void ReadRm(State& s, const Insn& i) {
        if (i.Memory()) Address(s, i, true);
        else ReadReg(s, i.rm);
    }
    void WriteRm(State& s, const Insn& i) {
        if (i.Memory()) Address(s, i, false);
        else Write(s, i.rm);
    }

    Tag Load(const State& s, const Insn& i) const {
        if (!i.Memory() || i.base < 0 || i.base >= 16 || i.index >= 0) return {};
        const Tag& b = s.tag[i.base];
        if (b.kind == Tag::This && i.disp == 0) return {Tag::Vtable};
        if (b.kind == Tag::Vtable && i.disp >= 0) return {Tag::Entry, static_cast<std::uint32_t>(i.disp)};
        return {};
    }

    void Note(const Insn& i) {
        if (i.hasImm && i.imm32) w_.immediates.insert(i.imm32);
        if (i.hasImm && i.opcode >= 0xB8 && i.opcode <= 0xBF && i.rexW) w_.immediates.insert(static_cast<Va>(i.imm));
        if (i.RipRelative()) w_.immediates.insert(i.RipTarget());
        else if (i.Memory() && (i.disp < -128 || i.disp > 127)) w_.immediates.insert(static_cast<std::uint32_t>(i.disp));
        if (i.opcode == 0x80 && i.reg == 7 && i.mod == 1 && i.index < 0 && i.imm == 0)
            w_.zeroByteTests.insert(static_cast<std::uint8_t>(i.disp));
    }

    // Steps over `i`; a conditional branch's target comes back to be walked
    // later, and stop_ ends the path.
    std::optional<Va> Step(State& s, const Insn& i) {
        Note(i);
        const std::uint8_t op = i.opcode;
        if (op == 0xC3 || op == 0xC2) {
            w_.returns.insert(0);
            stop_ = true;
            return std::nullopt;
        }
        if (op == 0xCC) {
            stop_ = true;
            return std::nullopt;
        }
        if (op == 0xE8) {
            w_.calls.insert(i.next + static_cast<Va>(i.imm));
            if (ProbesStack(s, i)) {
                // __chkstk: handed the frame size in eax, it keeps every
                // register but r10 and r11, and the caller takes the size off rsp.
                Forget(s, 10);
                Forget(s, 11);
            } else {
                Call(s);
            }
            return std::nullopt;
        }
        if (op == 0xE9 || op == 0xEB) {
            // A jump out of the window is a tail call into another function.
            stop_ = true;
            return i.next + static_cast<Va>(i.imm);
        }
        if ((op >= 0x70 && op <= 0x7F) || op == 0xE3) return i.next + static_cast<Va>(i.imm);
        if (op == 0x0F && i.opcode2 >= 0x80 && i.opcode2 <= 0x8F) return i.next + static_cast<Va>(i.imm);
        if (op == 0xFF && (i.reg == 2 || i.reg == 3 || i.reg == 4 || i.reg == 5)) {
            const Tag target = i.Memory() ? Load(s, i) : s.tag[i.rm];
            if (target.kind == Tag::Entry && s.tag[kRcx].kind == Tag::This) w_.thisCalls.insert(target.slot);
            ReadRm(s, i);
            if (i.reg >= 4) stop_ = true;  // a jump through a pointer: a tail call or a switch
            else Call(s);
            return std::nullopt;
        }
        Data(s, i);
        return std::nullopt;
    }

    // A call to __chkstk: eax holds a constant, and `sub rsp, rax` follows.
    bool ProbesStack(const State& s, const Insn& call) const {
        if (!s.constant[kRax] || !image_.InCode(call.next)) return false;
        const Insn n = x64::Decode(image_, call.next);
        return n.opcode == 0x2B && n.rexW && n.mod == 3 && n.reg == kRsp && n.rm == kRax;
    }

    void Data(State& s, const Insn& i) {
        const std::uint8_t op = i.opcode;
        if (op == 0x0F) {
            TwoByte(s, i);
            return;
        }
        if (op < 0x40 && (op & 7) < 4 && i.modrm) {
            const bool cmp = op >= 0x38;
            // add or sub rsp, reg: the frame grows by a size worked out in a register.
            if ((op == 0x03 || op == 0x2B) && i.mod == 3 && i.reg == kRsp) {
                ReadReg(s, i.rm);
                if (s.rsp && s.constant[i.rm]) *s.rsp += op == 0x2B ? -*s.constant[i.rm] : *s.constant[i.rm];
                else s.rsp.reset();
                return;
            }
            // xor and sub of a register with itself only write it.
            if ((op == 0x31 || op == 0x33 || op == 0x29 || op == 0x2B) && i.mod == 3 && i.reg == i.rm) {
                Write(s, i.reg);
                return;
            }
            if (op & 2) {  // reg op= r/m
                ReadRm(s, i);
                ReadReg(s, i.reg);
                if (!cmp) Write(s, i.reg);
            } else {  // r/m op= reg
                ReadReg(s, i.reg);
                ReadRm(s, i);
                if (!cmp) WriteRm(s, i);
            }
            return;
        }
        if (op < 0x40 && ((op & 7) == 4 || (op & 7) == 5)) {
            ReadReg(s, kRax);
            if (op < 0x38) Write(s, kRax);
            return;
        }
        if (op >= 0x50 && op <= 0x57) {
            ReadReg(s, i.reg);
            if (s.rsp) *s.rsp -= 8;
            return;
        }
        if (op >= 0x58 && op <= 0x5F) {
            Write(s, i.reg);
            if (s.rsp) *s.rsp += 8;
            return;
        }
        if (op == 0x68 || op == 0x6A) {
            if (s.rsp) *s.rsp -= 8;
            return;
        }
        if (op == 0x63 || op == 0x69 || op == 0x6B) {
            ReadRm(s, i);
            Write(s, i.reg);
            return;
        }
        if (op >= 0x80 && op <= 0x83) {
            ReadRm(s, i);
            if (i.reg != 7) {
                // sub rsp, imm and add rsp, imm move the frame.
                if (i.mod == 3 && i.rm == kRsp && (i.reg == 5 || i.reg == 0)) {
                    if (s.rsp) *s.rsp += i.reg == 5 ? -i.imm : i.imm;
                    return;
                }
                WriteRm(s, i);
            }
            return;
        }
        if (op == 0x84 || op == 0x85) {
            ReadReg(s, i.reg);
            ReadRm(s, i);
            return;
        }
        if (op == 0x86 || op == 0x87) {
            ReadReg(s, i.reg);
            ReadRm(s, i);
            Write(s, i.reg);
            WriteRm(s, i);
            return;
        }
        if (op == 0x88 || op == 0x89) {
            ReadReg(s, i.reg);
            if (i.Memory()) {
                Address(s, i, false);
                return;
            }
            const State before = s;
            Write(s, i.rm);
            if (op == 0x89 && i.rexW) {
                s.tag[i.rm] = before.tag[i.reg];
                if (i.reg == kRsp) s.alias[i.rm] = before.rsp;
                else s.alias[i.rm] = before.alias[i.reg];
            }
            if (i.rm == kRsp) s.rsp.reset();
            return;
        }
        if (op == 0x8A || op == 0x8B) {
            ReadRm(s, i);
            const Tag loaded = i.Memory() ? Load(s, i) : s.tag[i.rm];
            const std::optional<std::int64_t> alias =
                !i.Memory() && i.rexW ? (i.rm == kRsp ? s.rsp : s.alias[i.rm]) : std::nullopt;
            Write(s, i.reg);
            if (op == 0x8B && i.rexW) s.tag[i.reg] = loaded;
            s.alias[i.reg] = alias;
            if (i.reg == kRsp) s.rsp.reset();
            return;
        }
        if (op == 0x8D) {
            Address(s, i, false);
            std::optional<std::int64_t> alias;
            if (i.index < 0 && i.base >= 0 && i.base < 16) {
                const std::optional<std::int64_t> from = i.base == kRsp ? s.rsp : s.alias[i.base];
                if (from) alias = *from + i.disp;
            }
            Write(s, i.reg);
            if (i.reg == kRsp) s.rsp = alias;
            else s.alias[i.reg] = alias;
            return;
        }
        if (op == 0x8F) {
            WriteRm(s, i);
            if (s.rsp) *s.rsp += 8;
            return;
        }
        if (op >= 0x91 && op <= 0x97) {
            ReadReg(s, kRax);
            ReadReg(s, i.reg);
            Write(s, kRax);
            Write(s, i.reg);
            return;
        }
        if (op == 0x98) {
            ReadReg(s, kRax);
            Write(s, kRax);
            return;
        }
        if (op == 0x99) {
            ReadReg(s, kRax);
            Write(s, kRdx);
            return;
        }
        if (op == 0xA8 || op == 0xA9) {
            ReadReg(s, kRax);
            return;
        }
        if (op >= 0xA4 && op <= 0xAF) {
            for (int r : {0, 1, 6, 7}) ReadReg(s, r);
            for (int r : {0, 1, 6, 7}) Write(s, r);
            return;
        }
        if (op >= 0xB0 && op <= 0xBF) {
            Write(s, i.reg);
            if (op >= 0xB8) s.constant[i.reg] = i.imm;
            return;
        }
        if (op == 0xC0 || op == 0xC1 || (op >= 0xD0 && op <= 0xD3)) {
            if (op == 0xD2 || op == 0xD3) ReadReg(s, kRcx);
            ReadRm(s, i);
            WriteRm(s, i);
            return;
        }
        if (op == 0xC6 || op == 0xC7) {
            WriteRm(s, i);
            if (!i.Memory()) s.constant[i.rm] = i.imm;
            return;
        }
        if (op >= 0xD8 && op <= 0xDF) {
            if (i.Memory()) Address(s, i, true);
            return;
        }
        if (op == 0xF6 || op == 0xF7) {
            ReadRm(s, i);
            if (i.reg == 2 || i.reg == 3) WriteRm(s, i);
            if (i.reg >= 4) {
                ReadReg(s, kRax);
                Write(s, kRax);
                Write(s, kRdx);
            }
            return;
        }
        if (op == 0xFE || op == 0xFF) {
            ReadRm(s, i);
            if (i.reg <= 1) WriteRm(s, i);
            if (i.reg == 6 && s.rsp) *s.rsp -= 8;
            return;
        }
        if (i.modrm) {
            // Anything else with a ModRM byte reads both of its operands and may write either.
            ReadReg(s, i.reg);
            ReadRm(s, i);
            Write(s, i.reg);
            WriteRm(s, i);
        }
    }

    void TwoByte(State& s, const Insn& i) {
        const std::uint8_t op2 = i.opcode2;
        if (op2 == 0x1F || op2 == 0x18 || op2 == 0x0D) {  // nop, prefetch
            return;
        }
        if (VectorOp(op2)) {
            // Only these name a general register; the rest touch one only through an address.
            const bool readsRm = op2 == 0x2A || op2 == 0x6E || op2 == 0xC4;
            const bool writesReg = op2 == 0x2C || op2 == 0x2D || op2 == 0x50 || op2 == 0xC5 || op2 == 0xD7;
            const bool writesRm = op2 == 0x7E;
            if (i.Memory()) {
                const bool store = op2 == 0x11 || op2 == 0x13 || op2 == 0x17 || op2 == 0x29 || op2 == 0x2B || op2 == 0x7F ||
                                   op2 == 0xD6 || op2 == 0xE7 || op2 == 0x7E;
                Address(s, i, !store);
            } else if (readsRm) {
                ReadReg(s, i.rm);
            } else if (writesRm) {
                Write(s, i.rm);
            }
            if (writesReg) Write(s, i.reg);
            return;
        }
        if (op2 >= 0x40 && op2 <= 0x4F) {  // cmov
            ReadRm(s, i);
            ReadReg(s, i.reg);
            Write(s, i.reg);
            return;
        }
        if (op2 >= 0x90 && op2 <= 0x9F) {  // setcc
            WriteRm(s, i);
            return;
        }
        if (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF || op2 == 0xAF) {
            ReadRm(s, i);
            if (op2 == 0xAF) ReadReg(s, i.reg);
            Write(s, i.reg);
            return;
        }
        if (op2 == 0xA3 || op2 == 0xBA) {  // bt
            ReadRm(s, i);
            if (op2 == 0xA3) ReadReg(s, i.reg);
            return;
        }
        if (op2 == 0xA2) {  // cpuid
            for (int r : {0, 1, 2, 3}) Write(s, r);
            return;
        }
        if (op2 == 0x31) {  // rdtsc
            Write(s, kRax);
            Write(s, kRdx);
            return;
        }
        if (op2 >= 0xC8 && op2 <= 0xCF) return;  // bswap keeps what the register means for this walk
        if (i.modrm) {
            ReadReg(s, i.reg);
            ReadRm(s, i);
            Write(s, i.reg);
            WriteRm(s, i);
        }
    }

    const Image& image_;
    Va lo_, hi_;
    Walk w_;
    bool stop_ = false;
};

}  // namespace

Walk WalkFunction(const Image& image, Va entry, std::uint32_t limit) { return Walker(image, entry, limit).Run(); }

int MethodArguments(const Image& image, Va at, std::uint32_t limit) {
    return std::max(0, WalkFunction(image, at, limit).slots - 1);
}

}  // namespace uht::source
