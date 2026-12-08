// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_discovery.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <type_traits>
#include <cstdio>
#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "cry_code.h"
#include <cameraunlock/memory/word_scan.h>

namespace uht::cry {
namespace {

// The two halves of ISystem's view camera accessors, each one instruction:
// SetViewCamera is `add rcx, <camera>; jmp CCamera::operator=` and
// GetViewCamera is `lea rax, [rcx + <camera>]; ret`
// (found in prey-headtracking and kingdom-come-deliverance-headtracking).
// Crysis (CrySystem.dll, 2008 64-bit) copies the camera with memcpy instead:
// `add rcx, <camera>; mov r8d, <size>; jmp memcpy` (RVA 0x338C0, camera
// +0x3D8, 0x218 bytes).
std::optional<std::uint32_t> SetShape(const std::uint8_t* p) {
    if (p[0] != 0x48 || p[1] != 0x81 || p[2] != 0xC1) return std::nullopt;
    if (p[7] == 0xE9) return U32(p + 3);
    if (p[7] == 0x41 && p[8] == 0xB8 && p[13] == 0xE9) return U32(p + 3);
    return std::nullopt;
}
std::optional<std::uint32_t> GetShape(const std::uint8_t* p) {
    if (p[0] == 0x48 && p[1] == 0x8D && p[2] == 0x81 && p[7] == 0xC3) return U32(p + 3);
    return std::nullopt;
}

struct Pair {
    std::uintptr_t slotAt = 0;  // where the SetViewCamera entry sits; GetViewCamera is the next
    std::uint32_t camera = 0;
};

std::vector<Pair> FindAccessorPairs(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::vector<Code>& code) {
    std::vector<Pair> out;
    std::uintptr_t prevAt = 0;
    std::optional<std::uint32_t> prevSet;
    cameraunlock::memory::ForEachQword(mem, module.readonly, [&](std::uintptr_t at, std::uint64_t value) {
        const std::uint8_t* p = At(code, static_cast<std::uintptr_t>(value), 14);
        if (p && prevSet && prevAt + 8 == at) {
            if (const auto get = GetShape(p); get && *get == *prevSet) out.push_back({prevAt, *get});
        }
        prevAt = at;
        prevSet = p ? SetShape(p) : std::nullopt;
    });
    return out;
}

// Without RTTI nothing marks where a vtable begins, and vtables sit back to
// back. The constructor stores the vtable's address into the object, so the
// start is the closest address at or before the Set slot that code takes with
// a RIP-relative lea. On Prey, walking back to the first entry that is not code
// runs 0x48 bytes into the vtable before it.
std::uintptr_t VtableStart(const std::vector<Code>& code, std::uintptr_t setSlotAt) {
    constexpr std::uintptr_t kReach = 0x800;
    std::uintptr_t best = 0;
    for (const Code& c : code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 7 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if ((p[0] != 0x48 && p[0] != 0x4C) || p[1] != 0x8D || (p[2] & 0xC7) != 0x05) continue;
            const std::uintptr_t target = c.range.begin + i + 7 + I32(p + 3);
            if (target <= setSlotAt && target + kReach >= setSlotAt && target > best) best = target;
        }
    }
    return best;
}

// The functions code hands the camera GetViewCamera returned to as `this`:
// every `call [reg + getSlot]`, then the first direct call made while rcx still
// holds the result. A function that only tail-jumps somewhere (CCamera::SetFrustum
// ends in `jmp UpdateFrustum`) counts as that somewhere. Nothing when the code
// after a call does not decode before its camera is handed on or lost.
std::optional<std::set<std::uintptr_t>> CameraCallees(const std::vector<Code>& code, const cameraunlock::memory::CodeMap& map, std::uint32_t getSlot) {
    std::set<std::uintptr_t> out;
    for (const Code& c : code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 6 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if (p[0] != 0xFF || p[1] < 0x90 || p[1] > 0x97 || p[1] == 0x94 || U32(p + 2) != getSlot) continue;
            std::set<int> holders{kRax};
            std::uintptr_t at = c.range.begin + i + 6;
            for (int k = 0; k < 120; ++k) {
                Insn insn;
                if (!Decode(At(code, at, 16), at, insn)) return std::nullopt;
                at += insn.h.len;
                const hde64s& h = insn.h;
                if (h.opcode == 0xE8) {
                    if (holders.count(kRcx)) {
                        out.insert(RelTarget(insn));
                        break;
                    }
                    KillVolatile(holders);
                    if (holders.empty()) break;
                    continue;
                }
                if (h.opcode == 0xFF && h.modrm_reg == 2) {
                    KillVolatile(holders);
                    if (holders.empty()) break;
                    continue;
                }
                if (EndsStraightLine(h)) break;
                if (const auto mov = MovRegReg(h)) {
                    if (holders.count(mov->second)) holders.insert(mov->first);
                    else holders.erase(mov->first);
                    continue;
                }
                EraseWritten(holders, h);
            }
        }
    }
    std::set<std::uintptr_t> folded;
    for (const std::uintptr_t f : out) {
        std::uintptr_t target = f;
        for (const cameraunlock::memory::Range& part : map.Parts(f)) {
            if (part.begin != f || part.end - part.begin < 5) continue;
            const std::uint8_t* tail = At(code, part.end - 5, 5);
            if (tail && tail[0] == 0xE9) target = part.end + I32(tail + 1);
        }
        folded.insert(target);
    }
    return folded;
}

// What a function does with `this`: which of a Matrix34's nine basis floats it
// reads and how many fields past the matrix and projection it writes; nothing
// when its first part does not decode.
// UpdateFrustum reads the whole basis and rebuilds the frustum planes behind it
// (found in kingdom-come-deliverance-headtracking).
struct ThisUse {
    int basisRead = 0;
    int writesPast = 0;
};

std::optional<ThisUse> UseOfThis(const std::vector<Code>& code, const cameraunlock::memory::CodeMap& map, std::uintptr_t fn) {
    static constexpr std::array<std::int32_t, 9> kBasis = {0x00, 0x04, 0x08, 0x10, 0x14, 0x18, 0x20, 0x24, 0x28};
    cameraunlock::memory::Range root{};
    for (const cameraunlock::memory::Range& part : map.Parts(fn))
        if (part.begin == fn) root = part;
    // A function the unwind table does not know, a leaf that saves no
    // register, is taken to use nothing.
    if (!root.end) return ThisUse{};
    std::set<int> self{kRcx};
    std::set<std::int32_t> read;
    ThisUse use;
    for (std::uintptr_t at = root.begin; at < root.end;) {
        Insn insn;
        if (!Decode(At(code, at, 16), at, insn)) return std::nullopt;
        at += insn.h.len;
        const hde64s& h = insn.h;
        if (const auto mov = MovRegReg(h)) {
            if (self.count(mov->second)) self.insert(mov->first);
            else self.erase(mov->first);
            continue;
        }
        if ((h.flags & F_MODRM) && h.modrm_mod != 3 && !(h.modrm_mod == 0 && h.modrm_rm == 5)) {
            int base = RmField(h);
            if (h.modrm_rm == 4) {
                if ((h.sib_index | (h.rex_x << 3)) != 4) base = -1;
                else base = h.sib_base | (h.rex_b << 3);
            }
            if (base >= 0 && self.count(base)) {
                const std::int32_t disp = (h.flags & F_DISP8)    ? static_cast<std::int8_t>(h.disp.disp8)
                                          : (h.flags & F_DISP32) ? static_cast<std::int32_t>(h.disp.disp32)
                                                                 : 0;
                const bool write = OneByte(h, 0x88) || OneByte(h, 0x89) || OneByte(h, 0xC6) || OneByte(h, 0xC7) ||
                                   TwoByte(h, 0x11) || TwoByte(h, 0x29) || TwoByte(h, 0x13) || TwoByte(h, 0x17) ||
                                   TwoByte(h, 0x2B) || TwoByte(h, 0x7F) || TwoByte(h, 0xD6) || TwoByte(h, 0xE7) ||
                                   (TwoByte(h, 0x7E) && h.p_66);
                if (write && disp >= 0x30) ++use.writesPast;
                if (!write) read.insert(disp);
            }
        }
        EraseWritten(self, h);
    }
    for (const std::int32_t d : kBasis) use.basisRead += static_cast<int>(read.count(d));
    return use;
}

// How many direct calls and jumps in the module land on each of `targets`.
std::vector<int> DirectCallers(const std::vector<Code>& code, const std::vector<std::uintptr_t>& targets) {
    std::vector<int> out(targets.size(), 0);
    for (const Code& c : code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 5 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if (p[0] != 0xE8 && p[0] != 0xE9) continue;
            const std::uintptr_t to = c.range.begin + i + 5 + I32(p + 1);
            for (std::size_t k = 0; k < targets.size(); ++k)
                if (to == targets[k]) ++out[k];
        }
    }
    return out;
}

