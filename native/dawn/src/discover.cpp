// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

#include <cameraunlock/memory/x86_decode.h>

namespace uht::dawn::found {
namespace {

using cameraunlock::memory::DecodeX64;
using cameraunlock::memory::Insn;

constexpr int kRcx = 1;
// rbx, rbp, rsi, rdi, r12-r15: what a call leaves as it found it.
constexpr bool kCalleeSaved[16] = {false, false, false, true, false, true, true, true, false, false, false, false, true, true, true, true};
// How far into a slot's code the camera rows are looked for.
constexpr int kMaxInsns = 80;
// How many slots of the node's vtable are looked at.
constexpr int kMaxSlots = 32;
// How far into their functions the shorter searches read: the projection's
// copy, a stance's chain to its character, a state's bit and the code after
// it names the crosshair's clip.
constexpr int kMaxProjectionInsns = 24, kMaxChainInsns = 24, kMaxStateBitInsns = 40, kMaxContainerInsns = 160;
// The largest a member offset read off the code may be: of the node and the
// reticle, and of the further objects the chains and the movie reach.
constexpr std::int64_t kMaxMember = 0x1000, kMaxFarMember = 0x10000;

std::uint32_t U32(const Image& img, std::uint64_t rva) {
    std::uint32_t v;
    std::memcpy(&v, img.base + rva, 4);
    return v;
}

std::uint64_t U64(const Image& img, std::uint64_t rva) {
    std::uint64_t v;
    std::memcpy(&v, img.base + rva, 8);
    return v;
}

std::vector<std::uint64_t> FindAll(const Image& img, const void* needle, std::size_t n, std::size_t align) {
    std::vector<std::uint64_t> out;
    const auto* first = static_cast<const std::uint8_t*>(needle);
    const std::uint8_t* p = img.base;
    const std::uint8_t* end = img.base + img.size;
    while (p + n <= end) {
        const void* hit = std::memchr(p, first[0], static_cast<std::size_t>(end - p) - n + 1);
        if (!hit) break;
        const auto* h = static_cast<const std::uint8_t*>(hit);
        const auto rva = static_cast<std::uint64_t>(h - img.base);
        if (rva % align == 0 && std::memcmp(h, needle, n) == 0) out.push_back(rva);
        p = h + 1;
    }
    return out;
}

// A call, direct or through a register or memory (FF /2).
bool IsCall(const Insn& in) { return in.map == 0 && (in.opcode == 0xE8 || (in.opcode == 0xFF && in.has_modrm && in.reg == 2)); }

// The end of straight-line code: a return, a jump, or int3 padding.
bool EndsCode(const Insn& in) {
    return in.map == 0 && (in.opcode == 0xC3 || in.opcode == 0xC2 || in.opcode == 0xCC || in.opcode == 0xE9 || in.opcode == 0xEB ||
                           (in.opcode == 0xFF && in.has_modrm && (in.reg == 4 || in.reg == 5)));
}

bool IsMovupsLoad(const Insn& in) { return in.map == 1 && in.opcode2 == 0x10 && in.rep == 0 && !in.opsize16 && in.HasMemory(); }

// Whether the instruction writes general register `reg` (only the shapes
// that matter here: a mov, lea, pop or arithmetic into it; anything with it as
// the ModRM reg operand of a one-byte opcode that loads into it).
bool WritesGpr(const Insn& in, int reg) {
    if (in.map == 0 && in.has_modrm) {
        const std::uint8_t op = in.opcode;
        // op r, r/m forms (reg is the destination): 03 0B 13 1B 23 2B 33 8B 8D
        const bool regDest = op == 0x03 || op == 0x0B || op == 0x13 || op == 0x1B || op == 0x23 || op == 0x2B || op == 0x33 || op == 0x8B ||
                             op == 0x8D || op == 0x63 || op == 0x69 || op == 0x6B || op == 0x87;
        if (regDest && in.reg == reg) return true;
        // op r/m, r and r/m, imm forms with a register r/m
        if (in.mod == 3 && in.rm == reg && (op == 0x01 || op == 0x09 || op == 0x21 || op == 0x29 || op == 0x31 || op == 0x89 || op == 0x81 ||
                                            op == 0x83 || op == 0xC7 || op == 0xC1 || op == 0xD1 || op == 0xD3 || op == 0xF7 || op == 0xFF || op == 0x87))
            return true;
    }
    if (in.map == 0 && !in.has_modrm && in.opcode >= 0xB8 && in.opcode <= 0xBF && ((in.opcode - 0xB8) | (in.rex_b ? 8 : 0)) == reg) return true;
    if (in.map == 0 && !in.has_modrm && in.opcode >= 0x58 && in.opcode <= 0x5F && ((in.opcode - 0x58) | (in.rex_b ? 8 : 0)) == reg) return true;
    if (in.map == 1 && in.has_modrm && in.reg == reg && (in.opcode2 == 0xB6 || in.opcode2 == 0xB7 || in.opcode2 == 0xBE || in.opcode2 == 0xBF || in.opcode2 == 0xAF ||
                                                          (in.opcode2 >= 0x40 && in.opcode2 <= 0x4F)))
        return true;
    return false;
}

// `self[r]` while general register r holds `this`, followed across `in`: a
// mov r64, r64 copies it, a call keeps it only in the registers a call
// leaves, and anything else that writes a register drops it there.
void FollowThis(bool (&self)[16], const Insn& in) {
    if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.mod == 3) {
        self[in.reg] = self[in.rm];
        return;
    }
    if (in.map == 0 && in.opcode == 0x89 && in.rex_w && in.mod == 3) {
        self[in.rm] = self[in.reg];
        return;
    }
    if (IsCall(in)) {
        for (int r = 0; r < 16; ++r)
            if (!kCalleeSaved[r]) self[r] = false;
        return;
    }
    for (int r = 0; r < 16; ++r)
        if (self[r] && WritesGpr(in, r)) self[r] = false;
}

// The offset of the three rows the slot's code reads from `this` first, or
// nothing when its first reads of `this` are not three movups 0x10 apart.
std::optional<std::int32_t> CameraRows(const Image& img, std::uint32_t fn) {
    bool self[16] = {};
    self[kRcx] = true;
    std::vector<std::int64_t> rows;
    std::uint32_t at = fn;
    for (int n = 0; n < kMaxInsns && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in)) return std::nullopt;
        at += in.len;
        if (in.HasMemory() && in.base >= 0 && in.base < 16 && self[in.base] && in.index == Insn::kNone) {
            if (!IsMovupsLoad(in)) return std::nullopt;
            rows.push_back(in.disp);
            if (rows.size() == 3) {
                if (rows[1] != rows[0] + 0x10 || rows[2] != rows[0] + 0x20 || rows[0] <= 0 || rows[0] > kMaxMember) return std::nullopt;
                return static_cast<std::int32_t>(rows[0]);
            }
            continue;
        }
        if (EndsCode(in)) return std::nullopt;
        FollowThis(self, in);
    }
    return std::nullopt;
}

// The offset of the projection the render call's first call copies out of
// `this`: four movaps loads 0x10 apart through rcx, the first loads of it.
std::optional<std::int32_t> ProjectionRows(const Image& img, std::uint32_t render) {
    std::uint32_t at = render, callee = 0;
    for (int n = 0; n < kMaxInsns && img.Has(at, 1) && callee == 0; ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in)) return std::nullopt;
        at += in.len;
        if (in.map == 0 && in.opcode == 0xE8 && in.relative) callee = in.target;
        else if (EndsCode(in)) return std::nullopt;
    }
    if (callee == 0) return std::nullopt;
    std::vector<std::int64_t> rows;
    at = callee;
    for (int n = 0; n < kMaxProjectionInsns && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in)) return std::nullopt;
        at += in.len;
        if (EndsCode(in) || IsCall(in)) return std::nullopt;
        if (!in.IsMem(kRcx)) continue;
        if (!(in.map == 1 && in.opcode2 == 0x28 && in.rep == 0 && !in.opsize16)) return std::nullopt;
        rows.push_back(in.disp);
        if (rows.size() == 4) {
            for (int i = 1; i < 4; ++i)
                if (rows[i] != rows[0] + 0x10 * i) return std::nullopt;
            if (rows[0] <= 0 || rows[0] > kMaxMember) return std::nullopt;
            return static_cast<std::int32_t>(rows[0]);
        }
    }
    return std::nullopt;
}

// The bit a state's enter call sets: `mov r, [rcx+ctx]`, `lea rax, [r+array]`,
// the inline test of one bit of a dword, `test dword [rax+inlineAt], bit`,
// `mov rax, [rax]`, then `or byte ptr [rax+k], m` (or `and` with the mask's
// complement for the exit call, `set` false).
struct EnterShape {
    std::int64_t context = 0, array = 0, inlineAt = 0;
    std::uint32_t inlineBit = 0;
    StateBit bit;
};

bool OneBit(std::uint32_t m) { return m != 0 && (m & (m - 1)) == 0; }

std::optional<EnterShape> StateBitCall(const Image& img, std::uint32_t fn, bool set) {
    bool self[16] = {};
    self[kRcx] = true;
    int ctxReg = Insn::kNone, arrReg = Insn::kNone;
    bool tested = false, loaded = false;
    EnterShape out;
    std::uint32_t at = fn;
    for (int n = 0; n < kMaxStateBitInsns && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in)) return std::nullopt;
        at += in.len;
        if (EndsCode(in)) return std::nullopt;
        if (ctxReg == Insn::kNone) {
            // Before the context is read the call may hand `this` about and
            // call out; only what a call keeps stays `this`.
            if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
                self[in.base] && in.disp > 0) {
                ctxReg = in.reg;
                out.context = in.disp;
                continue;
            }
            FollowThis(self, in);
            continue;
        }
        if (IsCall(in)) return std::nullopt;
        if (arrReg == Insn::kNone) {
            if (in.map == 0 && in.opcode == 0x8D && in.rex_w && in.IsMem(ctxReg) && in.disp > 0) {
                arrReg = in.reg;
                out.array = in.disp;
            }
            continue;
        }
        if (!tested) {
            if (in.map == 0 && in.opcode == 0xF7 && in.reg == 0 && !in.rex_w && !in.opsize16 && in.IsMem(arrReg) && in.disp > 0 &&
                in.disp < kMaxMember && in.has_imm && OneBit(static_cast<std::uint32_t>(in.imm))) {
                tested = true;
                out.inlineAt = in.disp;
                out.inlineBit = static_cast<std::uint32_t>(in.imm);
            }
            continue;
        }
        if (!loaded) {
            if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.IsMem(arrReg) && in.disp == 0 && in.reg == arrReg) loaded = true;
            continue;
        }
        // 80 /1 ib is or, 80 /4 ib is and.
        if (in.map == 0 && in.opcode == 0x80 && in.IsMem(arrReg) && in.disp >= 0 && in.disp < 64 && in.has_imm) {
            const auto imm = static_cast<std::uint8_t>(in.imm);
            const auto cleared = static_cast<std::uint8_t>(~imm & 0xFF);
            if (set && in.reg == 1 && OneBit(imm)) {
                out.bit = {static_cast<int>(in.disp), imm};
                return out;
            }
            if (!set && in.reg == 4 && OneBit(cleared)) {
                out.bit = {static_cast<int>(in.disp), cleared};
                return out;
            }
        }
        return std::nullopt;
    }
    return std::nullopt;
}

