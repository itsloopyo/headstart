// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "kind_switch.h"

#include <cstdio>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>

#include "image.h"

namespace uht::red::kind_switch {
namespace {

using image::Insn;

std::string Hex(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%X", v);
    return b;
}

class Walk {
public:
    Walk(const std::uint8_t* code, std::size_t size, std::uint32_t rva) : code_(code), size_(size), rva_(rva) {}

    Insn At(std::uint32_t at) const {
        if (at < rva_ || at >= rva_ + size_) throw std::runtime_error("the kind switch jumps out of its function");
        const Insn in = image::Decode(code_ + (at - rva_), at);
        if (in.error || at + in.len > rva_ + size_) throw std::runtime_error("the kind switch has code it cannot read at " + Hex(at));
        return in;
    }

    // Where the walk for `kind`, starting at `from` with the kind in eax, has
    // rdx when it reaches the call that builds the name, or the return.
    std::uint32_t Name(std::uint32_t from, std::uint8_t kind) {
        for (auto& r : reg_) r.reset();
        reg_[0] = kind;
        flags_.reset();
        std::uint32_t at = from;
        for (int steps = 0; steps < 256; ++steps) {
            const Insn in = At(at);
            at = in.Next();
            if (in.CallRel() || in.op == 0xC3) {
                if (!reg_[2]) throw std::runtime_error("the kind switch reaches " + Hex(in.at) + " with no name in rdx for kind " +
                                                       std::to_string(kind));
                return static_cast<std::uint32_t>(*reg_[2]);
            }
            if (in.op == 0xEB || in.op == 0xE9) {
                at = in.target;
            } else if ((in.op >= 0x70 && in.op <= 0x7F) || (in.op >= 0x0F80 && in.op <= 0x0F8F)) {
                if (Taken(in.op & 0xF, in.at)) at = in.target;
            } else if (in.op == 0xFF && in.modrm && in.reg == 4) {
                if (in.mod != 3 || !reg_[in.rm]) throw std::runtime_error("the kind switch jumps somewhere it cannot follow at " + Hex(in.at));
                at = static_cast<std::uint32_t>(*reg_[in.rm]);
            } else {
                Step(in);
            }
        }
        throw std::runtime_error("the kind switch does not reach a name for kind " + std::to_string(kind));
    }

private:
    std::uint32_t Read(std::uint64_t rva, unsigned bytes) const {
        if (rva < rva_ || rva + bytes > rva_ + size_)
            throw std::runtime_error("the kind switch reads a table outside the code it was given, at " + Hex(static_cast<std::uint32_t>(rva)));
        std::uint32_t v = 0;
        std::memcpy(&v, code_ + (rva - rva_), bytes);
        return v;
    }

    // The memory operand's address, when every register in it is known.
    std::optional<std::uint64_t> Address(const Insn& in) const {
        if (in.ripRelative) return in.target;
        std::uint64_t a = static_cast<std::uint64_t>(static_cast<std::int64_t>(in.disp));
        if (in.base >= 0) {
            if (!reg_[in.base]) return std::nullopt;
            a += *reg_[in.base];
        }
        if (in.index >= 0) {
            if (!reg_[in.index]) return std::nullopt;
            a += *reg_[in.index] * in.scale;
        }
        return a;
    }