// gEnv->bMultiplayer, through the script bind the engine registers as
// "IsMultiplayer": `mov rcx, rdx; lea rdx, [bMultiplayer]; jmp <push bool>`,
// whose address is taken within 0x60 bytes of the name's (KCD1 0x213216C, KCD2
// 0x19DCFF8, Prey 0xD27D20, the last the one prey-headtracking
// src/PreyHeadTracking/mods/steam_offsets.cpp names).
std::uintptr_t MultiplayerFlag(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::vector<Code>& code, std::string& why) {
    static constexpr char kName[] = "\0IsMultiplayer";
    std::set<std::uintptr_t> names;
    for (const cameraunlock::memory::Range& r : module.readonly) {
        std::vector<std::uint8_t> bytes(r.end - r.begin);
        if (!mem.Read(r.begin, bytes.data(), bytes.size())) continue;
        const auto* b = bytes.data();
        for (std::size_t i = 0; i + sizeof(kName) <= bytes.size(); ++i)
            if (std::memcmp(b + i, kName, sizeof(kName)) == 0) names.insert(r.begin + i + 1);
    }
    if (names.empty()) {
        why = "no \"IsMultiplayer\" string";
        return 0;
    }
    std::set<std::uintptr_t> flags;
    for (const std::uintptr_t name : names)
        for (const std::uintptr_t ref : LeasOf(code, name))
            for (std::uintptr_t at = ref - 0x60; at < ref + 0x60; ++at) {
                const std::uint8_t* p = At(code, at, 7);
                if (!p || (p[0] != 0x48 && p[0] != 0x4C) || p[1] != 0x8D || (p[2] & 0xC7) != 0x05) continue;
                const std::uint8_t* fn = At(code, at + 7 + I32(p + 3), 15);
                if (!fn || fn[0] != 0x48 || fn[1] != 0x8B || fn[2] != 0xCA || fn[3] != 0x48 || fn[4] != 0x8D ||
                    fn[5] != 0x15 || fn[10] != 0xE9)
                    continue;
                const std::uintptr_t flag = at + 7 + I32(p + 3) + 10 + I32(fn + 6);
                for (const cameraunlock::memory::Range& w : module.writable)
                    if (w.Contains(flag)) flags.insert(flag);
            }
    if (flags.size() == 1) return *flags.begin();
    why = flags.empty() ? "no IsMultiplayer script bind hands over a flag in the module's data"
                        : "IsMultiplayer script binds hand over " + std::to_string(flags.size()) + " different flags";
    return 0;
}

}  // namespace

bool NamesMultiplayerBind(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    return !Strings(mem, module, {"IsMultiplayer"}).at("IsMultiplayer").empty();
}

// The script bind of a build that keeps the engine in its own DLLs reads the
// flag through the module's gEnv pointer: `mov rax, [rip+gEnv]; ...; movzx
// ecx, byte [rax+0xD2]` before any call (Crysis CryScriptSystem.dll RVA
// 0x34B10, gEnv at RVA 0x8EC50). The bind is the code whose address the
// nearest `lea rax, [rip+code]` within 0x60 bytes ahead of the name's lea
// takes (Crysis: 0x47 ahead), so a neighbouring bind is not read.
std::optional<EnvField> MultiplayerThroughEnv(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::string& why) {
    const std::vector<Code> code = ReadCode(mem, module);
    std::set<std::uintptr_t> names;
    for (const auto& [name, at] : Strings(mem, module, {"IsMultiplayer"}))
        names.insert(at.begin(), at.end());
    if (names.empty()) {
        why = "no \"IsMultiplayer\" string";
        return std::nullopt;
    }
    const auto writable = [&](std::uintptr_t at) {
        for (const cameraunlock::memory::Range& w : module.writable)
            if (w.Contains(at)) return true;
        return false;
    };
    std::set<std::pair<std::uintptr_t, std::uint32_t>> fields;
    for (const std::uintptr_t name : names)
        for (const std::uintptr_t ref : LeasOf(code, name))
            for (std::uintptr_t at = ref - 7; at >= ref - 0x60; --at) {
                const std::uint8_t* p = At(code, at, 7);
                if (!p || p[0] != 0x48 || p[1] != 0x8D || p[2] != 0x05) continue;
                std::uintptr_t ip = at + 7 + I32(p + 3);
                if (!At(code, ip, 16)) continue;
                std::map<int, std::uintptr_t> env;
                for (int n = 0; n < 12; ++n) {
                    Insn insn;
                    if (!Decode(At(code, ip, 16), ip, insn)) break;
                    const hde64s& h = insn.h;
                    if (OneByte(h, 0xE8) || EndsStraightLine(h) || (OneByte(h, 0xFF) && (h.modrm_reg == 2 || h.modrm_reg == 4))) break;
                    if (h.rex_w && OneByte(h, 0x8B) && RipTarget(insn) && writable(*RipTarget(insn))) {
                        env[RegField(h)] = *RipTarget(insn);
                    } else if (TwoByte(h, 0xB6)) {
                        const std::optional<MemRef> from = BaseDisp(h);
                        if (from && env.count(from->base) && from->disp > 0)
                            fields.insert({env[from->base], static_cast<std::uint32_t>(from->disp)});
                        EraseWritten(env, h);
                    } else {
                        EraseWritten(env, h);
                    }
                    ip += h.len;
                }
                break;
            }
    if (fields.size() == 1) return EnvField{fields.begin()->first, fields.begin()->second};
    why = fields.empty() ? "no IsMultiplayer script bind reads a byte through a module global"
                         : "IsMultiplayer script binds read " + std::to_string(fields.size()) + " different bytes";
    return std::nullopt;
}

namespace {

// gEnv->pConsole and IConsole::GetCVar: the module global and vtable slot of
// the call code most often makes with only a name from the module's constant
// data: the object is loaded from a rip-relative global, the name's address
// is handed in rdx, and the call goes through a slot of the object's vtable,
// whose answer it tests or keeps straight after. The other console calls that take a
// name first (ExecuteString, the Register family) leave their answer unused
// there. KCD1 0x29D1768 +0xB8 (299 such calls, the next 6), KCD2 0x492D8A8
// +0xB8 (152 against 6). With it, where each of those calls returns to.
struct GetCVarCalls {
    std::uintptr_t global = 0;
    std::uint32_t slot = 0;
    std::vector<std::uintptr_t> returns;
};
std::optional<GetCVarCalls> ConsoleGetCVar(const cameraunlock::memory::ModuleMap& module, const std::vector<Code>& code, std::string& why) {
    std::map<std::pair<std::uintptr_t, std::uint32_t>, int> calls;
    std::map<std::pair<std::uintptr_t, std::uint32_t>, std::vector<std::uintptr_t>> returns;
    for (const Code& c : code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 7 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if (p[0] != 0x48 || p[1] != 0x8B || p[2] != 0x0D) continue;
            const std::uintptr_t global = c.range.begin + i + 7 + I32(p + 3);
            if (!In(module.writable, global)) continue;
            for (std::size_t j = i + 7; j < i + 31 && j + 7 <= n; ++j) {
                const std::uint8_t* q = c.bytes.data() + j;
                if (q[0] != 0x48 || q[1] != 0x8D || q[2] != 0x15) continue;
                if (!In(module.readonly, c.range.begin + j + 7 + I32(q + 3))) break;
                for (std::size_t k = j + 7; k < j + 23 && k + 9 <= n; ++k) {
                    const std::uint8_t* r = c.bytes.data() + k;
                    if (r[0] != 0xFF || r[1] != 0x90) continue;
                    const std::uint8_t* t = r + 6;
                    const bool tested = t[0] == 0x48 && t[1] == 0x85 && t[2] == 0xC0;
                    const bool kept = (t[0] == 0x48 || t[0] == 0x4C) && t[1] == 0x8B && (t[2] & 0xC7) == 0xC0;
                    if (tested || kept) {
                        ++calls[{global, U32(r + 2)}];
                        returns[{global, U32(r + 2)}].push_back(c.range.begin + k + 6);
                    }
                    break;
                }
                break;
            }
        }
    }
    const Tally<std::pair<std::uintptr_t, std::uint32_t>> tally = Count(calls);
    if (tally.most >= 20 && tally.most >= 2 * tally.next) return GetCVarCalls{tally.best.first, tally.best.second, returns[tally.best]};
    why = "no global and slot are clearly the console's GetCVar (" + std::to_string(tally.most) +
          " calls on a name whose answer is used through the most common, " + std::to_string(tally.next) + " through the next)";
    return std::nullopt;
}

// The one entry of `vtable` whose first instructions are `shape`, as a byte
// offset into it.
template <class Shape>
std::optional<std::uint32_t> OnlySlot(const Module& m, std::uintptr_t vtable, const std::string& what, Shape shape,
                                      std::string& why) {
    const std::vector<std::uintptr_t> entries = VtableEntries(m.mem, m.module, vtable);
    std::vector<std::uint32_t> slots;
    for (std::size_t k = 0; k < entries.size(); ++k)
        if (shape(Straight(m, entries[k], 6))) slots.push_back(static_cast<std::uint32_t>(k * 8));
    if (slots.size() == 1) return slots.front();
    why = std::to_string(slots.size()) + " entries are " + what;
    return std::nullopt;
}

