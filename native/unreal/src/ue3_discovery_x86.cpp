// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// UE3 discovery for 32-bit builds. The search is the 64-bit one (DeProject's
// native -> its implementation -> CalcSceneView, the callee that hands its
// FVector& and FRotator& on to GetPlayerViewPoint), read in the x86 calling
// convention: `this` in ecx, every argument on the stack, and the callee
// popping its own arguments. A 32-bit image has no unwind table, so a
// function's extent is the code reachable from its entry.

#include "ue3_discovery.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "hde/hde32.h"

namespace uht::ue3 {
namespace {

constexpr int kEax = 0, kEcx = 1, kEdx = 2, kEsp = 4, kEbp = 5;
// Enough for the largest function discovery reads (CalcSceneView runs to a
// few thousand instructions); a walk that reaches it has left the function.
constexpr std::size_t kMaxInstructions = 40000;

struct Insn {
    std::uintptr_t at = 0;
    hde32s h{};
};

bool DecodeAt(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t at, Insn& out) {
    if (!module.InCode(at)) return false;
    std::uint8_t buf[16];
    if (!mem.Read(at, buf, sizeof buf)) return false;
    out.at = at;
    const unsigned len = hde32_disasm(buf, &out.h);
    return len && !(out.h.flags & F_ERROR);
}

std::uintptr_t RelTarget(const Insn& i) {
    const std::int32_t rel = (i.h.flags & F_IMM8) ? static_cast<std::int8_t>(i.h.imm.imm8)
                                                  : static_cast<std::int32_t>(i.h.imm.imm32);
    return static_cast<std::uintptr_t>(i.at + i.h.len + rel);
}

bool IsCall(const hde32s& h) { return h.opcode == 0xE8 || (h.opcode == 0xFF && h.modrm_reg == 2); }
bool IsConditional(const hde32s& h) {
    return (h.opcode >= 0x70 && h.opcode <= 0x7F) || (h.opcode >= 0xE0 && h.opcode <= 0xE3) ||
           (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F);
}

// What a register or stack slot holds. Every value the walk cannot name gets
// an id of its own, so a vtable and the object it came from can be matched.
struct Val {
    enum class K : std::uint8_t { Unknown, Entry, Arg, Addr, Vtbl, Slot, Const } k = K::Unknown;
    int frame = 0;      // Addr: which stack frame
    // Entry: the register; Arg: its offset from esp at entry; Addr: offset in
    // the frame; Slot: vtable offset; Const: the value
    std::int32_t v = 0;
    std::uint32_t id = 0;
    bool operator==(const Val&) const = default;
};

struct State {
    std::array<Val, 8> reg{};
    // An SSE register's low dword, where it was loaded from a constant.
    std::array<std::optional<std::uint32_t>, 8> xmm{};
    std::map<std::pair<int, std::int32_t>, Val> stack;
    std::int32_t pushed = 0;  // bytes pushed as outgoing arguments since the last call
};

// The address of a memory operand as a stack slot, when its base register
// points into a frame and nothing indexes it.
std::optional<std::pair<int, std::int32_t>> SlotOf(const hde32s& h, const State& s) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3) return std::nullopt;
    int base;
    if (h.modrm_rm == 4) {
        if (h.sib_index != 4 || (h.modrm_mod == 0 && h.sib_base == 5)) return std::nullopt;
        base = h.sib_base;
    } else {
        if (h.modrm_mod == 0 && h.modrm_rm == 5) return std::nullopt;
        base = h.modrm_rm;
    }
    const Val& b = s.reg[base];
    if (b.k != Val::K::Addr) return std::nullopt;
    const std::int32_t disp = h.modrm_mod == 1   ? static_cast<std::int8_t>(h.disp.disp8)
                              : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32)
                                                 : 0;
    return std::make_pair(b.frame, b.v + disp);
}

// The base register and displacement of a plain [reg+disp] operand.
std::optional<std::pair<int, std::int32_t>> BaseDisp(const hde32s& h) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3 || h.modrm_rm == 4 || (h.modrm_mod == 0 && h.modrm_rm == 5))
        return std::nullopt;
    const std::int32_t disp = h.modrm_mod == 1   ? static_cast<std::int8_t>(h.disp.disp8)
                              : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32)
                                                 : 0;
    return std::make_pair(static_cast<int>(h.modrm_rm), disp);
}

// The general registers an instruction writes, beyond the ones Step models
// itself. A write missed here lets a stale argument through; discovery asks
// for exactly one match, so a miss shows as a failure, not a wrong answer.
std::vector<int> Written(const hde32s& h) {
    const int R = h.modrm_reg, M = h.modrm_rm;
    const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
    const std::uint8_t op = h.opcode;
    if (op == 0x0F) {
        const std::uint8_t op2 = h.opcode2;
        switch (op2) {
            case 0xB6: case 0xB7: case 0xBE: case 0xBF: case 0xAF: case 0xBC: case 0xBD: case 0xB8:
            case 0x50: case 0x2C: case 0x2D: case 0x7E:
                return op2 == 0x7E ? (reg3 ? std::vector<int>{M} : std::vector<int>{}) : std::vector<int>{R};
            case 0xC0: case 0xC1:
                return reg3 ? std::vector<int>{R, M} : std::vector<int>{R};
            case 0xB0: case 0xB1:
                return reg3 ? std::vector<int>{M, kEax} : std::vector<int>{kEax};
            case 0xA4: case 0xA5: case 0xAC: case 0xAD: case 0xAB: case 0xB3: case 0xBB:
                return reg3 ? std::vector<int>{M} : std::vector<int>{};
            case 0xBA:
                return reg3 && h.modrm_reg >= 5 ? std::vector<int>{M} : std::vector<int>{};
            case 0x31: return {kEax, kEdx};
            case 0xA2: return {kEax, 3, kEcx, kEdx};
            default: break;
        }
        if (op2 >= 0x40 && op2 <= 0x4F) return {R};
        if (op2 >= 0x90 && op2 <= 0x9F) return reg3 ? std::vector<int>{M} : std::vector<int>{};
        if (op2 >= 0xC8 && op2 <= 0xCF) return {op2 & 7};
        return {};
    }
    switch (op) {
        case 0x02: case 0x03: case 0x0A: case 0x0B: case 0x12: case 0x13: case 0x1A: case 0x1B:
        case 0x22: case 0x23: case 0x2A: case 0x2B: case 0x32: case 0x33: case 0x8A: case 0x69: case 0x6B:
            return {R};
        case 0x00: case 0x01: case 0x08: case 0x09: case 0x10: case 0x11: case 0x18: case 0x19:
        case 0x20: case 0x21: case 0x28: case 0x29: case 0x30: case 0x31: case 0x88:
        case 0xC6: case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
            return reg3 ? std::vector<int>{M} : std::vector<int>{};
        case 0x80: case 0x81: case 0x83:
            return reg3 && h.modrm_reg != 7 ? std::vector<int>{M} : std::vector<int>{};
        case 0xF6: case 0xF7:
            if (h.modrm_reg == 2 || h.modrm_reg == 3) return reg3 ? std::vector<int>{M} : std::vector<int>{};
            if (h.modrm_reg >= 4) return op == 0xF6 ? std::vector<int>{kEax} : std::vector<int>{kEax, kEdx};
            return {};
        case 0xFE: case 0xFF:
            return reg3 && h.modrm_reg <= 1 ? std::vector<int>{M} : std::vector<int>{};
        case 0x86: case 0x87:
            return reg3 ? std::vector<int>{R, M} : std::vector<int>{R};
        case 0x04: case 0x05: case 0x0C: case 0x0D: case 0x14: case 0x15: case 0x1C: case 0x1D:
        case 0x24: case 0x25: case 0x2C: case 0x2D: case 0x34: case 0x35: case 0xA0: case 0xA1:
        case 0x98: return {kEax};
        case 0x99: return {kEdx};
        case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
            return {7, 6, kEcx, kEax};
        case 0x9F: return {kEax};
        default: break;
    }
    if (op >= 0x40 && op <= 0x4F) return {op & 7};
    if (op >= 0x91 && op <= 0x97) return {kEax, op & 7};
    if (op >= 0xB0 && op <= 0xBF) return {op & 7};
    return {};
}

// A function's code, walked along every branch from its entry. Each
// instruction is visited once, with the machine state of the first path that
// reaches it.
class Walk {
public:
    Walk(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t fn) : mem_(mem), module_(module), fn_(fn) {}

    // visit(insn, state before it) for every instruction reached; returns
    // false when the walk left the function or hit undecodable bytes.
    template <class Visit>
    bool Run(Visit&& visit, const std::map<std::uintptr_t, std::int32_t>* pops = nullptr) {
        State entry;
        for (int r = 0; r < 8; ++r) entry.reg[r] = {Val::K::Entry, 0, r, 0};
        entry.reg[kEsp] = {Val::K::Addr, 0, 0, 0};
        return RunFrom(fn_, entry, visit, pops);
    }

    // As Run, from the instruction at `from` with the state `s0` before it.
    template <class Visit>
    bool RunFrom(std::uintptr_t from, const State& s0, Visit&& visit,
                 const std::map<std::uintptr_t, std::int32_t>* pops = nullptr) {
        std::vector<std::pair<std::uintptr_t, State>> work{{from, s0}};
        std::set<std::uintptr_t> seen;
        bool complete = true;
        while (!work.empty()) {
            auto [at, s] = std::move(work.back());
            work.pop_back();
            for (;;) {
                if (!seen.insert(at).second) break;
                if (seen.size() > kMaxInstructions) return false;
                Insn i;
                if (!DecodeAt(mem_, module_, at, i)) {
                    complete = false;
                    break;
                }
                visit(i, static_cast<const State&>(s));
                const hde32s& h = i.h;
                const std::uintptr_t next = at + h.len;
                if (h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xCC) {
                    if (h.opcode != 0xCC) rets_.insert(h.opcode == 0xC2 ? h.imm.imm16 : 0);
                    break;
                }
                if (h.opcode == 0xE9 || h.opcode == 0xEB) {
                    const std::uintptr_t t = RelTarget(i);
                    if (TailCall(t)) {
                        tails_.insert(t);
                        break;
                    }
                    at = t;
                    continue;
                }
                if (h.opcode == 0xFF && (h.modrm_reg == 4 || h.modrm_reg == 5)) break;  // jump table or far jump
                if (IsConditional(h)) {
                    const std::uintptr_t t = RelTarget(i);
                    if (!TailCall(t)) work.emplace_back(t, s);
                }
                Step(i, s, next, pops);
                at = next;
            }
        }
        return complete;
    }

    // Functions this one calls directly or tail-jumps to (after Run).
    std::set<std::uintptr_t> callees;
    const std::set<std::uintptr_t>& Tails() const { return tails_; }
    // The byte counts its returns pop (after Run): {20} for a five-argument thiscall.
    const std::set<std::uint32_t>& Rets() const { return rets_; }

private:
    // A jump to the start of another function: outside this one's code, or to
    // an address the compiler padded up to with int3 or nop.
    bool TailCall(std::uintptr_t t) const {
        if (t <= fn_ || !module_.InCode(t)) return true;
        std::uint8_t before = 0;
        return mem_.Read(t - 1, &before, 1) && (before == 0xCC || before == 0x90);
    }

    Val Fresh() { return {Val::K::Unknown, 0, 0, ++nextId_}; }

    Val Load(const hde32s& h, const State& s) {
        if (const auto slot = SlotOf(h, s)) {
            const auto it = s.stack.find(*slot);
            if (it != s.stack.end()) return it->second;
            if (slot->first == 0 && slot->second > 0) return {Val::K::Arg, 0, slot->second, 0};
            return Fresh();
        }
        if (const auto bd = BaseDisp(h)) {
            const Val& b = s.reg[bd->first];
            if (bd->second == 0 && b.k != Val::K::Addr && b.k != Val::K::Vtbl) return {Val::K::Vtbl, 0, 0, Identity(b)};
            if (b.k == Val::K::Vtbl && bd->second > 0) return {Val::K::Slot, 0, bd->second, b.id};
        }
        return Fresh();
    }

    // A stable id for what a register holds, so the object a vtable was read
    // from can be recognised in ecx at the call.
    std::uint32_t Identity(const Val& v) {
        if (v.k == Val::K::Unknown) return v.id;
        const auto key = std::make_tuple(static_cast<int>(v.k), v.frame, v.v);
        auto [it, added] = ids_.try_emplace(key, 0);
        if (added) it->second = ++nextId_;
        return it->second;
    }