// The bit ZGameState_<name> sets on entry and clears on exit, from the one
// slot of its vtable that sets a bit and the one that clears the same bit.
std::optional<EnterShape> StateBitOf(const Image& img, const char* name, std::string& why) {
    const std::optional<std::uint32_t> vt = FindVtable(img, std::string(".?AVZGameState_") + name + "@@", why);
    if (!vt) return std::nullopt;
    std::vector<EnterShape> sets, clears;
    for (int slot = 0; slot < kMaxSlots; ++slot) {
        const std::uint32_t fn = SlotTarget(img, *vt, slot);
        if (fn == 0) break;
        if (const auto s = StateBitCall(img, fn, true)) sets.push_back(*s);
        if (const auto c = StateBitCall(img, fn, false)) clears.push_back(*c);
    }
    if (sets.size() != 1 || clears.size() != 1) {
        why = std::string("ZGameState_") + name + "'s vtable has " + std::to_string(sets.size()) + " calls that set a state bit and " +
              std::to_string(clears.size()) + " that clear one, where one of each was expected";
        return std::nullopt;
    }
    const EnterShape& s = sets[0];
    const EnterShape& c = clears[0];
    if (s.context != c.context || s.array != c.array || s.inlineAt != c.inlineAt || s.inlineBit != c.inlineBit || s.bit.byte != c.bit.byte ||
        s.bit.mask != c.bit.mask) {
        why = std::string("ZGameState_") + name + " sets one state bit and clears another";
        return std::nullopt;
    }
    return s;
}

std::optional<States> FindStates(const Image& img, std::string& why) {
    const std::optional<std::uint32_t> vt = FindVtable(img, ".?AVZGameStateContext@@", why);
    if (!vt) return std::nullopt;
    States st;
    st.contextVtable = *vt;
    if (!FindStateContext(img, st, why)) return std::nullopt;
    const char* names[] = {"Play", "PlayerCam", "Pause", "PlayerState_Dead", "Loading"};
    StateBit* bits[] = {&st.play, &st.playerCam, &st.pause, &st.dead, &st.loading};
    std::optional<EnterShape> first;
    for (int i = 0; i < 5; ++i) {
        const std::optional<EnterShape> s = StateBitOf(img, names[i], why);
        if (!s) return std::nullopt;
        if (first && (s->context != first->context || s->array != first->array || s->inlineAt != first->inlineAt || s->inlineBit != first->inlineBit)) {
            why = std::string("ZGameState_") + names[i] + " keeps its bit somewhere other than the other states";
            return std::nullopt;
        }
        if (!first) first = s;
        *bits[i] = s->bit;
    }
    st.array = static_cast<std::int32_t>(first->array);
    st.inlineAt = static_cast<std::int32_t>(first->inlineAt);
    st.inlineBit = first->inlineBit;
    return st;
}

bool IsBareRet(const Image& img, std::uint32_t fn) {
    if (!img.Has(fn, 3)) return false;
    const std::uint8_t* b = img.base + fn;
    return b[0] == 0xC3 || (b[0] == 0xC2 && b[1] == 0 && b[2] == 0);
}

// The target of the first direct call in `fn`, or 0.
std::uint32_t FirstCall(const Image& img, std::uint32_t fn) {
    std::uint32_t at = fn;
    for (int n = 0; n < kMaxInsns && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in)) return 0;
        at += in.len;
        if (in.map == 0 && in.opcode == 0xE8 && in.relative) return in.target;
    }
    return 0;
}

// The RVA of the one NUL-bounded string `text` in the image, or 0.
std::uint32_t OneString(const Image& img, const char* text, std::string& why) {
    std::string needle(1, '\0');
    needle += text;
    needle += '\0';
    const std::vector<std::uint64_t> hits = FindAll(img, needle.data(), needle.size(), 1);
    if (hits.size() != 1) {
        why = std::to_string(hits.size()) + " copies of the string \"" + text + "\" in the image, where one was expected";
        return 0;
    }
    return static_cast<std::uint32_t>(hits[0] + 1);
}

// Every `lea r64, [rip+x]` in the image that takes the address `target`.
std::vector<std::uint32_t> LeasOf(const Image& img, std::uint32_t target) {
    std::vector<std::uint32_t> out;
    for (std::uint64_t at = 0; at + 7 <= img.size; ++at) {
        const std::uint8_t* b = img.base + at;
        if ((b[0] != 0x48 && b[0] != 0x4C) || b[1] != 0x8D || (b[2] & 0xC7) != 0x05) continue;
        std::int32_t disp;
        std::memcpy(&disp, b + 3, 4);
        if (static_cast<std::int64_t>(at) + 7 + disp == static_cast<std::int64_t>(target)) out.push_back(static_cast<std::uint32_t>(at));
    }
    return out;
}

// How many slots of ZUIElement's vtable are looked at for the update.
constexpr int kMaxElementSlots = 64;

// The update: the slot ZUIElement leaves as a bare ret whose reticle code
// calls that ret first, as an override calls its base.
std::optional<int> ReticleUpdate(const Image& img, std::uint32_t reticle, std::uint32_t element, std::string& why) {
    std::vector<int> hits;
    for (int slot = 0; slot < kMaxElementSlots; ++slot) {
        const std::uint32_t base = SlotTarget(img, element, slot), own = SlotTarget(img, reticle, slot);
        if (base == 0 || own == 0) break;
        if (own != base && IsBareRet(img, base) && FirstCall(img, own) == base) hits.push_back(slot);
    }
    if (hits.size() == 1) return hits[0];
    why = std::to_string(hits.size()) +
          " slots of ZUIElement_Reticle's vtable call ZUIElement's empty entry for the slot first, where the one update was expected";
    return std::nullopt;
}

// The member the code naming "reticleContainer_mc" keeps the clip in: from
// that lea on, `this` (rcx there) is followed through register copies, and
// the first two stores through it, 8 apart, are the shared pointer's halves.
std::optional<std::int32_t> ContainerMember(const Image& img, std::string& why) {
    const std::uint32_t name = OneString(img, "reticleContainer_mc", why);
    if (name == 0) return std::nullopt;
    const std::vector<std::uint32_t> refs = LeasOf(img, name);
    if (refs.size() != 1) {
        why = std::to_string(refs.size()) + " places in the code take the address of \"reticleContainer_mc\", where one was expected";
        return std::nullopt;
    }
    bool self[16] = {};
    self[kRcx] = true;
    std::vector<std::int64_t> stores;
    std::uint32_t at = refs[0];
    for (int n = 0; n < kMaxContainerInsns && img.Has(at, 1) && stores.size() < 2; ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in)) break;
        at += in.len;
        if (in.map == 0 && in.opcode == 0x89 && in.rex_w && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
            self[in.base]) {
            stores.push_back(in.disp);
            continue;
        }
        FollowThis(self, in);
    }
    if (stores.size() == 2 && (stores[0] - stores[1] == 8 || stores[1] - stores[0] == 8)) {
        const std::int64_t lo = stores[0] < stores[1] ? stores[0] : stores[1];
        if (lo > 0 && lo < kMaxMember) return static_cast<std::int32_t>(lo);
    }
    why = "the code naming \"reticleContainer_mc\" does not store a shared pointer into the reticle";
    return std::nullopt;
}

// One ZDisplayObject accessor's call of GetDisplayInfo or SetDisplayInfo:
// `mov rcx, [this+value]`, `mov rdx, [rcx+data]`, `mov rcx, [rcx+interface]`,
// `lea r8, [rsp+info]`, the fields-set word stored at [rsp+flags], then the
// call. A getter reads the info back right after the call (the info ends
// with the fields-set word and a byte after it; a setter's next load is the
// frame's saved registers above it).
struct InfoCall {
    std::uint32_t target = 0;
    std::int64_t value = 0, data = 0, iface = 0, flags = 0;
    bool getter = false;
};

constexpr int kRdx = 2, kRsp = 4, kRbp = 5, kR8 = 8;

std::optional<InfoCall> InfoCallOf(const Image& img, std::uint32_t fn) {
    bool self[16] = {};
    self[kRcx] = true;
    int valueReg = Insn::kNone;
    std::optional<std::int64_t> value, data, iface, info, flags;
    std::uint32_t at = fn;
    for (int n = 0; n < kMaxInsns && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in)) return std::nullopt;
        at += in.len;
        if (IsCall(in)) {
            if (!in.relative || !(value && data && iface && info && flags) || *flags <= *info) {
                for (int r = 0; r < 16; ++r)
                    if (!kCalleeSaved[r]) self[r] = false;
                valueReg = Insn::kNone;
                value = data = iface = std::nullopt;
                continue;
            }
            InfoCall c{in.target, *value, *data, *iface, *flags - *info, false};
            Insn next;
            if (DecodeX64(img.base + at, img.size - at, at, next) && next.IsMem(kRsp) && next.disp >= *info && next.disp < *flags + 4)
                c.getter = (next.map == 0 && next.opcode == 0x8B) ||
                           (next.map == 1 && (next.opcode2 == 0x10 || next.opcode2 == 0x28 || next.opcode2 == 0xB6 || next.opcode2 == 0xB7));
            return c;
        }
        if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16) {
            if (self[in.base] && valueReg == Insn::kNone) {
                valueReg = in.reg;
                value = in.disp;
                self[in.reg] = false;
                continue;
            }
            if (in.base == valueReg) {
                if (in.reg == kRdx) data = in.disp;
                else if (in.reg == kRcx) iface = in.disp;
                if (in.reg == valueReg) valueReg = Insn::kNone;
                continue;
            }
        }
        if (in.map == 0 && in.opcode == 0x8D && in.rex_w && in.reg == kR8 && in.IsMem(kRsp)) {
            info = in.disp;
            continue;
        }
        if (in.map == 0 && in.opcode == 0x89 && in.opsize16 && in.IsMem(kRsp)) {
            flags = in.disp;
            continue;
        }
        FollowThis(self, in);
    }
    return std::nullopt;
}