// What code does with a GetCVar answer straight after the call: the first call
// through the answer's own vtable with the answer in rcx, the slot it calls,
// whether xmm1 was written on the way (a float handed in: Set(float)) and
// whether the instruction after it takes xmm0 (a float handed back: GetFVal).
// Nothing when another call, a return or a jump comes first.
struct CVarCall {
    std::uint32_t slot = 0;
    bool floatIn = false;
    bool floatOut = false;
};
std::optional<CVarCall> FirstCVarCall(const Module& m, std::uintptr_t after) {
    constexpr int kXmm0 = 0, kXmm1 = 1;
    const std::vector<Insn> s = Straight(m, after, 24);
    std::set<int> answer{kRax}, vtable;
    bool floatIn = false;
    for (std::size_t k = 0; k < s.size(); ++k) {
        const hde64s& h = s[k].h;
        const std::optional<MemRef> at = BaseDisp(h);
        if (IndirectCall(h)) {
            if (!at || !vtable.count(at->base) || !answer.count(kRcx) || at->disp < 0) return std::nullopt;
            bool floatOut = false;
            if (k + 1 < s.size()) {
                const hde64s& n = s[k + 1].h;
                floatOut = ((TwoByte(n, 0x28) || TwoByte(n, 0x10)) && n.modrm_mod == 3 && RmField(n) == kXmm0) ||
                           (TwoByte(n, 0x11) && n.modrm_mod != 3 && RegField(n) == kXmm0);
            }
            return CVarCall{static_cast<std::uint32_t>(at->disp), floatIn, floatOut};
        }
        if (OneByte(h, 0xE8) || OneByte(h, 0xC3) || OneByte(h, 0xC2) || OneByte(h, 0xE9) || OneByte(h, 0xEB) ||
            (OneByte(h, 0xFF) && (h.modrm_reg == 4 || h.modrm_reg == 5)))
            return std::nullopt;
        if (const auto mov = MovRegReg(h)) {
            const bool fromAnswer = answer.count(mov->second) > 0;
            answer.erase(mov->first);
            vtable.erase(mov->first);
            if (fromAnswer) answer.insert(mov->first);
            continue;
        }
        if (h.rex_w && OneByte(h, 0x8B) && at && at->disp == 0 && answer.count(at->base)) {
            answer.erase(RegField(h));
            vtable.insert(RegField(h));
            continue;
        }
        if ((TwoByte(h, 0x10) || TwoByte(h, 0x28) || TwoByte(h, 0x57) || TwoByte(h, 0x2A)) && RegField(h) == kXmm1) floatIn = true;
        EraseWritten(answer, h);
        EraseWritten(vtable, h);
    }
    return std::nullopt;
}

// GetFVal and Set(float) from what code does with GetCVar's answers: the slot
// most often called with xmm0 taken straight after, and the one most often
// called with xmm1 written first. Prey, whose console variable classes carry
// no RTTI: GetFVal +0x20 (5 calls, no other slot), Set(float) +0x40 (23, none).
std::optional<std::pair<std::uint32_t, std::uint32_t>> FloatSlotsByUse(const Module& m, const GetCVarCalls& calls, std::string& why) {
    std::map<std::uint32_t, int> reads, sets;
    for (const std::uintptr_t r : calls.returns) {
        const auto call = FirstCVarCall(m, r);
        if (!call) continue;
        if (call->floatOut)
            ++reads[call->slot];
        else if (call->floatIn)
            ++sets[call->slot];
    }
    const Tally<std::uint32_t> read = Count(reads), set = Count(sets);
    if (read.most < 3 || read.most < 2 * read.next || set.most < 3 || set.most < 2 * set.next || read.best == set.best) {
        why = "of " + std::to_string(calls.returns.size()) + " GetCVar answers, " + std::to_string(read.most) +
              " are called through one slot that hands back a float (the next slot " + std::to_string(read.next) + ") and " +
              std::to_string(set.most) + " through one that is handed one (the next " + std::to_string(set.next) +
              "), which does not tell GetFVal and Set(float)";
        return std::nullopt;
    }
    return std::pair{read.best, set.best};
}

// ICVar::GetFVal and ICVar::Set(float). Where the console variable classes
// carry RTTI, off their own vtables: the float variable's GetFVal is `movss
// xmm0, [rcx+value]; ret`, and the integer variable's Set(float) truncates the
// float in xmm1 into edx and jumps on to its own Set(int) (`mov rax, [rcx];
// cvttss2si edx, xmm1; jmp [rax+slot]`). KCD1 and KCD2: GetFVal +0x20,
// Set(float) +0x40. Where they carry none, from what code does with GetCVar's
// answers (FloatSlotsByUse).
std::optional<Console> FindConsole(const Module& m, std::string& why) {
    const auto getCVar = ConsoleGetCVar(m.module, m.code, why);
    if (!getCVar) return std::nullopt;
    std::string rttiWhy;
    const std::uintptr_t floats = RttiVtable(m.mem, m.module, "CXConsoleVariableFloat", rttiWhy);
    const std::uintptr_t ints = floats ? RttiVtable(m.mem, m.module, "CXConsoleVariableInt", rttiWhy) : 0;
    if (!floats || !ints) {
        std::string useWhy;
        const auto slots = FloatSlotsByUse(m, *getCVar, useWhy);
        if (!slots) {
            why = rttiWhy + "; " + useWhy;
            return std::nullopt;
        }
        return Console{getCVar->global, getCVar->slot, slots->first, slots->second};
    }
    const auto getFVal = OnlySlot(
        m, floats, "CXConsoleVariableFloat's GetFVal (movss xmm0, [rcx+value]; ret)",
        [](const std::vector<Insn>& s) {
            const std::optional<MemRef> at = s.empty() ? std::nullopt : BaseDisp(s[0].h);
            return s.size() >= 2 && s[0].h.p_rep == 0xF3 && TwoByte(s[0].h, 0x10) && RegField(s[0].h) == 0 && at &&
                   at->base == kRcx && OneByte(s[1].h, 0xC3);
        },
        why);
    if (!getFVal) return std::nullopt;
    const auto setFloat = OnlySlot(
        m, ints, "CXConsoleVariableInt's Set(float) (cvttss2si edx, xmm1 and jmp [rax+Set(int)] off its own vtable)",
        [](const std::vector<Insn>& s) {
            bool vtable = false, truncated = false;
            for (const Insn& i : s) {
                const std::optional<MemRef> at = BaseDisp(i.h);
                if (LoadsFrom(i.h, kRax, kRcx, 0))
                    vtable = true;
                else if (i.h.p_rep == 0xF3 && TwoByte(i.h, 0x2C) && !i.h.rex_w && i.h.modrm_mod == 3 && RegField(i.h) == kRdx &&
                         RmField(i.h) == 1)
                    truncated = true;
                else
                    return OneByte(i.h, 0xFF) && i.h.modrm_reg == 4 && at && at->base == kRax && vtable && truncated;
            }
            return false;
        },
        why);
    if (!setFloat) return std::nullopt;
    return Console{getCVar->global, getCVar->slot, *getFVal, *setFloat};
}

// The name tags each module hands its ray queries, "RayWorldIntersection(Game)",
// "(Action)", "(AI)" and so on (CryEngine's RWI_NAME_TAG), where each starts in
// the module's constant data.
std::set<std::uintptr_t> RwiTags(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    static constexpr char kTag[] = "\0RayWorldIntersection(";
    std::set<std::uintptr_t> tags;
    for (const cameraunlock::memory::Range& r : module.readonly) {
        std::vector<std::uint8_t> bytes(r.end - r.begin);
        if (!mem.Read(r.begin, bytes.data(), bytes.size())) continue;
        const auto* b = bytes.data();
        const std::size_t len = sizeof(kTag) - 1;
        for (std::size_t i = 0; i + len + 2 <= bytes.size(); ++i) {
            if (std::memcmp(b + i, kTag, len) != 0) continue;
            // The module's name and the closing bracket, then the string's end.
            for (std::size_t k = i + len; k < i + len + 32 && k + 1 < bytes.size(); ++k) {
                const char c = static_cast<char>(b[k]);
                if (c == ')' && b[k + 1] == 0) {
                    tags.insert(r.begin + i + 1);
                    break;
                }
                if (!std::isalnum(static_cast<unsigned char>(c))) break;
            }
        }
    }
    return tags;
}