    // A store of `width` bytes ends every slot it overlaps.
    static void Forget(State& s, const std::pair<int, std::int32_t>& slot, std::int32_t width) {
        for (auto it = s.stack.lower_bound({slot.first, slot.second - 3});
             it != s.stack.end() && it->first.first == slot.first && it->first.second < slot.second + width;)
            it = s.stack.erase(it);
    }

    void Store(const hde32s& h, State& s, const Val& v, std::int32_t width = 4) {
        if (const auto slot = SlotOf(h, s)) {
            Forget(s, *slot, width);
            s.stack[*slot] = v;
        }
    }

    void Push(State& s, const Val& v) {
        s.reg[kEsp].v -= 4;
        s.stack[{s.reg[kEsp].frame, s.reg[kEsp].v}] = v;
        // A callee-saved register pushed with its value from entry is the
        // prologue saving it, not an argument.
        if (v.k != Val::K::Entry) s.pushed += 4;
    }

    bool AddEsp(const Insn& i) const {
        const hde32s& h = i.h;
        return (h.opcode == 0x83 || h.opcode == 0x81) && (h.flags & F_MODRM) && h.modrm_mod == 3 &&
               h.modrm_rm == kEsp && h.modrm_reg == 0;
    }

    void Step(const Insn& i, State& s, std::uintptr_t next,
              const std::map<std::uintptr_t, std::int32_t>* pops) {
        const hde32s& h = i.h;
        const int R = h.modrm_reg, M = h.modrm_rm;
        const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
        const bool wide = !h.p_66;
        if (IsCall(h)) {
            std::int32_t popped = s.pushed;
            if (h.opcode == 0xE8) {
                const std::uintptr_t t = RelTarget(i);
                if (module_.InCode(t)) callees.insert(t);
                if (pops) {
                    const auto it = pops->find(t);
                    if (it != pops->end()) popped = it->second;
                }
            } else {
                Insn after;
                if (DecodeAt(mem_, module_, next, after) && AddEsp(after)) popped = 0;
            }
            s.reg[kEsp].v += popped;
            // The compiler may push the next call's arguments before this one's
            // (Mirror's Edge's viewport draw): what this call left stays pushed.
            s.pushed = std::max(0, s.pushed - popped);
            for (const int r : {kEax, kEcx, kEdx}) s.reg[r] = Fresh();
            s.xmm = {};
            return;
        }
        if (h.opcode >= 0x50 && h.opcode <= 0x57) return Push(s, s.reg[h.opcode & 7]);
        if (h.opcode == 0x68) return Push(s, {Val::K::Const, 0, static_cast<std::int32_t>(h.imm.imm32), 0});
        if (h.opcode == 0x6A) return Push(s, {Val::K::Const, 0, static_cast<std::int8_t>(h.imm.imm8), 0});
        if (h.opcode >= 0xB8 && h.opcode <= 0xBF && wide) {
            s.reg[h.opcode & 7] = {Val::K::Const, 0, static_cast<std::int32_t>(h.imm.imm32), 0};
            return;
        }
        if ((h.opcode == 0x31 || h.opcode == 0x33 || h.opcode == 0x29 || h.opcode == 0x2B) && reg3 && R == M) {
            s.reg[R] = {Val::K::Const, 0, 0, 0};
            return;
        }
        if (h.opcode == 0xFF && R == 6) return Push(s, reg3 ? s.reg[M] : Load(h, s));
        if (h.opcode >= 0x58 && h.opcode <= 0x5F) {
            const auto it = s.stack.find({s.reg[kEsp].frame, s.reg[kEsp].v});
            const Val v = it == s.stack.end() ? Fresh() : it->second;
            s.reg[kEsp].v += 4;
            s.pushed = std::max(0, s.pushed - 4);
            s.reg[h.opcode & 7] = v;
            return;
        }
        if ((h.opcode == 0x83 || h.opcode == 0x81) && reg3 && M == kEsp) {
            const std::int32_t imm = h.opcode == 0x83 ? static_cast<std::int8_t>(h.imm.imm8)
                                                      : static_cast<std::int32_t>(h.imm.imm32);
            if (R == 0) {
                s.reg[kEsp].v += imm;
                s.pushed = 0;
            } else if (R == 5) {
                s.reg[kEsp].v -= imm;
                s.pushed = 0;
            } else if (R == 4) {
                // and esp, -16: a frame of its own from here on
                s.reg[kEsp] = {Val::K::Addr, ++frames_, 0, 0};
                s.pushed = 0;
            } else {
                s.reg[kEsp] = Fresh();
            }
            return;
        }
        if (h.opcode == 0xC9) {  // leave
            s.reg[kEsp] = s.reg[kEbp];
            const auto it = s.stack.find({s.reg[kEsp].frame, s.reg[kEsp].v});
            s.reg[kEbp] = it == s.stack.end() ? Fresh() : it->second;
            s.reg[kEsp].v += 4;
            return;
        }
        // The SEH prologue links its record into fs:[0]: what it pushed was
        // the frame, not arguments.
        if (h.p_seg == 0x64 && (h.opcode == 0x89 || h.opcode == 0xA3)) {
            s.pushed = 0;
            return;
        }
        if (h.opcode == 0x8B) {
            s.reg[R] = !wide ? Fresh() : reg3 ? s.reg[M] : Load(h, s);
            return;
        }
        if (h.opcode == 0x89) {
            if (reg3) s.reg[M] = wide ? s.reg[R] : Fresh();
            else Store(h, s, wide ? s.reg[R] : Fresh());
            return;
        }
        if (h.opcode == 0xC7 || h.opcode == 0xC6 || h.opcode == 0x88) {
            if (reg3) s.reg[M] = Fresh();
            else Store(h, s, h.opcode == 0xC7 && wide ? Val{Val::K::Const, 0, static_cast<std::int32_t>(h.imm.imm32), 0}
                                                      : Fresh(),
                       h.opcode == 0xC7 ? (h.p_66 ? 2 : 4) : 1);
            return;
        }
        if (h.opcode == 0x83 && R == 1 && h.imm.imm8 == 0xFF) {  // or r32, -1 and or dword [m], -1
            if (reg3) s.reg[M] = {Val::K::Const, 0, -1, 0};
            else Store(h, s, wide ? Val{Val::K::Const, 0, -1, 0} : Fresh(), wide ? 4 : 2);
            return;
        }
        if (h.opcode == 0x0F && (h.flags & F_MODRM)) {
            const bool movss = h.p_rep == 0xF3 && !h.p_66;
            if (movss && h.opcode2 == 0x11 && !reg3 && s.xmm[R]) {
                Store(h, s, {Val::K::Const, 0, static_cast<std::int32_t>(*s.xmm[R]), 0});
                return;
            }
            // Stores of 8 and 16 bytes end every slot they cover.
            if (!reg3) {
                if (const auto slot = SlotOf(h, s)) {
                    const std::uint8_t o = h.opcode2;
                    if (o == 0x11) Forget(s, *slot, movss ? 4 : h.p_rep == 0xF2 ? 8 : 16);
                    else if (o == 0x29 || o == 0x7F) Forget(s, *slot, 16);
                    else if (o == 0xD6 || o == 0x13 || o == 0x17) Forget(s, *slot, 8);
                    else if (o == 0x7E && h.p_66) Forget(s, *slot, 4);
                }
            }
            switch (h.opcode2) {
                case 0x11: if (reg3) s.xmm[M].reset(); break;
                case 0x29: case 0x7F: case 0xD6: case 0x13: case 0x17:
                    if (reg3) s.xmm[M].reset();
                    break;
                case 0x7E:  // 66: movd into r/m from an xmm; F3: movq into an xmm
                    if (!h.p_66) s.xmm[R].reset();
                    break;
                case 0x2E: case 0x2F: break;
                case 0x10: {
                    s.xmm[R].reset();
                    std::uint32_t v = 0;
                    if (movss && h.modrm_mod == 0 && h.modrm_rm == 5 && mem_.Get(h.disp.disp32, v)) s.xmm[R] = v;
                    break;
                }
                default: s.xmm[R].reset(); break;
            }
        }
        if (h.opcode == 0x8D) {
            const auto slot = SlotOf(h, s);
            s.reg[R] = slot ? Val{Val::K::Addr, slot->first, slot->second, 0} : Fresh();
            return;
        }
        // Any other store into the frame forgets what it covers.
        if (!reg3 && (h.flags & F_MODRM))
            if (const auto slot = SlotOf(h, s)) Forget(s, *slot, 4);
        for (const int r : Written(h)) s.reg[r] = Fresh();
    }

    const cameraunlock::memory::Memory& mem_;
    const cameraunlock::memory::ModuleMap& module_;
    std::uintptr_t fn_;
    std::set<std::uintptr_t> tails_;
    std::set<std::uint32_t> rets_;
    std::map<std::tuple<int, int, std::int32_t>, std::uint32_t> ids_;
    std::uint32_t nextId_ = 0;
    int frames_ = 0;
};

std::string Hex(std::uintptr_t v, std::uintptr_t base) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "RVA 0x%llx", static_cast<unsigned long long>(v - base));
    return buf;
}

// An offset or a vtable slot, which is no address in the module.
std::string HexOffset(std::uintptr_t v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

// The bytes each of `fns` pops on return, when all its returns agree.
std::map<std::uintptr_t, std::int32_t> PopsOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                              const std::set<std::uintptr_t>& fns) {
    std::map<std::uintptr_t, std::int32_t> out;
    for (const std::uintptr_t fn : fns) {
        Walk w(mem, module, fn);
        if (w.Run([](const Insn&, const State&) {}) && w.Rets().size() == 1)
            out[fn] = static_cast<std::int32_t>(*w.Rets().begin());
    }
    return out;
}

// A call in a function, with the first two arguments on the stack as it
// makes it, its target when it is direct, and the vtable slot when it is a
// virtual call on the object in ecx.
struct CallSite {
    std::uintptr_t call = 0, ret = 0, target = 0;
    std::optional<std::uint32_t> slot;
    Val first, second;
    bool onThis = false;  // made on the caller's own `this`, ecx as it arrived
};

const Val kLocation{Val::K::Arg, 0, 8, 0}, kRotation{Val::K::Arg, 0, 12, 0};

// CalcSceneView handing its own FVector& and FRotator& (its second and third
// stack arguments) to GetPlayerViewPoint unchanged.
bool Forwards(const CallSite& c) { return c.first == kLocation && c.second == kRotation; }
// A call handed two addresses in the caller's own frame: GetPlayerViewPoint
// asked to fill locals the caller copies out afterwards (BioShock Infinite).
bool IntoLocals(const CallSite& c) { return c.first.k == Val::K::Addr && c.second.k == Val::K::Addr; }

// Every call `fn` makes with at least two arguments on the stack.
std::vector<CallSite> CallSites(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t fn,
                                std::set<std::uint32_t>* rets) {
    // Callees' own returns tell how much each call pops.
    Walk first(mem, module, fn);
    if (!first.Run([](const Insn&, const State&) {})) return {};
    const auto pops = PopsOf(mem, module, first.callees);
    std::vector<CallSite> out;
    Walk w(mem, module, fn);
    w.Run(
        [&](const Insn& i, const State& s) {
            if (!IsCall(i.h)) return;
            const Val& esp = s.reg[kEsp];
            if (esp.k != Val::K::Addr) return;
            const auto a = s.stack.find({esp.frame, esp.v});
            const auto b = s.stack.find({esp.frame, esp.v + 4});
            if (a == s.stack.end() || b == s.stack.end()) return;
            CallSite f{i.at, i.at + i.h.len, 0, std::nullopt, a->second, b->second,
                       s.reg[kEcx] == Val{Val::K::Entry, 0, kEcx, 0}};
            if (i.h.opcode == 0xE8) {
                f.target = RelTarget(i);
            } else {
                // call [vtbl+slot] or call reg holding [vtbl+slot], with ecx the object.
                Val fnVal;
                if ((i.h.flags & F_MODRM) && i.h.modrm_mod == 3) {
                    fnVal = s.reg[i.h.modrm_rm];
                } else if (const auto bd = BaseDisp(i.h); bd && s.reg[bd->first].k == Val::K::Vtbl && bd->second > 0) {
                    fnVal = {Val::K::Slot, 0, bd->second, s.reg[bd->first].id};
                }
                const Val& ecx = s.reg[kEcx];
                const bool onEcx = fnVal.k == Val::K::Slot &&
                                   ((ecx.k == Val::K::Unknown && ecx.id == fnVal.id) || ecx.k != Val::K::Unknown);
                if (onEcx && fnVal.v % 4 == 0) f.slot = static_cast<std::uint32_t>(fnVal.v);
            }
            out.push_back(f);
        },
        &pops);
    if (rets) *rets = w.Rets();
    return out;
}