// The function an exception directory entry's code belongs to: the entry's
// own start, or, for a chunk whose unwind info is chained (UNW_FLAG_CHAININFO)
// or indirect, the start its chain leads back to. 0 when the chain cannot be
// read.
std::uint32_t ChainRoot(const Image& img, std::uint32_t begin, std::uint32_t unwind) {
    constexpr std::uint8_t kChainInfo = 4;
    constexpr int kMaxChain = 8;
    for (int hop = 0; hop < kMaxChain; ++hop) {
        if (unwind & 1) {
            if (!img.Has(unwind & ~1u, 12)) return 0;
            begin = U32(img, unwind & ~1u);
            unwind = U32(img, (unwind & ~1u) + 8);
            continue;
        }
        if (unwind == 0 || !img.Has(unwind, 4)) return 0;
        if (!((img.base[unwind] >> 3) & kChainInfo)) return begin;
        const std::uint64_t parent = unwind + 4 + ((img.base[unwind + 2] + 1u) & ~1u) * 2;
        if (!img.Has(parent, 12)) return 0;
        begin = U32(img, parent);
        unwind = U32(img, parent + 8);
    }
    return 0;
}

// The code of the function that starts at `start`: its own exception
// directory entry and every chunk whose unwind info chains back to it, in
// address order. Empty when no entry starts there.
std::vector<std::pair<std::uint32_t, std::uint32_t>> FunctionChunks(const Image& img, std::uint32_t start) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> chunks;
    if (!img.Has(0x3C, 4)) return chunks;
    const std::uint64_t dir = U32(img, 0x3C) + 0x18 + 0x70 + 3 * 8;
    if (!img.Has(dir, 8)) return chunks;
    const std::uint32_t table = U32(img, dir), size = U32(img, dir + 4);
    if (!img.Has(table, size)) return chunks;
    bool own = false;
    for (std::uint64_t e = table; e + 12 <= std::uint64_t{table} + size; e += 12) {
        const std::uint32_t begin = U32(img, e), end = U32(img, e + 4);
        if (ChainRoot(img, begin, U32(img, e + 8)) != start || end <= begin) continue;
        own = own || begin == start;
        chunks.emplace_back(begin, end);
    }
    if (!own) chunks.clear();
    std::sort(chunks.begin(), chunks.end());
    return chunks;
}

// A write to the low byte of general register `reg` that WritesGpr does not
// cover: mov, setcc, the byte arithmetic and shifts (not cmp or test), mov
// r8, imm8.
bool WritesByte(const Insn& in, int reg) {
    if (in.map == 0 && in.has_modrm) {
        const std::uint8_t op = in.opcode;
        if (in.reg == reg && (op == 0x02 || op == 0x0A || op == 0x22 || op == 0x2A || op == 0x32 || op == 0x8A)) return true;
        if (in.mod == 3 && in.rm == reg &&
            (op == 0x00 || op == 0x08 || op == 0x20 || op == 0x28 || op == 0x30 || (op == 0x80 && in.reg != 7) || op == 0x88 || op == 0xC0 ||
             op == 0xC6 || op == 0xD0 || op == 0xD2 || (op == 0xF6 && in.reg >= 2) || op == 0xFE))
            return true;
    }
    if (in.map == 0 && !in.has_modrm && in.opcode >= 0xB0 && in.opcode <= 0xB7 && ((in.opcode - 0xB0) | (in.rex_b ? 8 : 0)) == reg) return true;
    return in.map == 1 && in.has_modrm && in.mod == 3 && in.rm == reg && in.opcode2 >= 0x90 && in.opcode2 <= 0x9F;
}

// Scaleform's DisplayInfo as its SetDisplayInfo (`r.setInfo`, called as
// (interface, data, info)) reads it: for each low bit of the fields-set word,
// the double it loads when the bit is set,
//   movzx r, [info + flags]; shr r, bit; test r, 1; jcc; movsd x, [info + field]
// with no shift, or the word tested in memory, for bit 0. Scaleform's bits 0
// to 4 are the x, y, rotation, x scale and y scale.
bool ReadInfoFields(const Image& img, Reticle& r, std::string& why) {
    constexpr int kFields = 5;
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> chunks = FunctionChunks(img, r.setInfo);
    if (chunks.empty()) {
        why = "SetDisplayInfo has no exception directory entry of its own, so how far its code runs is not known";
        return false;
    }
    bool info[16] = {};
    info[kR8] = true;
    int bits[16];
    std::fill(std::begin(bits), std::end(bits), -1);
    std::optional<std::int64_t> field[kFields];
    int pending = -1, stage = 0;
    for (const auto& [chunkStart, chunkEnd] : chunks)
    for (std::uint32_t at = chunkStart; at < chunkEnd;) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in)) {
            why = "SetDisplayInfo's code could not be read to its end";
            return false;
        }
        at += in.len;
        const int was = stage;
        stage = 0;
        if (was == 2 && in.map == 1 && in.opcode2 == 0x10 && in.rep == 0xF2 && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 &&
            in.base < 16 && info[in.base] && pending < kFields) {
            if (field[pending] && *field[pending] != in.disp) {
                why = "SetDisplayInfo reads two places for one field of the info";
                return false;
            }
            field[pending] = in.disp;
        }
        if (was == 1 && ((in.map == 0 && in.opcode >= 0x70 && in.opcode <= 0x7F) || (in.map == 1 && in.opcode2 >= 0x80 && in.opcode2 <= 0x8F))) {
            stage = 2;
            continue;
        }
        const bool testsOne = in.map == 0 && in.has_imm && in.imm == 1;
        if (testsOne && in.opcode == 0xA8 && bits[0] >= 0) {
            pending = bits[0];
            stage = 1;
            continue;
        }
        if (testsOne && in.opcode == 0xF6 && in.reg == 0) {
            if (in.mod == 3 && (in.rex || in.rm < 4 || in.rm >= 8) && bits[in.rm] >= 0) {
                pending = bits[in.rm];
                stage = 1;
                continue;
            }
            if (in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && info[in.base] && in.disp == r.infoFlags) {
                pending = 0;
                stage = 1;
                continue;
            }
        }
        if (IsCall(in)) {
            for (int g = 0; g < 16; ++g)
                if (!kCalleeSaved[g]) {
                    info[g] = false;
                    bits[g] = -1;
                }
            continue;
        }
        if (in.map == 0 && (in.opcode == 0x8B || in.opcode == 0x89) && in.mod == 3) {
            const int to = in.opcode == 0x8B ? in.reg : in.rm, from = in.opcode == 0x8B ? in.rm : in.reg;
            info[to] = info[from] && in.rex_w;
            bits[to] = bits[from];
            continue;
        }
        if (in.map == 1 && (in.opcode2 == 0xB6 || in.opcode2 == 0xB7)) {
            info[in.reg] = false;
            if (in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && info[in.base] && in.disp == r.infoFlags) bits[in.reg] = 0;
            else bits[in.reg] = in.mod == 3 ? bits[in.rm] : -1;
            continue;
        }
        if (in.map == 0 && in.mod == 3 && in.has_modrm && in.reg == 5 && bits[in.rm] >= 0 &&
            (((in.opcode == 0xC0 || in.opcode == 0xC1) && in.has_imm) || in.opcode == 0xD0 || in.opcode == 0xD1)) {
            bits[in.rm] += in.opcode == 0xC0 || in.opcode == 0xC1 ? static_cast<int>(in.imm) : 1;
            continue;
        }
        for (int g = 0; g < 16; ++g)
            if (WritesGpr(in, g) || WritesByte(in, g)) {
                info[g] = false;
                bits[g] = -1;
            }
    }
    for (int k = 0; k < kFields; ++k) {
        if (!field[k] || *field[k] < 0 || *field[k] + 8 > kDisplayInfoBytes || (*field[k] < r.infoFlags + 2 && *field[k] + 8 > r.infoFlags)) {
            why = "SetDisplayInfo reads no field, or one past the backend's info or over the fields-set word, for bit " + std::to_string(k);
            return false;
        }
        for (int j = 0; j < k; ++j)
            if (*field[j] < *field[k] + 8 && *field[k] < *field[j] + 8) {
                why = "SetDisplayInfo reads the fields for bits " + std::to_string(j) + " and " + std::to_string(k) + " from overlapping places";
                return false;
            }
    }
    r.infoX = static_cast<std::int32_t>(*field[0]);
    r.infoY = static_cast<std::int32_t>(*field[1]);
    r.infoRotation = static_cast<std::int32_t>(*field[2]);
    r.infoXScale = static_cast<std::int32_t>(*field[3]);
    r.infoYScale = static_cast<std::int32_t>(*field[4]);
    return true;
}