    // What an instruction the walk does not follow may have changed, forgotten:
    // the registers it may write, and the flags unless it is a move.
    void Forget(const Insn& in) {
        const bool nop = in.op == 0x90 || in.op == 0x0F1F;
        const bool move = nop || (in.op >= 0x88 && in.op <= 0x8B) || in.op == 0x8D || in.op == 0xC6 || in.op == 0xC7 ||
                          (in.op >= 0xB0 && in.op <= 0xBF) || in.op == 0x0FB6 || in.op == 0x0FB7 || in.op == 0x0FBE || in.op == 0x0FBF;
        if (!move) flags_.reset();
        if (nop) return;
        if (in.modrm) {
            const bool store = in.mod != 3 && (in.op == 0x88 || in.op == 0x89 || in.op == 0xC6 || in.op == 0xC7);
            const bool compare = (in.op >= 0x38 && in.op <= 0x3B) || in.op == 0x84 || in.op == 0x85 ||
                                 ((in.op >= 0x80 && in.op <= 0x83) && in.reg == 7) || ((in.op == 0xF6 || in.op == 0xF7) && in.reg == 0);
            if (store || compare) return;
            // In the group opcodes reg picks the operation, and only rm is written.
            const bool group = (in.op >= 0x80 && in.op <= 0x83) || in.op == 0xC0 || in.op == 0xC1 || (in.op >= 0xD0 && in.op <= 0xD3) ||
                               in.op == 0xF6 || in.op == 0xF7 || in.op == 0xFE || in.op == 0xFF;
            if (!group) reg_[in.reg].reset();
            if (in.mod == 3) reg_[in.rm].reset();
            return;
        }
        // Without a ModRM byte, REX.B is in rm: mov r, imm and pop name their register in the opcode.
        if ((in.op >= 0xB0 && in.op <= 0xBF) || (in.op >= 0x58 && in.op <= 0x5F)) {
            reg_[(in.op & 7) | (in.rm & 8)].reset();
            return;
        }
        if (in.op >= 0x50 && in.op <= 0x57) return;
        // The rest without a ModRM byte (cdq, cwde, xchg with eax, string ops) use rax and rdx.
        reg_[0].reset(), reg_[2].reset();
    }

    // The flags of a - b at an operand width of `bits` (8 or 32).
    void Compare(std::uint64_t a, std::uint64_t b, unsigned bits) {
        flags_ = Flags{static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b), bits};
    }

    // A byte register numbered 4 to 7 may be ah to bh, which the walk does not follow.
    static bool HighByte(const Insn& in) { return in.mod == 3 && in.rm >= 4 && in.rm < 8; }