// Whether `fn` or a function it calls loads or calls through vtable slot `slot`.
bool UsesSlot(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t fn, std::uint32_t slot) {
    bool used = false;
    const auto look = [&](const Insn& i, const State&) {
        const auto bd = BaseDisp(i.h);
        if (bd && bd->second == static_cast<std::int32_t>(slot) &&
            (i.h.opcode == 0x8B || (i.h.opcode == 0xFF && i.h.modrm_reg == 2)))
            used = true;
    };
    Walk w(mem, module, fn);
    w.Run(look);
    for (const std::uintptr_t callee : w.callees) {
        Walk c(mem, module, callee);
        c.Run(look);
    }
    return used;
}

// A ULocalPlayer::CalcSceneView of (family, &location, &rotation, viewport,
// drawer) pops 20 bytes, and one that also takes a stereo pass after the
// drawer (Aliens: Colonial Marines) 24; GetPlayerViewPoint(&location,
// &rotation) pops 8. The detours are written for exactly those.
constexpr std::uint32_t kCalcSceneViewPops = 20, kCalcSceneViewNoDrawerPops = 16, kCalcSceneViewStereoPops = 24,
                        kViewPointPops = 8;

// The module's code, read once for byte scans.
struct CodeBytes {
    std::uintptr_t begin = 0;
    std::vector<std::uint8_t> bytes;
};

std::vector<CodeBytes> ReadCode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    std::vector<CodeBytes> out;
    for (const cameraunlock::memory::Range& r : module.code) {
        CodeBytes c{r.begin, std::vector<std::uint8_t>(r.end - r.begin)};
        if (!mem.Read(r.begin, c.bytes.data(), c.bytes.size())) continue;
        out.push_back(std::move(c));
    }
    return out;
}

std::uint32_t Dword(const std::vector<std::uint8_t>& b, std::size_t i) {
    std::uint32_t v;
    std::memcpy(&v, b.data() + i, 4);
    return v;
}

// The start of the function holding `at`: the nearest address before it that
// the compiler padded up to with int3 on a 16-byte boundary, and from which
// `at` is reachable.
std::optional<std::uintptr_t> FunctionHolding(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t at) {
    constexpr std::uintptr_t kFurthest = 0x8000;
    for (std::uintptr_t start = at & ~std::uintptr_t{15}; start + kFurthest > at && module.InCode(start); start -= 16) {
        std::uint8_t before = 0;
        if (!mem.Read(start - 1, &before, 1) || before != 0xCC) continue;
        bool reached = false;
        Walk w(mem, module, start);
        w.Run([&](const Insn& i, const State&) { reached = reached || (i.at <= at && at < i.at + i.h.len); });
        if (reached) return start;
    }
    return std::nullopt;
}

// Every function that reads the engine's FName for "GetPlayerViewPoint" and
// returns with ret 8: the script event thunks. The engine builds that FName
// at startup from a literal, UTF-16 (Mirror's Edge) or ASCII (Arkham City):
// push the literal, construct on the stack, copy the result's two dwords into
// the global.
std::set<std::uintptr_t> ViewPointEvents(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::vector<CodeBytes>& code,
                                         std::string& why) {
    std::set<std::uintptr_t> literals;
    for (const cameraunlock::memory::Range& r : module.readonly) {
        std::vector<std::uint8_t> b(r.end - r.begin);
        if (!mem.Read(r.begin, b.data(), b.size())) continue;
        for (const std::size_t width : {std::size_t{1}, std::size_t{2}}) {
            std::vector<std::uint8_t> text;
            for (const char c : std::string("GetPlayerViewPoint")) {
                text.push_back(static_cast<std::uint8_t>(c));
                if (width == 2) text.push_back(0);
            }
            text.insert(text.end(), width, 0);
            const std::boyer_moore_horspool_searcher search(text.begin(), text.end());
            for (auto it = b.begin();; ++it) {
                it = std::search(it, b.end(), search);
                if (it == b.end()) break;
                const std::size_t i = static_cast<std::size_t>(it - b.begin());
                bool whole = i % width == 0 && i >= width;
                for (std::size_t k = 1; whole && k <= width; ++k) whole = b[i - k] == 0;
                if (whole) literals.insert(r.begin + i);
            }
        }
    }
    if (literals.empty()) {
        why = "the image holds no \"GetPlayerViewPoint\" literal";
        return {};
    }
    std::set<std::uintptr_t> globals;
    for (const CodeBytes& c : code)
        for (std::size_t i = 0; i + 5 <= c.bytes.size(); ++i) {
            if (c.bytes[i] != 0x68 || !literals.count(Dword(c.bytes, i + 1))) continue;
            // After the constructor call: mov reg, [eax], then mov [global], reg.
            std::uintptr_t at = c.begin + i;
            bool called = false;
            int fromResult = -1;
            for (int n = 0; n < 16; ++n) {
                Insn insn;
                if (!DecodeAt(mem, module, at, insn)) break;
                const hde32s& h = insn.h;
                if (h.opcode == 0xE8) {
                    called = true;
                } else if (called && h.opcode == 0x8B && h.modrm_mod == 0 && h.modrm_rm == kEax) {
                    fromResult = h.modrm_reg;
                } else if (fromResult >= 0 && h.opcode == 0x89 && h.modrm_mod == 0 && h.modrm_rm == 5 &&
                           h.modrm_reg == fromResult) {
                    globals.insert(h.disp.disp32);
                    break;
                }
                at += h.len;
            }
        }
    if (globals.empty()) {
        why = "no code builds an FName from \"GetPlayerViewPoint\" into a global";
        return {};
    }
    std::set<std::uintptr_t> events;
    for (const CodeBytes& c : code)
        for (std::size_t i = 0; i + 4 <= c.bytes.size(); ++i) {
            const std::uint32_t v = Dword(c.bytes, i);
            if (!globals.count(v) && !globals.count(v - 4)) continue;
            // The FName's address is the operand of a load a few bytes back.
            for (std::size_t back = 1; back <= 3 && back <= i; ++back) {
                Insn insn;
                const std::uintptr_t at = c.begin + i - back;
                if (!DecodeAt(mem, module, at, insn) || at + insn.h.len < c.begin + i + 4) continue;
                if (insn.h.opcode != 0x8B && insn.h.opcode != 0xA1 && insn.h.opcode != 0xFF) continue;
                const auto fn = FunctionHolding(mem, module, at);
                if (!fn) continue;
                Walk w(mem, module, *fn);
                if (w.Run([](const Insn&, const State&) {}) && w.Rets() == std::set<std::uint32_t>{kViewPointPops})
                    events.insert(*fn);
                break;
            }
        }
    if (events.empty()) why = "nothing that reads the GetPlayerViewPoint FName returns with ret 8";
    return events;
}

// For a CalcSceneView that takes no FViewElementDrawer (Mirror's Edge's
// pops 16 bytes), the call that builds the frame's view rather than one to
// project with: UGameViewportClient::Draw(Viewport, Canvas) hands the same
// FSceneViewFamily to BeginRenderingViewFamily(Canvas, &Family), where a
// caller that only projects builds the family and destroys it.
std::optional<std::uintptr_t> DrawCall(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::vector<CodeBytes>& code,
                                       std::uintptr_t csv, std::string& why) {
    const Val canvas{Val::K::Arg, 0, 8, 0};
    std::vector<std::uintptr_t> draws;
    int callers = 0;
    for (const CodeBytes& c : code)
        for (std::size_t i = 0; i + 5 <= c.bytes.size(); ++i) {
            if (c.bytes[i] != 0xE8 || c.begin + i + 5 + static_cast<std::int32_t>(Dword(c.bytes, i + 1)) != csv) continue;
            const std::uintptr_t site = c.begin + i;
            const auto fn = FunctionHolding(mem, module, site);
            if (!fn) continue;
            ++callers;
            const std::vector<CallSite> calls = CallSites(mem, module, *fn, nullptr);
            const auto own = std::find_if(calls.begin(), calls.end(), [&](const CallSite& call) {
                return call.call == site && call.first.k == Val::K::Addr;
            });
            if (own == calls.end()) continue;
            if (std::any_of(calls.begin(), calls.end(), [&](const CallSite& call) {
                    return call.first == canvas && call.second == own->first;
                }))
                draws.push_back(site + 5);
        }
    if (draws.size() != 1) {
        why = std::to_string(draws.size()) + " of CalcSceneView's " + std::to_string(callers) +
              " callers hand its FSceneViewFamily to BeginRenderingViewFamily with their own FCanvas";
        return std::nullopt;
    }
    return draws[0];
}

// Builds that register no ULocalPlayer DeProject or Project native (Mirror's
// Edge, Arkham City) still ask the GetPlayerViewPoint script event for the
// view from CalcSceneView: the one caller of an event thunk that hands it its
// own FVector& and FRotator& and pops CalcSceneView's 20 bytes, or 16 in a
// build whose CalcSceneView takes no FViewElementDrawer.
Result DiscoverThroughEvent(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    Result result;
    const std::vector<CodeBytes> code = ReadCode(mem, module);
    std::string why;
    const std::set<std::uintptr_t> events = ViewPointEvents(mem, module, code, why);
    if (events.empty()) {
        result.why = "no ULocalPlayer DeProject or Project native, and " + why;
        return result;
    }
    std::set<std::uintptr_t> callers;
    for (const CodeBytes& c : code)
        for (std::size_t i = 0; i + 5 <= c.bytes.size(); ++i) {
            if (c.bytes[i] != 0xE8) continue;
            const std::uintptr_t t = c.begin + i + 5 + static_cast<std::int32_t>(Dword(c.bytes, i + 1));
            if (!events.count(t)) continue;
            if (const auto fn = FunctionHolding(mem, module, c.begin + i)) callers.insert(*fn);
        }
    std::vector<std::pair<std::uintptr_t, CallSite>> found;
    for (const std::uintptr_t fn : callers) {
        std::set<std::uint32_t> rets;
        const std::vector<CallSite> calls = CallSites(mem, module, fn, &rets);
        if (rets != std::set<std::uint32_t>{kCalcSceneViewPops} &&
            rets != std::set<std::uint32_t>{kCalcSceneViewNoDrawerPops})
            continue;
        for (const CallSite& call : calls)
            if (call.target && events.count(call.target) && Forwards(call)) found.emplace_back(fn, call);
    }
    std::string names;
    for (const std::uintptr_t e : events) names += (names.empty() ? "" : ", ") + Hex(e, module.base);
    if (found.size() != 1) {
        result.why = "no ULocalPlayer DeProject or Project native, and " + std::to_string(found.size()) + " of the " +
                     std::to_string(callers.size()) + " callers of the GetPlayerViewPoint event (" + names +
                     ") hand it their own FVector& and FRotator& and pop 20 or 16 bytes:";
        for (const auto& [fn, call] : found) result.why += " " + Hex(fn, module.base);
        return result;
    }
    const auto& [csv, call] = found[0];
    Discovery d{csv, call.target, call.ret, 0, "the GetPlayerViewPoint event at " + Hex(call.target, module.base)};
    Walk w(mem, module, csv);
    w.Run([](const Insn&, const State&) {});
    if (w.Rets() == std::set<std::uint32_t>{kCalcSceneViewNoDrawerPops}) {
        const auto draw = DrawCall(mem, module, code, csv, why);
        if (!draw) {
            result.why = "CalcSceneView at " + Hex(csv, module.base) + " takes no FViewElementDrawer, and " + why;
            return result;
        }
        d.drawReturn = *draw;
    }
    result.found = std::move(d);
    return result;
}

// The general registers an instruction leaves holding something new, Step's
// own cases included.
std::vector<int> Dests(const hde32s& h) {
    const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
    if (IsCall(h)) return {kEax, kEcx, kEdx};
    if (h.opcode == 0x8B || h.opcode == 0x8D) return {h.modrm_reg};
    if (h.opcode == 0x89 || h.opcode == 0xC7) return reg3 ? std::vector<int>{h.modrm_rm} : std::vector<int>{};
    if (h.opcode >= 0x58 && h.opcode <= 0x5F) return {h.opcode & 7};
    return Written(h);
}

}  // namespace