std::optional<Reticle> FindReticle(const Image& img, std::string& why) {
    const std::optional<std::uint32_t> reticle = FindVtable(img, ".?AVZUIElement_Reticle@@", why);
    if (!reticle) return std::nullopt;
    const std::optional<std::uint32_t> element = FindVtable(img, ".?AVZUIElement@@", why);
    if (!element) return std::nullopt;
    const std::optional<int> update = ReticleUpdate(img, *reticle, *element, why);
    if (!update) return std::nullopt;
    const std::optional<std::int32_t> container = ContainerMember(img, why);
    if (!container) return std::nullopt;
    const std::optional<std::uint32_t> display = FindVtable(img, ".?AVZDisplayObject@flash@gfx@@", why);
    if (!display) return std::nullopt;
    std::vector<InfoCall> calls;
    for (int slot = 0; slot < kMaxSlots; ++slot) {
        const std::uint32_t fn = SlotTarget(img, *display, slot);
        if (fn == 0) break;
        if (const std::optional<InfoCall> c = InfoCallOf(img, fn)) calls.push_back(*c);
    }
    if (calls.empty()) {
        why = "no ZDisplayObject accessor reaches the clip's display info";
        return std::nullopt;
    }
    Reticle r;
    r.vtable = *reticle;
    r.update = *update;
    r.container = *container;
    for (const InfoCall& c : calls) {
        if (c.value != calls[0].value || c.data != calls[0].data || c.iface != calls[0].iface || c.flags != calls[0].flags) {
            why = "ZDisplayObject's accessors reach the clip's display info in more than one way";
            return std::nullopt;
        }
        std::uint32_t& fn = c.getter ? r.getInfo : r.setInfo;
        if (fn != 0 && fn != c.target) {
            why = std::string("ZDisplayObject's accessors call more than one ") + (c.getter ? "GetDisplayInfo" : "SetDisplayInfo");
            return std::nullopt;
        }
        fn = c.target;
    }
    if (calls[0].flags <= 0 || calls[0].flags + 2 > kDisplayInfoBytes) {
        why = "the clip's display info is larger than the backend allows for";
        return std::nullopt;
    }
    if (r.getInfo == 0 || r.setInfo == 0) {
        why = "ZDisplayObject's accessors do not both read and write the clip's display info";
        return std::nullopt;
    }
    r.value = static_cast<std::int32_t>(calls[0].value);
    r.valueData = static_cast<std::int32_t>(calls[0].data);
    r.valueInterface = static_cast<std::int32_t>(calls[0].iface);
    r.infoFlags = static_cast<std::int32_t>(calls[0].flags);
    r.infoKnown = ReadInfoFields(img, r, r.infoWhy);
    return r;
}

// The chain a state's code starts down to its character: the first load
// through `this` (`mov a, [this+context]`), the first through what that
// loaded (`mov b, [a+data]`) and the first through that (`mov c,
// [b+character]`), all before the code calls out.
struct Chain {
    std::int64_t context = 0, data = 0, character = 0;
    bool operator==(const Chain&) const = default;
};

std::optional<Chain> ChainOf(const Image& img, std::uint32_t fn, int maxInsns = kMaxChainInsns) {
    // level[r]: 1 when r holds `this`, 2 what [this+context] held, 3 what [+data] held.
    int level[16] = {};
    level[kRcx] = 1;
    // The offset loaded through each level so far, -1 before the first.
    std::int64_t seen[3] = {-1, -1, -1};
    std::uint32_t at = fn;
    for (int n = 0; n < maxInsns && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in) || IsCall(in)) return std::nullopt;
        at += in.len;
        if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
            level[in.base] != 0) {
            const int from = level[in.base];
            if (in.disp < 0 || in.disp >= kMaxFarMember) return std::nullopt;
            if (from == 3) return Chain{seen[1], seen[2], in.disp};
            // The same load again is a copy; another offset at the same
            // level leaves which one leads on unknown.
            if (seen[from] != -1 && seen[from] != in.disp) return std::nullopt;
            seen[from] = in.disp;
            level[in.reg] = from + 1;
            continue;
        }
        if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.mod == 3) {
            level[in.reg] = level[in.rm];
            continue;
        }
        if (in.map == 0 && in.opcode == 0x89 && in.rex_w && in.mod == 3) {
            level[in.rm] = level[in.reg];
            continue;
        }
        for (int r = 0; r < 16; ++r)
            if (level[r] != 0 && WritesGpr(in, r)) level[r] = 0;
    }
    return std::nullopt;
}

// The start of the function whose code holds `rva`, from the image's
// exception directory, following chained unwind info back to the function's
// own entry; 0 when no entry covers it.
std::uint32_t FunctionContaining(const Image& img, std::uint32_t rva) {
    if (!img.Has(0x3C, 4)) return 0;
    // PE32+: the data directories start 0x70 into the optional header, which
    // follows the 0x18 bytes of signature and file header; the exception
    // directory is the fourth.
    const std::uint64_t dir = U32(img, 0x3C) + 0x18 + 0x70 + 3 * 8;
    if (!img.Has(dir, 8)) return 0;
    const std::uint32_t table = U32(img, dir), size = U32(img, dir + 4);
    if (!img.Has(table, size)) return 0;
    constexpr std::uint8_t kChainInfo = 4;
    constexpr int kMaxChain = 8;
    for (int hop = 0; hop < kMaxChain; ++hop) {
        std::uint32_t begin = 0, unwind = 0;
        for (std::uint64_t e = table; e + 12 <= std::uint64_t{table} + size; e += 12) {
            if (U32(img, e) <= rva && rva < U32(img, e + 4)) {
                begin = U32(img, e);
                unwind = U32(img, e + 8);
                break;
            }
        }
        // An odd unwind RVA (RUNTIME_FUNCTION_INDIRECTION) names another
        // entry rather than unwind info.
        if (unwind & 1) {
            if (!img.Has(unwind & ~1u, 12)) return 0;
            rva = U32(img, unwind & ~1u);
            continue;
        }
        if (unwind == 0 || !img.Has(unwind, 4)) return 0;
        if (!((img.base[unwind] >> 3) & kChainInfo)) return begin;
        // The parent's entry follows the unwind codes, padded to an even count.
        const std::uint64_t parent = unwind + 4 + ((img.base[unwind + 2] + 1u) & ~1u) * 2;
        if (!img.Has(parent, 12)) return 0;
        rva = U32(img, parent);
    }
    return 0;
}

std::optional<Sights> FindSights(const Image& img, std::string& why) {
    Sights s;
    const std::optional<std::uint32_t> iron = FindVtable(img, ".?AV?$TCharacterState@VIronSight@Stance@Armed@@@@", why);
    if (!iron) return std::nullopt;
    const std::optional<std::uint32_t> going = FindVtable(img, ".?AV?$TCharacterState@VGoingToIronSight@Stance@Armed@@@@", why);
    if (!going) return std::nullopt;
    const std::optional<std::uint32_t> player = FindVtable(img, ".?AVZPlayerCharacter@@", why);
    if (!player) return std::nullopt;
    s.ironSight = *iron;
    s.goingToIronSight = *going;
    s.player = *player;
    std::optional<Chain> chain;
    for (const std::uint32_t vt : {*iron, *going}) {
        int found = 0;
        for (int slot = 0; slot < kMaxSlots; ++slot) {
            const std::uint32_t fn = SlotTarget(img, vt, slot);
            if (fn == 0) break;
            const std::optional<Chain> c = ChainOf(img, fn);
            if (!c) continue;
            if (chain && !(*c == *chain)) {
                why = "the sights' stance states reach their character in more than one way";
                return std::nullopt;
            }
            chain = c;
            s.slots.emplace_back(vt, slot);
            ++found;
        }
        if (found == 0) {
            why = std::string(vt == *iron ? "IronSight" : "GoingToIronSight") + "'s vtable has no slot that starts by reading the state's character";
            return std::nullopt;
        }
    }
    s.context = static_cast<std::int32_t>(chain->context);
    s.data = static_cast<std::int32_t>(chain->data);
    s.character = static_cast<std::int32_t>(chain->character);
    return s;
}

// How many slots of the collision manager's vtable are looked at.
constexpr int kMaxManagerSlots = 160;

// The layer mask: `mov ecx, edx` (either encoding), then `shl eax, cl` and a return within a few instructions.
bool IsLayerMask(const Image& img, std::uint32_t fn) {
    std::uint32_t at = fn;
    for (int n = 0; n < 6 && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in)) return false;
        at += in.len;
        if (n == 0) {
            const bool load = in.opcode == 0x8B && in.reg == kRcx && in.rm == kRdx;
            const bool store = in.opcode == 0x89 && in.reg == kRdx && in.rm == kRcx;
            if (!(in.map == 0 && in.mod == 3 && !in.rex_w && (load || store))) return false;
            continue;
        }
        if (in.map == 0 && in.opcode == 0xD3 && in.mod == 3 && in.reg == 4 && in.rm == 0 && !in.rex_w) {
            Insn next;
            return DecodeX64(img.base + at, img.size - at, at, next) && next.map == 0 && next.opcode == 0xC3;
        }
        if (EndsCode(in) || IsCall(in)) return false;
    }
    return false;
}

// Every `mov r64, [rip+x]` in the image that loads the qword at `target`.
std::vector<std::uint32_t> LoadsOf(const Image& img, std::uint32_t target) {
    std::vector<std::uint32_t> out;
    const std::uint8_t* p = img.base;
    const std::uint8_t* end = img.base + img.size;
    while (p + 7 <= end) {
        const void* hit = std::memchr(p, 0x8B, static_cast<std::size_t>(end - p));
        if (!hit) break;
        const auto* h = static_cast<const std::uint8_t*>(hit);
        p = h + 1;
        if (h == img.base || h + 6 > end) continue;
        const std::uint8_t rex = h[-1];
        if ((rex != 0x48 && rex != 0x4C) || (h[1] & 0xC7) != 0x05) continue;
        std::int32_t disp;
        std::memcpy(&disp, h + 2, 4);
        const auto at = static_cast<std::int64_t>(h - 1 - img.base);
        if (at + 7 + disp == static_cast<std::int64_t>(target)) out.push_back(static_cast<std::uint32_t>(at));
    }
    return out;
}

// The vtable slot the code at a load of the manager pointer calls through it,
// and where: `mov m, [rip+g]`, `mov v, [m]`, `call [v+slot*8]`, with nothing
// called between.
struct ManagerCall {
    int slot = 0;
    std::uint32_t call = 0;
};