// gEnv->pPhysicalWorld and its RayWorldIntersection slot, from the engine's own
// ray queries, each handed its module's name tag in r8:
//   mov rcx, [rip+pPhysicalWorld]; lea r8, [tag]; mov r9d, <caller>;
//   lea rdx, [params]; mov rax, [rcx]; call [rax+slot]
// with the world loaded from 0x30 bytes before the tag's lea to 0x20 after it,
// and the caller's mov r9d from 0x10 before it to the call. A call counts only
// when it is tied to its world: the register it calls through was last loaded
// from [rcx], and rcx before that from a module global. Every such call must
// name the same slot, and one global and one caller must be the ones most of
// them have (KCD1 2 calls, KCD2 1, Prey 43; no other global appears).
std::optional<PhysicalWorld> FindPhysicalWorld(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::vector<Code>& code,
                                               std::string& why) {
    const std::set<std::uintptr_t> tags = RwiTags(mem, module);
    if (tags.empty()) {
        why = "no \"RayWorldIntersection(<module>)\" name tag";
        return std::nullopt;
    }
    const auto in = [](const std::vector<cameraunlock::memory::Range>& ranges, std::uintptr_t at) {
        for (const cameraunlock::memory::Range& r : ranges)
            if (r.Contains(at)) return true;
        return false;
    };
    std::map<std::uint32_t, int> slots;
    std::map<std::int32_t, int> callers;
    std::map<std::uintptr_t, int> globals;
    for (const Code& c : code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0x30; i + 0x30 + 7 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if (p[0] != 0x4C || p[1] != 0x8D || p[2] != 0x05) continue;
            if (!tags.count(c.range.begin + i + 7 + I32(p + 3))) continue;
            std::optional<std::uint32_t> slot;
            std::optional<std::int32_t> caller;
            std::size_t call = 0;
            int base = -1;
            for (std::size_t j = i - 0x10; j + 6 <= i; ++j) {
                const std::uint8_t* q = c.bytes.data() + j;
                if (q[0] == 0x41 && q[1] == 0xB9) caller = I32(q + 2);
            }
            for (std::size_t j = i + 7; j < i + 0x20; ++j) {
                const std::uint8_t* q = c.bytes.data() + j;
                if (q[0] == 0x41 && q[1] == 0xB9) caller = I32(q + 2);
                // call [reg+disp32], any base but rsp (rm 4 takes a SIB byte);
                // rm 5 with mod 10 is [rbp+disp32], or r13 with REX.B.
                if (q[0] == 0xFF && (q[1] & 0xF8) == 0x90 && (q[1] & 7) != 4) {
                    slot = U32(q + 2);
                    base = q[1] & 7;
                    call = j;
                    break;
                }
                if (q[0] == 0x41 && q[1] == 0xFF && (q[2] & 0xF8) == 0x90 && (q[2] & 7) != 4) {
                    slot = U32(q + 3);
                    base = 8 + (q[2] & 7);
                    call = j;
                    break;
                }
            }
            if (!slot) continue;
            // The register called through holds the world's vtable: its last
            // load before the call is `mov reg, [rcx]` (REX.W, plus REX.R for
            // r8-r15; mod 00, rm 001).
            const std::uint8_t rex = base >= 8 ? 0x4C : 0x48;
            const std::uint8_t modrm = static_cast<std::uint8_t>(((base & 7) << 3) | 1);
            std::optional<std::size_t> vtableLoad;
            for (std::size_t j = i - 0x30; j + 3 <= call; ++j) {
                const std::uint8_t* q = c.bytes.data() + j;
                if (q[0] == rex && q[1] == 0x8B && q[2] == modrm) vtableLoad = j;
            }
            if (!vtableLoad) continue;
            // And rcx's last load before that is the world, from a module global.
            std::uintptr_t global = 0;
            for (std::size_t j = i - 0x30; j + 7 <= *vtableLoad; ++j) {
                const std::uint8_t* q = c.bytes.data() + j;
                if (q[0] == 0x48 && q[1] == 0x8B && q[2] == 0x0D) global = c.range.begin + j + 7 + I32(q + 3);
            }
            if (!global || !in(module.writable, global)) continue;
            ++slots[*slot];
            ++globals[global];
            if (caller) ++callers[*caller];
        }
    }
    if (slots.empty()) {
        why = "no call through a world's vtable, the world loaded from a module global, hands over a "
              "RayWorldIntersection name tag";
        return std::nullopt;
    }
    if (slots.size() != 1) {
        why = "the tagged ray queries call " + std::to_string(slots.size()) + " different vtable slots";
        return std::nullopt;
    }
    // The key most of the calls agree on; none when two are as common.
    const auto most = [](const auto& counts) {
        std::optional<typename std::decay_t<decltype(counts)>::key_type> best;
        int top = 0, next = 0;
        for (const auto& [key, count] : counts) {
            if (count > top) {
                next = top;
                top = count;
                best = key;
            } else if (count > next) {
                next = count;
            }
        }
        return top > next ? best : std::nullopt;
    };
    const auto global = most(globals);
    if (!global) {
        why = "two globals load the world for the tagged ray queries equally often";
        return std::nullopt;
    }
    if (callers.empty()) {
        why = "no tagged ray query hands a caller in r9d";
        return std::nullopt;
    }
    const auto caller = most(callers);
    if (!caller) {
        why = "the tagged ray queries hand " + std::to_string(callers.size()) +
              " different callers in r9d, none more often than the rest";
        return std::nullopt;
    }
    return PhysicalWorld{*global, slots.begin()->first, *caller};
}

}  // namespace

bool TagsRayQueries(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) { return !RwiTags(mem, module).empty(); }

// CryEngine 2 calls the query with its arguments one by one, the tag the
// twelfth ([rsp+0x58]) and the caller the fourteenth ([rsp+0x68]), and each
// module reaches the world through its gEnv pointer (Crysis CryGame.dll RVA
// 0x33D88-0x33DB3):
//   lea r12, [tag]; ...; mov [rsp+0x58], r12; ...; mov rax, [rip+gEnv];
//   mov rcx, [rax+0x58]; ...; mov rax, [rcx]; call [rax+0xE8]
// Each call is followed in a straight line from its tag's lea, at most 64
// instructions and none of them a direct call, a jump or a return; it counts
// when the tag reaches [rsp+0x58], rcx is loaded from a field of what a module
// global points to and still holds it, and the call goes through the register
// last loaded from [rcx]. Every such call must name the same slot, global and
// field; the caller is the immediate most of them store (the script system's
// calls store 1), and calls that store a register are not counted for it.
std::optional<PhysicalWorld> PhysicalWorldThroughEnv(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::string& why) {
    const std::vector<Code> code = ReadCode(mem, module);
    const std::set<std::uintptr_t> tags = RwiTags(mem, module);
    if (tags.empty()) {
        why = "no \"RayWorldIntersection(<module>)\" name tag";
        return std::nullopt;
    }
    const auto writable = [&](std::uintptr_t at) {
        for (const cameraunlock::memory::Range& w : module.writable)
            if (w.Contains(at)) return true;
        return false;
    };
    std::map<std::tuple<std::uint32_t, std::uintptr_t, std::uint32_t>, int> calls;
    std::map<std::int32_t, int> callers;
    std::map<std::uintptr_t, std::vector<std::uintptr_t>> refs = LeasOf(code, tags);
    for (const auto& [tag, leas] : refs)
        for (const std::uintptr_t lea : leas) {
            Insn first;
            if (!Decode(At(code, lea, 16), lea, first)) continue;
            std::set<int> tagRegs{RegField(first.h)};
            std::map<int, std::uintptr_t> env;
            std::optional<std::pair<std::uintptr_t, std::uint32_t>> world;
            std::optional<std::int32_t> caller;
            // The caller is often stored ahead of the tag's lea: the last
            // `mov dword [rsp+0x68], imm32` there, unless a register store to
            // the same slot (`mov [rsp+0x68], r32`) comes after it. The bytes
            // read start past the last int3 in them, the padding ahead of the
            // function, so another function's store is not taken.
            if (const std::uint8_t* before = At(code, lea - 0x40, 0x40)) {
                std::size_t start = 0;
                for (std::size_t j = 0; j < 0x40; ++j)
                    if (before[j] == 0xCC) start = j + 1;
                for (std::size_t j = start; j + 4 <= 0x40; ++j) {
                    const std::uint8_t* q = before + j;
                    if (j + 8 <= 0x40 && q[0] == 0xC7 && q[1] == 0x44 && q[2] == 0x24 && q[3] == 0x68)
                        caller = I32(q + 4);
                    else if (q[0] == 0x89 && (q[1] & 0xC7) == 0x44 && q[2] == 0x24 && q[3] == 0x68)
                        caller.reset();
                }
            }
            // The register last loaded from [rcx] while rcx held the world.
            std::optional<int> vtable;
            bool tagged = false;
            std::uintptr_t ip = lea + first.h.len;
            for (int n = 0; n < 64; ++n) {
                Insn insn;
                if (!Decode(At(code, ip, 16), ip, insn)) break;
                const hde64s& h = insn.h;
                ip += h.len;
                if (OneByte(h, 0xE8) || EndsStraightLine(h)) break;
                const std::optional<MemRef> mem0 = BaseDisp(h);
                if (OneByte(h, 0xFF) && h.modrm_reg == 2) {
                    if (tagged && world && vtable && mem0 && mem0->base == *vtable && mem0->disp > 0) {
                        ++calls[{static_cast<std::uint32_t>(mem0->disp), world->first, world->second}];
                        if (caller) ++callers[*caller];
                    }
                    break;
                }
                if (h.rex_w && OneByte(h, 0x89) && Is(mem0, kRsp, 0x58) && tagRegs.count(RegField(h))) tagged = true;
                if (!h.rex_w && OneByte(h, 0xC7) && Is(mem0, kRsp, 0x68)) caller = static_cast<std::int32_t>(h.imm.imm32);
                if (!h.rex_w && OneByte(h, 0x89) && Is(mem0, kRsp, 0x68)) caller.reset();
                const std::uint32_t written = Writes(h);
                if (vtable && (written & (1u << *vtable))) vtable.reset();
                if (h.rex_w && OneByte(h, 0x8B) && RipTarget(insn) && writable(*RipTarget(insn))) {
                    tagRegs.erase(RegField(h));
                    env[RegField(h)] = *RipTarget(insn);
                    if (RegField(h) == kRcx) world.reset();
                    continue;
                }
                if (h.rex_w && OneByte(h, 0x8B) && RegField(h) == kRcx && mem0 && env.count(mem0->base) && mem0->disp > 0) {
                    world = {env[mem0->base], static_cast<std::uint32_t>(mem0->disp)};
                    env.erase(kRcx);
                    tagRegs.erase(kRcx);
                    continue;
                }
                if (world && LoadsFrom(h, RegField(h), kRcx, 0)) {
                    vtable = RegField(h);
                    env.erase(RegField(h));
                    tagRegs.erase(RegField(h));
                    continue;
                }
                if (const auto mov = MovRegReg(h)) {
                    if (tagRegs.count(mov->second)) tagRegs.insert(mov->first);
                    else tagRegs.erase(mov->first);
                    if (env.count(mov->second)) env[mov->first] = env[mov->second];
                    else env.erase(mov->first);
                    if (mov->first == kRcx) world.reset();
                    continue;
                }
                if (written & (1u << kRcx)) world.reset();
                EraseWritten(env, h);
                EraseWritten(tagRegs, h);
            }
        }
    if (calls.empty()) {
        why = "no tagged ray query passes its tag as the twelfth argument and calls a world read through a module global";
        return std::nullopt;
    }
    if (calls.size() != 1) {
        why = "the tagged ray queries name " + std::to_string(calls.size()) + " different slots, globals or fields";
        return std::nullopt;
    }
    const Tally<std::int32_t> tally = Count(callers);
    if (tally.most == 0 || tally.most == tally.next) {
        why = "the tagged ray queries store no caller as an immediate more often than any other (";
        for (const auto& [value, count] : callers) why += std::to_string(value) + ": " + std::to_string(count) + " ";
        why += "of " + std::to_string(calls.begin()->second) + " calls)";
        return std::nullopt;
    }
    const auto& [slot, global, field] = calls.begin()->first;
    PhysicalWorld w{global, slot, tally.best};
    w.envOffset = field;
    w.flatArgs = true;
    return w;
}