std::uintptr_t ViewPointThrough(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t controller,
                                std::uint32_t slot) {
    const std::uintptr_t fn = mem.Ptr(mem.Ptr(controller) + slot);
    if (!module.InCode(fn)) return 0;
    Walk w(mem, module, fn);
    if (!w.Run([](const Insn&, const State&) {}) || w.Rets() != std::set<std::uint32_t>{kViewPointPops}) return 0;
    return fn;
}

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap&) {
    Result result;
    const std::map<std::string, Native> entries =
        FindNatives(mem, module, {"ULocalPlayerexecDeProject", "ULocalPlayerexecProject"});
    std::set<std::uintptr_t> natives;
    bool unfilled = false;
    std::string spelled;
    for (const auto& [name, native] : entries) {
        natives.insert(native.fns.begin(), native.fns.end());
        unfilled = unfilled || native.unfilled;
        spelled += (spelled.empty() ? "" : ", ") + native.spelled;
    }
    if (entries.empty()) return DiscoverThroughEvent(mem, module);
    if (natives.empty()) {
        result.retry = unfilled;
        result.why = unfilled ? "the native table naming " + spelled + " is not filled in yet"
                              : "no native table entry points at " + spelled;
        return result;
    }

    const auto calleesOf = [&](std::uintptr_t fn) {
        Walk w(mem, module, fn);
        w.Run([](const Insn&, const State&) {});
        std::set<std::uintptr_t> out = w.callees;
        out.insert(w.Tails().begin(), w.Tails().end());
        return out;
    };
    struct Found {
        CallSite call;
        std::set<std::uint32_t> rets;
    };
    std::map<std::uintptr_t, Found> found;
    std::map<std::uintptr_t, std::pair<std::vector<CallSite>, std::set<std::uint32_t>>> candidates;
    for (const std::uintptr_t native : natives)
        for (const std::uintptr_t impl : calleesOf(native))
            for (const std::uintptr_t fn : calleesOf(impl)) {
                if (candidates.count(fn)) continue;
                auto& [calls, rets] = candidates[fn];
                calls = CallSites(mem, module, fn, &rets);
            }
    // What the engine's execGetPlayerViewPoint native calls on its controller:
    // its targets, and the vtable slots of its virtual calls.
    std::set<std::uintptr_t> viewPoint;
    std::set<std::uint32_t> viewPointSlots;
    for (const auto& [name, native] : FindNatives(mem, module, {"AControllerexecGetPlayerViewPoint",
                                                                "APlayerControllerexecGetPlayerViewPoint"}))
        for (const std::uintptr_t exec : native.fns)
            for (const CallSite& call : CallSites(mem, module, exec, nullptr)) {
                if (!call.onThis) continue;
                if (call.target) viewPoint.insert(call.target);
                if (call.slot) viewPointSlots.insert(*call.slot);
            }
    for (const auto& [fn, c] : candidates) {
        std::vector<CallSite> forwarding;
        for (const CallSite& call : c.first)
            if (Forwards(call)) forwarding.push_back(call);
        // CalcSceneView may hand its references to more than the view point
        // call (Aliens: Colonial Marines also passes them through vtable slot
        // 0x660 after GetPlayerViewPoint's 0x494): the one execGetPlayerViewPoint
        // makes too is the view point.
        if (forwarding.size() > 1)
            std::erase_if(forwarding, [&](const CallSite& call) {
                return !(call.target ? viewPoint.count(call.target) != 0
                                     : call.slot && viewPointSlots.count(*call.slot) != 0);
            });
        if (forwarding.size() == 1) found[fn] = {forwarding[0], c.second};
    }
    std::string how = "hands its FVector& and FRotator& to a call";
    if (found.empty()) {
        // No CalcSceneView passes its own references on, so look for the one
        // that asks GetPlayerViewPoint for the view into locals: a call into
        // the function the engine's execGetPlayerViewPoint native calls on its
        // controller, or one that calls it in turn.
        how = "asks execGetPlayerViewPoint's view point function for the view into its locals";
        for (const auto& [fn, c] : candidates) {
            std::vector<CallSite> asks;
            for (const CallSite& call : c.first) {
                if (!call.target || !IntoLocals(call)) continue;
                bool reaches = viewPoint.count(call.target) != 0;
                if (!reaches)
                    for (const std::uintptr_t callee : calleesOf(call.target)) reaches = reaches || viewPoint.count(callee);
                if (reaches) asks.push_back(call);
            }
            if (asks.size() == 1) found[fn] = {asks[0], c.second};
        }
    }
    if (found.size() != 1) {
        result.why = found.empty() ? "no function under " + spelled + " " + how
                                   : std::to_string(found.size()) + " functions under " + spelled + " " + how + ":";
        for (const auto& [fn, f] : found) result.why += " " + Hex(fn, module.base);
        return result;
    }
    const auto& [csv, f] = *found.begin();
    const bool stereoPass = f.rets == std::set<std::uint32_t>{kCalcSceneViewStereoPops};
    if (f.rets != std::set<std::uint32_t>{kCalcSceneViewPops} && !stereoPass) {
        result.why = "CalcSceneView at " + Hex(csv, module.base) + " does not return with ret 0x14 or ret 0x18 alone, so "
                     "it does not take the five or six arguments the hook passes on";
        return result;
    }
    if (f.call.target) {
        if (!module.InCode(f.call.target)) {
            result.why = "CalcSceneView at " + Hex(csv, module.base) + " calls " + Hex(f.call.target, module.base) +
                         " for the view point, which is not in the module's code";
            return result;
        }
        Walk gpv(mem, module, f.call.target);
        if (!gpv.Run([](const Insn&, const State&) {}) || gpv.Rets() != std::set<std::uint32_t>{kViewPointPops}) {
            result.why = "GetPlayerViewPoint at " + Hex(f.call.target, module.base) + " does not return with ret 8 alone";
            return result;
        }
        result.found = Discovery{csv, f.call.target, f.call.ret, 0, spelled};
        result.found->stereoPass = stereoPass;
        return result;
    }
    if (!f.call.slot) {
        result.why = "CalcSceneView at " + Hex(csv, module.base) +
                     " asks for the view point through an indirect call that is not a virtual call on the controller";
        return result;
    }
    const std::map<std::string, Native> exec = FindNatives(
        mem, module, {"AControllerexecGetPlayerViewPoint", "APlayerControllerexecGetPlayerViewPoint"});
    bool witnessed = false;
    unfilled = false;
    for (const auto& [name, native] : exec) {
        unfilled = unfilled || native.unfilled;
        for (const std::uintptr_t fn : native.fns) witnessed = witnessed || UsesSlot(mem, module, fn, *f.call.slot);
    }
    if (!witnessed) {
        result.retry = unfilled;
        result.why = "CalcSceneView at " + Hex(csv, module.base) + " asks for the view point through vtable slot " +
                     HexOffset(*f.call.slot) + ", and execGetPlayerViewPoint " +
                     (unfilled ? "is not filled in yet" : "does not go through that slot");
        return result;
    }
    result.found = Discovery{csv, 0, f.call.ret, *f.call.slot, spelled};
    result.found->stereoPass = stereoPass;
    return result;
}

ProcessEventSlot FindProcessEventSlot(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    const std::vector<CodeBytes> code = ReadCode(mem, module);
    // Each call to ProcessEvent's slot, and the function making it.
    std::vector<std::pair<std::uint32_t, std::uintptr_t>> sites;
    for (const CodeBytes& c : code)
        for (std::size_t i = 0; i + 6 <= c.bytes.size(); ++i) {
            // FindFunctionChecked, called directly or through a vtable slot
            // (Arkham City): the function it returns is pushed last, as
            // ProcessEvent's first argument, and ProcessEvent called through a
            // slot within a few movs.
            const std::uint8_t op = c.bytes[i];
            if (op != 0xE8 && !(op == 0xFF && (c.bytes[i + 1] & 0x38) == 0x10)) continue;
            Insn call;
            if (!DecodeAt(mem, module, c.begin + i, call) || !IsCall(call.h)) continue;
            std::array<std::optional<std::int32_t>, 8> slotIn{};
            std::uintptr_t at = c.begin + i + call.h.len;
            bool pushedResult = false;
            for (int n = 0; n < 10; ++n) {
                Insn insn;
                if (!DecodeAt(mem, module, at, insn)) break;
                const hde32s& h = insn.h;
                const auto bd = BaseDisp(h);
                if (h.opcode == 0xFF && h.modrm_reg == 2) {
                    const std::optional<std::int32_t> disp = h.modrm_mod == 3 ? slotIn[h.modrm_rm]
                                                             : bd             ? std::optional<std::int32_t>(bd->second)
                                                                              : std::nullopt;
                    if (pushedResult && disp && *disp >= 0x40 && *disp < 0x2000 && *disp % 4 == 0)
                        sites.emplace_back(static_cast<std::uint32_t>(*disp), c.begin + i);
                    break;
                }
                if (h.opcode == 0x50) {
                    pushedResult = true;
                } else if ((h.opcode >= 0x51 && h.opcode <= 0x57) || h.opcode == 0x6A || h.opcode == 0x68) {
                    if (pushedResult) break;
                } else if (h.opcode == 0x8B || h.opcode == 0x89) {
                    const std::vector<int> dests = Dests(h);
                    if (!pushedResult && std::find(dests.begin(), dests.end(), kEax) != dests.end()) break;
                    for (const int r : dests) slotIn[r] = std::nullopt;
                    if (h.opcode == 0x8B && bd && !h.p_66) slotIn[h.modrm_reg] = bd->second;
                } else {
                    break;
                }
                at += h.len;
            }
        }

    // A build whose eventXxx wrappers all go through one helper taking the
    // event's FName (Arkham City's, called from 1192 places) makes the call
    // in that helper only: a call counts once for each direct call into the
    // function making it.
    std::map<std::uintptr_t, int> callers;
    std::vector<std::pair<std::uint32_t, std::uintptr_t>> made;
    for (const auto& [slot, site] : sites) {
        const std::uintptr_t fn = FunctionHolding(mem, module, site).value_or(0);
        made.emplace_back(slot, fn);
        if (fn) callers.emplace(fn, 0);
    }
    for (const CodeBytes& c : code)
        for (std::size_t i = 0; i + 5 <= c.bytes.size(); ++i)
            if (c.bytes[i] == 0xE8)
                if (const auto it = callers.find(c.begin + i + 5 + static_cast<std::int32_t>(Dword(c.bytes, i + 1)));
                    it != callers.end())
                    ++it->second;
    std::map<std::uint32_t, int> votes;
    for (const auto& [slot, fn] : made) votes[slot] += fn ? std::max(1, callers[fn]) : 1;

    ProcessEventSlot out;
    int runnerUp = 0;
    for (const auto& [slot, n] : votes) {
        if (n > out.votes) {
            runnerUp = out.votes;
            out.votes = n;
            out.slot = slot;
        } else if (n > runnerUp) {
            runnerUp = n;
        }
    }
    out.runnerUp = runnerUp;
    if (out.votes < 20 || out.votes < 3 * runnerUp) {
        out.why = "no vtable slot stands out among the script event calls (best " + std::to_string(out.votes) +
                  " calls, next " + std::to_string(runnerUp) + ")";
        out.slot = 0;
    }
    return out;
}