std::optional<ManagerCall> SlotCalledAt(const Image& img, std::uint32_t load) {
    Insn in;
    if (!DecodeX64(img.base + load, img.size - load, load, in)) return std::nullopt;
    const int manager = in.reg;
    int table = Insn::kNone;
    std::uint32_t at = load + in.len;
    // A query fills in its input between loading the manager and the call: up to
    // 40 instructions (in v1.19, 28 of the 29 closest-hit calls after a mask sit
    // more than 12 instructions after their load).
    for (int n = 0; n < 40 && img.Has(at, 1); ++n) {
        if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in)) return std::nullopt;
        at += in.len;
        if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.IsMem(manager) && in.disp == 0) {
            table = in.reg;
            continue;
        }
        if (IsCall(in)) {
            if (table == Insn::kNone || in.opcode != 0xFF || !in.IsMem(table) || in.disp < 0 || in.disp % 8 != 0) return std::nullopt;
            return ManagerCall{static_cast<int>(in.disp / 8), in.rva};
        }
        if (WritesGpr(in, manager) || (table != Insn::kNone && WritesGpr(in, table))) return std::nullopt;
    }
    return std::nullopt;
}

std::optional<Rays> FindRays(const Image& img, std::string& why) {
    const std::optional<std::uint32_t> vt = FindVtable(img, ".?AVZCollisionManager@@", why);
    if (!vt) return std::nullopt;
    Rays r;
    r.vtable = *vt;
    std::vector<int> masks;
    for (int slot = 0; slot < kMaxManagerSlots; ++slot) {
        const std::uint32_t fn = SlotTarget(img, *vt, slot);
        if (fn == 0) break;
        if (IsLayerMask(img, fn)) masks.push_back(slot);
    }
    if (masks.size() != 1) {
        why = std::to_string(masks.size()) + " slots of ZCollisionManager's vtable turn a layer into a mask, where one was expected";
        return std::nullopt;
    }
    r.layerMask = masks[0];
    return r;
}

// GetViewport: a run of `mov eax, [rcx+v+4k]`, `mov [rdx+4k], eax` from
// k = 0, ending in ret; the viewport's six ints at least.
std::optional<std::int32_t> ViewportCopy(const Image& img, std::uint32_t fn) {
    constexpr int kViewportInts = 6, kMaxInts = 32;
    std::int64_t first = -1;
    int copied = 0;
    std::uint32_t at = fn;
    for (int n = 0; n <= kMaxInts && img.Has(at, 1); ++n) {
        Insn load;
        if (!DecodeX64(img.base + at, img.size - at, at, load)) return std::nullopt;
        at += load.len;
        if (load.map == 0 && load.opcode == 0xC3) {
            if (copied < kViewportInts) return std::nullopt;
            return static_cast<std::int32_t>(first);
        }
        if (!(load.map == 0 && load.opcode == 0x8B && !load.rex_w && load.reg == 0 && load.IsMem(kRcx))) return std::nullopt;
        Insn store;
        if (!DecodeX64(img.base + at, img.size - at, at, store)) return std::nullopt;
        at += store.len;
        if (!(store.map == 0 && store.opcode == 0x89 && !store.rex_w && store.reg == 0 && store.IsMem(kRdx))) return std::nullopt;
        if (copied == 0) first = load.disp;
        if (load.disp != first + 4 * copied || store.disp != 4 * copied || first <= 0 || first >= kMaxFarMember) return std::nullopt;
        ++copied;
    }
    return std::nullopt;
}

// GetVisibleFrameRect: a float constant loaded from the image, then four
// floats loaded from [rcx+v], [rcx+v+4], [rcx+v+8] and [rcx+v+12] in any
// order, each multiplied (by the constant) and stored out, ending in ret.
std::optional<MovieView> VisibleScaled(const Image& img, std::uint32_t fn) {
    constexpr int kMaxRectInsns = 24;
    std::uint32_t at = fn;
    Insn first;
    if (!DecodeX64(img.base + at, img.size - at, at, first)) return std::nullopt;
    at += first.len;
    const bool movss = first.map == 1 && first.opcode2 == 0x10 && first.rep == 0xF3 && !first.vex;
    if (!movss || !first.IsRipRelative() || !img.Has(first.RipTarget(), 4)) return std::nullopt;
    MovieView v;
    std::memcpy(&v.visibleScale, img.base + first.RipTarget(), 4);
    std::vector<std::int64_t> loads;
    int multiplies = 0;
    bool returned = false;
    for (int n = 0; n < kMaxRectInsns && img.Has(at, 1) && !returned; ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in)) return std::nullopt;
        at += in.len;
        if (in.map == 0 && in.opcode == 0xC3) returned = true;
        else if (in.map == 1 && in.opcode2 == 0x10 && in.rep == 0xF3 && in.IsMem(kRcx)) loads.push_back(in.disp);
        else if (in.map == 1 && in.opcode2 == 0x59 && in.rep == 0xF3) ++multiplies;
        else if (IsCall(in) || EndsCode(in)) return std::nullopt;
    }
    if (!returned || loads.size() != 4 || multiplies != 4) return std::nullopt;
    std::sort(loads.begin(), loads.end());
    for (std::size_t k = 1; k < loads.size(); ++k)
        if (loads[k] != loads[0] + 4 * static_cast<std::int64_t>(k)) return std::nullopt;
    if (loads[0] <= 0 || loads[0] >= kMaxFarMember || !(std::isfinite(v.visibleScale) && v.visibleScale > 0)) return std::nullopt;
    v.visible = static_cast<std::int32_t>(loads[0]);
    return v;
}

std::optional<CameraNode> FindCameraNode(const Image& img, std::string& why) {
    const std::optional<std::uint32_t> vt = FindVtable(img, ".?AVZRenderGraphNodeCamera@@", why);
    if (!vt) return std::nullopt;
    std::vector<CameraNode> hits;
    for (int slot = 0; slot < kMaxSlots; ++slot) {
        const std::uint32_t fn = SlotTarget(img, *vt, slot);
        if (fn == 0) break;
        if (const std::optional<std::int32_t> rows = CameraRows(img, fn)) hits.push_back({*vt, slot, *rows, 0});
    }
    if (hits.size() != 1) {
        why = hits.empty() ? "no slot of ZRenderGraphNodeCamera's vtable reads the camera's rows from the node first"
                           : std::to_string(hits.size()) + " slots of ZRenderGraphNodeCamera's vtable read rows from the node first";
        return std::nullopt;
    }
    const std::optional<std::int32_t> projection = ProjectionRows(img, SlotTarget(img, *vt, hits[0].slot));
    if (!projection) {
        why = "the camera node's render call does not start by copying a projection out of the node";
        return std::nullopt;
    }
    hits[0].projection = *projection;
    return hits[0];
}

// The four rows of the node's projection (at `projection`), then four more
// 0x10 apart, read with movaps through `this` from the start of `fn`: the
// second four's offset, or nothing when the function does not read so.
std::optional<std::int32_t> FirstPersonRows(const Image& img, std::uint32_t fn, std::int32_t projection) {
    constexpr int kMaxRowInsns = 60;
    bool self[16] = {};
    self[kRcx] = true;
    std::vector<std::int64_t> rows;
    std::uint32_t at = fn;
    for (int n = 0; n < kMaxRowInsns && img.Has(at, 1) && rows.size() < 8; ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in)) return std::nullopt;
        at += in.len;
        const bool load = in.map == 1 && in.opcode2 == 0x28 && in.rep == 0 && !in.opsize16 && in.HasMemory() && in.index == Insn::kNone;
        if (load && in.base >= 0 && in.base < 16 && self[in.base]) rows.push_back(in.disp);
        FollowThis(self, in);
    }
    if (rows.size() != 8) return std::nullopt;
    std::sort(rows.begin(), rows.begin() + 4);
    std::sort(rows.begin() + 4, rows.end());
    for (int i = 0; i < 4; ++i)
        if (rows[i] != projection + 0x10 * i || rows[4 + i] != rows[4] + 0x10 * i) return std::nullopt;
    if ((rows[4] < projection + 0x40 && projection < rows[4] + 0x40) || rows[4] <= 0 || rows[4] > kMaxMember) return std::nullopt;
    return static_cast<std::int32_t>(rows[4]);
}

std::optional<std::int32_t> FindFirstPersonProjection(const Image& img, std::int32_t projection, std::string& why) {
    const std::optional<std::uint32_t> vt = FindVtable(img, ".?AVZRenderPipelineCamera@@", why);
    if (!vt) return std::nullopt;
    constexpr int kMaxFirstCallInsns = 24;
    std::vector<std::int32_t> found;
    for (int slot = 0; slot < kMaxSlots; ++slot) {
        const std::uint32_t fn = SlotTarget(img, *vt, slot);
        if (fn == 0) break;
        std::uint32_t at = fn;
        for (int n = 0; n < kMaxFirstCallInsns && img.Has(at, 1); ++n) {
            Insn in;
            if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in)) break;
            at += in.len;
            if (!(in.map == 0 && in.opcode == 0xE8 && in.relative)) continue;
            if (const std::optional<std::int32_t> rows = FirstPersonRows(img, in.target, projection))
                if (std::find(found.begin(), found.end(), *rows) == found.end()) found.push_back(*rows);
            break;
        }
    }
    if (found.size() != 1) {
        why = std::to_string(found.size()) +
              " places past the projection where ZRenderPipelineCamera's first calls read a second projection out of the camera node, where one "
              "was expected";
        return std::nullopt;
    }
    return found[0];
}

// The start of the exception directory's entry that covers `rva`, not
// followed back to its function's own entry: code that runs straight on from
// there to `rva`. 0 when no entry covers it.
std::uint32_t ChunkContaining(const Image& img, std::uint32_t rva) {
    if (!img.Has(0x3C, 4)) return 0;
    const std::uint64_t dir = U32(img, 0x3C) + 0x18 + 0x70 + 3 * 8;
    if (!img.Has(dir, 8)) return 0;
    const std::uint32_t table = U32(img, dir), size = U32(img, dir + 4);
    if (!img.Has(table, size)) return 0;
    for (std::uint64_t e = table; e + 12 <= std::uint64_t{table} + size; e += 12)
        if (U32(img, e) <= rva && rva < U32(img, e + 4)) return U32(img, e);
    return 0;
}

// The instructions from `from` up to and including the one at `to`, or none
// when decoding does not land on `to`.
std::vector<Insn> DecodeTo(const Image& img, std::uint32_t from, std::uint32_t to) {
    std::vector<Insn> run;
    for (std::uint32_t at = from; at <= to && img.Has(at, 1);) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in)) return {};
        run.push_back(in);
        if (at == to) return run;
        at += in.len;
    }
    return {};
}