namespace {

// The camera-space branch reads its node's offset pointer around a call to
// GetViewCamera: `cmp qword [node+offset], 0` just ahead of the call, then
// `mov reg, [node+offset]` after it, with no branch between the call and the
// load. Prey has one such call (0x97456f).
struct BodySite {
    std::uintptr_t call = 0;
    int node = -1;
    std::int32_t offset = 0;
};

std::vector<BodySite> BodySites(const std::vector<Code>& code, std::uint32_t getSlot) {
    std::vector<BodySite> out;
    for (const Code& c : code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0x20; i + 6 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if (p[0] != 0xFF || p[1] != 0x90 || U32(p + 2) != getSlot) continue;
            const std::uintptr_t call = c.range.begin + i;
            std::optional<MemRef> checked;
            for (std::uintptr_t start = call - 0x20; start < call && !checked; ++start) {
                Insn first;
                if (!Decode(At(code, start, 16), start, first)) continue;
                const hde64s& h = first.h;
                if (!h.rex_w || h.opcode != 0x83 || h.modrm_reg != 7 || h.imm.imm8 != 0) continue;
                const std::optional<MemRef> m = BaseDisp(h);
                if (!m) continue;
                std::uintptr_t at = start + h.len;
                while (at < call) {
                    Insn next;
                    if (!Decode(At(code, at, 16), at, next)) break;
                    at += next.h.len;
                }
                if (at == call) checked = m;
            }
            if (!checked) continue;
            std::uintptr_t at = call + 6;
            for (int k = 0; k < 40; ++k) {
                Insn insn;
                if (!Decode(At(code, at, 16), at, insn) || EndsStraightLine(insn.h)) break;
                at += insn.h.len;
                if (insn.h.rex_w && OneByte(insn.h, 0x8B) && Is(BaseDisp(insn.h), checked->base, checked->disp)) {
                    out.push_back({call, checked->base, checked->disp});
                    break;
                }
            }
        }
    }
    return out;
}

std::optional<CameraSpaceBody> FindCameraSpaceBody(const std::vector<Code>& code, const cameraunlock::memory::CodeMap& map, std::uint32_t getSlot,
                                                    std::uintptr_t base, std::string& why) {
    const std::vector<BodySite> sites = BodySites(code, getSlot);
    if (sites.size() != 1) {
        why = sites.empty() ? "no GetViewCamera call sits between a null check and a load of one node field"
                            : std::to_string(sites.size()) + " GetViewCamera calls sit between a null check and a load of one node field";
        return std::nullopt;
    }
    const BodySite& site = sites.front();
    const std::uintptr_t root = map.RootOf(site.call);
    if (!root) {
        why = "the call at " + Hex(site.call - base) + " is in no function the unwind table knows";
        return std::nullopt;
    }
    const std::optional<std::vector<Insn>> listed = Listing(code, map, root);
    if (!listed) {
        why = "the function at " + Hex(root - base) + " does not decode";
        return std::nullopt;
    }
    const std::vector<Insn>& listing = *listed;

    // The node is the first argument and the entity the second, each kept in a
    // register of its own from the prologue on.
    int entity = -1;
    bool nodeIsThis = false;
    for (std::size_t k = 0; k < listing.size() && k < 24; ++k)
        if (const auto mov = MovRegReg(listing[k].h)) {
            if (mov->second == kRcx && mov->first == site.node) nodeIsThis = true;
            if (mov->second == kRdx && entity < 0) entity = mov->first;
        }
    if (!nodeIsThis || entity < 0) {
        why = "the function at " + Hex(root - base) + " does not keep its first two arguments from the prologue on";
        return std::nullopt;
    }

    // The camera-space bit: `movzx r, byte [node+flags]; shr r8, s; and r8, 1`.
    std::set<std::pair<std::int32_t, int>> flags;
    for (std::size_t k = 0; k < listing.size(); ++k) {
        const hde64s& h = listing[k].h;
        if (!TwoByte(h, 0xB6)) continue;
        const std::optional<MemRef> m = BaseDisp(h);
        if (!m || m->base != site.node) continue;
        const int reg = RegField(h);
        int shift = -1;
        for (std::size_t j = k + 1; j < listing.size() && j < k + 5; ++j) {
            const hde64s& g = listing[j].h;
            if (g.modrm_mod != 3 || RmField(g) != reg) continue;
            if (OneByte(g, 0xD0) && g.modrm_reg == 5) shift = 1;
            else if (OneByte(g, 0xC0) && g.modrm_reg == 5) shift = g.imm.imm8;
            else if (OneByte(g, 0x80) && g.modrm_reg == 4 && g.imm.imm8 == 1 && shift >= 0 && shift < 8) {
                flags.insert({m->disp, shift});
                break;
            }
        }
    }
    if (flags.size() != 1) {
        why = "the function at " + Hex(root - base) + " tests " + std::to_string(flags.size()) +
              " single bits of a node byte, not one";
        return std::nullopt;
    }

    // The entity's world matrix: `mov rax, [entity]; mov rcx, entity; call
    // [rax+slot]`, whose result is read as floats from +0 and +4.
    std::set<std::int32_t> slots;
    for (std::size_t k = 0; k < listing.size(); ++k) {
        const hde64s& h = listing[k].h;
        if (!h.rex_w || !OneByte(h, 0x8B) || RegField(h) != kRax || !Is(BaseDisp(h), entity, 0)) continue;
        bool thisSet = false;
        for (std::size_t j = k + 1; j < listing.size() && j < k + 10; ++j) {
            const hde64s& g = listing[j].h;
            if (const auto mov = MovRegReg(g); mov && mov->first == kRcx) thisSet = mov->second == entity;
            if (!OneByte(g, 0xFF) || g.modrm_reg != 2) continue;
            const std::optional<MemRef> callee = BaseDisp(g);
            if (!thisSet || !callee || callee->base != kRax) break;
            std::set<std::int32_t> read;
            for (std::size_t r = j + 1; r < listing.size() && r < j + 8; ++r) {
                const hde64s& f = listing[r].h;
                if (f.p_rep == 0xF3 && TwoByte(f, 0x10))
                    if (const std::optional<MemRef> src = BaseDisp(f); src && src->base == kRax) read.insert(src->disp);
            }
            if (read.count(0) && read.count(4)) slots.insert(callee->disp);
            break;
        }
    }
    if (slots.size() != 1) {
        why = "the function at " + Hex(root - base) + " reads a matrix from " + std::to_string(slots.size()) +
              " entity getters, not one";
        return std::nullopt;
    }
    CameraSpaceBody body;
    body.render = root;
    body.flags = static_cast<std::uint32_t>(flags.begin()->first);
    body.flagMask = static_cast<std::uint8_t>(1u << flags.begin()->second);
    body.offset = static_cast<std::uint32_t>(site.offset);
    body.worldTmSlot = static_cast<std::uint32_t>(*slots.begin());
    // BodySites matched the call as `call [rax + getSlot]`, six bytes.
    body.viewCameraReturn = site.call + 6;
    return body;
}