namespace {

// The nonzero constants `s` has stored in the frame from `hit`, as
// LineCheck::seed. The FCheckResult ends at the nearest other argument of the
// call that lies above it in the same frame, or after kSeedBytes: BioShock
// Infinite stores its Params filter and an exception handler pointer within
// 0x100 bytes of its hit (+0x5C and +0x68).
std::vector<std::pair<std::int32_t, std::uint32_t>> SeedOf(const State& s, const Val& hit, const std::vector<Val>& args) {
    std::int32_t end = hit.v + kSeedBytes;
    for (const Val& a : args)
        if (a.k == Val::K::Addr && a.frame == hit.frame && a.v > hit.v) end = std::min(end, a.v);
    std::vector<std::pair<std::int32_t, std::uint32_t>> out;
    for (auto it = s.stack.lower_bound({hit.frame, hit.v});
         it != s.stack.end() && it->first.first == hit.frame && it->first.second + 4 <= end; ++it)
        if (it->second.k == Val::K::Const && it->second.v != 0)
            out.emplace_back(it->first.second - hit.v, static_cast<std::uint32_t>(it->second.v));
    return out;
}

// A move of TRACE_World into a register or into memory (Bulletstorm's
// execTrace stores it in a local and reads it back into eax).
bool MovesTraceWorld(const hde32s& h) {
    const bool intoReg = h.opcode >= 0xB8 && h.opcode <= 0xBF;
    const bool intoRm = h.opcode == 0xC7 && (h.flags & F_MODRM) && h.modrm_reg == 0;
    return (intoReg || intoRm) && !h.p_66 && h.imm.imm32 == kTraceWorld;
}

// The flags execTrace builds for a trace that takes actors in. It picks
// TRACE_World or those on bTraceActors, so one way from a conditional jump
// begins by moving 0x2086, and the first constant the other way moves or adds
// that holds every TRACE_World bit and more is the actors' (Batman: Arkham
// City's add of 0x20BF to 0 or 0x20 by another flag).
std::optional<std::uint32_t> ActorTraceFlags(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::vector<Insn>& jumps) {
    const auto run = [&](std::uintptr_t at) {
        std::vector<hde32s> out;
        Insn i;
        while (out.size() < 12 && DecodeAt(mem, module, at, i)) {
            const std::uint8_t op = i.h.opcode;
            if (op == 0xE9 || op == 0xEB || op == 0xC3 || op == 0xC2) break;
            out.push_back(i.h);
            at += i.h.len;
        }
        return out;
    };
    const auto wider = [](const hde32s& h) -> std::optional<std::uint32_t> {
        const bool mov = h.opcode >= 0xB8 && h.opcode <= 0xBF && !h.p_66;
        // add or or into a register, eax's short forms (05, 0D) among them
        const bool addOr = !h.p_66 && ((h.opcode == 0x81 && (h.flags & F_MODRM) && h.modrm_mod == 3 && h.modrm_reg <= 1) ||
                                       h.opcode == 0x05 || h.opcode == 0x0D);
        if ((!mov && !addOr) || (h.imm.imm32 & kTraceWorld) != kTraceWorld || h.imm.imm32 == kTraceWorld)
            return std::nullopt;
        return h.imm.imm32;
    };
    std::set<std::uint32_t> found;
    for (const Insn& j : jumps) {
        const auto taken = run(RelTarget(j)), fall = run(j.at + j.h.len);
        for (const auto& [way, other] : {std::pair{&taken, &fall}, std::pair{&fall, &taken}}) {
            if (way->empty() || !MovesTraceWorld(way->front())) continue;
            for (const hde32s& o : *other)
                if (const auto v = wider(o)) {
                    found.insert(*v);
                    break;
                }
        }
    }
    if (found.size() != 1) return std::nullopt;
    return *found.begin();
}

}  // namespace

LineCheckResult FindLineCheck(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap&) {
    LineCheckResult result;
    const std::map<std::string, Native> natives = FindNatives(mem, module, {"AActorexecTrace"});
    const auto native = natives.find("AActorexecTrace");
    if (native == natives.end()) {
        result.why = "the build registers no AActorexecTrace native";
        result.noNative = true;
        return result;
    }
    if (native->second.fns.size() != 1) {
        result.retry = native->second.fns.empty() && native->second.unfilled;
        result.why = result.retry ? "the native table naming " + native->second.spelled + " is not filled in yet"
                                  : std::to_string(native->second.fns.size()) + " functions are registered as " +
                                        native->second.spelled;
        return result;
    }
    const std::uintptr_t execTrace = *native->second.fns.begin();
    Walk first(mem, module, execTrace);
    if (!first.Run([](const Insn&, const State&) {})) {
        result.why = "AActor::execTrace at " + Hex(execTrace, module.base) + " could not be walked to its end";
        return result;
    }
    const auto pops = PopsOf(mem, module, first.callees);
    const auto inWritable = [&](std::uintptr_t at) {
        for (const cameraunlock::memory::Range& r : module.writable)
            if (r.Contains(at)) return true;
        return false;
    };

    // Along each straight run of code: the global a register was loaded from.
    std::array<std::uintptr_t, 8> global{};
    std::uintptr_t expect = 0;
    bool traceWorld = false;
    struct Match {
        LineCheck check;
        std::pair<int, std::int32_t> hit;
        std::uintptr_t at;
        State before;
    };
    std::vector<Match> matches;
    std::vector<Insn> jumps;
    std::string why;
    Walk w(mem, module, execTrace);
    w.Run(
        [&](const Insn& i, const State& s) {
            const hde32s& h = i.h;
            if (IsConditional(h)) jumps.push_back(i);
            if (i.at != expect) global = {};
            expect = i.at + h.len;
            traceWorld = traceWorld || MovesTraceWorld(h);
            if (h.opcode == 0xE8 && global[kEcx] && inWritable(global[kEcx]) && s.reg[kEsp].k == Val::K::Addr) {
                const auto arg = [&](int n) {
                    const auto it = s.stack.find({s.reg[kEsp].frame, s.reg[kEsp].v + 4 * n});
                    return it == s.stack.end() ? Val{} : it->second;
                };
                const Val hit = arg(0), end = arg(2), start = arg(3);
                const auto popped = pops.find(RelTarget(i));
                if (hit.k != Val::K::Addr || end.k != Val::K::Addr || start.k != Val::K::Addr) {
                    why = "the call with GWorld at " + Hex(i.at, module.base) +
                          " does not take a stack FCheckResult, End and Start";
                } else if (popped == pops.end() || popped->second < 20 || popped->second > 36 || popped->second % 4) {
                    why = "the call with GWorld at " + Hex(i.at, module.base) +
                          " goes to a function that does not pop five to nine arguments";
                } else {
                    Match m{{}, {hit.frame, hit.v}, i.at, s};
                    m.check.fn = RelTarget(i);
                    m.check.gWorld = global[kEcx];
                    std::vector<Val> args;
                    for (int n = 0; n < popped->second / 4; ++n) args.push_back(arg(n));
                    m.check.seed = SeedOf(s, hit, args);
                    int extents = 0;
                    for (int n = 5; n < popped->second / 4; ++n) {
                        const Val a = arg(n);
                        LineCheck::Arg out;
                        if (a.k == Val::K::Addr && extents == 1 && a.frame == 0 && -a.v >= 12 &&
                            static_cast<std::uint64_t>(-a.v) <= LineCheck::kBufferMost) {
                            // A stack address after the extent is scratch the
                            // line check may fill: Aliens: Colonial Marines
                            // passes a zeroed TArray its MultiLineCheck writes
                            // only under trace flag 0x40000000. All of the
                            // frame above it is zeroed scratch here, the
                            // entry frame's offsets being below the return
                            // address.
                            out.kind = LineCheck::Arg::Kind::Buffer;
                            out.value = static_cast<std::uint64_t>(-a.v);
                        } else if (a.k == Val::K::Addr) {
                            out.kind = LineCheck::Arg::Kind::Extent;
                            ++extents;
                        } else if (a.k == Val::K::Const) {
                            out.value = static_cast<std::uint32_t>(a.v);
                        } else {
                            why = "argument " + std::to_string(n + 1) + " of the call with GWorld at " +
                                  Hex(i.at, module.base) + " is neither a constant nor a stack address";
                            extents = -1;
                            break;
                        }
                        m.check.tail.push_back(out);
                    }
                    if (extents == 1) {
                        matches.push_back(std::move(m));
                    } else if (extents >= 0) {
                        why = "the call with GWorld at " + Hex(i.at, module.base) + " passes " +
                              std::to_string(extents) + " stack addresses after the flags, not one extent";
                    }
                }
            }
            const std::array<std::uintptr_t, 8> globalBefore = global;
            for (const int r : Dests(h)) global[r] = 0;
            if (h.opcode == 0x8B && !h.p_66 && h.modrm_mod == 0 && h.modrm_rm == 5) global[h.modrm_reg] = h.disp.disp32;
            if (h.opcode == 0xA1 && !h.p_66 && !h.p_seg) global[kEax] = h.imm.imm32;
            if (h.opcode == 0x8B && !h.p_66 && (h.flags & F_MODRM) && h.modrm_mod == 3)
                global[h.modrm_reg] = globalBefore[h.modrm_rm];
        },
        &pops);
    if (!traceWorld) {
        result.why = "AActor::execTrace at " + Hex(execTrace, module.base) + " never builds TRACE_World (0x2086)";
        return result;
    }
    if (matches.size() != 1) {
        result.why = matches.empty() ? "AActor::execTrace at " + Hex(execTrace, module.base) +
                                           " makes no direct call with GWorld in ecx" + (why.empty() ? "" : ": " + why)
                                     : std::to_string(matches.size()) + " calls in AActor::execTrace at " +
                                           Hex(execTrace, module.base) + " take GWorld";
        return result;
    }

    // The copies out of the hit, walked afresh from the line check's call:
    // the first walk may have been through the code after it already, from
    // another branch (Bulletstorm's MultiLineCheck branch joins the single
    // line check's at its copies, RVA 0x4f63a4).
    const Match& match = matches[0];
    // Between the line check and the next call: [base+disp] <- the hit's dword at offset.
    struct Copy {
        Val base;
        std::int32_t disp, offset;
    };
    std::vector<Copy> copies;
    bool copying = true;
    // Calls made since the line check: the copies may follow one (Aliens:
    // Colonial Marines makes a conditional call first).
    int callsSince = 0;
    // Along each straight run of code: the offset into the FCheckResult a
    // register was loaded from, and an SSE register, for copies made with
    // movss (Aliens: Colonial Marines).
    std::array<std::optional<std::int32_t>, 8> fromHit{}, xmmFromHit{};
    expect = 0;
    const auto hitOffset = [&](const hde32s& h, const State& s) -> std::optional<std::int32_t> {
        const auto slot = SlotOf(h, s);
        if (!slot || slot->first != match.hit.first) return std::nullopt;
        const std::int32_t off = slot->second - match.hit.second;
        return off >= 0 && off < 0x100 ? std::optional<std::int32_t>(off) : std::nullopt;
    };
    Walk after(mem, module, execTrace);
    after.RunFrom(
        match.at, match.before,
        [&](const Insn& i, const State& s) {
            const hde32s& h = i.h;
            if (i.at != expect) {
                fromHit = {};
                xmmFromHit = {};
            }
            expect = i.at + h.len;
            if (IsCall(h) && i.at != match.at) {
                copying = copying && ++callsSince <= 1;
                xmmFromHit = {};
            }
            if (copying && h.opcode == 0x89 && !h.p_66 && (h.flags & F_MODRM) && h.modrm_mod != 3 &&
                fromHit[h.modrm_reg])
                if (const auto bd = BaseDisp(h)) copies.push_back({s.reg[bd->first], bd->second, *fromHit[h.modrm_reg]});
            // movss: a load from the hit into an SSE register, and its store.
            if (h.opcode == 0x0F && (h.flags & F_MODRM)) {
                const bool movss = h.p_rep == 0xF3 && !h.p_66;
                if (copying && movss && h.opcode2 == 0x11 && h.modrm_mod != 3 && xmmFromHit[h.modrm_reg]) {
                    if (const auto bd = BaseDisp(h)) copies.push_back({s.reg[bd->first], bd->second, *xmmFromHit[h.modrm_reg]});
                } else if (h.opcode2 != 0x11 && h.opcode2 != 0x29 && h.opcode2 != 0x2E && h.opcode2 != 0x2F) {
                    xmmFromHit[h.modrm_reg] = std::nullopt;
                    if (copying && movss && h.opcode2 == 0x10 && h.modrm_mod != 3) xmmFromHit[h.modrm_reg] = hitOffset(h, s);
                }
            }
            for (const int r : Dests(h)) fromHit[r] = std::nullopt;
            if (copying && h.opcode == 0x8B && !h.p_66)
                if (const auto off = hitOffset(h, s)) fromHit[h.modrm_reg] = off;
        },
        &pops);

    // execTrace copies the hit's Location and then its Normal out, dword by
    // dword, each into a vector of its caller's.
    std::vector<std::int32_t> vectors;
    for (const Copy& c : copies) {
        if (c.disp != 0) continue;
        const auto has = [&](std::int32_t disp, std::int32_t offset) {
            return std::any_of(copies.begin(), copies.end(), [&](const Copy& o) {
                return o.base == c.base && o.disp == disp && o.offset == offset;
            });
        };
        if (has(4, c.offset + 4) && has(8, c.offset + 8)) vectors.push_back(c.offset);
    }
    if (vectors.size() < 2) {
        result.why = "AActor::execTrace at " + Hex(execTrace, module.base) +
                     " does not copy two vectors out of the FCheckResult after the line check";
        return result;
    }
    LineCheck check = std::move(matches[0].check);
    check.location = vectors[0];
    check.normal = vectors[1];
    if (const std::string seedWhy = CheckSeed(check); !seedWhy.empty())
        check.seedWhy = "AActor::execTrace at " + Hex(execTrace, module.base) + seedWhy;
    if (const auto actors = ActorTraceFlags(mem, module, jumps)) check.traceActors = *actors;
    else
        check.actorsWhy = "AActor::execTrace at " + Hex(execTrace, module.base) +
                          " has no one branch to TRACE_World (0x2086) whose other way builds wider flags";
    result.found = std::move(check);
    return result;
}