// A buffer on the stack frame: [base+disp], base rsp or rbp.
struct Frame {
    int base = Insn::kNone;
    std::int64_t disp = 0;
};

// The stack buffer the call that ends `run` is handed in `reg`: the last
// write of `reg` before it, when that is `lea reg, [rsp/rbp+disp]`.
std::optional<Frame> BufferIn(const std::vector<Insn>& run, int reg) {
    constexpr std::size_t kMaxSetupInsns = 40;
    for (std::size_t i = run.size() - 1; i-- > 0 && run.size() - i <= kMaxSetupInsns;) {
        const Insn& in = run[i];
        if (IsCall(in)) return std::nullopt;
        if (!WritesGpr(in, reg)) continue;
        if (in.map == 0 && in.opcode == 0x8D && in.rex_w && in.reg == reg && (in.IsMem(kRsp) || in.IsMem(kRbp))) return Frame{in.base, in.disp};
        return std::nullopt;
    }
    return std::nullopt;
}

using Votes = std::map<std::int64_t, int>;

// Where the caller stores what the layer mask slot hands back: the last call
// through [v+layerMask*8] before the query, its eax followed through register
// moves to its first store.
void VoteMask(const std::vector<Insn>& run, int layerMask, const Frame& in, Votes& votes) {
    std::optional<std::size_t> maskCall;
    for (std::size_t j = 0; j + 1 < run.size(); ++j) {
        const Insn& x = run[j];
        if (IsCall(x) && x.opcode == 0xFF && x.HasMemory() && x.base != Insn::kRip && x.disp == static_cast<std::int64_t>(layerMask) * 8) maskCall = j;
    }
    if (!maskCall) return;
    bool holds[16] = {};
    holds[0] = true;
    for (std::size_t j = *maskCall + 1; j + 1 < run.size(); ++j) {
        const Insn& x = run[j];
        if (IsCall(x)) return;
        if (x.map == 0 && x.has_modrm && x.mod == 3 && !x.rex_w && (x.opcode == 0x89 || x.opcode == 0x8B)) {
            holds[x.opcode == 0x89 ? x.rm : x.reg] = holds[x.opcode == 0x89 ? x.reg : x.rm];
            continue;
        }
        if (x.map == 0 && x.opcode == 0x89 && !x.rex_w && !x.opsize16 && x.HasMemory() && holds[x.reg]) {
            if (x.IsMem(in.base)) ++votes[x.disp - in.disp];
            return;
        }
        for (int r = 0; r < 16; ++r)
            if (holds[r] && WritesGpr(x, r)) holds[r] = false;
    }
}

// `mov word [m], kQueryFlagsWord`, the query input's pair of flag bytes.
bool StoresFlagsWord(const Insn& x) {
    return x.map == 0 && x.opcode == 0xC7 && x.opsize16 && x.HasMemory() && x.index == Insn::kNone && x.has_imm && x.imm == kQueryFlagsWord;
}

// A 16-byte store from an xmm register: movups, movaps or movdqa.
bool StoresRow(const Insn& x) {
    return x.map == 1 && x.HasMemory() && x.index == Insn::kNone && x.rep == 0 &&
           (((x.opcode2 == 0x11 || x.opcode2 == 0x29) && !x.opsize16) || (x.opcode2 == 0x7F && x.opsize16));
}

// In a constructor called with the input as `this`: the flag word's place,
// and the first of the first two 16-byte rows it clears when they lie 0x10
// apart. `this` is followed through copies and through what is added to it.
void VoteConstructor(const Image& img, std::uint32_t fn, Votes& flags, Votes& ends) {
    constexpr int kMaxConstructorInsns = 40;
    std::optional<std::int64_t> self[16];
    self[kRcx] = 0;
    std::vector<std::int64_t> rows;
    bool flagged = false;
    std::uint32_t at = fn;
    for (int n = 0; n < kMaxConstructorInsns && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in)) break;
        at += in.len;
        const bool throughThis = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && self[in.base].has_value();
        if (StoresFlagsWord(in) && throughThis && !flagged) {
            ++flags[*self[in.base] + in.disp];
            flagged = true;
        }
        if (StoresRow(in) && throughThis) rows.push_back(*self[in.base] + in.disp);
        if (in.map == 0 && (in.opcode == 0x8B || in.opcode == 0x89) && in.rex_w && in.mod == 3) {
            const int to = in.opcode == 0x8B ? in.reg : in.rm, from = in.opcode == 0x8B ? in.rm : in.reg;
            self[to] = self[from];
            continue;
        }
        if (in.map == 0 && (in.opcode == 0x83 || in.opcode == 0x81) && in.reg == 0 && in.mod == 3 && in.rex_w && in.has_imm && self[in.rm]) {
            *self[in.rm] += in.imm;
            continue;
        }
        if (IsCall(in)) {
            for (int r = 0; r < 16; ++r)
                if (!kCalleeSaved[r]) self[r].reset();
            continue;
        }
        for (int r = 0; r < 16; ++r)
            if (self[r] && WritesGpr(in, r)) self[r].reset();
    }
    if (rows.size() >= 2 && rows[1] == rows[0] + 0x10) ++ends[rows[0]];
}

// Where the caller, or the input's constructor it calls on the input, stores
// the flag word, and where that constructor clears the line's ends.
void VoteFlags(const Image& img, const std::vector<Insn>& run, const Frame& in, Votes& votes, Votes& ends) {
    constexpr std::size_t kMaxToConstructor = 4;
    for (std::size_t j = 0; j + 1 < run.size(); ++j) {
        const Insn& x = run[j];
        if (StoresFlagsWord(x) && x.IsMem(in.base)) ++votes[x.disp - in.disp];
        if (!(x.map == 0 && x.opcode == 0x8D && x.rex_w && x.reg == kRcx && x.IsMem(in.base) && x.disp == in.disp)) continue;
        for (std::size_t k = j + 1; k + 1 < run.size() && k <= j + kMaxToConstructor; ++k) {
            if (run[k].map == 0 && run[k].opcode == 0xE8 && run[k].relative) {
                VoteConstructor(img, run[k].target, votes, ends);
                break;
            }
            if (WritesGpr(run[k], kRcx)) break;
        }
    }
}

// After the query, the caller's test of the output's list word for its top
// bit, then its read of the list pointer within the next few instructions.
void VoteList(const Image& img, std::uint32_t call, const Frame& out, Votes& words, Votes& lists, Votes& inlines) {
    constexpr int kMaxAfterInsns = 80, kMaxToList = 3;
    Insn in;
    if (!DecodeX64(img.base + call, img.size - call, call, in)) return;
    std::uint32_t at = call + in.len;
    for (int n = 0; n < kMaxAfterInsns && img.Has(at, 1); ++n) {
        if (!DecodeX64(img.base + at, img.size - at, at, in)) return;
        at += in.len;
        if (in.map == 0 && (in.opcode == 0xC3 || in.opcode == 0xCC)) return;
        const bool test = in.map == 0 && in.opcode == 0xF7 && (in.reg & 7) == 0 && !in.rex_w && !in.opsize16 && in.IsMem(out.base) && in.has_imm &&
                          OneBit(static_cast<std::uint32_t>(in.imm));
        if (!test) continue;
        const std::int64_t word = in.disp - out.disp;
        const auto bit = static_cast<std::uint32_t>(in.imm);
        for (int k = 0; k < kMaxToList && img.Has(at, 1); ++k) {
            if (!DecodeX64(img.base + at, img.size - at, at, in)) return;
            at += in.len;
            if (in.map == 0 && in.rex_w && in.IsMem(out.base) && (in.opcode == 0x39 || in.opcode == 0x3B || in.opcode == 0x8B)) {
                ++words[word];
                ++lists[in.disp - out.disp];
                ++inlines[bit];
                return;
            }
        }
        return;
    }
}

// After the query: the 16-byte field of the output the caller dots with the
// up axis (movaps x, [out+n]; mulps x, [0, 0, 1, 0]), the surface's normal;
// and the reference the caller lets go of (mov rdx, [out+o]; ...; lea rcx,
// [out+o]; call release).
void VoteAfter(const Image& img, std::uint32_t call, const Frame& out, Votes& normals, Votes& owned, Votes& releases) {
    constexpr int kMaxAfterInsns = 160, kMaxToRelease = 8;
    constexpr float kUp[4] = {0.f, 0.f, 1.f, 0.f};
    Insn in;
    if (!DecodeX64(img.base + call, img.size - call, call, in)) return;
    std::uint32_t at = call + in.len;
    std::vector<Insn> seen;
    for (int n = 0; n < kMaxAfterInsns && img.Has(at, 1); ++n) {
        if (!DecodeX64(img.base + at, img.size - at, at, in)) return;
        at += in.len;
        if (in.map == 0 && (in.opcode == 0xC3 || in.opcode == 0xCC)) return;
        seen.push_back(in);
        const std::size_t k = seen.size() - 1;
        if (k >= 1) {
            const Insn& load = seen[k - 1];
            const bool loads = load.map == 1 && load.opcode2 == 0x28 && load.rep == 0 && !load.opsize16 && load.IsMem(out.base);
            const bool dots = in.map == 1 && in.opcode2 == 0x59 && in.rep == 0 && !in.opsize16 && in.IsRipRelative() && in.reg == load.reg;
            if (loads && dots && img.Has(in.RipTarget(), 16) && std::memcmp(img.base + in.RipTarget(), kUp, 16) == 0) ++normals[load.disp - out.disp];
        }
        if (k >= 1 && in.map == 0 && in.opcode == 0xE8 && in.relative) {
            const Insn& lea = seen[k - 1];
            if (!(lea.map == 0 && lea.opcode == 0x8D && lea.rex_w && lea.reg == kRcx && lea.IsMem(out.base))) continue;
            for (std::size_t j = k - 1; j-- > 0 && k - 1 - j <= kMaxToRelease;) {
                const Insn& x = seen[j];
                if (x.map == 0 && x.opcode == 0x8B && x.rex_w && x.reg == kRdx && x.IsMem(out.base) && x.disp == lea.disp) {
                    ++owned[lea.disp - out.disp];
                    ++releases[in.target];
                    break;
                }
            }
        }
    }
}