// Where code takes the address of the NUL-terminated text `name` in the
// module's constant data, as the roots of the functions doing it. The byte
// ahead of the text must not continue a name ("CSystem::Render" inside
// "XCSystem::Render"); it need not be a NUL, as KCD2 pads the string with 0xFB.
// The data is read a page at a time: in a running game a page in the
// constant ranges may not be readable, and text touching one is not matched.
std::set<std::uintptr_t> FunctionsNaming(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& map,
                                         const std::vector<Code>& code, const std::string& name,
                                         std::size_t& unreadablePages) {
    constexpr std::uintptr_t kPage = 0x1000;
    std::set<std::uintptr_t> at;
    for (const cameraunlock::memory::Range& r : module.readonly) {
        std::vector<std::uint8_t> bytes(r.end - r.begin);
        std::vector<bool> readable(bytes.size());
        for (std::uintptr_t page = r.begin; page < r.end;) {
            const std::uintptr_t end = std::min<std::uintptr_t>((page & ~(kPage - 1)) + kPage, r.end);
            if (mem.Read(page, bytes.data() + (page - r.begin), end - page))
                std::fill(readable.begin() + (page - r.begin), readable.begin() + (end - r.begin), true);
            else
                ++unreadablePages;
            page = end;
        }
        for (std::size_t i = 0; i + name.size() + 1 <= bytes.size(); ++i) {
            if (!readable[i] || !readable[i + name.size()] || bytes[i + name.size()] != 0 ||
                std::memcmp(bytes.data() + i, name.data(), name.size()) != 0)
                continue;
            if (i > 0) {
                if (!readable[i - 1]) continue;
                const unsigned char before = bytes[i - 1];
                if (std::isalnum(before) || before == '_' || before == ':') continue;
            }
            at.insert(r.begin + i);
        }
    }
    std::set<std::uintptr_t> roots;
    for (const auto& [text, leas] : LeasOf(code, at))
        for (const std::uintptr_t lea : leas)
            if (const std::uintptr_t root = map.RootOf(lea)) roots.insert(root);
    return roots;
}

// What SetFrustum's walk knows a register holds: its width or height
// argument, either converted to a float (the width maybe divided by the pixel
// aspect ratio on the way), the width over the height, a FOV, or a 0.5
// constant.
enum class Holds : std::uint8_t { Nothing, Width, Height, WidthF, HeightF, Ratio, Fov, Half };

// An xmm register's content; a FOV carries the generation it was made in.
struct Xmm {
    Holds holds = Holds::Nothing;
    int generation = 0;
};

struct FrustumFields {
    std::uint32_t fov = 0;
    std::uint32_t ratio = 0;
};

bool Branch(const hde64s& h) {
    return (h.opcode >= 0x70 && h.opcode <= 0x7F) || (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F);
}

// The xmm register an SSE instruction writes, or nothing when it writes none
// (a store into memory, a compare, a move into a general register, or no SSE
// instruction at all).
std::optional<int> XmmWritten(const hde64s& h) {
    if (h.opcode != 0x0F || !(h.flags & F_MODRM)) return std::nullopt;
    const std::uint8_t o = h.opcode2;
    const bool regs = h.modrm_mod == 3;
    if (o == 0xD6 && h.p_rep) return h.p_rep == 0xF3 ? std::optional<int>(RegField(h)) : std::nullopt;
    if (o == 0x11 || o == 0x29 || o == 0x7F || o == 0xD6 || o == 0x13 || o == 0x17 || o == 0x2B || o == 0xE7 ||
        (o == 0x7E && h.p_66))
        return regs && !(o == 0x7E && h.p_66) ? std::optional<int>(RmField(h)) : std::nullopt;
    if (o == 0x2E || o == 0x2F || o == 0x2C || o == 0x2D || o == 0x50 || o == 0xC5 || o == 0xD7) return std::nullopt;
    if (o >= 0x71 && o <= 0x73) return h.p_66 ? std::optional<int>(RmField(h)) : std::nullopt;
    if ((o >= 0x10 && o <= 0x17) || (o >= 0x28 && o <= 0x2F) || (o >= 0x51 && o <= 0x7F) || o == 0xC2 ||
        (o >= 0xC4 && o <= 0xC6) || o >= 0xD0)
        return RegField(h);
    return std::nullopt;
}

// What the walk knows at one point of SetFrustum's code: what each register
// holds, and which general registers hold the camera.
struct WalkState {
    std::array<Holds, 16> gpr{};
    std::array<Xmm, 16> xmm{};
    std::set<int> self{kRcx};
};

bool Loops(const hde64s& h) { return h.opcode >= 0xE0 && h.opcode <= 0xE3; }

// CCamera::SetFrustum(this, int width, int height, float fov, ...), walked
// through its head part and the cold code its branches go to: the field it
// stores the FOV drawn with in, and the one it stores width / height in.
// Nothing, with `why` set, when the function is not of that shape.
// The FOV comes in xmm3 and is halved (mulss xmm3 by a 0.5 constant, read
// straight from the constant data or loaded into a register first, as KCD2
// does) for the projection's tangent. Both Kingdom Come games first store it
// as asked at +0x34, then may replace it with what a call returns: KCD2
// inline, past a je, KCD1 in a cold part a jne goes to. A call's result is a
// FOV of a new generation, and where two paths meet a register holding two
// generations holds a third. The field drawn with is the one field stored
// from the generation that is halved: +0x30 in all three (Prey stores xmm3
// once, there, and a constant at +0x34). A halved xmm3 that is no FOV, the
// halved generation stored into two fields or put anywhere else, refuses.
// The ratio is the one quotient of the float width over the float height
// stored into the camera (KCD1 0x30099c, KCD2 0x53909c, Prey 0x2167e0: +0x40,
// beside the width +0x38 and height +0x3C as ints).
// The walk SetFrustumFields makes: the state it keeps across SetFrustum's
// code, the paths that meet ahead of it and what has been stored.
class FrustumWalk {
public:
    FrustumWalk(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& map, const std::vector<Code>& code, cameraunlock::memory::Range part, std::string& why)
        : mem_(mem), map_(map), code_(code), part_(part), why_(why) {
        w_.gpr[kRdx] = Holds::Width;
        w_.gpr[kR8] = Holds::Height;
        w_.xmm[3] = {Holds::Fov, generation_};
    }

    std::optional<FrustumFields> Run() {
        for (std::uintptr_t at = part_.begin; at < part_.end;) {
            if (const auto j = joins_.find(at); j != joins_.end()) {
                Merge(w_, j->second);
                joins_.erase(j);
            }
            Insn insn;
            if (!Decode(At(code_, at, 16), at, insn)) {
                why_ = "does not decode at " + Off(at);
                return std::nullopt;
            }
            at += insn.h.len;
            const hde64s& h = insn.h;
            if (Branch(h)) {
                const std::optional<std::uintptr_t> target = JumpTarget(insn);
                if (!target) {
                    why_ = "branches at " + Off(insn.at) + " to where it does not say";
                    return std::nullopt;
                }
                if (!(part_.Contains(*target) ? JoinAt(*target, w_, insn.at) : Cold(*target, insn.at))) return std::nullopt;
                continue;
            }
            if ((EndsStraightLine(h) && at != part_.end) || Loops(h)) {
                why_ = "leaves at " + Off(insn.at) + ", ahead of its jump to UpdateFrustum";
                return std::nullopt;
            }
            if (!Step(w_, insn)) return std::nullopt;
        }
        return Fields();
    }

private:
    std::string Off(std::uintptr_t at) const { return "+" + Hex(at - part_.begin); }

    bool Half(const Insn& i) const {
        float factor = 0;
        const std::optional<std::uintptr_t> constant = RipTarget(i);
        return constant && mem_.Read(*constant, &factor, sizeof(factor)) && factor == 0.5f;
    }

    // Registers holding the same two generations on the two paths hold one
    // value, and get one generation.
    void Merge(WalkState& into, const WalkState& other) {
        std::map<std::pair<int, int>, int> met;
        for (int r = 0; r < 16; ++r) {
            if (into.gpr[r] != other.gpr[r]) into.gpr[r] = Holds::Nothing;
            Xmm& x = into.xmm[r];
            const Xmm& y = other.xmm[r];
            if (x.holds == y.holds && x.generation == y.generation) continue;
            if (x.holds != Holds::Fov || y.holds != Holds::Fov) {
                x = {};
                continue;
            }
            const auto [it, added] = met.try_emplace({x.generation, y.generation}, 0);
            if (added) it->second = ++generation_;
            x = {Holds::Fov, it->second};
        }
        for (auto it = into.self.begin(); it != into.self.end();)
            it = other.self.count(*it) ? std::next(it) : into.self.erase(it);
    }

    bool JoinAt(std::uintptr_t target, const WalkState& s, std::uintptr_t from) {
        if (target <= from) {
            why_ = "goes back at " + Off(from);
            return false;
        }
        if (const auto j = joins_.find(target); j != joins_.end()) Merge(j->second, s);
        else joins_.emplace(target, s);
        return true;
    }