LineCheckResult FindTraceActionLineCheck(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vtable) {
    LineCheckResult result;
    const auto inWritable = [&](std::uintptr_t at) {
        for (const cameraunlock::memory::Range& r : module.writable)
            if (r.Contains(at)) return true;
        return false;
    };
    constexpr std::int32_t kParamsCheckPops = 28;
    std::set<std::uintptr_t> fns;
    for (std::uintptr_t at = vtable; fns.size() < 0x400; at += 4) {
        const std::uintptr_t fn = mem.Ptr(at);
        if (!module.InCode(fn)) break;
        fns.insert(fn);
    }
    if (fns.empty()) {
        result.why = "the SeqAct_Trace vtable at " + Hex(vtable, module.base) + " holds no function of the game's";
        return result;
    }
    struct Found {
        std::uintptr_t activated = 0;
        LineCheck check;
    };
    std::vector<Found> found;
    for (const std::uintptr_t fn : fns) {
        Walk first(mem, module, fn);
        if (!first.Run([](const Insn&, const State&) {})) continue;
        const auto pops = PopsOf(mem, module, first.callees);
        std::array<std::uintptr_t, 8> global{};
        std::uintptr_t expect = 0;
        std::vector<LineCheck> calls;
        Val hit, start;
        // After the call: the FCheckResult offset each xmm register was loaded
        // from, and for each hit offset less the Start offset subtracted from
        // it, which of Start's three components were.
        std::array<std::optional<std::int32_t>, 8> xmmHit{};
        std::map<std::int32_t, std::set<std::int32_t>> lessStart;
        Walk w(mem, module, fn);
        w.Run(
            [&](const Insn& i, const State& s) {
                const hde32s& h = i.h;
                if (i.at != expect) global = {};
                expect = i.at + h.len;
                if (h.opcode == 0xE8 && global[kEcx] && inWritable(global[kEcx]) && s.reg[kEsp].k == Val::K::Addr) {
                    const auto popped = pops.find(RelTarget(i));
                    const auto arg = [&](int n) {
                        const auto it = s.stack.find({s.reg[kEsp].frame, s.reg[kEsp].v + 4 * n});
                        return it == s.stack.end() ? Val{} : it->second;
                    };
                    if (popped != pops.end() && popped->second == kParamsCheckPops && arg(0).k == Val::K::Addr &&
                        arg(1).k == Val::K::Addr && arg(2).k == Val::K::Addr && arg(4).k == Val::K::Addr &&
                        arg(6).k == Val::K::Const) {
                        LineCheck c;
                        c.fn = RelTarget(i);
                        c.gWorld = global[kEcx];
                        c.params = true;
                        c.tail.push_back({LineCheck::Arg::Kind::Value, static_cast<std::uint32_t>(arg(6).v)});
                        std::vector<Val> args;
                        for (int n = 0; n < kParamsCheckPops / 4; ++n) args.push_back(arg(n));
                        c.seed = SeedOf(s, arg(0), args);
                        calls.push_back(std::move(c));
                        hit = arg(0);
                        start = arg(2);
                        xmmHit = {};
                    }
                }
                // movss xmm, [m] and subss xmm, [m]
                if (!calls.empty() && h.opcode == 0x0F && h.p_rep == 0xF3 && (h.flags & F_MODRM) && h.modrm_mod != 3) {
                    const auto slot = SlotOf(h, s);
                    if (h.opcode2 == 0x10) {
                        xmmHit[h.modrm_reg] = slot && slot->first == hit.frame
                                                  ? std::optional<std::int32_t>(slot->second - hit.v)
                                                  : std::nullopt;
                    } else if (h.opcode2 == 0x5C && slot && slot->first == start.frame && xmmHit[h.modrm_reg]) {
                        const std::int32_t component = slot->second - start.v;
                        if (component == 0 || component == 4 || component == 8)
                            lessStart[*xmmHit[h.modrm_reg] - component].insert(component);
                    }
                }
                // movaps xmm, xmm: BioShock Infinite's build of November 2026 keeps Location.X as well as measuring it.
                if (h.opcode == 0x0F && h.opcode2 == 0x28 && !h.p_66 && h.modrm_mod == 3) xmmHit[h.modrm_reg] = xmmHit[h.modrm_rm];
                const std::array<std::uintptr_t, 8> before = global;
                for (const int r : Dests(h)) global[r] = 0;
                if (h.opcode == 0x8B && !h.p_66 && h.modrm_mod == 0 && h.modrm_rm == 5) global[h.modrm_reg] = h.disp.disp32;
                if (h.opcode == 0xA1 && !h.p_66 && !h.p_seg) global[kEax] = h.imm.imm32;
                if (h.opcode == 0x8B && !h.p_66 && (h.flags & F_MODRM) && h.modrm_mod == 3)
                    global[h.modrm_reg] = before[h.modrm_rm];
            },
            &pops);
        if (calls.size() != 1) continue;
        std::vector<std::int32_t> locations;
        for (const auto& [offset, components] : lessStart)
            if (components.size() == 3) locations.push_back(offset);
        if (locations.size() != 1) {
            result.why = "the function at " + Hex(fn, module.base) + " calls a line check at " +
                         Hex(calls[0].fn, module.base) + " but measures " + std::to_string(locations.size()) +
                         " vectors of its FCheckResult from Start";
            return result;
        }
        calls[0].location = locations[0];
        calls[0].normal = locations[0] + 12;
        if (const std::string seedWhy = CheckSeed(calls[0]); !seedWhy.empty())
            calls[0].seedWhy = "the function at " + Hex(fn, module.base) + seedWhy;
        calls[0].actorsWhy = "the profile gives the flags for this build's Params line check";
        found.push_back({fn, std::move(calls[0])});
    }
    if (found.size() != 1) {
        result.why = std::to_string(found.size()) + " functions of the SeqAct_Trace vtable at " + Hex(vtable, module.base) +
                     " make one call with GWorld that takes a stack FCheckResult, End, Start and Params";
        for (const Found& f : found) result.why += " " + Hex(f.activated, module.base);
        return result;
    }
    result.found = std::move(found[0].check);
    return result;
}

namespace {

// A function's instructions in address order from `fn`, up to its first
// `ret` when `toFirstRet`, else up to the int3 padding after a ret. Read out
// of `code`, so a scan over every function touches no memory of its own.
std::vector<Insn> Linear(const std::vector<CodeBytes>& code, std::uintptr_t fn, bool toFirstRet, std::size_t most) {
    std::vector<Insn> out;
    for (const CodeBytes& c : code) {
        if (fn < c.begin || fn >= c.begin + c.bytes.size()) continue;
        std::size_t i = fn - c.begin;
        while (out.size() < most && i + 16 <= c.bytes.size()) {
            Insn ins;
            ins.at = c.begin + i;
            if (!hde32_disasm(c.bytes.data() + i, &ins.h) || (ins.h.flags & F_ERROR)) return {};
            out.push_back(ins);
            i += ins.h.len;
            const bool ret = ins.h.opcode == 0xC2 || ins.h.opcode == 0xC3;
            if (ret && (toFirstRet || c.bytes[i] == 0xCC)) return out;
        }
        return {};
    }
    return out;
}

std::int32_t Disp(const hde32s& h) {
    return (h.flags & F_DISP8) ? static_cast<std::int8_t>(h.disp.disp8) : static_cast<std::int32_t>(h.disp.disp32);
}
bool Ret(const hde32s& h, std::uint16_t pops) { return h.opcode == 0xC2 && h.imm.imm16 == pops; }
bool MovImm(const hde32s& h, std::uint32_t v) { return h.opcode >= 0xB8 && h.opcode <= 0xBF && h.imm.imm32 == v; }
// mov r32, [base+disp]
bool LoadFrom(const hde32s& h) {
    return h.opcode == 0x8B && !h.p_66 && (h.flags & F_MODRM) && (h.modrm_mod == 1 || h.modrm_mod == 2);
}

std::vector<std::uintptr_t> DirectCalls(const std::vector<Insn>& body) {
    std::vector<std::uintptr_t> out;
    for (const Insn& i : body)
        if (i.h.opcode == 0xE8) out.push_back(RelTarget(i));
    return out;
}

struct PositionShape {
    std::uintptr_t fn = 0;
    std::uintptr_t displayInfo = 0;  // the third call: Get or SetDisplayInfo
    std::int32_t valueOffset = 0;
    bool set = false;
};

// UGFxObject::GetPosition or SetPosition, as GfxFunctions describes them.
std::optional<PositionShape> PositionShapeOf(const std::vector<CodeBytes>& code, std::uintptr_t fn) {
    const std::vector<Insn> body = Linear(code, fn, true, 64);
    if (body.empty() || !Ret(body.back().h, 8)) return std::nullopt;
    std::vector<std::uintptr_t> calls;
    for (std::size_t k = 0; k < body.size(); ++k) {
        // xor ecx, esp or ebp comes before the check of the stack that a compiler may put at the end.
        const hde32s& before = body[k ? k - 1 : 0].h;
        const bool check = before.opcode == 0x33 && before.modrm_mod == 3 && before.modrm_reg == kEcx && (before.modrm_rm == kEsp || before.modrm_rm == kEbp);
        if (body[k].h.opcode == 0xE8 && !check) calls.push_back(RelTarget(body[k]));
    }
    if (calls.size() != 3 || calls[0] != calls[1] || calls[2] == calls[0]) return std::nullopt;
    std::optional<std::int32_t> typeAt;
    std::map<int, std::int32_t> loaded;  // register -> disp of its last [reg+disp] load
    bool three = false, one = false;
    for (const Insn& i : body) {
        const hde32s& h = i.h;
        if (LoadFrom(h)) loaded[h.modrm_reg] = Disp(h);
        // and r8, 0x8f on the register the type was loaded into
        if (h.opcode == 0x80 && h.modrm_mod == 3 && h.modrm_reg == 4 && h.imm.imm8 == 0x8F && loaded.count(h.modrm_rm))
            typeAt = loaded[h.modrm_rm];
        // and al, 0x8f
        if (h.opcode == 0x24 && h.imm.imm8 == 0x8F && loaded.count(kEax)) typeAt = loaded[kEax];
        three = three || MovImm(h, 3);
        one = one || (h.opcode == 0xB8 && h.imm.imm32 == 1);
    }
    if (!typeAt || three == one) return std::nullopt;
    return PositionShape{fn, calls[2], *typeAt - 4, three};
}

// The calls of GetDisplayInfo followed, within a few instructions, by `flag`
// going into the DisplayInfo's flags.
std::vector<std::uintptr_t> CallsBeforeFlag(const std::vector<Insn>& body, std::uint32_t flag) {
    std::vector<std::uintptr_t> out;
    for (std::size_t k = 0; k < body.size(); ++k) {
        if (body[k].h.opcode != 0xE8) continue;
        for (std::size_t j = k + 1; j < body.size() && j <= k + 6 && body[j].h.opcode != 0xE8; ++j)
            if (MovImm(body[j].h, flag)) {
                out.push_back(RelTarget(body[k]));
                break;
            }
    }
    return out;
}

// The parent link a matrix getter walks while its own matrix is null:
// cmp dword [esi+field], 0 ... mov eax, [esi+parent].
std::optional<std::int32_t> ParentWalked(const std::vector<CodeBytes>& code, std::uintptr_t getter) {
    const std::vector<Insn> body = Linear(code, getter, true, 32);
    if (body.empty() || !Ret(body.back().h, 4)) return std::nullopt;
    std::set<std::int32_t> fields, loads;
    for (const Insn& i : body) {
        if (i.h.opcode == 0x83 && i.h.modrm_reg == 7 && (i.h.modrm_mod == 1 || i.h.modrm_mod == 2) && i.h.imm.imm8 == 0)
            fields.insert(Disp(i.h));
        if (LoadFrom(i.h)) loads.insert(Disp(i.h));
    }
    std::set<std::int32_t> parents;
    for (const std::int32_t d : loads)
        if (!fields.count(d) && d > 0) parents.insert(d);
    if (fields.size() != 1 || parents.size() != 1) return std::nullopt;
    return *parents.begin();
}

}  // namespace