// The closest hit's reads of its input before anything else: the 16-byte
// rows and the dwords it loads through the input it was handed (rdx), kept
// across its first calls in the registers a call leaves.
struct InputReads {
    std::vector<std::int64_t> rows, dwords;
};

InputReads ReadsOfInput(const Image& img, std::uint32_t fn) {
    constexpr int kMaxReadInsns = 80;
    InputReads reads;
    bool self[16] = {};
    self[kRdx] = true;
    std::uint32_t at = fn;
    for (int n = 0; n < kMaxReadInsns && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in)) break;
        at += in.len;
        const bool through = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && self[in.base];
        if (through && in.map == 1 && (in.opcode2 == 0x28 || in.opcode2 == 0x10) && in.rep == 0 && !in.opsize16) reads.rows.push_back(in.disp);
        if (through && in.map == 0 && in.opcode == 0x8B && !in.rex_w && !in.opsize16) reads.dwords.push_back(in.disp);
        // A large frame's stack probe (mov eax, size; call probe; sub rsp,
        // rax) keeps every register.
        Insn next;
        if (IsCall(in) && DecodeX64(img.base + at, img.size - at, at, next) && next.map == 0 && next.opcode == 0x29 && next.rex_w && next.mod == 3 &&
            next.rm == kRsp && next.reg == 0)
            continue;
        FollowThis(self, in);
    }
    return reads;
}

// The closest hit's first call made on its output: `mov rcx, r8` while r8 is
// what the function was handed, then the next direct call with rcx unchanged.
std::uint32_t OutputReset(const Image& img, std::uint32_t fn) {
    constexpr int kMaxResetInsns = 40;
    bool r8Kept = true, rcxOut = false;
    std::uint32_t at = fn;
    for (int n = 0; n < kMaxResetInsns && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in)) return 0;
        at += in.len;
        if (rcxOut && in.map == 0 && in.opcode == 0xE8 && in.relative) return in.target;
        const bool copy = in.map == 0 && in.rex_w && in.has_modrm && in.mod == 3 &&
                          ((in.opcode == 0x89 && in.rm == kRcx && in.reg == kR8) || (in.opcode == 0x8B && in.reg == kRcx && in.rm == kR8));
        if (copy && r8Kept) {
            rcxOut = true;
            continue;
        }
        if (WritesGpr(in, kRcx)) rcxOut = false;
        if (WritesGpr(in, kR8)) r8Kept = false;
    }
    return 0;
}

// How many bytes a store writes, 0 for anything that is not a plain store.
std::int64_t StoreSize(const Insn& x) {
    if (!x.HasMemory()) return 0;
    if (x.map == 0) {
        if (x.opcode == 0x88 || x.opcode == 0xC6) return 1;
        if (x.opcode == 0x89 || x.opcode == 0xC7) return x.rex_w ? 8 : x.opsize16 ? 2 : 4;
        return 0;
    }
    if (x.map != 1) return 0;
    if (x.opcode2 == 0x29 || x.opcode2 == 0x7F || (x.opcode2 == 0x11 && x.rep == 0)) return 16;
    if (x.opcode2 == 0x11) return x.rep == 0xF3 ? 4 : 8;
    if (x.opcode2 == 0xD6) return 8;
    return 0;
}

struct Reset {
    std::vector<std::int64_t> ones, ends;
    std::int64_t reach = 0;
};

// What the output's reset stores through its `this`: the dword 1.0 (the
// fraction), the qword -1 (the list's end), and how far its stores reach.
Reset ReadReset(const Image& img, std::uint32_t fn) {
    constexpr int kMaxResetBodyInsns = 60;
    constexpr std::int64_t kOne = 0x3F800000;
    Reset r;
    bool self[16] = {};
    self[kRcx] = true;
    std::uint32_t at = fn;
    for (int n = 0; n < kMaxResetBodyInsns && img.Has(at, 1); ++n) {
        Insn in;
        if (!DecodeX64(img.base + at, img.size - at, at, in) || EndsCode(in)) break;
        at += in.len;
        if (in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && self[in.base]) {
            if (const std::int64_t size = StoreSize(in)) r.reach = std::max(r.reach, in.disp + size);
            if (in.map == 0 && in.opcode == 0xC7 && !in.rex_w && !in.opsize16 && in.has_imm && in.imm == kOne) r.ones.push_back(in.disp);
            if (in.map == 0 && in.opcode == 0xC7 && in.rex_w && in.has_imm && in.imm == -1) r.ends.push_back(in.disp);
        }
        FollowThis(self, in);
    }
    return r;
}

// The one place the votes name inside `room` bytes, when it is named at least
// `least` times.
std::optional<std::int32_t> Agreed(const Votes& votes, std::int64_t room, int least, int calls, const char* what, std::string& why) {
    std::vector<std::pair<std::int64_t, int>> inside;
    for (const auto& [at, n] : votes)
        if (at >= 0 && at <= room) inside.emplace_back(at, n);
    if (inside.size() == 1 && inside[0].second >= least) return static_cast<std::int32_t>(inside[0].first);
    why = "the game's " + std::to_string(calls) + " closest-hit calls put " + what + " at";
    for (const auto& [at, n] : inside) why += " +" + std::to_string(at) + " (" + std::to_string(n) + " calls)";
    if (inside.empty()) why += " no place";
    why += ", where one place named at least " + std::to_string(least) + " times was expected";
    return std::nullopt;
}

}  // namespace

// ZDisplayObject's localToGlobal: the function that names "localToGlobal",
// which reaches the clip's movie as [[[this+value]+interface]+root] first.
bool FindLocalToGlobal(const Image& img, Reticle& r, std::string& why) {
    const std::uint32_t name = OneString(img, "localToGlobal", why);
    if (name == 0) return false;
    const std::vector<std::uint32_t> refs = LeasOf(img, name);
    if (refs.size() != 1) {
        why = std::to_string(refs.size()) + " places in the code take the address of \"localToGlobal\", where one was expected";
        return false;
    }
    const std::uint32_t fn = FunctionContaining(img, refs[0]);
    if (fn == 0) {
        why = "the code naming \"localToGlobal\" is in no function the image's exception directory lists";
        return false;
    }
    // The movie is reached past the function's prologue and the building of
    // its Point on the stack (31 instructions in v1.19).
    constexpr int kMaxPrologue = 64;
    const std::optional<Chain> c = ChainOf(img, fn, kMaxPrologue);
    if (!c || c->context != r.value || c->data != r.valueInterface) {
        why = "the code naming \"localToGlobal\" does not first reach the clip's movie through its value's object interface";
        return false;
    }
    r.localToGlobal = fn;
    r.movieRoot = static_cast<std::int32_t>(c->character);
    return true;
}

bool FindStateContext(const Image& img, States& st, std::string& why) {
    const std::uint64_t vtVa = img.pointerBase + st.contextVtable;
    const std::vector<std::uint64_t> objects = FindAll(img, &vtVa, 8, 8);
    if (objects.size() > 1) {
        why = std::to_string(objects.size()) + " ZGameStateContext objects in the image, where the game state manager's one was expected";
        return false;
    }
    st.context = objects.empty() ? 0 : static_cast<std::uint32_t>(objects[0]);
    return true;
}

bool FindCollisionManager(const Image& img, Rays& r, std::string& why) {
    const std::uint64_t vtVa = img.pointerBase + r.vtable;
    const std::vector<std::uint64_t> objects = FindAll(img, &vtVa, 8, 8);
    if (objects.size() > 1) {
        why = std::to_string(objects.size()) + " ZCollisionManager objects in the image, where the one static manager was expected";
        return false;
    }
    if (objects.empty()) return true;
    // The game reaches the manager through pointers to it; at each load of
    // one, the slot called through it. A query asks for its mask first.
    const std::uint64_t objectVa = img.pointerBase + objects[0];
    const std::vector<std::uint64_t> pointers = FindAll(img, &objectVa, 8, 8);
    if (pointers.empty()) return true;
    std::vector<std::pair<std::uint32_t, int>> calls;
    std::vector<std::pair<int, std::uint32_t>> sites;
    for (const std::uint64_t pointer : pointers)
        for (const std::uint32_t load : LoadsOf(img, static_cast<std::uint32_t>(pointer)))
            if (const std::optional<ManagerCall> c = SlotCalledAt(img, load)) {
                calls.emplace_back(load, c->slot);
                sites.emplace_back(c->slot, c->call);
            }
    // The game's own pointer to the manager is set, and its code found, once
    // the manager is in use; a stray copy of its address points nowhere.
    if (calls.empty()) return true;
    std::sort(calls.begin(), calls.end());
    // How close behind a mask the call that uses it is looked for.
    constexpr std::uint32_t kAfterMask = 0x400;
    std::map<int, int> after;
    for (std::size_t i = 0; i + 1 < calls.size(); ++i)
        if (calls[i].second == r.layerMask && calls[i + 1].second != r.layerMask && calls[i + 1].first - calls[i].first < kAfterMask)
            ++after[calls[i + 1].second];
    int best = -1, bestCount = 0, runnerUp = 0;
    for (const auto& [slot, count] : after) {
        if (count > bestCount) {
            runnerUp = bestCount;
            best = slot;
            bestCount = count;
        } else if (count > runnerUp) runnerUp = count;
    }
    // A slot the game calls after a mask at least this often, and more often than any other.
    constexpr int kMinCalls = 3;
    if (best < 0 || bestCount < kMinCalls || bestCount == runnerUp) {
        why = "no one slot of ZCollisionManager's vtable is called most often after the layer mask (" + std::to_string(calls.size()) +
              " calls through pointers to the manager)";
        return false;
    }
    if (SlotTarget(img, r.vtable, best) == 0) {
        why = "the slot called most often after the layer mask, " + std::to_string(best) + ", is past the end of ZCollisionManager's vtable";
        return false;
    }
    r.manager = static_cast<std::uint32_t>(objects[0]);
    r.closestHit = best;
    r.closestHitCalls.clear();
    for (const auto& [slot, call] : sites)
        if (slot == best) r.closestHitCalls.push_back(call);
    return true;
}