    bool Step(WalkState& s, const Insn& insn) {
        const hde64s& h = insn.h;
        const std::optional<MemRef> to = (h.flags & F_MODRM) && h.modrm_mod != 3 ? BaseDisp(h) : std::nullopt;
        const bool intoSelf = to && s.self.count(to->base) && StoreWidth(h);
        if (intoSelf && to->disp < 0) {
            why_ = "stores at a negative offset from the camera at " + Off(insn.at);
            return false;
        }
        if (intoSelf && OneByte(h, 0x89) && !h.rex_w && !h.p_66) {
            if (s.gpr[RegField(h)] == Holds::Width) widths_.insert(to->disp);
            if (s.gpr[RegField(h)] == Holds::Height) heights_.insert(to->disp);
            return true;
        }
        if (intoSelf && TwoByte(h, 0x11) && h.p_rep == 0xF3) {
            const Xmm& from = s.xmm[RegField(h)];
            if (from.holds == Holds::Ratio) ratios_.insert(to->disp);
            if (from.holds == Holds::Fov) fovStores_[from.generation].insert(to->disp);
            return true;
        }
        // A FOV put anywhere but the camera (the stack, a general register)
        // may come back into a field the walk cannot see it reach.
        const bool xmmOut = h.opcode == 0x0F && (h.flags & F_MODRM) &&
                            (((h.opcode2 == 0x11 || h.opcode2 == 0x29 || h.opcode2 == 0xD6 || h.opcode2 == 0x7F) &&
                              h.modrm_mod != 3) ||
                             (h.opcode2 == 0x7E && h.p_66));
        if (xmmOut && s.xmm[RegField(h)].holds == Holds::Fov) spilled_.insert(s.xmm[RegField(h)].generation);
        if (OneByte(h, 0xE8) || IndirectCall(h)) {
            for (const int r : kVolatileRegs) s.gpr[r] = Holds::Nothing;
            for (int r = 0; r < 6; ++r) s.xmm[r] = {};
            // What a call returns may be the replaced FOV.
            s.xmm[0] = {Holds::Fov, ++generation_};
            KillVolatile(s.self);
            return true;
        }
        if (h.opcode == 0x0F && (h.flags & F_MODRM) && !StepSse(s, insn)) return false;
        if ((OneByte(h, 0x89) || OneByte(h, 0x8B)) && h.modrm_mod == 3 && !h.p_66) {
            const bool toRm = OneByte(h, 0x89);
            const int dst = toRm ? RmField(h) : RegField(h), from = toRm ? RegField(h) : RmField(h);
            s.gpr[dst] = s.gpr[from];
        } else {
            const std::uint32_t written = Writes(h);
            for (int r = 0; r < 16; ++r)
                if ((written >> r) & 1) s.gpr[r] = Holds::Nothing;
        }
        if (const auto mov = MovRegReg(h)) {
            if (s.self.count(mov->second)) s.self.insert(mov->first);
            else s.self.erase(mov->first);
            return true;
        }
        EraseWritten(s.self, h);
        return true;
    }

    // An SSE form's effect on the xmm registers: the width and height
    // converted to floats, their quotient, the FOV halved once.
    bool StepSse(WalkState& s, const Insn& insn) {
        const hde64s& h = insn.h;
        const std::uint8_t o = h.opcode2;
        const int reg = RegField(h);
        const bool regs = h.modrm_mod == 3;
        const Xmm src = regs ? s.xmm[RmField(h)] : Xmm{};
        const auto converted = [](Holds g) {
            return Xmm{g == Holds::Width ? Holds::WidthF : g == Holds::Height ? Holds::HeightF : Holds::Nothing, 0};
        };
        if (o == 0x10 && h.p_rep == 0xF3 && !regs) {
            s.xmm[reg] = {Half(insn) ? Holds::Half : Holds::Nothing, 0};
        } else if ((o == 0x28 && !h.p_rep) || (o == 0x10 && h.p_rep == 0xF3)) {
            s.xmm[reg] = src;
        } else if ((o == 0x11 || o == 0x29) && regs) {
            s.xmm[RmField(h)] = s.xmm[reg];
        } else if (o == 0x6E && h.p_66) {
            s.xmm[reg] = {regs ? s.gpr[RmField(h)] : Holds::Nothing, 0};
        } else if (o == 0x5B && !h.p_66 && !h.p_rep) {
            s.xmm[reg] = converted(src.holds);
        } else if (o == 0x2A && h.p_rep == 0xF3) {
            s.xmm[reg] = converted(regs && !h.rex_w ? s.gpr[RmField(h)] : Holds::Nothing);
        } else if (o == 0x5E && h.p_rep == 0xF3) {
            s.xmm[reg] = {s.xmm[reg].holds != Holds::WidthF ? Holds::Nothing
                          : src.holds == Holds::HeightF     ? Holds::Ratio
                          : src.holds == Holds::Nothing     ? Holds::WidthF
                                                            : Holds::Nothing,
                          0};
        } else if (o == 0x59 && h.p_rep == 0xF3 && reg == 3 && !halved_) {
            if (!(regs ? src.holds == Holds::Half : Half(insn))) {
                why_ = "scales xmm3 at " + Off(insn.at) + " by something other than a 0.5 constant";
                return false;
            }
            if (s.xmm[3].holds != Holds::Fov) {
                why_ = "halves xmm3 at " + Off(insn.at) + " when it holds no FOV";
                return false;
            }
            halved_ = s.xmm[3].generation;
            s.xmm[3] = {};
        } else if (const std::optional<int> written = XmmWritten(h)) {
            s.xmm[*written] = {};
        }
        return true;
    }

    // The cold code a branch at `from` goes to, walked from `target` up to its
    // jump back into the head part. Cold code the walk cannot follow refuses,
    // unless the FOV was halved before the branch and no register holds what
    // was halved, so nothing that code stores can be the FOV drawn with. KCD1
    // branches so at 0x300a9f, into a cold part that calls and branches.
    // A second width, height or ratio field stored there goes unseen; it
    // would hold the same value as the one found.
    bool Cold(std::uintptr_t target, std::uintptr_t from) {
        const std::optional<int> halvedBefore = halved_;
        const auto unfollowed = [&](const char* reason) {
            const bool fovHeld = halvedBefore && std::any_of(w_.xmm.begin(), w_.xmm.end(), [&](const Xmm& x) {
                return x.holds == Holds::Fov && x.generation == *halvedBefore;
            });
            if (halvedBefore && !fovHeld) return true;
            why_ = "branches at " + Off(from) + reason;
            return false;
        };
        if (map_.RootOf(target) != part_.begin) return unfollowed(" out of the function");
        const cameraunlock::memory::Range coldPart = map_.PartAt(target);
        WalkState s = w_;
        for (std::uintptr_t at = target;;) {
            Insn insn;
            if (!coldPart.Contains(at) || !Decode(At(code_, at, 16), at, insn))
                return unfollowed(" to code that runs off its part or does not decode");
            at += insn.h.len;
            if (OneByte(insn.h, 0xE9) || OneByte(insn.h, 0xEB)) {
                const std::optional<std::uintptr_t> back = JumpTarget(insn);
                if (!back || !part_.Contains(*back)) return unfollowed(" to code that does not come back to it");
                return JoinAt(*back, s, from);
            }
            if (EndsStraightLine(insn.h) || Loops(insn.h))
                return unfollowed(" to code that branches or leaves before it comes back");
            if (!Step(s, insn)) return false;
        }
    }

    // What the walk found, once it has reached the end of the head part.
    std::optional<FrustumFields> Fields() {
        if (!joins_.empty()) {
            why_ = "branches to " + Off(joins_.begin()->first) + ", which is no instruction it runs";
            return std::nullopt;
        }
        if (widths_.size() != 1 || heights_.size() != 1) {
            why_ = "stores its width argument into " + std::to_string(widths_.size()) + " fields and its height into " +
                   std::to_string(heights_.size());
            return std::nullopt;
        }
        if (ratios_.size() != 1) {
            why_ = "stores the width over the height into " + std::to_string(ratios_.size()) + " fields";
            return std::nullopt;
        }
        if (!halved_) {
            why_ = "never halves its FOV argument in xmm3";
            return std::nullopt;
        }
        if (spilled_.count(*halved_)) {
            why_ = "puts the FOV it halves somewhere other than the camera";
            return std::nullopt;
        }
        const std::set<std::int32_t>& drawn = fovStores_[*halved_];
        if (drawn.size() != 1) {
            std::string fields;
            for (const std::int32_t d : drawn) fields += " +" + Hex(d);
            why_ = "stores the FOV it halves into " + std::to_string(drawn.size()) + " fields" +
                   (fields.empty() ? "" : ":" + fields);
            return std::nullopt;
        }
        return FrustumFields{static_cast<std::uint32_t>(*drawn.begin()), static_cast<std::uint32_t>(*ratios_.begin())};
    }

    const cameraunlock::memory::Memory& mem_;
    const cameraunlock::memory::CodeMap& map_;
    const std::vector<Code>& code_;
    const cameraunlock::memory::Range part_;
    std::string& why_;
    WalkState w_;
    int generation_ = 1;
    std::set<std::int32_t> widths_, heights_, ratios_;
    std::map<int, std::set<std::int32_t>> fovStores_;
    std::set<int> spilled_;
    std::optional<int> halved_;
    std::map<std::uintptr_t, WalkState> joins_;
};

std::optional<FrustumFields> SetFrustumFields(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& map, const std::vector<Code>& code,
                                              cameraunlock::memory::Range part, std::string& why) {
    return FrustumWalk(mem, map, code, part, why).Run();
}

}  // namespace