std::optional<std::uint32_t> ReturnPops(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t fn) {
    Walk w(mem, module, fn);
    if (!w.Run([](const Insn&, const State&) {}) || w.Rets().size() != 1) return std::nullopt;
    return *w.Rets().begin();
}

GfxResult FindGfxPosition(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    GfxResult result;
    const std::vector<CodeBytes> code = ReadCode(mem, module);
    std::set<std::uintptr_t> targets;
    for (const CodeBytes& c : code)
        for (std::size_t i = 0; i + 5 <= c.bytes.size(); ++i)
            if (c.bytes[i] == 0xE8) {
                const std::uintptr_t t = c.begin + i + 5 + static_cast<std::int32_t>(Dword(c.bytes, i + 1));
                if (module.InCode(t)) targets.insert(t);
            }
    std::vector<PositionShape> sets, gets;
    for (const std::uintptr_t t : targets)
        if (const auto s = PositionShapeOf(code, t)) (s->set ? sets : gets).push_back(*s);
    if (sets.size() != 1 || gets.size() != 1) {
        result.why = std::to_string(sets.size()) + " functions look like UGFxObject::SetPosition and " +
                     std::to_string(gets.size()) + " like GetPosition, where one of each was looked for";
        return result;
    }
    if (sets[0].valueOffset != gets[0].valueOffset) {
        result.why = "SetPosition at " + Hex(sets[0].fn, module.base) + " and GetPosition at " +
                     Hex(gets[0].fn, module.base) + " read the GFx value at different offsets";
        return result;
    }
    GfxFunctions f;
    f.setPosition = sets[0].fn;
    f.getPosition = gets[0].fn;
    f.valueOffset = sets[0].valueOffset;
    const std::vector<Insn> info = Linear(code, gets[0].displayInfo, false, 400);
    const std::vector<std::uintptr_t> infoCalls = DirectCalls(info);
    const std::vector<std::uintptr_t> proj = CallsBeforeFlag(info, 0x1000), view = CallsBeforeFlag(info, 0x2000);
    if (infoCalls.empty() || proj.size() != 1 || view.size() != 1) {
        result.why = "GetDisplayInfo at " + Hex(gets[0].displayInfo, module.base) + " makes " +
                     std::to_string(infoCalls.size()) + " direct calls, " + std::to_string(proj.size()) +
                     " before the projection flag and " + std::to_string(view.size()) + " before the view flag";
        return result;
    }
    f.resolveCharacter = infoCalls[0];
    f.projectionMatrix = proj[0];
    f.viewMatrix = view[0];
    const auto parentP = ParentWalked(code, f.projectionMatrix), parentV = ParentWalked(code, f.viewMatrix);
    if (!parentP || parentP != parentV) {
        result.why = "the projection and view matrix getters at " + Hex(f.projectionMatrix, module.base) + " and " +
                     Hex(f.viewMatrix, module.base) + " do not walk one parent link";
        return result;
    }
    f.parentOffset = *parentP;
    std::vector<std::uintptr_t> worlds;
    for (const std::uintptr_t t : targets) {
        const std::vector<Insn> body = Linear(code, t, true, 48);
        if (body.empty() || !Ret(body.back().h, 4)) continue;
        bool parent = false, self = false, sixteen = false, copy = false;
        for (const Insn& i : body) {
            parent = parent || (LoadFrom(i.h) && i.h.modrm_reg == kEcx && Disp(i.h) == f.parentOffset);
            self = self || (i.h.opcode == 0xE8 && RelTarget(i) == t);
            sixteen = sixteen || (i.h.opcode == 0xB9 && i.h.imm.imm32 == 16);
            copy = copy || (i.h.opcode == 0xA5 && i.h.p_rep == 0xF3);
        }
        if (parent && self && sixteen && copy) worlds.push_back(t);
    }
    if (worlds.size() != 1) {
        result.why = std::to_string(worlds.size()) +
                     " functions recurse through the display character's parent and copy a 4x4 matrix, where one "
                     "world matrix getter was looked for";
        return result;
    }
    f.worldMatrix = worlds[0];
    result.found = f;
    return result;
}

namespace {

// Up to `most` instructions from `at` in address order, stopping after a ret
// that int3 padding follows (the function's end).
std::vector<Insn> Straight(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t at, std::size_t most) {
    std::vector<Insn> out;
    while (out.size() < most) {
        Insn i;
        if (!DecodeAt(mem, module, at, i)) return {};
        out.push_back(i);
        at += i.h.len;
        if (i.h.opcode == 0xC2 || i.h.opcode == 0xC3) {
            std::uint8_t next = 0;
            if (mem.Read(at, &next, 1) && next == 0xCC) return out;
        }
    }
    return out;
}

bool NoSib(const hde32s& h) { return (h.flags & F_MODRM) && h.modrm_rm != kEsp; }

// The vtable calls of `body`: an object's vtable loaded into a register, an
// entry loaded from it at a displacement, the object moved into ecx and the
// entry called, with four pushes between the load and the call. Their
// displacements.
std::vector<std::int32_t> MovieCalls(const std::vector<Insn>& body) {
    std::vector<std::int32_t> out;
    for (std::size_t k = 0; k + 1 < body.size(); ++k) {
        const hde32s& load = body[k].h;
        if (load.opcode != 0x8B || load.modrm_mod != 0 || !NoSib(load) || load.modrm_rm == kEbp) continue;
        const int a = load.modrm_reg, b = load.modrm_rm;
        for (std::size_t j = k + 1; j < body.size() && j <= k + 3; ++j) {
            const hde32s& slot = body[j].h;
            if (slot.opcode != 0x8B || slot.modrm_reg != a || slot.modrm_rm != a || slot.modrm_mod != 1) continue;
            int pushes = 0;
            bool thisSet = false;
            for (std::size_t c = j + 1; c < body.size() && c <= j + 10; ++c) {
                const hde32s& h = body[c].h;
                if (h.opcode >= 0x50 && h.opcode <= 0x57) ++pushes;
                if (h.opcode == 0x8B && h.modrm_mod == 3 && h.modrm_reg == kEcx && h.modrm_rm == b) thisSet = true;
                if (h.opcode == 0xFF && h.modrm_reg == 2 && h.modrm_mod == 3 && h.modrm_rm == a) {
                    if (pushes == 4 && thisSet) out.push_back(static_cast<std::int8_t>(slot.disp.disp8));
                    break;
                }
                if (IsCall(h)) break;
            }
            break;
        }
    }
    return out;
}

}  // namespace

GfxInvokeResult FindGfxInvoke(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t actionScriptVoid) {
    GfxInvokeResult result;
    const std::vector<Insn> body = Straight(mem, module, actionScriptVoid, 200);
    if (body.empty()) {
        result.why = "execActionScriptVoid at " + Hex(actionScriptVoid, module.base) + " does not decode";
        return result;
    }
    // mov r, [ecx+movieAt] then add r, viewAt.
    std::vector<std::pair<std::int32_t, std::int32_t>> holders;
    std::size_t after = 0;
    for (std::size_t k = 0; k < body.size(); ++k) {
        const hde32s& h = body[k].h;
        if (!LoadFrom(h) || h.modrm_rm != kEcx || !NoSib(h)) continue;
        for (std::size_t j = k + 1; j < body.size() && j <= k + 12; ++j) {
            const hde32s& add = body[j].h;
            if ((add.opcode == 0x83 || add.opcode == 0x81) && add.modrm_mod == 3 && add.modrm_reg == 0 &&
                add.modrm_rm == h.modrm_reg) {
                const std::int32_t imm = add.opcode == 0x83 ? static_cast<std::int8_t>(add.imm.imm8)
                                                            : static_cast<std::int32_t>(add.imm.imm32);
                holders.emplace_back(Disp(h), imm);
                after = j;
                break;
            }
        }
    }
    if (holders.size() != 1) {
        result.why = "execActionScriptVoid at " + Hex(actionScriptVoid, module.base) + " takes " +
                     std::to_string(holders.size()) + " movies from the player, where one was looked for";
        return result;
    }
    std::vector<std::pair<std::uintptr_t, std::int32_t>> invokes;
    for (std::size_t k = after; k < body.size(); ++k) {
        if (body[k].h.opcode != 0xE8) continue;
        const std::uintptr_t helper = RelTarget(body[k]);
        const std::vector<std::int32_t> calls = MovieCalls(Straight(mem, module, helper, 1200));
        if (calls.size() == 1) invokes.emplace_back(helper, calls[0]);
    }
    if (invokes.size() != 1) {
        result.why = std::to_string(invokes.size()) + " functions execActionScriptVoid at " +
                     Hex(actionScriptVoid, module.base) +
                     " calls make one vtable call on the movie with four arguments, where one was looked for";
        return result;
    }
    result.found = GfxInvoke{holders[0].first, holders[0].second, invokes[0].second, invokes[0].first};
    return result;
}