    void Step(const Insn& in) {
        const bool r3 = in.modrm && in.mod == 3;
        // movzx r32, r/m8: the kind widened, or a byte table entry
        if (in.op == 0x0FB6 && in.modrm) {
            if (r3 && reg_[in.rm]) {
                reg_[in.reg] = *reg_[in.rm] & 0xFF;
                return;
            }
            if (!r3) {
                if (const auto a = Address(in)) {
                    reg_[in.reg] = Read(*a, 1);
                    return;
                }
            }
        }
        // mov r, r and mov r32, [table]
        if (in.op == 0x8B && in.modrm) {
            if (r3) {
                reg_[in.reg] = reg_[in.rm];
                return;
            }
            if (!in.wide) {
                if (const auto a = Address(in)) {
                    reg_[in.reg] = Read(*a, 4);
                    return;
                }
            }
        }
        if (in.op == 0x89 && r3) {
            reg_[in.rm] = reg_[in.reg];
            return;
        }
        // lea r, [rip + x] and lea r, [known + ...]
        if (in.op == 0x8D && in.modrm) {
            reg_[in.reg] = Address(in);
            return;
        }
        // add r, r (a table entry onto the image base)
        if (in.op == 0x03 && r3) {
            reg_[in.reg] = reg_[in.reg] && reg_[in.rm] ? std::optional(*reg_[in.reg] + *reg_[in.rm]) : std::nullopt;
            flags_.reset();
            return;
        }
        // cmp, sub, add with an immediate on a known register
        if ((in.op == 0x83 || in.op == 0x81 || (in.op == 0x80 && in.reg == 7 && !HighByte(in))) && r3 && reg_[in.rm] &&
            (in.reg == 7 || in.reg == 5 || in.reg == 0)) {
            const unsigned bits = in.op == 0x80 ? 8 : 32;
            std::uint64_t imm = in.imm;
            if (in.op == 0x83) imm = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int8_t>(in.imm)));
            else if (in.op == 0x81) imm = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(in.imm)));
            const std::uint64_t v = *reg_[in.rm];
            if (in.reg == 7) {
                Compare(v, imm, bits);
            } else if (in.reg == 5) {
                Compare(v, imm, bits);
                reg_[in.rm] = static_cast<std::uint32_t>(v - imm);
            } else {
                reg_[in.rm] = static_cast<std::uint32_t>(v + imm);
                flags_.reset();
            }
            return;
        }
        // cmp eax, imm32 / cmp al, imm8
        if ((in.op == 0x3D || in.op == 0x3C) && reg_[0]) {
            Compare(*reg_[0], in.imm, in.op == 0x3C ? 8 : 32);
            return;
        }
        // test r, r on the same register
        if ((in.op == 0x85 || (in.op == 0x84 && !HighByte(in))) && r3 && in.reg == in.rm && reg_[in.rm]) {
            Compare(*reg_[in.rm], 0, in.op == 0x84 ? 8 : 32);
            return;
        }
        Forget(in);
    }

    bool Taken(unsigned cc, std::uint32_t at) const {
        if (!flags_) throw std::runtime_error("the kind switch branches at " + Hex(at) + " on something other than the kind");
        const std::uint32_t mask = flags_->bits == 8 ? 0xFFu : 0xFFFFFFFFu, top = flags_->bits == 8 ? 0x80u : 0x80000000u;
        const std::uint32_t a = flags_->a & mask, b = flags_->b & mask;
        const auto sign = [&](std::uint32_t v) { return static_cast<std::int64_t>(v) - ((v & top) ? static_cast<std::int64_t>(mask) + 1 : 0); };
        const bool cf = a < b, zf = a == b;
        const bool sf = (((a - b) & mask) & top) != 0;
        const bool lt = sign(a) < sign(b);
        switch (cc) {
        case 0x2: return cf;
        case 0x3: return !cf;
        case 0x4: return zf;
        case 0x5: return !zf;
        case 0x6: return cf || zf;
        case 0x7: return !cf && !zf;
        case 0x8: return sf;
        case 0x9: return !sf;
        case 0xC: return lt;
        case 0xD: return !lt;
        case 0xE: return lt || zf;
        case 0xF: return !lt && !zf;
        default: throw std::runtime_error("the kind switch branches on overflow or parity at " + Hex(at));
        }
    }

    const std::uint8_t* code_;
    std::size_t size_;
    std::uint32_t rva_;
    std::optional<std::uint64_t> reg_[16];
    struct Flags {
        std::uint32_t a, b;
        unsigned bits;
    };
    std::optional<Flags> flags_;
};

}  // namespace

KindSwitch Read(const std::uint8_t* code, std::size_t size, std::uint32_t rva) {
    Walk walk(code, size, rva);
    // The kind getter's call comes first: mov rax, [rcx], then call [rax + slot].
    KindSwitch out;
    int vtable = -1;
    std::uint32_t at = rva;
    for (int i = 0; i < 8 && out.slot == 0; ++i) {
        const Insn in = walk.At(at);
        at = in.Next();
        if (in.op == 0x8B && in.wide && in.mod == 0 && in.base == 1 && in.index < 0 && in.disp == 0) vtable = in.reg;
        else if (in.op == 0xFF && in.modrm && in.reg == 2 && in.mod != 3 && vtable >= 0 && in.base == vtable && in.index < 0 && in.disp > 0)
            out.slot = static_cast<std::uint32_t>(in.disp);
        else if (in.CallRel() || in.op == 0xFF || in.op == 0xC3) break;
    }
    if (out.slot == 0) throw std::runtime_error("the kind switch makes no call through the type's vtable first");
    for (int kind = 0; kind < 256; ++kind) out.names[static_cast<std::uint8_t>(kind)] = walk.Name(at, static_cast<std::uint8_t>(kind));
    return out;
}

}  // namespace uht::red::kind_switch