namespace {

// Every rule after the accessor pair, for one pair: the vtable it sits in, the
// one slot ahead of SetViewCamera holding a function in `renderers`, one
// UpdateFrustum among the functions handed its camera, and the one function
// tail-jumping there that is SetFrustum.
Result FromPair(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& map, const std::vector<Code>& code,
                const Pair& pair, const std::set<std::uintptr_t>& renderers) {
    Discovery d;
    d.viewCamera = pair.camera;
    d.systemVtable = VtableStart(code, pair.slotAt);
    if (!d.systemVtable) return {std::nullopt, "no code takes the address of a vtable ahead of the view camera pair"};
    d.setViewCameraSlot = static_cast<std::uint32_t>(pair.slotAt - d.systemVtable);
    d.getViewCameraSlot = d.setViewCameraSlot + 8;
    d.setViewCamera = mem.Ptr(pair.slotAt);
    std::vector<std::uint32_t> renderSlots;
    for (std::uint32_t slot = 0; slot < d.setViewCameraSlot; slot += 8)
        if (renderers.count(mem.Ptr(d.systemVtable + slot))) renderSlots.push_back(slot);
    if (renderSlots.size() != 1) {
        std::string slots;
        for (const std::uint32_t slot : renderSlots) slots += " +" + Hex(slot);
        return {std::nullopt, std::to_string(renderSlots.size()) + " slots ahead of SetViewCamera hold a function naming "
                                  "\"CSystem::Render\"" + (slots.empty() ? "" : ":" + slots)};
    }
    d.renderSlot = renderSlots.front();
    d.render = mem.Ptr(d.systemVtable + d.renderSlot);

    std::vector<std::uintptr_t> frustum;
    std::string seen;
    const std::optional<std::set<std::uintptr_t>> callees = CameraCallees(code, map, d.getViewCameraSlot);
    if (!callees) return {std::nullopt, "the code after a GetViewCamera call does not decode"};
    for (const std::uintptr_t f : *callees) {
        const std::optional<ThisUse> use = UseOfThis(code, map, f);
        if (!use) return {std::nullopt, "the function at " + Hex(f - module.base) + " given GetViewCamera's camera does not decode"};
        seen += " " + Hex(f - module.base) + " (" + std::to_string(use->basisRead) + "/9 basis, " +
                std::to_string(use->writesPast) + " writes)";
        if (use->basisRead == 9 && use->writesPast >= 20) frustum.push_back(f);
    }
    // Kingdom Come: Deliverance II hands the camera to a second function of that
    // shape. UpdateFrustum is what every camera setter ends in: 34 direct calls
    // there against 7 for the other, so the one with over twice the calls of any
    // other is taken.
    if (frustum.size() > 1) {
        const std::vector<int> calls = DirectCallers(code, frustum);
        std::size_t best = 0;
        for (std::size_t k = 1; k < frustum.size(); ++k)
            if (calls[k] > calls[best]) best = k;
        bool clear = true;
        for (std::size_t k = 0; k < frustum.size(); ++k)
            if (k != best && calls[best] <= 2 * calls[k]) clear = false;
        if (clear) frustum = {frustum[best]};
        else
            for (std::size_t k = 0; k < frustum.size(); ++k) seen += " " + Hex(frustum[k] - module.base) + " called " + std::to_string(calls[k]) + "x;";
    }
    if (frustum.size() != 1)
        return {std::nullopt, std::string(frustum.empty() ? "no" : "more than one") +
                                  " function given GetViewCamera's camera reads its whole basis and rebuilds what follows; "
                                  "candidates:" + seen};
    d.updateFrustum = frustum.front();

    std::vector<std::pair<std::uintptr_t, FrustumFields>> setters;
    std::string notSetters;
    for (const std::uintptr_t site : CallsTo(code, d.updateFrustum)) {
        const cameraunlock::memory::Range part = map.PartAt(site);
        const std::uint8_t* p = At(code, site, 1);
        if (!p || *p != 0xE9 || part.end != site + 5 || map.RootOf(site) != part.begin) continue;
        std::string why;
        if (const std::optional<FrustumFields> f = SetFrustumFields(mem, map, code, part, why)) setters.push_back({part.begin, *f});
        else notSetters += " " + Hex(part.begin - module.base) + " " + why + ";";
    }
    if (setters.size() != 1) {
        std::string many;
        for (const auto& [fn, f] : setters) many += " " + Hex(fn - module.base);
        return {std::nullopt, std::to_string(setters.size()) + " functions ending in a jump to UpdateFrustum are "
                                  "SetFrustum(width, height, fov, ...)" + (many.empty() ? "" : ":" + many) +
                                  (notSetters.empty() ? "" : "; not:" + notSetters)};
    }
    d.setFrustum = setters.front().first;
    d.fovField = setters.front().second.fov;
    d.ratioField = setters.front().second.ratio;
    return {d, {}};
}

}  // namespace

// Kingdom Come: Deliverance II has a second pair of the same shape in another
// class (camera +0x398); only ISystem's passes every rule after it.
Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& map) {
    const std::vector<Code> code = ReadCode(mem, module);

    const std::vector<Pair> pairs = FindAccessorPairs(mem, module, code);
    if (pairs.empty()) return {std::nullopt, "no ISystem SetViewCamera/GetViewCamera pair in this module"};
    // CSystem::Render hands RenderWorld its own name (__FUNCTION__) as the
    // pass's debug name; nothing else in KCD1, KCD2 or Prey names it.
    std::size_t unreadablePages = 0;
    const std::set<std::uintptr_t> renderers =
        FunctionsNaming(mem, module, map, code, "CSystem::Render", unreadablePages);
    if (renderers.empty())
        return {std::nullopt, "no function takes the address of a \"CSystem::Render\" string" +
                                  (unreadablePages ? " (constant data pages unreadable: " +
                                                         std::to_string(unreadablePages) + ")"
                                                   : std::string())};
    std::vector<Discovery> passed;
    std::string why;
    for (const Pair& p : pairs) {
        Result r = FromPair(mem, module, map, code, p, renderers);
        if (r.found) passed.push_back(*r.found);
        else why += " pair at " + Hex(p.slotAt - module.base) + " (camera +" + Hex(p.camera) + "): " + r.why + ";";
    }
    if (passed.size() == 1) {
        passed.front().multiplayer = MultiplayerFlag(mem, module, code, passed.front().multiplayerWhy);
        passed.front().console = FindConsole(Module{mem, module, map, code}, passed.front().consoleWhy);
        passed.front().physicalWorld = FindPhysicalWorld(mem, module, code, passed.front().physicalWorldWhy);
        passed.front().body =
            FindCameraSpaceBody(code, map, passed.front().getViewCameraSlot, module.base, passed.front().bodyWhy);
        return {passed.front(), {}};
    }
    if (passed.empty()) return {std::nullopt, pairs.size() == 1 ? why.substr(why.find(": ") + 2) : "no pair passes:" + why};
    std::string many = "more than one SetViewCamera/GetViewCamera pair passes every rule:";
    for (const Discovery& d : passed) many += " camera +" + Hex(d.viewCamera);
    return {std::nullopt, many};
}

std::vector<std::string> Describe(const Discovery& d, std::uintptr_t base) {
    return {
        "ISystem vtable at RVA " + Hex(d.systemVtable - base) + ", SetViewCamera +" + Hex(d.setViewCameraSlot) +
            ", GetViewCamera +" + Hex(d.getViewCameraSlot),
        "CSystem view camera at +" + Hex(d.viewCamera),
        "ISystem::Render at RVA " + Hex(d.render - base) + ", vtable +" + Hex(d.renderSlot),
        "CCamera::UpdateFrustum at RVA " + Hex(d.updateFrustum - base),
        "CCamera::SetFrustum at RVA " + Hex(d.setFrustum - base) + ": the FOV drawn with at +" + Hex(d.fovField) +
            ", width / height at +" + Hex(d.ratioField),
        d.multiplayer      ? "gEnv->bMultiplayer at RVA " + Hex(d.multiplayer - base)
        : d.multiplayerEnv ? "gEnv->bMultiplayer at +" + Hex(d.multiplayerEnv->offset) + " of another module's gEnv"
                           : "gEnv->bMultiplayer not found (" + d.multiplayerWhy + "); the value multiplayer does not read",
        d.console ? "the console (gEnv->pConsole) at RVA " + Hex(d.console->global - base) + ", GetCVar +" +
                        Hex(d.console->getCVar) + ", ICVar::GetFVal +" + Hex(d.console->getFVal) + ", ICVar::Set(float) +" +
                        Hex(d.console->setFloat)
                  : "the console not found (" + d.consoleWhy + "); [[cvar]] holds stand aside",
        d.physicalWorld && d.physicalWorld->envOffset
            ? "the physical world (gEnv->pPhysicalWorld) at +" + Hex(*d.physicalWorld->envOffset) +
                  " of another module's gEnv, RayWorldIntersection +" + Hex(d.physicalWorld->slot) +
                  " with its arguments one by one, caller " + std::to_string(d.physicalWorld->caller)
        : d.physicalWorld
            ? "the physical world (gEnv->pPhysicalWorld) at RVA " + Hex(d.physicalWorld->global - base) +
                  ", RayWorldIntersection +" + Hex(d.physicalWorld->slot) + ", caller " +
                  std::to_string(d.physicalWorld->caller)
                        : "the physical world not found (" + d.physicalWorldWhy + "); a lean is not kept out of walls",
        d.body ? "the camera-space body render at RVA " + Hex(d.body->render - base) + " (node flag byte +" +
                     Hex(d.body->flags) + " mask " + Hex(d.body->flagMask) + ", offset pointer +" + Hex(d.body->offset) +
                     ", entity world matrix getter +" + Hex(d.body->worldTmSlot) + ", its GetViewCamera call returning to RVA " +
                     Hex(d.body->viewCameraReturn - base) + ")"
               : "no camera-space body render (" + d.bodyWhy + "); a profile's [body] stands aside",
    };
}

}  // namespace uht::cry