namespace {

// The instructions that end exactly at `at`, decoded from as far back as
// `back` bytes: the longest run that lands on it.
std::vector<Insn> EndingAt(const CodeBytes& c, std::size_t at, std::size_t back) {
    for (std::size_t from = at > back ? at - back : 0; from < at; ++from) {
        std::vector<Insn> out;
        std::size_t i = from;
        while (i < at) {
            Insn ins;
            ins.at = c.begin + i;
            if (!hde32_disasm(c.bytes.data() + i, &ins.h) || (ins.h.flags & F_ERROR)) break;
            out.push_back(ins);
            i += ins.h.len;
        }
        if (i == at && !out.empty()) return out;
    }
    return {};
}

bool Writes(const hde32s& h, int reg) {
    const std::vector<int> w = Written(h);
    return std::find(w.begin(), w.end(), reg) != w.end() || (h.opcode == 0x8B && h.modrm_reg == reg) ||
           (h.opcode == 0x8D && h.modrm_reg == reg) || (h.opcode >= 0x58 && h.opcode <= 0x5F && (h.opcode & 7) == reg) ||
           (h.opcode == 0x89 && h.modrm_mod == 3 && h.modrm_rm == reg);
}

std::uint32_t ImmOf(const hde32s& h) {
    return h.opcode == 0x83 ? static_cast<std::uint32_t>(static_cast<std::int8_t>(h.imm.imm8)) : h.imm.imm32;
}

struct KindCase {
    std::int32_t type = 0, number = 0;
    std::uint32_t mask = 0, kind = 0;
    std::uintptr_t jump = 0;
    bool operator<(const KindCase& o) const {
        return std::tie(type, number, mask, kind) < std::tie(o.type, o.number, o.mask, o.kind);
    }
};

// The switch ending in `jump` (jmp [index*4 + table]) when it is one on a
// value's kind with a case that loads the value's number as a double: the
// index is loaded from [value+type] and reaches the jump through moves, an
// `and` mask and the bounding compare only.
std::optional<KindCase> KindSwitch(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::vector<Insn>& before,
                                   const Insn& jump) {
    std::optional<std::uint32_t> last;
    std::uint32_t mask = ~0u;
    int index = jump.h.sib_index, value = -1;
    std::int32_t type = 0;
    std::size_t loadAt = 0;
    for (std::size_t k = before.size(); k-- > 0;) {
        const hde32s& h = before[k].h;
        const bool onIndex = (h.flags & F_MODRM) && h.modrm_mod == 3 && h.modrm_rm == index &&
                             (h.opcode == 0x83 || h.opcode == 0x81);
        // On eax the compiler takes the short forms: cmp eax, imm32 and and eax, imm32.
        if (!last && ((onIndex && h.modrm_reg == 7) || (index == kEax && h.opcode == 0x3D))) {
            last = h.opcode == 0x3D ? h.imm.imm32 : ImmOf(h);
            continue;
        }
        if ((onIndex && h.modrm_reg == 4) || (index == kEax && h.opcode == 0x25)) {
            mask &= h.opcode == 0x25 ? h.imm.imm32 : ImmOf(h);
            continue;
        }
        if (h.opcode == 0x8B && h.modrm_mod == 3 && h.modrm_reg == index) {
            index = h.modrm_rm;
            continue;
        }
        if (h.opcode == 0x89 && h.modrm_mod == 3 && h.modrm_rm == index) {
            index = h.modrm_reg;
            continue;
        }
        if (h.opcode == 0x8B && !h.p_66 && h.modrm_reg == index && h.modrm_mod != 3 && NoSib(h) &&
            !(h.modrm_mod == 0 && h.modrm_rm == kEbp)) {
            value = h.modrm_rm;
            type = h.modrm_mod == 0 ? 0 : Disp(h);
            loadAt = k;
            break;
        }
        if (Writes(h, index) || IsCall(h)) return std::nullopt;
    }
    if (!last || value < 0 || *last > 64 || (*last & ~mask) != 0) return std::nullopt;
    for (std::size_t k = loadAt + 1; k < before.size(); ++k)
        if (Writes(before[k].h, value) || IsCall(before[k].h)) return std::nullopt;
    std::optional<KindCase> found;
    const std::uintptr_t table = jump.h.disp.disp32;
    for (std::uint32_t kind = 0; kind <= *last; ++kind) {
        std::uint32_t target = 0;
        if (!module.InModule(table + 4 * kind) || !mem.Read(table + 4 * kind, &target, 4)) return std::nullopt;
        Insn c;
        if (!DecodeAt(mem, module, target, c)) return std::nullopt;
        const hde32s& h = c.h;
        if (h.opcode != 0xDD || h.modrm_reg != 0 || h.modrm_mod == 3 || !NoSib(h) || h.modrm_rm != value ||
            (h.modrm_mod == 0 && h.modrm_rm == kEbp))
            continue;
        if (found) return std::nullopt;
        found = KindCase{type, h.modrm_mod == 0 ? 0 : Disp(h), mask, kind, jump.at};
    }
    return found;
}

// The step by which a caller of a function moves the pointer it pushes last,
// in a loop that hands the function one value of an array at a time: the
// register is pushed, the function called, the step added to or taken from
// the register, and a conditional jump goes back to before the call.
std::optional<std::int32_t> LoopStep(const CodeBytes& c, std::size_t call) {
    const std::vector<Insn> before = EndingAt(c, call, 32);
    int pushed = -1;
    for (std::size_t k = before.size(); k-- > 0 && k + 8 >= before.size();) {
        const hde32s& h = before[k].h;
        if (h.opcode >= 0x50 && h.opcode <= 0x57) {
            pushed = h.opcode & 7;
            break;
        }
        if (h.opcode == 0x68 || h.opcode == 0x6A || (h.opcode == 0xFF && h.modrm_reg == 6) || IsCall(h)) return std::nullopt;
    }
    // A register the call leaves as it was, so the loop's pointer survives it.
    if (pushed < 0 || pushed == kEax || pushed == kEcx || pushed == kEdx || pushed == kEsp) return std::nullopt;
    std::optional<std::int32_t> step;
    std::size_t i = call + 5;
    for (int n = 0; n < 32 && i + 16 <= c.bytes.size(); ++n) {
        Insn ins;
        ins.at = c.begin + i;
        if (!hde32_disasm(c.bytes.data() + i, &ins.h) || (ins.h.flags & F_ERROR)) return std::nullopt;
        i += ins.h.len;
        const hde32s& h = ins.h;
        if (!step && h.opcode == 0x83 && h.modrm_mod == 3 && h.modrm_rm == pushed && (h.modrm_reg == 0 || h.modrm_reg == 5)) {
            step = std::abs(static_cast<std::int32_t>(static_cast<std::int8_t>(h.imm.imm8)));
            continue;
        }
        if (!step && Writes(h, pushed)) return std::nullopt;
        if (step && IsConditional(h) && RelTarget(ins) <= c.begin + call) return step;
        if (h.opcode == 0xC2 || h.opcode == 0xC3 || h.opcode == 0xE9 || h.opcode == 0xEB) return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace

GfxValueResult FindGfxValue(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    GfxValueResult result;
    const std::vector<CodeBytes> code = ReadCode(mem, module);
    // Each layout read, with every switch it was read off: Scaleform may
    // keep the same switch in more than one function.
    std::map<KindCase, std::vector<std::uintptr_t>> cases;
    constexpr std::size_t kWindow = 8;
    for (const CodeBytes& c : code) {
        std::vector<Insn> window;
        for (std::size_t i = 0; i + 16 <= c.bytes.size();) {
            Insn ins;
            ins.at = c.begin + i;
            if (!hde32_disasm(c.bytes.data() + i, &ins.h) || (ins.h.flags & F_ERROR)) {
                window.clear();
                ++i;
                continue;
            }
            i += ins.h.len;
            const hde32s& h = ins.h;
            if (h.opcode == 0xFF && h.modrm_reg == 4 && h.modrm_mod == 0 && h.modrm_rm == 4 && (h.flags & F_SIB) &&
                h.sib_base == kEbp && h.sib_scale == 2 && h.sib_index != kEsp)
                if (const std::optional<KindCase> k = KindSwitch(mem, module, window, ins)) cases[*k].push_back(k->jump);
            window.push_back(ins);
            if (window.size() > kWindow) window.erase(window.begin());
        }
    }
    if (cases.size() != 1) {
        result.why = std::to_string(cases.size()) +
                     " kinds of switch on a Scaleform value's kind load its number as a double, where one was looked for";
        return result;
    }
    const KindCase k = cases.begin()->first;
    if (k.type < 0 || k.number < 0 || (k.number < k.type + 4 && k.type < k.number + 8)) {
        result.why = "a Scaleform value's kind at " + HexOffset(static_cast<std::uint32_t>(k.type)) + " and its number at " +
                     HexOffset(static_cast<std::uint32_t>(k.number)) + " overlap";
        return result;
    }
    std::set<std::uintptr_t> fns;
    for (const std::uintptr_t jump : cases.begin()->second) {
        const std::optional<std::uintptr_t> fn = FunctionHolding(mem, module, jump);
        if (!fn) {
            result.why = "the switch on a Scaleform value's kind at " + Hex(jump, module.base) + " lies in no function found";
            return result;
        }
        fns.insert(*fn);
    }
    std::set<std::int32_t> steps;
    for (const CodeBytes& c : code)
        for (std::size_t i = 0; i + 5 <= c.bytes.size(); ++i) {
            if (c.bytes[i] != 0xE8) continue;
            const auto rel = static_cast<std::int32_t>(Dword(c.bytes, i + 1));
            if (!fns.count(c.begin + i + 5 + static_cast<std::uintptr_t>(rel))) continue;
            if (const std::optional<std::int32_t> step = LoopStep(c, i)) steps.insert(*step);
        }
    if (steps.size() != 1) {
        result.why = std::to_string(steps.size()) +
                     " steps through an array of Scaleform values are taken by the callers of the switch at " +
                     Hex(k.jump, module.base) + ", where one was looked for";
        return result;
    }
    const std::int32_t size = *steps.begin();
    if (size < k.type + 4 || size < k.number + 8 || size > kMaxGfxValueBytes) {
        result.why = "a Scaleform value of " + std::to_string(size) + " bytes cannot hold its kind at " +
                     HexOffset(static_cast<std::uint32_t>(k.type)) + " and its number at " +
                     HexOffset(static_cast<std::uint32_t>(k.number)) + ", or is longer than " +
                     std::to_string(kMaxGfxValueBytes);
        return result;
    }
    result.found = GfxValue{k.type, k.number, size, k.mask, k.kind, k.jump};
    return result;
}

CanvasDeprojectResult FindCanvasDeproject(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap&,
                                          std::int32_t sceneViewOffset) {
    CanvasDeprojectResult result;
    const std::map<std::string, Native> natives = FindNatives(mem, module, {"UCanvasexecDeProject"});
    const auto native = natives.find("UCanvasexecDeProject");
    if (native == natives.end()) {
        result.why = "the build registers no UCanvasexecDeProject native";
        return result;
    }
    if (native->second.fns.size() != 1) {
        result.retry = native->second.fns.empty() && native->second.unfilled;
        result.why = result.retry ? "the native table naming " + native->second.spelled + " is not filled in yet"
                                  : std::to_string(native->second.fns.size()) + " functions are registered as " +
                                        native->second.spelled;
        return result;
    }
    const std::uintptr_t exec = *native->second.fns.begin();
    const std::vector<Insn> body = Straight(mem, module, exec, 400);
    if (body.empty()) {
        result.why = "UCanvas::execDeProject at " + Hex(exec, module.base) + " does not decode";
        return result;
    }
    // Which registers hold the canvas (`this`, ecx at entry), and whether ecx
    // holds the canvas's SceneView.
    std::array<bool, 8> canvas{};
    canvas[kEcx] = true;
    bool viewInEcx = false;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> calls;  // {callee, return address}
    for (const Insn& i : body) {
        const hde32s& h = i.h;
        const int R = h.modrm_reg, M = h.modrm_rm;
        const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
        if (IsCall(h)) {
            if (h.opcode == 0xE8 && viewInEcx) calls.emplace_back(RelTarget(i), i.at + h.len);
            for (const int r : {kEax, kEcx, kEdx}) canvas[r] = false;
            viewInEcx = false;
            continue;
        }
        if ((h.opcode == 0x8B || h.opcode == 0x89) && reg3) {
            const int to = h.opcode == 0x8B ? R : M, from = h.opcode == 0x8B ? M : R;
            canvas[to] = canvas[from];
            if (to == kEcx) viewInEcx = false;
            continue;
        }
        if (h.opcode == 0x8B && R == kEcx) {
            const auto bd = BaseDisp(h);
            viewInEcx = bd && canvas[bd->first] && bd->second == sceneViewOffset;
            canvas[kEcx] = false;
            continue;
        }
        std::vector<int> written = Written(h);
        if (h.opcode == 0x8B || h.opcode == 0x8D) written.push_back(R);
        if (h.opcode == 0xC7 && reg3) written.push_back(M);
        if (h.opcode >= 0x58 && h.opcode <= 0x5F) written.push_back(h.opcode & 7);
        for (const int r : written) {
            canvas[r] = false;
            if (r == kEcx) viewInEcx = false;
        }
    }
    if (calls.size() != 1) {
        char offset[16];
        std::snprintf(offset, sizeof offset, "%x", static_cast<unsigned>(sceneViewOffset));
        result.why = "UCanvas::execDeProject at " + Hex(exec, module.base) + " makes " + std::to_string(calls.size()) +
                     " direct calls with the canvas's SceneView (+0x" + offset + ") in ecx, not one";
        return result;
    }
    result.found = CanvasDeproject{calls[0].first, calls[0].second};
    return result;
}

ScriptNativeResult FindScriptNative(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap&,
                                    const std::string& name) {
    ScriptNativeResult result;
    const std::map<std::string, Native> natives = FindNatives(mem, module, {name});
    const auto native = natives.find(name);
    if (native == natives.end()) {
        result.why = "the build registers no " + name + " native";
        return result;
    }
    if (native->second.fns.size() != 1) {
        result.retry = native->second.fns.empty() && native->second.unfilled;
        result.why = result.retry ? "the native table naming " + native->second.spelled + " is not filled in yet"
                                  : std::to_string(native->second.fns.size()) + " functions are registered as " +
                                        native->second.spelled;
        return result;
    }
    const std::uintptr_t exec = *native->second.fns.begin();
    // The displacement each register was last loaded from, [base + disp].
    std::array<std::optional<std::int32_t>, 8> loaded{};
    for (const Insn& i : Straight(mem, module, exec, 40)) {
        const hde32s& h = i.h;
        const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
        if (h.opcode == 0x0F && h.opcode2 == 0xB6 && !reg3 && h.modrm_mod == 0) {
            const auto bd = BaseDisp(h);
            if (bd && loaded[bd->first]) {
                result.found = ScriptNative{exec, *loaded[bd->first]};
                return result;
            }
        }
        if (IsCall(h)) break;
        if (h.opcode == 0x8B && !reg3) {
            const auto bd = BaseDisp(h);
            if (bd && bd->first != kEsp) loaded[h.modrm_reg] = bd->second;
            else loaded[h.modrm_reg].reset();
            continue;
        }
        std::vector<int> written = Written(h);
        if (h.opcode == 0x8B || h.opcode == 0x8D) written.push_back(h.modrm_reg);
        if (h.opcode >= 0x58 && h.opcode <= 0x5F) written.push_back(h.opcode & 7);
        for (const int r : written) loaded[r].reset();
    }
    result.why = name + " at " + Hex(exec, module.base) + " reads no bytecode byte through a pointer it loaded";
    return result;
}

}  // namespace uht::ue3
