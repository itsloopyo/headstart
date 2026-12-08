// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_core.h"

namespace uht::gamebryo::discovery {

bool FloatLoad(const Instruction& i) {
    return (i.Op() == 0xD9 && i.decoded.modrm_reg == 0 && i.decoded.modrm_mod != 3) ||
        (i.Op() == 0x0F && i.decoded.opcode2 == 0x10 && i.decoded.p_rep == 0xF3 && i.decoded.modrm_mod != 3);
}

bool SseStore(const Instruction& i) {
    return i.Op() == 0x0F && i.decoded.opcode2 == 0x11 && i.decoded.p_rep == 0xF3 && i.decoded.modrm_mod != 3;
}

namespace {

bool IndirectCall(const Instruction& i) { return i.Op() == 0xFF && (i.decoded.modrm_reg == 2 || i.decoded.modrm_reg == 3); }

}  // namespace

uint8_t WrittenRegisters(const Instruction& i) {
    const auto op = i.Op();
    const bool modrm = (i.decoded.flags & F_MODRM) != 0;
    const bool direct = modrm && i.decoded.modrm_mod == 3;
    const uint8_t all = 0xFF;
    // Byte forms name al..bl as 0..3 and ah..bh as 4..7, all within eax..ebx.
    const auto bit = [](int reg, bool byte) { return static_cast<uint8_t>(1u << (byte ? reg & 3 : reg)); };
    const auto reg = [&](bool byte) { return bit(i.decoded.modrm_reg, byte); };
    const auto rm = [&](bool byte) { return direct ? bit(i.decoded.modrm_rm, byte) : uint8_t{0}; };
    constexpr uint8_t eax = 1, ecx = 2, edx = 4, ebx = 8, ebp = 32, esi = 64, edi = 128;
    if (i.Call() || IndirectCall(i)) return eax | ecx | edx;
    if (op == 0x0F) {
        const auto op2 = i.decoded.opcode2;
        if (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF || op2 == 0xAF || (op2 >= 0x40 && op2 <= 0x4F) ||
            op2 == 0x2C || op2 == 0x2D || op2 == 0xBC || op2 == 0xBD || op2 == 0x50 || op2 == 0xC5 || op2 == 0xD7 ||
            op2 == 0x02 || op2 == 0x03)
            return reg(false);
        if (op2 >= 0x90 && op2 <= 0x9F) return rm(true);
        if (op2 == 0x7E || op2 == 0xA4 || op2 == 0xA5 || op2 == 0xAC || op2 == 0xAD || op2 == 0xAB || op2 == 0xB3 ||
            op2 == 0xBB || op2 == 0xB0)
            return rm(op2 == 0xB0);
        if (op2 == 0xBA) return i.decoded.modrm_reg >= 5 ? rm(false) : uint8_t{0};
        if (op2 == 0xC0 || op2 == 0xC1) return static_cast<uint8_t>(rm(op2 == 0xC0) | reg(op2 == 0xC0));
        if (op2 == 0xB1) return static_cast<uint8_t>(rm(false) | eax);
        if (op2 >= 0xC8 && op2 <= 0xCF) return bit(op2 - 0xC8, false);
        if (op2 == 0x31) return eax | edx;
        if (op2 == 0xA2) return eax | ecx | edx | ebx;
        return 0;
    }
    if (op < 0x40 && (op & 7) < 6) {
        const bool cmp = op >= 0x38;
        if (cmp) return 0;
        switch (op & 7) {
            case 0: case 1: return rm(op % 2 == 0);
            case 2: case 3: return reg(op % 2 == 0);
            default: return eax;
        }
    }
    if (op == 0x27 || op == 0x2F || op == 0x37 || op == 0x3F) return eax;
    if (op >= 0x40 && op <= 0x4F) return bit(op & 7, false);
    if (op >= 0x50 && op <= 0x57) return 0;
    if (op >= 0x58 && op <= 0x5F) return bit(op - 0x58, false);
    if (op == 0x60 || op == 0x68 || op == 0x6A || op == 0x9C || op == 0x9D) return 0;
    if (op == 0x61) return all;
    if (op == 0x69 || op == 0x6B) return reg(false);
    if ((op >= 0x70 && op <= 0x7F) || op == 0xE9 || op == 0xEB || op == 0xC2 || op == 0xC3 || op == 0xCC || op == 0x90)
        return 0;
    if (op >= 0x80 && op <= 0x83) return i.decoded.modrm_reg == 7 ? uint8_t{0} : rm(op == 0x80 || op == 0x82);
    if (op == 0x84 || op == 0x85) return 0;
    if (op == 0x86 || op == 0x87) return static_cast<uint8_t>(rm(op == 0x86) | reg(op == 0x86));
    if (op == 0x88 || op == 0x89 || op == 0x8C || op == 0x8F) return rm(op == 0x88);
    if (op == 0x8A || op == 0x8B || op == 0x8D) return reg(op == 0x8A);
    if (op >= 0x91 && op <= 0x97) return static_cast<uint8_t>(eax | bit(op - 0x90, false));
    if (op == 0x98 || op == 0x9F || op == 0xA0 || op == 0xA1 || op == 0xD4 || op == 0xD5 || op == 0xD6 || op == 0xD7 ||
        op == 0xE4 || op == 0xE5 || op == 0xEC || op == 0xED)
        return eax;
    if (op == 0x99) return edx;
    if (op == 0xA2 || op == 0xA3 || op == 0xA8 || op == 0xA9) return 0;
    if ((op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF)) {
        uint8_t w = i.decoded.p_rep ? ecx : uint8_t{0};
        if (op <= 0xA7 || op >= 0xAE) w |= edi;
        if (op <= 0xA7 || op == 0xAC || op == 0xAD) w |= esi;
        if (op == 0xAA || op == 0xAB) w |= edi;
        if (op == 0xAC || op == 0xAD) w |= eax;
        return w;
    }
    if (op >= 0xB0 && op <= 0xB7) return bit(op - 0xB0, true);
    if (op >= 0xB8 && op <= 0xBF) return bit(op - 0xB8, false);
    if (op == 0xC0 || op == 0xC1 || (op >= 0xD0 && op <= 0xD3) || op == 0xC6 || op == 0xC7)
        return rm(op == 0xC0 || op == 0xD0 || op == 0xD2 || op == 0xC6);
    if (op == 0xC8 || op == 0xC9) return ebp;
    if (op >= 0xD8 && op <= 0xDF) return op == 0xDF && i.decoded.modrm == 0xE0 ? eax : uint8_t{0};
    if (op >= 0xE0 && op <= 0xE2) return ecx;
    if (op == 0xE3) return 0;
    if (op == 0xF6 || op == 0xF7) {
        const auto r = i.decoded.modrm_reg;
        if (r <= 1) return 0;
        if (r <= 3) return rm(op == 0xF6);
        return op == 0xF6 ? eax : static_cast<uint8_t>(eax | edx);
    }
    if (op == 0xFE || op == 0xFF) return i.decoded.modrm_reg <= 1 ? rm(op == 0xFE) : uint8_t{0};
    if (op == 0xF5 || op == 0xF8 || op == 0xF9 || op == 0xFA || op == 0xFB || op == 0xFC || op == 0xFD) return 0;
    return all;
}

bool Writes(const Instruction& i, int reg) { return reg >= 0 && reg < 8 && (WrittenRegisters(i) >> reg & 1); }

bool Unconditional(const Instruction& i) {
    return i.Ret() || i.Op() == 0xE9 || i.Op() == 0xEB ||
        (i.Op() == 0xFF && (i.decoded.modrm_reg == 4 || i.decoded.modrm_reg == 5));
}

const Instruction* EcxSource(const Code& code, size_t n) {
    for (size_t k = n; k-- > 0 && n - k <= 16;) {
        if (code[k].Call() || IndirectCall(code[k]) || Unconditional(code[k])) return nullptr;
        if (Writes(code[k], 1)) return &code[k];
    }
    return nullptr;
}

size_t IndexOf(const Code& code, uint32_t address) {
    for (size_t n = 0; n < code.size(); ++n) if (code[n].address == address) return n;
    Require(false, "instruction outside its decoded function");
    return 0;
}

bool ReturnsPopping(Image& image, uint32_t function, uint32_t bytes) {
    bool any = false;
    for (const auto& i : image.Function(function)) if (i.Ret()) {
        any = true;
        if ((i.Op() == 0xC2 ? i.decoded.imm.imm16 : 0u) != bytes) return false;
    }
    return any;
}

uint32_t FieldGetter(Image& image, uint32_t function, bool byte) {
    std::vector<uint32_t> offsets;
    const auto& code = image.Function(function);
    Require(code.size() <= 40, "field getter exceeds bound");
    std::array<bool,8> owner{};
    owner[1] = true;
    std::map<int32_t,bool> saved;
    for (const auto& i : code) {
        Require(!i.Call(), "field getter delegates without a validated receiver");
        if (i.Op() == (byte ? 0x8A : 0x8B) && i.decoded.modrm_reg == 0 && i.Base() >= 0 && owner[i.Base()] &&
            i.Index() == -1 && i.Disp() >= 0 && !i.decoded.p_66) offsets.push_back(static_cast<uint32_t>(i.Disp()));
        if (i.Op() == 0x89 && i.Base() == 5 && i.Index() == -1 && i.Disp() < 0)
            saved[i.Disp()] = owner[i.decoded.modrm_reg];
        if (i.Op() == 0x8B) {
            owner[i.decoded.modrm_reg] = i.decoded.modrm_mod == 3 ? owner[i.decoded.modrm_rm] :
                i.Base() == 5 && i.Disp() < 0 && saved[i.Disp()];
        } else if (i.Op() == 0x89 && i.decoded.modrm_mod == 3) {
            owner[i.decoded.modrm_rm] = owner[i.decoded.modrm_reg];
        } else if (i.Op() == 0x8A || i.Op() == 0x8D || (i.Op() == 0x0F && (i.decoded.opcode2 == 0xB6 || i.decoded.opcode2 == 0xB7))) {
            owner[i.decoded.modrm_reg] = false;
        } else if (i.Op() >= 0xB8 && i.Op() <= 0xBF) {
            owner[i.Op()-0xB8] = false;
        }
    }
    return Unique(offsets, "typed field getter");
}

ThisTrack TrackThis(const Code& code) {
    ThisTrack track;
    track.regs.resize(code.size());
    track.slots.resize(code.size());
    uint8_t regs = 1u << 1;
    std::set<int32_t> slots;
    for (size_t n = 0; n < code.size(); ++n) {
        track.regs[n] = regs;
        track.slots[n] = slots;
        const auto& i = code[n];
        if (i.Call()) {
            regs &= static_cast<uint8_t>(~0x07u);
            continue;
        }
        const bool frameStore = i.decoded.modrm_mod != 3 && i.Base() == 5 && i.Index() == -1 &&
            (i.Op() == 0x89 || i.Op() == 0xC7 || i.Op() == 0x88 || i.Op() == 0xC6);
        if (frameStore) {
            if (i.Op() == 0x89 && (regs >> i.decoded.modrm_reg & 1)) slots.insert(i.Disp());
            else slots.erase(i.Disp());
            continue;
        }
        // A pop of a callee-saved register is an early exit's epilogue; the
        // path laid out after it still has the receiver where the prologue
        // put it. A pop into eax, ecx or edx discards a value and ends it.
        if (i.Op() == 0x5B || (i.Op() >= 0x5D && i.Op() <= 0x5F)) continue;
        const uint8_t written = WrittenRegisters(i);
        if (!written) continue;
        const bool single = (written & (written - 1)) == 0;
        int target = 0;
        while (single && !(written >> target & 1)) ++target;
        bool alias = false;
        if (i.Op() == 0x8B && i.decoded.modrm_mod == 3) alias = regs >> i.decoded.modrm_rm & 1;
        else if (i.Op() == 0x89 && i.decoded.modrm_mod == 3) alias = regs >> i.decoded.modrm_reg & 1;
        else if (i.Op() == 0x8B && i.Base() == 5 && i.Index() == -1) alias = slots.count(i.Disp()) != 0;
        regs = single && alias ? static_cast<uint8_t>(regs | 1u << target) : static_cast<uint8_t>(regs & ~written);
    }
    return track;
}

int32_t ReceiverSpill(const Code& code) {
    for (size_t n = 0; n < std::min<size_t>(code.size(), 20); ++n) {
        const auto& i = code[n];
        if (i.Call()) break;
        if (i.Op() == 0x89 && i.Base() == 5 && i.Index() == -1 && i.Disp() < 0 && i.decoded.modrm_reg == 1) {
            const int32_t slot = i.Disp();
            for (size_t k = n + 1; k < code.size(); ++k)
                if (code[k].Base() == 5 && code[k].Disp() == slot &&
                    (code[k].Op() == 0x89 || code[k].Op() == 0xC7 || code[k].Op() == 0x88)) return 0;
            return slot;
        }
    }
    return 0;
}

bool GlobalReceiver(Image& image, uint32_t method, uint32_t global, unsigned depth) {
    if (!depth) return false;
    for (uint32_t site : image.CallSites(method)) for (uint32_t entry : image.Enclosing(site, 0x5000)) {
        const auto& code = image.Function(entry);
        for (size_t n = 1; n < code.size(); ++n) if (code[n].address == site) {
            const Instruction* receiver = EcxSource(code, n);
            if (!receiver || receiver->Op() != 0x8B) continue;
            if (receiver->Absolute() == global) return true;
            const ThisTrack self = TrackThis(code);
            const size_t k = IndexOf(code, receiver->address);
            const bool passes = receiver->decoded.modrm_mod == 3 ? self.Reg(k, receiver->decoded.modrm_rm) :
                receiver->Base() == 5 && receiver->Index() == -1 && self.Slot(k, receiver->Disp());
            if (passes && GlobalReceiver(image, entry, global, depth - 1)) return true;
        }
    }
    return false;
}

uint32_t AddedReceiverMember(Image& image, uint32_t target, int reg) {
    const auto& code = image.Function(target);
    const int32_t spill = ReceiverSpill(code);
    Require(spill != 0, "member-address receiver ABI");
    std::vector<uint32_t> offsets;
    for (size_t n = 1; n < code.size(); ++n) {
        const auto& i = code[n];
        if ((i.Op() == 0x81 || i.Op() == 0x83) && i.decoded.modrm_mod == 3 &&
            i.decoded.modrm_reg == 0 && i.decoded.modrm_rm == reg && code[n-1].Load(reg, 5, spill))
            offsets.push_back(i.Op() == 0x81 ? i.decoded.imm.imm32 : i.decoded.imm.imm8);
    }
    return Unique(offsets, "owned member address");
}

}  // namespace uht::gamebryo::discovery