bool FindQueryLayout(const Image& img, Rays& r, std::string& why) {
    Votes masks, flags, ends, words, lists, inlines, normals, owned, releases;
    int read = 0;
    for (const std::uint32_t call : r.closestHitCalls) {
        const std::uint32_t chunk = ChunkContaining(img, call);
        if (chunk == 0) continue;
        const std::vector<Insn> run = DecodeTo(img, chunk, call);
        if (run.empty()) continue;
        ++read;
        if (const std::optional<Frame> in = BufferIn(run, kRdx)) {
            VoteMask(run, r.layerMask, *in, masks);
            VoteFlags(img, run, *in, flags, ends);
        }
        if (const std::optional<Frame> out = BufferIn(run, kR8)) {
            VoteList(img, call, *out, words, lists, inlines);
            VoteAfter(img, call, *out, normals, owned, releases);
        }
    }
    // How often the calls must name each field: the mask, the list word and
    // the list are named by 17, 14 and 13 calls in v1.19, the flag word by 3,
    // the reference they let go of by more than 30.
    constexpr int kLeastMask = 3, kLeastFlags = 2, kLeastList = 3, kLeastOwned = 3;
    const std::optional<std::int32_t> mask = Agreed(masks, kQueryInputBytes - 4, kLeastMask, read, "the layer mask", why);
    if (!mask) return false;
    const std::optional<std::int32_t> flag = Agreed(flags, kQueryInputBytes - 2, kLeastFlags, read, "the flag word 0x100", why);
    if (!flag) return false;
    const std::uint32_t closestHit = SlotTarget(img, r.vtable, r.closestHit);
    if (closestHit == 0) {
        why = "the collision manager's closest-hit slot holds no code";
        return false;
    }
    // The closest hit reads the line's two ends first, one row after the
    // other, and the mask among its first dwords; the input's constructor,
    // where a call makes one, clears the same two rows.
    const InputReads reads = ReadsOfInput(img, closestHit);
    if (reads.rows.size() < 2 || reads.rows[1] != reads.rows[0] + 0x10 || reads.rows[0] < 0) {
        why = "the closest hit does not read the line's two ends from its input first, one row after the other";
        return false;
    }
    if (reads.rows[0] > kQueryInputBytes - 0x20) {
        why = "the closest hit reads the line's ends at +" + std::to_string(reads.rows[0]) + ", past the input's " +
              std::to_string(kQueryInputBytes) + " bytes";
        return false;
    }
    const std::int32_t end = static_cast<std::int32_t>(reads.rows[0]);
    if (std::find(reads.dwords.begin(), reads.dwords.end(), *mask) == reads.dwords.end()) {
        why = "the closest hit does not read the layer mask at +" + std::to_string(*mask) + " where its callers store it";
        return false;
    }
    for (const auto& [at, n] : ends)
        if (at != end) {
            why = "the input's constructor clears the line's ends at +" + std::to_string(at) + ", where the closest hit reads them at +" +
                  std::to_string(end);
            return false;
        }
    const std::optional<std::int32_t> word = Agreed(words, kQueryOutputBytes - 4, kLeastList, read, "the list word they test", why);
    if (!word) return false;
    const std::optional<std::int32_t> list = Agreed(lists, kQueryOutputBytes - 8, kLeastList, read, "the list pointer they read after its word", why);
    if (!list) return false;
    if (inlines.size() != 1) {
        why = "the game's closest-hit calls test " + std::to_string(inlines.size()) + " different bits of the list word, where one was expected";
        return false;
    }
    const std::optional<std::int32_t> held = Agreed(owned, kQueryOutputBytes - 8, kLeastOwned, read, "the reference they let go of", why);
    if (!held) return false;
    if (releases.size() != 1) {
        why = "the game's closest-hit calls let go of the output's reference with " + std::to_string(releases.size()) +
              " different functions, where one was expected";
        return false;
    }
    const std::uint32_t reset = OutputReset(img, closestHit);
    if (reset == 0) {
        why = "the closest hit's code makes no call on its output first, where its reset was expected";
        return false;
    }
    const Reset rs = ReadReset(img, reset);
    if (rs.ones.size() != 1 || rs.ends.size() != 1) {
        why = "the closest hit's output reset stores 1.0 " + std::to_string(rs.ones.size()) + " times and a -1 qword " +
              std::to_string(rs.ends.size()) + " times, where once each was expected";
        return false;
    }
    if (rs.reach > kQueryOutputBytes || rs.ones[0] < 0 || rs.ends[0] < 0) {
        why = "the closest hit's output reset writes as far as +" + std::to_string(rs.reach) + ", past the " +
              std::to_string(kQueryOutputBytes) + " bytes the backend gives the output";
        return false;
    }
    QueryLayout q;
    q.mask = *mask;
    q.flags = *flag;
    q.ends = end;
    q.fraction = static_cast<std::int32_t>(rs.ones[0]);
    q.listEnd = static_cast<std::int32_t>(rs.ends[0]);
    q.list = *list;
    q.listWord = *word;
    q.listInline = static_cast<std::uint32_t>(inlines.begin()->first);
    q.owned = *held;
    q.release = static_cast<std::uint32_t>(releases.begin()->first);
    // The normal is read by fewer calls (one in v1.19, a slope test), and the
    // sweep can measure a surface without it.
    std::string normalWhy;
    if (const std::optional<std::int32_t> normal = Agreed(normals, kQueryOutputBytes - 0x10, 1, read, "the surface's normal they dot with the up axis", normalWhy))
        q.normal = *normal;
    else q.normalWhy = normalWhy;
    struct Span {
        const char* name;
        std::int64_t at, size;
    };
    const auto disjoint = [&](const char* what, const std::vector<Span>& spans) {
        for (std::size_t i = 0; i < spans.size(); ++i)
            for (std::size_t j = 0; j < i; ++j)
                if (spans[i].at < spans[j].at + spans[j].size && spans[j].at < spans[i].at + spans[i].size) {
                    why = std::string("the query's ") + what + " has its " + spans[j].name + " and " + spans[i].name + " in overlapping places";
                    return false;
                }
        return true;
    };
    if (!disjoint("input", {{"line's ends", q.ends, 0x20}, {"layer mask", q.mask, 4}, {"flag word", q.flags, 2}})) return false;
    std::vector<Span> output = {{"fraction", q.fraction, 4}, {"list's end", q.listEnd, 8}, {"list", q.list, 8}, {"list word", q.listWord, 4},
                                {"reference", q.owned, 8}};
    if (q.normal) output.push_back({"normal", *q.normal, 12});
    if (!disjoint("output", output)) return false;
    r.layout = q;
    return true;
}

std::uint32_t SlotTarget(const Image& img, std::uint32_t vtable, int slot) {
    const std::uint64_t at = vtable + static_cast<std::uint64_t>(slot) * 8;
    if (!img.Has(at, 8)) return 0;
    const std::uint64_t p = U64(img, at);
    if (p <= img.pointerBase || p - img.pointerBase >= img.size) return 0;
    const std::uint64_t rva = p - img.pointerBase;
    // The next vtable's complete object locator (signature 1, its own RVA at
    // +20) ends this one.
    if (img.Has(rva, 24) && U32(img, rva) == 1 && U32(img, rva + 20) == rva) return 0;
    return static_cast<std::uint32_t>(rva);
}

std::optional<std::uint32_t> FindVtable(const Image& img, const std::string& mangled, std::string& why) {
    const std::string name = mangled + '\0';
    std::vector<std::uint32_t> found;
    for (const std::uint64_t at : FindAll(img, name.data(), name.size(), 1)) {
        if (at < 0x10) continue;
        const auto td = static_cast<std::uint32_t>(at - 0x10);
        for (const std::uint64_t ref : FindAll(img, &td, 4, 4)) {
            if (ref < 12) continue;
            const std::uint64_t col = ref - 12;
            // signature 1 (x64), offset 0 (the primary vtable), self RVA.
            if (!img.Has(col, 24) || U32(img, col) != 1 || U32(img, col + 4) != 0 || U32(img, col + 20) != col) continue;
            const std::uint64_t colVa = img.pointerBase + col;
            for (const std::uint64_t p : FindAll(img, &colVa, 8, 8)) found.push_back(static_cast<std::uint32_t>(p + 8));
        }
    }
    if (found.size() == 1) return found[0];
    why = found.empty() ? "no vtable for " + mangled + " in the game's RTTI"
                        : std::to_string(found.size()) + " primary vtables for " + mangled + ", where one was expected";
    return std::nullopt;
}

std::optional<MovieView> FindMovieView(const Image& img, std::uint32_t vtable, std::string& why) {
    constexpr int kMaxMovieSlots = 128;
    std::vector<std::int32_t> viewports;
    std::vector<MovieView> visibles;
    for (int slot = 0; slot < kMaxMovieSlots; ++slot) {
        const std::uint32_t fn = SlotTarget(img, vtable, slot);
        if (fn == 0) break;
        if (const std::optional<std::int32_t> v = ViewportCopy(img, fn)) viewports.push_back(*v);
        if (const std::optional<MovieView> v = VisibleScaled(img, fn)) visibles.push_back(*v);
    }
    if (viewports.size() != 1 || visibles.size() != 1) {
        why = std::to_string(viewports.size()) + " slots of the HUD movie's vtable copy out a viewport and " + std::to_string(visibles.size()) +
              " scale out a visible rect, where one of each was expected";
        return std::nullopt;
    }
    MovieView v = visibles[0];
    v.viewport = viewports[0];
    return v;
}

Found Discover(const Image& img) {
    Found f;
    f.cameraNode = FindCameraNode(img, f.cameraNodeWhy);
    if (f.cameraNode) f.firstPersonProjection = FindFirstPersonProjection(img, f.cameraNode->projection, f.firstPersonProjectionWhy);
    else f.firstPersonProjectionWhy = "the camera node was not found";
    f.states = FindStates(img, f.statesWhy);
    f.reticle = FindReticle(img, f.reticleWhy);
    if (f.reticle && !FindLocalToGlobal(img, *f.reticle, f.reticleWhy)) f.reticle.reset();
    f.sights = FindSights(img, f.sightsWhy);
    f.rays = FindRays(img, f.raysWhy);
    if (f.rays && !FindCollisionManager(img, *f.rays, f.raysWhy)) f.rays.reset();
    return f;
}

}  // namespace uht::dawn::found
