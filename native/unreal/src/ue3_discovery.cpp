// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_discovery.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#if defined(_WIN64)
#include "hde/hde64.h"
#endif
#include <cameraunlock/memory/word_scan.h>

namespace uht::ue3 {
namespace {

struct NativeName {
    std::uintptr_t at = 0;
    std::string name;
    std::string spelled;
    // A NUL ends whatever is before it. Where something else is (Aliens:
    // Colonial Marines keeps a code address right before each native's name,
    // whose high byte is the image's, relocated), it is a name only if a
    // pointer in the module's data points at it.
    bool delimited = true;
};

std::vector<std::uint8_t> Bytes(const cameraunlock::memory::Memory& mem, cameraunlock::memory::Range r) {
    std::vector<std::uint8_t> out(r.end - r.begin);
    if (out.empty() || !mem.Read(r.begin, out.data(), out.size())) out.clear();
    return out;
}

// Where each of `names` is spelled as a whole string in constant data, in
// ASCII ("ULocalPlayerexecDeProject": Blue Estate, Outlast) or UTF-16 with an
// "int" prefix ("intULocalPlayerexecDeProject": Thief).
// With `wholeName` false, a name is matched as the start of a longer one.
std::vector<NativeName> FindNativeNames(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                        const std::vector<std::string>& names, bool wholeName = true) {
    std::vector<NativeName> out;
    for (const cameraunlock::memory::Range& range : module.readonly) {
        const std::vector<std::uint8_t> b = Bytes(mem, range);
        for (const std::size_t width : {std::size_t{1}, std::size_t{2}}) {
            const auto encode = [width](const std::string& s) {
                std::vector<std::uint8_t> e;
                for (const char c : s) {
                    e.push_back(static_cast<std::uint8_t>(c));
                    if (width == 2) e.push_back(0);
                }
                return e;
            };
            const auto nulAt = [&](std::size_t i) {
                for (std::size_t k = 0; k < width; ++k)
                    if (i + k >= b.size() || b[i + k] != 0) return false;
                return true;
            };
            const std::vector<std::uint8_t> intPrefix = encode("int");
            for (const std::string& name : names) {
                const std::vector<std::uint8_t> text = encode(name);
                const std::boyer_moore_horspool_searcher search(text.begin(), text.end());
                for (auto it = b.begin();; ++it) {
                    it = std::search(it, b.end(), search);
                    if (it == b.end()) break;
                    const std::size_t at = static_cast<std::size_t>(it - b.begin());
                    if (at % width || (wholeName && !nulAt(at + text.size()))) continue;
                    std::size_t start = at;
                    bool prefixed = false;
                    if (at >= intPrefix.size() &&
                        std::equal(intPrefix.begin(), intPrefix.end(), b.begin() + static_cast<std::ptrdiff_t>(at - intPrefix.size()))) {
                        start = at - intPrefix.size();
                        prefixed = true;
                    }
                    out.push_back({range.begin + start, name,
                                   std::string(prefixed ? "int" : "") + name + (width == 2 ? " (UTF-16)" : ""),
                                   start < width || nulAt(start - width)});
                }
            }
        }
    }
    return out;
}

}  // namespace

bool LooksLikeUe3(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    const std::vector<NativeName> strings = FindNativeNames(mem, module, {"ULocalPlayerexec"}, false);
    if (strings.empty()) return false;
    std::set<std::uintptr_t> at;
    for (const NativeName& n : strings) at.insert(n.at);
    bool registered = false;
    cameraunlock::memory::ForEachPointer(mem, module.writable, [&](std::uintptr_t, std::uintptr_t value) {
        registered = registered || at.count(value) != 0;
    });
    return registered;
}

std::map<std::string, Native> FindNatives(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                          const std::vector<std::string>& names) {
    std::map<std::string, Native> out;
    const std::vector<NativeName> strings = FindNativeNames(mem, module, names);
    for (const NativeName& n : strings) {
        if (!n.delimited) continue;
        Native& native = out[n.name];
        native.spelled += (native.spelled.empty() ? "" : ", ") + n.spelled;
    }
    std::set<std::uintptr_t> spelledAt;
    cameraunlock::memory::ForEachPointer(mem, module.writable, [&](std::uintptr_t at, std::uintptr_t value) {
        for (const NativeName& n : strings) {
            if (value != n.at) continue;
            Native& native = out[n.name];
            if (!n.delimited && spelledAt.insert(n.at).second)
                native.spelled += (native.spelled.empty() ? "" : ", ") + n.spelled;
            const std::uintptr_t fn = mem.Ptr(at + sizeof(std::uintptr_t));
            if (module.InCode(fn)) native.fns.insert(fn);
            else if (!fn) native.unfilled = true;
        }
    });
    return out;
}

std::string CheckSeed(const LineCheck& check) {
    int times = 0;
    for (const auto& [offset, value] : check.seed)
        if (value == 0x3F800000u && offset >= check.normal + 12) ++times;
    if (times == 1) return {};
    return " seeds " + std::to_string(times) + " dwords of its FCheckResult past Normal with 1.0, not the one Time";
}

// The code analysis below reads x64 code; a 32-bit build has its own in
// ue3_discovery_x86.cpp.
#if defined(_WIN64)

namespace {

// One decoded instruction of a function's root part.
struct Insn {
    std::uintptr_t at = 0;
    hde64s h{};
};

std::vector<Insn> DecodePart(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::Range& part) {
    std::vector<Insn> out;
    const std::vector<std::uint8_t> b = Bytes(mem, part);
    // hde64 may look up to 15 bytes ahead of an instruction's start.
    std::vector<std::uint8_t> padded(b);
    padded.resize(b.size() + 16, 0xCC);
    for (std::size_t i = 0; i < b.size();) {
        Insn insn{part.begin + i, {}};
        const unsigned len = hde64_disasm(padded.data() + i, &insn.h);
        if (!len || (insn.h.flags & F_ERROR)) break;
        out.push_back(insn);
        i += len;
    }
    return out;
}

std::vector<Insn> Decode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t fn) {
    cameraunlock::memory::Range part{};
    for (const cameraunlock::memory::Range& p : code.Parts(fn))
        if (p.begin == fn) part = p;
    return DecodePart(mem, part);
}

std::uintptr_t RelTarget(const Insn& i) {
    return i.at + i.h.len + static_cast<std::int64_t>(static_cast<std::int32_t>(i.h.imm.imm32));
}

// Functions `fn` calls directly or tail-jumps into.
std::set<std::uintptr_t> Callees(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code, std::uintptr_t fn) {
    std::set<std::uintptr_t> out;
    for (const Insn& i : Decode(mem, code, fn)) {
        if (i.h.opcode != 0xE8 && i.h.opcode != 0xE9) continue;
        const std::uintptr_t t = RelTarget(i);
        if (module.InCode(t) && code.RootOf(t) == t && t != fn) out.insert(t);
    }
    return out;
}

constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRbx = 3, kRsp = 4, kRbp = 5, kRsi = 6, kRdi = 7, kR8 = 8, kR9 = 9;
// What a register or stack slot holds: nothing known, or the function's
// third or fourth argument as it arrived.
enum Held : std::uint8_t { kNothing = 0, kArg3 = 3, kArg4 = 4 };

// The general registers an instruction writes, as far as the instructions a
// compiler emits between a function's entry and a call go. A write it misses
// would let a stale argument through; the caller asks for exactly one match.
std::vector<int> Written(const hde64s& h) {
    const int R = h.modrm_reg | (h.rex_r << 3);
    const int M = h.modrm_rm | (h.rex_b << 3);
    const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
    const std::uint8_t op = h.opcode;
    if (op == 0x0F) {
        const std::uint8_t op2 = h.opcode2;
        switch (op2) {
            case 0xB6: case 0xB7: case 0xBE: case 0xBF: case 0xAF: case 0xBC: case 0xBD: case 0xB8:
            case 0x50: case 0x2C: case 0x2D:
                return {R};
            case 0xC0: case 0xC1:
                return reg3 ? std::vector<int>{R, M} : std::vector<int>{R};
            case 0xB0: case 0xB1:
                return reg3 ? std::vector<int>{M, kRax} : std::vector<int>{kRax};
            case 0xA4: case 0xA5: case 0xAC: case 0xAD: case 0xAB: case 0xB3: case 0xBB:
                return reg3 ? std::vector<int>{M} : std::vector<int>{};
            case 0xBA:
                return reg3 && h.modrm_reg >= 5 ? std::vector<int>{M} : std::vector<int>{};
            case 0x31: return {kRax, kRdx};
            case 0xA2: return {kRax, kRbx, kRcx, kRdx};
            case 0x7E: return h.p_66 && reg3 ? std::vector<int>{M} : std::vector<int>{};
            default: break;
        }
        if (op2 >= 0x40 && op2 <= 0x4F) return {R};
        if (op2 >= 0x90 && op2 <= 0x9F) return reg3 ? std::vector<int>{M} : std::vector<int>{};
        if (op2 >= 0xC8 && op2 <= 0xCF) return {(op2 & 7) | (h.rex_b << 3)};
        return {};
    }
    switch (op) {
        case 0x02: case 0x03: case 0x0A: case 0x0B: case 0x12: case 0x13: case 0x1A: case 0x1B:
        case 0x22: case 0x23: case 0x2A: case 0x2B: case 0x32: case 0x33: case 0x63: case 0x8A:
        case 0x8B: case 0x8D: case 0x69: case 0x6B:
            return {R};
        case 0x00: case 0x01: case 0x08: case 0x09: case 0x10: case 0x11: case 0x18: case 0x19:
        case 0x20: case 0x21: case 0x28: case 0x29: case 0x30: case 0x31: case 0x88: case 0x89:
        case 0xC6: case 0xC7: case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: case 0x8F:
            return reg3 ? std::vector<int>{M} : std::vector<int>{};
        case 0x80: case 0x81: case 0x83:
            return reg3 && h.modrm_reg != 7 ? std::vector<int>{M} : std::vector<int>{};
        case 0xF6: case 0xF7:
            if (h.modrm_reg == 2 || h.modrm_reg == 3) return reg3 ? std::vector<int>{M} : std::vector<int>{};
            if (h.modrm_reg >= 4) return op == 0xF6 ? std::vector<int>{kRax} : std::vector<int>{kRax, kRdx};
            return {};
        case 0xFE: case 0xFF:
            return reg3 && h.modrm_reg <= 1 ? std::vector<int>{M} : std::vector<int>{};
        case 0x86: case 0x87:
            return reg3 ? std::vector<int>{R, M} : std::vector<int>{R};
        case 0x04: case 0x05: case 0x0C: case 0x0D: case 0x14: case 0x15: case 0x1C: case 0x1D:
        case 0x24: case 0x25: case 0x2C: case 0x2D: case 0x34: case 0x35: case 0xA0: case 0xA1:
        case 0x98: return {kRax};
        case 0x99: return {kRdx};
        case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
            return {kRdi, kRsi, kRcx, kRax};
        case 0xC9: return {kRbp};
        default: break;
    }
    if (op >= 0x58 && op <= 0x5F) return {(op & 7) | (h.rex_b << 3)};
    if (op >= 0x91 && op <= 0x97) return {kRax, (op & 7) | (h.rex_b << 3)};
    if (op == 0x90 && h.rex_b) return {kRax, 8};
    if (op >= 0xB0 && op <= 0xBF) return {(op & 7) | (h.rex_b << 3)};
    return {};
}

// A memory operand addressed off rsp or rbp alone, as a stack slot key: rsp
// slots relative to rsp at entry, rbp slots as written.
struct Slot {
    bool ok = false;
    std::pair<int, std::int64_t> key;
};

Slot StackSlot(const hde64s& h, std::int64_t rspDelta) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3) return {};
    int base;
    if (h.modrm_rm == 4) {
        if (!(h.flags & F_SIB) || (h.sib_index | (h.rex_x << 3)) != 4) return {};
        base = h.sib_base | (h.rex_b << 3);
        if (h.modrm_mod == 0 && h.sib_base == 5) return {};
    } else {
        if (h.modrm_mod == 0 && h.modrm_rm == 5) return {};  // rip-relative
        base = h.modrm_rm | (h.rex_b << 3);
    }
    if (base != kRsp && base != kRbp) return {};
    const std::int64_t disp = h.modrm_mod == 1   ? static_cast<std::int8_t>(h.disp.disp8)
                              : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32)
                                                 : 0;
    return {true, {base, base == kRsp ? rspDelta + disp : disp}};
}

bool IsCall(const hde64s& h) { return h.opcode == 0xE8 || (h.opcode == 0xFF && h.modrm_reg == 2); }

// The general registers a call may leave changed.
constexpr int kVolatile[] = {kRax, kRcx, kRdx, kR8, kR9, 10, 11};

// Which registers and stack slots hold the function's third and fourth
// arguments as they arrived, followed through register moves and stack
// spills, one instruction at a time from the function's entry.
struct ArgTrack {
    std::array<Held, 16> reg{};
    std::map<std::pair<int, std::int64_t>, Held> stack;
    std::int64_t rspDelta = 0;

    ArgTrack() {
        reg[kR8] = kArg3;
        reg[kR9] = kArg4;
    }

    void Step(const hde64s& h) {
        const int R = h.modrm_reg | (h.rex_r << 3);
        const int M = h.modrm_rm | (h.rex_b << 3);
        const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
        if (IsCall(h)) {
            for (const int r : kVolatile) reg[r] = kNothing;
            return;
        }
        if (h.opcode >= 0x50 && h.opcode <= 0x57) {
            rspDelta -= 8;
            stack[{kRsp, rspDelta}] = reg[(h.opcode & 7) | (h.rex_b << 3)];
            return;
        }
        if (h.opcode >= 0x58 && h.opcode <= 0x5F) {
            const auto it = stack.find({kRsp, rspDelta});
            reg[(h.opcode & 7) | (h.rex_b << 3)] = it == stack.end() ? kNothing : it->second;
            rspDelta += 8;
            return;
        }
        if ((h.opcode == 0x83 || h.opcode == 0x81) && reg3 && M == kRsp && h.rex_w &&
            (h.modrm_reg == 5 || h.modrm_reg == 0)) {
            const std::int64_t imm = h.opcode == 0x83 ? static_cast<std::int8_t>(h.imm.imm8)
                                                      : static_cast<std::int32_t>(h.imm.imm32);
            rspDelta += h.modrm_reg == 5 ? -imm : imm;
            return;
        }
        if (h.opcode == 0x89) {
            if (reg3) {
                reg[M] = h.rex_w ? reg[R] : kNothing;
            } else if (const Slot s = StackSlot(h, rspDelta); s.ok) {
                stack[s.key] = h.rex_w ? reg[R] : kNothing;
            }
            return;
        }
        if (h.opcode == 0x8B) {
            if (reg3) {
                reg[R] = h.rex_w ? reg[M] : kNothing;
            } else if (const Slot s = StackSlot(h, rspDelta); s.ok && h.rex_w) {
                const auto it = stack.find(s.key);
                reg[R] = it == stack.end() ? kNothing : it->second;
            } else {
                reg[R] = kNothing;
            }
            return;
        }
        // A write to the stack through anything else forgets that slot.
        if ((h.opcode == 0xC7 || h.opcode == 0x88 || h.opcode == 0xC6) && !reg3)
            if (const Slot s = StackSlot(h, rspDelta); s.ok) stack.erase(s.key);
        for (const int r : Written(h)) reg[r] = kNothing;
    }
};

// Calls in `fn` that pass on its third and fourth arguments, unchanged, as
// their second and third: rdx and r8 at the call hold what r8 and r9 held at
// entry, followed through register moves and stack spills.
std::vector<Insn> ForwardingCalls(const std::vector<Insn>& body) {
    ArgTrack track;
    std::vector<Insn> out;
    for (const Insn& i : body) {
        if (IsCall(i.h) && track.reg[kRdx] == kArg3 && track.reg[kR8] == kArg4) out.push_back(i);
        track.Step(i.h);
    }
    return out;
}

// The vtable slot of the virtual call body[n], when it is made on the object in
// rcx: call [reg+disp], reg last written by mov reg,[X], and rcx at the call
// still X, or set from it.
std::optional<std::uint32_t> VirtualSlot(const std::vector<Insn>& body, std::size_t n) {
    const hde64s& call = body[n].h;
    if (call.opcode != 0xFF || call.modrm_reg != 2 || (call.modrm_mod != 1 && call.modrm_mod != 2) ||
        call.modrm_rm == 4 || call.modrm_rm == 5)
        return std::nullopt;
    const int vtable = call.modrm_rm | (call.rex_b << 3);
    bool rcxSet = false;  // rcx was written after the vtable load: it must be mov rcx, X
    int rcxFrom = -1;
    for (std::size_t k = n; k-- > 0 && n - k <= 16;) {
        const hde64s& h = body[k].h;
        const int R = h.modrm_reg | (h.rex_r << 3);
        const int M = h.modrm_rm | (h.rex_b << 3);
        const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
        const std::vector<int> written = Written(h);
        if (std::find(written.begin(), written.end(), vtable) != written.end()) {
            if (h.opcode != 0x8B || !h.rex_w || h.modrm_mod != 0 || h.modrm_rm == 4 || h.modrm_rm == 5) return std::nullopt;
            if (rcxSet ? rcxFrom != M : M != kRcx) return std::nullopt;
            const std::int64_t disp = call.modrm_mod == 1 ? static_cast<std::int8_t>(call.disp.disp8)
                                                          : static_cast<std::int32_t>(call.disp.disp32);
            if (disp <= 0 || disp % 8) return std::nullopt;
            return static_cast<std::uint32_t>(disp);
        }
        if (std::find(written.begin(), written.end(), kRcx) != written.end()) {
            if (rcxSet) return std::nullopt;
            if (!reg3 || !h.rex_w || !(h.opcode == 0x8B || h.opcode == 0x89)) return std::nullopt;
            rcxSet = true;
            rcxFrom = h.opcode == 0x8B ? M : R;
        }
    }
    return std::nullopt;
}

// Whether `body` loads or calls through vtable slot `slot`.
bool UsesSlot(const std::vector<Insn>& body, std::uint32_t slot) {
    for (const Insn& i : body) {
        const hde64s& h = i.h;
        if (!(h.flags & F_MODRM) || (h.modrm_mod != 1 && h.modrm_mod != 2) || h.modrm_rm == 4 || h.modrm_rm == 5) continue;
        const std::int64_t disp = h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8)
                                                   : static_cast<std::int32_t>(h.disp.disp32);
        if (disp != slot) continue;
        if ((h.opcode == 0xFF && h.modrm_reg == 2) || (h.opcode == 0x8B && h.rex_w)) return true;
    }
    return false;
}

// A memory operand's base register and displacement, for [reg] and [reg+disp]
// with no index and not rip-relative.
struct BaseDisp {
    int base = -1;
    std::int64_t disp = 0;
};

BaseDisp MemoryOperand(const hde64s& h) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3 || h.modrm_rm == 4 || (h.modrm_mod == 0 && h.modrm_rm == 5)) return {};
    const std::int64_t disp = h.modrm_mod == 1   ? static_cast<std::int8_t>(h.disp.disp8)
                              : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32)
                                                 : 0;
    return {h.modrm_rm | (h.rex_b << 3), disp};
}

// Whether body[from, to) writes `r`, counting what a call may change.
bool WritesBetween(const std::vector<Insn>& body, std::size_t from, std::size_t to, int r) {
    for (std::size_t k = from; k < to; ++k) {
        if (IsCall(body[k].h)) {
            if (std::find(std::begin(kVolatile), std::end(kVolatile), r) != std::end(kVolatile)) return true;
            continue;
        }
        const std::vector<int> w = Written(body[k].h);
        if (std::find(w.begin(), w.end(), r) != w.end()) return true;
    }
    return false;
}

// The instruction before body[n] that last wrote `r`, or n when none in reach.
std::size_t LastWrite(const std::vector<Insn>& body, std::size_t n, int r) {
    for (std::size_t k = n; k-- > 0 && n - k <= 48;)
        if (WritesBetween(body, k, k + 1, r)) return k;
    return n;
}

// Whether body[k] is mov `to`, `from` (64-bit, register to register).
bool MovesRegister(const hde64s& h, int to, int from) {
    const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
    if (!reg3 || !h.rex_w) return false;
    const int R = h.modrm_reg | (h.rex_r << 3);
    const int M = h.modrm_rm | (h.rex_b << 3);
    return (h.opcode == 0x8B && R == to && M == from) || (h.opcode == 0x89 && M == to && R == from);
}

// The ProcessEvent slot of the indirect call body[n] when it is made the way
// a script event is raised on an object: the function to run in rdx straight
// from the call before (FindFunction's result, mov rdx, rax), the object in
// rcx, and the call through that object's vtable, either call [vt+slot] or
// call reg with reg loaded from [vt+slot] earlier (Mass Effect Legendary
// Edition: mov rax,[rdi]; mov rbx,[rax+250h] ... mov rcx,rdi; call rbx).
std::optional<std::uint32_t> EventSlot(const std::vector<Insn>& body, std::size_t n) {
    const hde64s& call = body[n].h;
    if (call.opcode != 0xFF || call.modrm_reg != 2) return std::nullopt;
    const std::size_t rdx = LastWrite(body, n, kRdx);
    if (rdx == n || !MovesRegister(body[rdx].h, kRdx, kRax)) return std::nullopt;
    const std::size_t rax = LastWrite(body, rdx, kRax);
    if (rax == rdx || body[rax].h.opcode != 0xE8) return std::nullopt;
    // Where the vtable slot is read: the call itself, or the load of the register it calls.
    std::size_t slotAt = n;
    BaseDisp slot = MemoryOperand(call);
    if (call.modrm_mod == 3) {
        const int target = call.modrm_rm | (call.rex_b << 3);
        slotAt = LastWrite(body, n, target);
        if (slotAt == n) return std::nullopt;
        const hde64s& load = body[slotAt].h;
        if (load.opcode != 0x8B || !load.rex_w || (load.modrm_reg | (load.rex_r << 3)) != target) return std::nullopt;
        slot = MemoryOperand(load);
    }
    if (slot.base < 0 || slot.disp <= 0 || slot.disp % 8) return std::nullopt;
    const std::size_t vtAt = LastWrite(body, slotAt, slot.base);
    if (vtAt == slotAt) return std::nullopt;
    const hde64s& vt = body[vtAt].h;
    const BaseDisp object = MemoryOperand(vt);
    if (vt.opcode != 0x8B || !vt.rex_w || object.base < 0 || object.disp != 0 ||
        (vt.modrm_reg | (vt.rex_r << 3)) != slot.base)
        return std::nullopt;
    // The object is the one in rcx at the call, unchanged since its vtable was read.
    const std::size_t rcx = LastWrite(body, n, kRcx);
    if (WritesBetween(body, vtAt, n, object.base)) return std::nullopt;
    if (object.base != kRcx && (rcx == n || !MovesRegister(body[rcx].h, kRcx, object.base) || rcx < vtAt))
        return std::nullopt;
    return static_cast<std::uint32_t>(slot.disp);
}

// Indirect calls made with r8 the address of a stack block whose FVector at
// +0 and FRotator at +0xC are copied, right after the call, through the
// registers holding the function's third and fourth arguments: CalcSceneView
// raising the GetPlayerViewPoint event with a copy of its FVector& and
// FRotator& as the parameters, then handing the result back (Mass Effect
// Legendary Edition, all three games: lea r8,[rbp-10h] ... call rbx;
// movsd xmm0,[rbp-10h]; movsd [r13],xmm0 ... movsd xmm0,[rbp-4]; movsd [r15],xmm0).
// Each with its index in `body`.
std::vector<std::size_t> EventCopyCalls(const std::vector<Insn>& body) {
    constexpr std::size_t kCopyWithin = 24;
    using Key = std::pair<int, std::int64_t>;
    ArgTrack track;
    std::array<std::optional<Key>, 16> address{};  // a register holding the address of a stack slot
    std::vector<std::size_t> out;
    for (std::size_t n = 0; n < body.size(); ++n) {
        const hde64s& h = body[n].h;
        if (h.opcode == 0xFF && h.modrm_reg == 2 && address[kR8]) {
            const Key block = *address[kR8];
            ArgTrack after = track;
            after.Step(h);
            std::array<std::optional<Key>, 32> from{};  // general registers 0-15, xmm 16-31
            bool location = false, rotation = false;
            for (std::size_t k = n + 1; k < body.size() && k <= n + kCopyWithin && !(location && rotation); ++k) {
                const hde64s& c = body[k].h;
                if (IsCall(c)) break;
                const int R = c.modrm_reg | (c.rex_r << 3);
                const bool movsd = c.opcode == 0x0F && c.p_rep == 0xF2 && (c.opcode2 == 0x10 || c.opcode2 == 0x11);
                const bool mov32 = (c.opcode == 0x8B || c.opcode == 0x89) && !c.rex_w;
                if ((movsd && c.opcode2 == 0x10) || (mov32 && c.opcode == 0x8B)) {
                    const Slot s = StackSlot(c, after.rspDelta);
                    from[movsd ? 16 + R : R] = s.ok ? std::optional<Key>(s.key) : std::nullopt;
                } else if ((movsd && c.opcode2 == 0x11) || (mov32 && c.opcode == 0x89)) {
                    const BaseDisp to = MemoryOperand(c);
                    const std::optional<Key>& value = from[movsd ? 16 + R : R];
                    if (to.base >= 0 && to.disp == 0 && value && value->first == block.first) {
                        location = location || (after.reg[to.base] == kArg3 && value->second == block.second);
                        rotation = rotation || (after.reg[to.base] == kArg4 && value->second == block.second + 0xC);
                    }
                } else {
                    // Anything else written there no longer holds what was loaded from the block.
                    for (const int r : Written(c)) from[r] = std::nullopt;
                    if (c.opcode == 0x0F && (c.flags & F_MODRM)) from[16 + R] = std::nullopt;
                }
                after.Step(c);
            }
            if (location && rotation) out.push_back(n);
        }
        if (h.opcode == 0x8D && h.rex_w) {
            const Slot s = StackSlot(h, track.rspDelta);
            address[h.modrm_reg | (h.rex_r << 3)] = s.ok ? std::optional<Key>(s.key) : std::nullopt;
        } else if (IsCall(h)) {
            for (const int r : kVolatile) address[r] = std::nullopt;
        } else {
            for (const int r : Written(h)) address[r] = std::nullopt;
        }
        track.Step(h);
    }
    return out;
}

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

// Where no function under the natives hands its FVector& and FRotator& to a
// call: the one that raises the GetPlayerViewPoint event with a copy of them
// (EventCopyCalls), through ProcessEvent's vtable slot.
Result DiscoverEvent(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code,
                     const std::set<std::uintptr_t>& natives, const std::string& spelled) {
    Result result;
    // CalcSceneView -> (the instruction ProcessEvent returns to, its slot when the call reads as an event's)
    std::map<std::uintptr_t, std::pair<std::uintptr_t, std::optional<std::uint32_t>>> found;
    bool several = false;
    for (const std::uintptr_t native : natives)
        for (const std::uintptr_t impl : Callees(mem, module, code, native))
            for (const std::uintptr_t fn : Callees(mem, module, code, impl)) {
                const std::vector<Insn> body = Decode(mem, code, fn);
                const std::vector<std::size_t> calls = EventCopyCalls(body);
                if (calls.empty()) continue;
                several = several || calls.size() > 1;
                const Insn& call = body[calls[0]];
                found[fn] = {call.at + call.h.len, EventSlot(body, calls[0])};
            }
    if (found.size() != 1 || several) {
        result.why = found.empty() ? "no function under " + spelled +
                                         " hands its FVector& and FRotator& to a call, or raises an event with a copy "
                                         "of them and copies the result back"
                                   : "the functions under " + spelled +
                                         " raise more than one event with a copy of their FVector& and FRotator&:";
        for (const auto& [fn, call] : found) result.why += " " + Hex(fn, module.base);
        return result;
    }
    const auto& [csv, call] = *found.begin();
    const auto& [returnTo, slot] = call;
    if (!slot) {
        result.why = "CalcSceneView at " + Hex(csv, module.base) +
                     " raises an event with a copy of its FVector& and FRotator&, and the call returning to " +
                     Hex(returnTo, module.base) +
                     " is not ProcessEvent through the object's vtable with the function the call before it found";
        return result;
    }
    Discovery d;
    d.calcSceneView = csv;
    d.viewPointReturn = returnTo;
    d.viewPointSlot = *slot;
    d.viewPointEvent = true;
    d.natives = spelled;
    result.found = d;
    return result;
}

}  // namespace

ProcessEventSlot FindProcessEventSlot(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    std::map<std::uint32_t, int> votes;
    constexpr std::size_t kChunk = 0x100000, kTail = 64;
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::vector<std::uint8_t> b = Bytes(mem, {at, std::min<std::uintptr_t>(r.end, at + kChunk + kTail)});
            const std::size_t stop = std::min<std::size_t>(b.size(), kChunk);
            for (std::size_t i = 0; i < stop; ++i) {
                if (b[i] != 0xE8 || i + 5 + kTail > b.size()) continue;
                // call FindFunctionChecked, then within a few bytes mov rdx, rax.
                std::size_t mov = 0;
                for (std::size_t j = i + 5; j <= i + 13 && !mov; ++j)
                    if (b[j] == 0x48 && b[j + 1] == 0x8B && b[j + 2] == 0xD0) mov = j + 3;
                if (!mov) continue;
                // The first indirect call after it, call [reg+disp] with no SIB.
                for (std::size_t k = mov; k < mov + 32; ++k) {
                    if (b[k] == 0xE8) break;
                    if (b[k] != 0xFF) continue;
                    const std::uint8_t modrm = b[k + 1];
                    const int mod = modrm >> 6, reg = (modrm >> 3) & 7, rm = modrm & 7;
                    if (reg != 2) continue;
                    if (rm == 4 || (mod != 1 && mod != 2)) break;
                    std::int32_t disp = 0;
                    if (mod == 1) disp = static_cast<std::int8_t>(b[k + 2]);
                    else std::memcpy(&disp, &b[k + 2], 4);
                    if (disp >= 0x40 && disp < 0x2000 && disp % 8 == 0) ++votes[static_cast<std::uint32_t>(disp)];
                    break;
                }
            }
        }
    }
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

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code) {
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
    if (natives.empty()) {
        result.retry = unfilled;
        result.why = unfilled ? "the native table naming " + spelled + " is not filled in yet"
                              : "no native table entry points at " + spelled;
        return result;
    }

    // native -> its implementation -> CalcSceneView, which alone among their
    // callees forwards its FVector& and FRotator& to one call.
    // (fn, return) -> the target of a direct call, or the slot of a virtual one
    std::map<std::pair<std::uintptr_t, std::uintptr_t>, std::pair<std::uintptr_t, std::optional<std::uint32_t>>> found;
    for (const std::uintptr_t native : natives)
        for (const std::uintptr_t impl : Callees(mem, module, code, native))
            for (const std::uintptr_t fn : Callees(mem, module, code, impl)) {
                const std::vector<Insn> body = Decode(mem, code, fn);
                const std::vector<Insn> calls = ForwardingCalls(body);
                if (calls.size() != 1) continue;
                const Insn& call = calls[0];
                std::optional<std::uint32_t> slot;
                if (call.h.opcode != 0xE8)
                    for (std::size_t n = 0; n < body.size(); ++n)
                        if (body[n].at == call.at) slot = VirtualSlot(body, n);
                found[{fn, call.at + call.h.len}] = {call.h.opcode == 0xE8 ? RelTarget(call) : 0, slot};
            }
    if (found.empty()) return DiscoverEvent(mem, module, code, natives, spelled);
    if (found.size() != 1) {
        result.why = std::to_string(found.size()) + " functions under " + spelled +
                     " hand their FVector& and FRotator& to a call:";
        for (const auto& [where, target] : found) result.why += " " + Hex(where.first, module.base);
        return result;
    }
    const auto& [where, call] = *found.begin();
    const auto& [target, slot] = call;
    if (target) {
        if (!module.InCode(target)) {
            result.why = "CalcSceneView at " + Hex(where.first, module.base) + " calls " + Hex(target, module.base) +
                         " for the view point, which is not in the module's code";
            return result;
        }
        result.found = Discovery{where.first, target, where.second, 0, spelled};
        return result;
    }
    if (!slot) {
        result.why = "CalcSceneView at " + Hex(where.first, module.base) +
                     " asks for the view point through an indirect call that is not a virtual call on the controller";
        return result;
    }
    // The slot is taken only when the engine's own script native for
    // GetPlayerViewPoint goes through it too.
    const std::map<std::string, Native> exec = FindNatives(
        mem, module, {"AControllerexecGetPlayerViewPoint", "APlayerControllerexecGetPlayerViewPoint"});
    bool witnessed = false;
    unfilled = false;
    for (const auto& [name, native] : exec) {
        unfilled = unfilled || native.unfilled;
        for (const std::uintptr_t fn : native.fns) {
            witnessed = witnessed || UsesSlot(Decode(mem, code, fn), *slot);
            for (const std::uintptr_t callee : Callees(mem, module, code, fn))
                witnessed = witnessed || UsesSlot(Decode(mem, code, callee), *slot);
        }
    }
    if (!witnessed) {
        result.retry = unfilled;
        result.why = "CalcSceneView at " + Hex(where.first, module.base) + " asks for the view point through vtable slot " +
                     HexOffset(*slot) + ", and execGetPlayerViewPoint " +
                     (unfilled ? "is not filled in yet" : "does not go through that slot");
        return result;
    }
    result.found = Discovery{where.first, 0, where.second, *slot, spelled};
    result.why.clear();
    return result;
}

namespace {

// What a register holds, as far as the line check's call site needs it: an
// address in the stack frame (as an offset from rsp at entry), zero, a value
// loaded from a module global, or something else.
struct Val {
    // Incoming: one of the function's own arguments, as it was handed in.
    enum class Kind { Unknown, Frame, Zero, Global, Incoming } kind = Kind::Unknown;
    std::int64_t value = 0;  // Frame: offset from rsp at entry; Global: the global's address
};

// The base register of a memory operand with no index register; -1 for any other.
int BaseOf(const hde64s& h) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3) return -1;
    if (h.modrm_rm == 4) {
        if (!(h.flags & F_SIB) || (h.sib_index | (h.rex_x << 3)) != 4) return -1;
        if (h.modrm_mod == 0 && h.sib_base == 5) return -1;
        return h.sib_base | (h.rex_b << 3);
    }
    if (h.modrm_mod == 0 && h.modrm_rm == 5) return -1;
    return h.modrm_rm | (h.rex_b << 3);
}

std::int64_t Disp(const hde64s& h) {
    return h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8)
         : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32)
                            : 0;
}

bool RipRelative(const hde64s& h) { return (h.flags & F_MODRM) && h.modrm_mod == 0 && h.modrm_rm == 5; }

// A memory operand's address as a frame offset, when its base is one.
std::optional<std::int64_t> FrameAddress(const hde64s& h, const std::array<Val, 16>& reg) {
    const int base = BaseOf(h);
    if (base < 0 || reg[base].kind != Val::Kind::Frame) return std::nullopt;
    return reg[base].value + Disp(h);
}

// An outgoing argument execTrace stores at [rsp+disp] before a call.
struct Stored {
    Val val;
    bool imm = false;  // a constant written straight to the slot
    bool narrow = false;  // a dword or byte store
};

// The line check's call, checked against the shape every build in hand passes it.
// `forwarded`: the call is in execTrace's trace helper, which takes End, Start
// and the extent as its own arguments and passes them on.
std::optional<LineCheck> MatchCall(const Insn& call, const std::array<Val, 16>& reg,
                                   const std::map<std::int64_t, Stored>& out, const cameraunlock::memory::ModuleMap& module, bool forwarded,
                                   std::int64_t& seedEnd, std::string& why) {
    const auto pointer = [&](const Val& v) {
        return v.kind == Val::Kind::Frame || (forwarded && v.kind == Val::Kind::Incoming);
    };
    const auto inWritable = [&](std::uintptr_t at) {
        for (const cameraunlock::memory::Range& r : module.writable)
            if (r.Contains(at)) return true;
        return false;
    };
    if (reg[kRcx].kind != Val::Kind::Global || !inWritable(static_cast<std::uintptr_t>(reg[kRcx].value))) return {};
    if (reg[kRdx].kind != Val::Kind::Frame || !pointer(reg[kR9])) {
        why = "the call with GWorld does not take a stack FCheckResult and End";
        return {};
    }
    const auto start = out.find(0x20);
    const auto flags = out.find(0x28);
    if (start == out.end() || !pointer(start->second.val) || flags == out.end() ||
        !flags->second.narrow) {
        why = "the call with GWorld does not take Start and the trace flags on the stack";
        return {};
    }
    LineCheck check;
    check.fn = RelTarget(call);
    check.gWorld = static_cast<std::uintptr_t>(reg[kRcx].value);
    int extents = 0;
    for (std::int64_t slot = 0x30;; slot += 8) {
        const auto it = out.find(slot);
        if (it == out.end()) break;
        const Stored& s = it->second;
        LineCheck::Arg arg;
        if (s.imm) {
            arg.value = static_cast<std::uint64_t>(s.val.value);
        } else if (s.val.kind == Val::Kind::Frame && !s.narrow && extents == 1 && s.val.value < 0 &&
                   static_cast<std::uint64_t>(-s.val.value) > LineCheck::kBufferRoom &&
                   static_cast<std::uint64_t>(-s.val.value) <= LineCheck::kBufferMost) {
            // Frame offsets are below the return address, so -offset is the room above.
            arg.kind = LineCheck::Arg::Kind::Buffer;
            arg.value = static_cast<std::uint64_t>(-s.val.value);
        } else if (pointer(s.val) && !s.narrow) {
            arg.kind = LineCheck::Arg::Kind::Extent;
            ++extents;
        } else if (s.val.kind != Val::Kind::Zero) {
            why = "argument [rsp+" + HexOffset(static_cast<std::uintptr_t>(slot)) +
                  "] of the call with GWorld is neither a constant, zero nor a stack address";
            return {};
        }
        check.tail.push_back(arg);
    }
    if (extents != 1 || check.tail.size() > 4) {
        why = "the call with GWorld passes " + std::to_string(extents) + " stack addresses and " +
              std::to_string(check.tail.size()) + " arguments after the flags, not one extent among at most four";
        return {};
    }
    check.location = static_cast<std::int32_t>(reg[kRdx].value);  // the FCheckResult, made relative later
    // The FCheckResult ends at the nearest other argument above it in the
    // frame, or after kSeedBytes, as on x86.
    const std::int64_t hit = reg[kRdx].value;
    seedEnd = hit + kSeedBytes;
    const auto bound = [&](const Val& v) {
        if (v.kind == Val::Kind::Frame && v.value > hit) seedEnd = std::min(seedEnd, v.value);
    };
    bound(reg[kR8]);
    bound(reg[kR9]);
    for (std::int64_t slot = 0x20; slot < 0x30 + 8 * static_cast<std::int64_t>(check.tail.size()); slot += 8)
        if (const auto it = out.find(slot); it != out.end() && !it->second.imm) bound(it->second.val);
    return check;
}

// A frame too big for one `sub rsp, imm` is probed first: mov eax, size;
// call __chkstk; sub rsp, rax (Borderlands GOTY Enhanced's execTrace). The
// size when `body[n]` is that sub.
std::optional<std::int64_t> ProbedAllocation(const std::vector<Insn>& body, std::size_t n) {
    const hde64s& h = body[n].h;
    const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
    if (!reg3 || !h.rex_w || n < 2) return std::nullopt;
    const int R = h.modrm_reg | (h.rex_r << 3);
    const int M = h.modrm_rm | (h.rex_b << 3);
    const bool sub = (h.opcode == 0x2B && R == kRsp && M == kRax) || (h.opcode == 0x29 && M == kRsp && R == kRax);
    const hde64s& call = body[n - 1].h;
    const hde64s& size = body[n - 2].h;
    if (!sub || call.opcode != 0xE8 || size.opcode != 0xB8 || size.rex_b || size.rex_w) return std::nullopt;
    return static_cast<std::int64_t>(size.imm.imm32);
}

// Whether `h` is a load of the 4 (mov r32, m32) or 8 bytes (movsd xmm, m64)
// execTrace copies the hit out with; `size` set.
bool HitCopyLoad(const hde64s& h, int& size) {
    if ((h.flags & F_MODRM) && h.modrm_mod == 3) return false;
    if (h.opcode == 0x8B && !h.rex_w) {
        size = 4;
        return true;
    }
    if (h.opcode == 0x0F && h.opcode2 == 0x10 && (h.flags & F_PREFIX_REP) == F_PREFIX_REPNZ) {
        size = 8;
        return true;
    }
    return false;
}

}  // namespace

std::uintptr_t ViewPointThrough(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t controller,
                                std::uint32_t slot) {
    const std::uintptr_t fn = mem.Ptr(mem.Ptr(controller) + slot);
    return module.InCode(fn) ? fn : 0;
}

namespace {

// What a function has seeded its frame from `hit` to `end` with,
// instruction by instruction: dwords stored as an immediate (or dword [m], -1
// among them), from a register holding one, or from an SSE register loaded
// from a constant in the image. Any other write there forgets what it covers.
struct Seeding {
    std::int64_t hit = 0, end = 0;
    std::map<std::int64_t, std::uint32_t> seeded;  // by frame address
    std::array<std::optional<std::uint32_t>, 16> gpr{}, xmm{};

    void Forget(std::int64_t at, std::int64_t width) {
        for (auto it = seeded.begin(); it != seeded.end();)
            it = it->first < at + width && it->first + 4 > at ? seeded.erase(it) : std::next(it);
    }

    void Step(const cameraunlock::memory::Memory& mem, const Insn& i, const std::array<Val, 16>& reg) {
        const hde64s& h = i.h;
        const int R = h.modrm_reg | (h.rex_r << 3);
        const int M = h.modrm_rm | (h.rex_b << 3);
        const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
        if (h.opcode == 0xE8 || (h.opcode == 0xFF && h.modrm_reg == 2)) {
            for (const int r : {kRax, kRcx, kRdx, kR8, kR9, 10, 11}) gpr[r].reset();
            for (int x = 0; x < 6; ++x) xmm[x].reset();
            return;
        }
        const std::optional<std::int64_t> at = reg3 ? std::nullopt : FrameAddress(h, reg);
        const bool inHit = at && *at + 16 > hit && *at < end;
        const auto put = [&](std::optional<std::uint32_t> v, std::int64_t width) {
            if (!inHit) return;
            Forget(*at, width);
            if (v && width == 4 && *v) seeded[*at] = *v;
        };
        if (h.opcode == 0x0F && (h.flags & F_MODRM)) {
            const std::uint32_t rep = h.flags & F_PREFIX_REP;
            switch (h.opcode2) {
                case 0x11:  // movups, movss, movsd stores
                    if (!reg3) put(rep == F_PREFIX_REPX ? xmm[R] : std::nullopt, rep == F_PREFIX_REPX ? 4 : rep ? 8 : 16);
                    else xmm[M].reset();
                    return;
                case 0x29: case 0x7F: case 0xD6: case 0x13: case 0x17:
                    if (!reg3) put(std::nullopt, h.opcode2 == 0x29 || h.opcode2 == 0x7F ? 16 : 8);
                    else xmm[M].reset();
                    break;
                case 0x7E:  // 66: movd or movq into r/m from an xmm; F3: movq into an xmm
                    if (h.p_66) {
                        if (!reg3) put(std::nullopt, h.rex_w ? 8 : 4);
                    } else {
                        xmm[R].reset();
                    }
                    break;
                case 0x2E: case 0x2F: break;
                case 0x10:
                    xmm[R].reset();
                    if (rep == F_PREFIX_REPX && RipRelative(h)) {
                        std::uint32_t v = 0;
                        if (mem.Get(i.at + h.len + static_cast<std::int32_t>(h.disp.disp32), v)) xmm[R] = v;
                    }
                    break;
                default: xmm[R].reset(); break;
            }
        }
        if (!reg3 && (h.opcode == 0xC7 || h.opcode == 0x89)) {
            const std::int64_t width = h.rex_w ? 8 : h.p_66 ? 2 : 4;
            if (h.opcode == 0xC7) put(width == 4 ? std::optional<std::uint32_t>(h.imm.imm32) : std::nullopt, width);
            else put(width == 4 ? gpr[R] : std::nullopt, width);
            return;
        }
        if (!reg3 && (h.opcode == 0x88 || h.opcode == 0xC6)) return put(std::nullopt, 1);
        if (!reg3 && (h.flags & F_MODRM)) {
            const std::int64_t width = h.rex_w ? 8 : h.p_66 ? 2 : 4;
            const std::uint8_t op = h.opcode;
            const bool byte = op < 0x40 ? !(op & 1) : op == 0x80 || op == 0xC0 || op == 0xD0 || op == 0xD2 ||
                                                          op == 0xF6 || op == 0xFE || op == 0x86;
            if ((op == 0x83 && h.modrm_reg == 1 && h.imm.imm8 == 0xFF) ||
                (op == 0x81 && h.modrm_reg == 1 && h.imm.imm32 == 0xFFFFFFFFu))
                return put(width == 4 ? std::optional<std::uint32_t>(0xFFFFFFFFu) : std::nullopt, width);
            // ALU ops into memory, immediate ALU ops other than cmp, shifts,
            // inc, dec, not, neg and xchg write what they address.
            const bool writes = (op < 0x40 && (op & 7) < 2 && (op & 0x38) != 0x38) ||
                                ((op >= 0x80 && op <= 0x83) && h.modrm_reg != 7) || op == 0xC0 || op == 0xC1 ||
                                (op >= 0xD0 && op <= 0xD3) || ((op == 0xFE || op == 0xFF) && h.modrm_reg < 2) ||
                                ((op == 0xF6 || op == 0xF7) && (h.modrm_reg == 2 || h.modrm_reg == 3)) ||
                                op == 0x86 || op == 0x87 ||
                                (op == 0x0F && ((h.opcode2 >= 0x90 && h.opcode2 <= 0x9F) || h.opcode2 == 0xB0 ||
                                                h.opcode2 == 0xB1 || h.opcode2 == 0xAB || h.opcode2 == 0xB3 ||
                                                h.opcode2 == 0xBB || h.opcode2 == 0xC0 || h.opcode2 == 0xC1));
            if (writes)
                put(std::nullopt, op == 0x0F ? (h.opcode2 >= 0x90 && h.opcode2 <= 0x9F ? 1 : width) : byte ? 1 : width);
        }
        if (h.opcode >= 0xB8 && h.opcode <= 0xBF) {
            const int r = (h.opcode & 7) | (h.rex_b << 3);
            gpr[r] = h.rex_w ? std::nullopt : std::optional<std::uint32_t>(h.imm.imm32);
            return;
        }
        if ((h.opcode == 0x31 || h.opcode == 0x33) && reg3 && R == M) {
            gpr[R] = 0;
            return;
        }
        if (h.opcode == 0x83 && reg3 && h.modrm_reg == 1 && h.imm.imm8 == 0xFF) {
            gpr[M] = 0xFFFFFFFFu;
            return;
        }
        for (const int r : Written(h)) gpr[r].reset();
    }
};

// The flags execTrace builds for a trace that takes actors in. It picks
// TRACE_World or those on bTraceActors, so one way from a conditional jump
// begins by moving 0x2086, and the first constant the other way moves or adds
// that holds every TRACE_World bit and more is the actors' (Borderlands GOTY
// Enhanced's 0x20BF, which a later cmov swaps for 0x20DF on another flag).
std::optional<std::uint32_t> ActorTraceFlags(const std::vector<Insn>& body) {
    std::map<std::uintptr_t, std::size_t> index;
    for (std::size_t n = 0; n < body.size(); ++n) index[body[n].at] = n;
    const auto run = [&](std::uintptr_t at) {
        std::vector<const hde64s*> out;
        for (auto it = index.find(at); it != index.end() && out.size() < 12; ++it) {
            const hde64s& h = body[it->second].h;
            if (h.opcode == 0xE9 || h.opcode == 0xEB || h.opcode == 0xC3 || h.opcode == 0xC2) break;
            out.push_back(&h);
        }
        return out;
    };
    const auto world = [](const hde64s& h) {
        return h.opcode >= 0xB8 && h.opcode <= 0xBF && !h.rex_w && h.imm.imm32 == kTraceWorld;
    };
    const auto wider = [](const hde64s& h) -> std::optional<std::uint32_t> {
        const bool mov = h.opcode >= 0xB8 && h.opcode <= 0xBF && !h.rex_w;
        // add or or into a register, eax's short forms (05, 0D) among them
        const bool addOr = (h.opcode == 0x81 && (h.flags & F_MODRM) && h.modrm_mod == 3 && h.modrm_reg <= 1) ||
                           ((h.opcode == 0x05 || h.opcode == 0x0D) && !h.rex_w);
        if ((!mov && !addOr) || (h.imm.imm32 & kTraceWorld) != kTraceWorld || h.imm.imm32 == kTraceWorld)
            return std::nullopt;
        return h.imm.imm32;
    };
    std::set<std::uint32_t> found;
    for (const Insn& i : body) {
        const hde64s& h = i.h;
        if (!((h.opcode >= 0x70 && h.opcode <= 0x7F) || (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F)))
            continue;
        const std::int64_t rel = (h.flags & F_IMM8) ? static_cast<std::int8_t>(h.imm.imm8)
                                                    : static_cast<std::int32_t>(h.imm.imm32);
        const auto taken = run(i.at + h.len + rel), fall = run(i.at + h.len);
        for (const auto& [way, other] : {std::pair{&taken, &fall}, std::pair{&fall, &taken}}) {
            if (way->empty() || !world(*way->front())) continue;
            for (const hde64s* o : *other)
                if (const auto v = wider(*o)) {
                    found.insert(*v);
                    break;
                }
        }
    }
    if (found.size() != 1) return std::nullopt;
    return *found.begin();
}

bool BuildsTraceWorld(const std::vector<Insn>& body) {
    for (const Insn& i : body)
        if (i.h.opcode >= 0xB8 && i.h.opcode <= 0xBF && !i.h.rex_w && i.h.imm.imm32 == kTraceWorld) return true;
    return false;
}

// The line check's call in `fn`, which builds TRACE_World: execTrace itself,
// or with `forwarded` the helper execTrace leaves the trace to, when the
// actors' flags are looked for in execTrace's own parts too.
LineCheckResult TraceCall(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code, std::uintptr_t fn,
                          std::uintptr_t forwardedFrom) {
    const bool forwarded = forwardedFrom != 0;
    LineCheckResult result;
    const std::string what = (forwarded ? "AActor::execTrace's trace helper at " : "AActor::execTrace at ") +
                             Hex(fn, module.base);
    const std::vector<Insn> body = Decode(mem, code, fn);
    std::array<Val, 16> reg{};
    reg[kRsp] = {Val::Kind::Frame, 0};
    for (const int r : {kRcx, kRdx, kR8, kR9}) reg[r] = {Val::Kind::Incoming, r};
    std::map<std::int64_t, Stored> out;
    struct Match {
        std::size_t n;
        LineCheck check;
        std::int64_t seedEnd;
    };
    std::vector<Match> matches;
    std::string why;
    for (std::size_t n = 0; n < body.size(); ++n) {
        const hde64s& h = body[n].h;
        const int R = h.modrm_reg | (h.rex_r << 3);
        const int M = h.modrm_rm | (h.rex_b << 3);
        const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
        if (h.opcode == 0xE8 || (h.opcode == 0xFF && (h.modrm_reg == 2 || h.modrm_reg == 4))) {
            std::int64_t seedEnd = 0;
            if (h.opcode == 0xE8)
                if (auto m = MatchCall(body[n], reg, out, module, forwarded, seedEnd, why))
                    matches.push_back({n, std::move(*m), seedEnd});
            for (const int r : {kRax, kRcx, kRdx, kR8, kR9, 10, 11}) reg[r] = {};
            out.clear();
            continue;
        }
        if (h.opcode >= 0x50 && h.opcode <= 0x57) {
            reg[kRsp].value -= 8;
            continue;
        }
        if (h.opcode >= 0x58 && h.opcode <= 0x5F) {
            reg[(h.opcode & 7) | (h.rex_b << 3)] = {};
            reg[kRsp].value += 8;
            continue;
        }
        if (const auto size = ProbedAllocation(body, n)) {
            reg[kRsp].value -= *size;
            continue;
        }
        if ((h.opcode == 0x83 || h.opcode == 0x81) && reg3 && M == kRsp && h.rex_w &&
            (h.modrm_reg == 5 || h.modrm_reg == 0)) {
            const std::int64_t imm = h.opcode == 0x83 ? static_cast<std::int8_t>(h.imm.imm8)
                                                      : static_cast<std::int32_t>(h.imm.imm32);
            reg[kRsp].value += h.modrm_reg == 5 ? -imm : imm;
            continue;
        }
        // A store to an outgoing argument slot.
        if ((h.opcode == 0x89 || h.opcode == 0x88 || h.opcode == 0xC7 || h.opcode == 0xC6) && !reg3 &&
            BaseOf(h) == kRsp) {
            Stored s;
            s.imm = h.opcode == 0xC7 || h.opcode == 0xC6;
            s.narrow = h.opcode == 0x88 || h.opcode == 0xC6 || !h.rex_w;
            if (s.imm) s.val.value = h.opcode == 0xC6 ? h.imm.imm8 : static_cast<std::int32_t>(h.imm.imm32);
            else s.val = reg[R];
            out[Disp(h)] = s;
            continue;
        }
        if ((h.opcode == 0x31 || h.opcode == 0x33) && reg3 && R == M) {
            reg[R] = {Val::Kind::Zero, 0};
            continue;
        }
        if (h.opcode == 0x8D && h.rex_w) {
            const auto at = FrameAddress(h, reg);
            reg[R] = at ? Val{Val::Kind::Frame, *at} : Val{};
            continue;
        }
        if ((h.opcode == 0x8B || h.opcode == 0x89) && reg3 && h.rex_w) {
            reg[h.opcode == 0x8B ? R : M] = reg[h.opcode == 0x8B ? M : R];
            continue;
        }
        // A stack argument, past the return address and the four register homes.
        if (h.opcode == 0x8B && h.rex_w && !reg3)
            if (const auto at = FrameAddress(h, reg); at && *at >= 0x28) {
                reg[R] = {Val::Kind::Incoming, *at};
                continue;
            }
        if (h.opcode == 0x8B && h.rex_w && RipRelative(h)) {
            reg[R] = {Val::Kind::Global,
                      static_cast<std::int64_t>(body[n].at + h.len + static_cast<std::int32_t>(h.disp.disp32))};
            continue;
        }
        for (const int r : Written(h)) reg[r] = {};
    }
    if (matches.size() != 1) {
        result.why = matches.empty() ? what + " makes no direct call with GWorld in rcx" + (why.empty() ? "" : ": " + why)
                                     : std::to_string(matches.size()) + " calls in " + what + " take GWorld";
        return result;
    }

    // execTrace copies the hit's Location and then its Normal out, dword by
    // dword or as a qword and a dword each (Borderlands GOTY Enhanced, after a
    // call it makes only for some flags).
    LineCheck check = std::move(matches[0].check);
    const std::int64_t hit = check.location;
    std::vector<std::int64_t> loads;
    Seeding seeding;
    seeding.hit = hit;
    seeding.end = matches[0].seedEnd;
    reg = {};
    reg[kRsp] = {Val::Kind::Frame, 0};
    for (std::size_t n = 0; n < body.size(); ++n) {
        const hde64s& h = body[n].h;
        const int R = h.modrm_reg | (h.rex_r << 3);
        const int M = h.modrm_rm | (h.rex_b << 3);
        const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
        if ((n > matches[0].n && h.opcode == 0xC3) || loads.size() >= 6) break;
        if (n < matches[0].n) seeding.Step(mem, body[n], reg);
        if (h.opcode == 0xE8 || (h.opcode == 0xFF && h.modrm_reg == 2)) {
            for (const int r : {kRax, kRcx, kRdx, kR8, kR9, 10, 11}) reg[r] = {};
            continue;
        }
        int size = 0;
        if (n > matches[0].n && HitCopyLoad(h, size))
            if (const auto at = FrameAddress(h, reg); at && *at >= hit && *at < hit + 0x100)
                for (int part = 0; part < size; part += 4) loads.push_back(*at - hit + part);
        if (const auto probed = ProbedAllocation(body, n)) reg[kRsp].value -= *probed;
        else if (h.opcode >= 0x50 && h.opcode <= 0x57) reg[kRsp].value -= 8;
        else if (h.opcode >= 0x58 && h.opcode <= 0x5F) reg[kRsp].value += 8, reg[(h.opcode & 7) | (h.rex_b << 3)] = {};
        else if ((h.opcode == 0x83 || h.opcode == 0x81) && reg3 && M == kRsp && h.rex_w &&
                 (h.modrm_reg == 5 || h.modrm_reg == 0))
            reg[kRsp].value += (h.modrm_reg == 5 ? -1 : 1) * (h.opcode == 0x83 ? static_cast<std::int8_t>(h.imm.imm8)
                                                                               : static_cast<std::int32_t>(h.imm.imm32));
        else if (h.opcode == 0x8D && h.rex_w) {
            const auto at = FrameAddress(h, reg);
            reg[R] = at ? Val{Val::Kind::Frame, *at} : Val{};
        } else if ((h.opcode == 0x8B || h.opcode == 0x89) && reg3 && h.rex_w)
            reg[h.opcode == 0x8B ? R : M] = reg[h.opcode == 0x8B ? M : R];
        else if (reg3 || (h.opcode != 0x89 && h.opcode != 0x88 && h.opcode != 0xC7 && h.opcode != 0xC6))
            for (const int r : Written(h)) reg[r] = {};
    }
    if (loads.size() < 6 || loads[1] != loads[0] + 4 || loads[2] != loads[0] + 8 || loads[3] != loads[0] + 12 ||
        loads[4] != loads[0] + 16 || loads[5] != loads[0] + 20) {
        result.why = what + " does not copy two vectors out of the FCheckResult after the line check";
        return result;
    }
    check.location = static_cast<std::int32_t>(loads[0]);
    check.normal = static_cast<std::int32_t>(loads[3]);
    for (const auto& [at, v] : seeding.seeded)
        if (at >= hit && at + 4 <= seeding.end) check.seed.emplace_back(static_cast<std::int32_t>(at - hit), v);
    if (const std::string seedWhy = CheckSeed(check); !seedWhy.empty()) check.seedWhy = what + seedWhy;
    std::optional<std::uint32_t> actors = ActorTraceFlags(body);
    if (!actors && forwarded) {
        std::vector<Insn> caller;
        for (const cameraunlock::memory::Range& part : code.Parts(forwardedFrom)) {
            const std::vector<Insn> insns = DecodePart(mem, part);
            caller.insert(caller.end(), insns.begin(), insns.end());
        }
        actors = ActorTraceFlags(caller);
    }
    if (actors) check.traceActors = *actors;
    else
        check.actorsWhy = what + (forwarded ? " and AActor::execTrace have" : " has") +
                          " no one branch to TRACE_World (0x2086) whose other way builds wider flags";
    result.found = std::move(check);
    return result;
}

}  // namespace

LineCheckResult FindLineCheck(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code) {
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
    if (BuildsTraceWorld(Decode(mem, code, execTrace))) return TraceCall(mem, module, code, execTrace, 0);
    // Mass Effect Legendary Edition calls its helper from a part of execTrace
    // apart from its entry's.
    std::set<std::uintptr_t> helpers;
    for (const cameraunlock::memory::Range& part : code.Parts(execTrace))
        for (const Insn& i : DecodePart(mem, part)) {
            if (i.h.opcode != 0xE8 && i.h.opcode != 0xE9) continue;
            const std::uintptr_t t = RelTarget(i);
            if (module.InCode(t) && code.RootOf(t) == t && t != execTrace && BuildsTraceWorld(Decode(mem, code, t)))
                helpers.insert(t);
        }
    if (helpers.size() != 1) {
        result.why = "AActor::execTrace at " + Hex(execTrace, module.base) +
                     (helpers.empty() ? " never builds TRACE_World (0x2086), nor does any function it calls"
                                      : " calls " + std::to_string(helpers.size()) +
                                            " functions that build TRACE_World (0x2086)");
        return result;
    }
    return TraceCall(mem, module, code, *helpers.begin(), execTrace);
}

CanvasDeprojectResult FindCanvasDeproject(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code,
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
    // Which registers hold the canvas (`this`, rcx at entry), and whether rcx
    // holds the canvas's SceneView.
    std::array<bool, 16> canvas{};
    canvas[kRcx] = true;
    bool viewInRcx = false;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> calls;  // {callee, return address}
    for (const Insn& i : Decode(mem, code, exec)) {
        const hde64s& h = i.h;
        const int R = h.modrm_reg | (h.rex_r << 3);
        const int M = h.modrm_rm | (h.rex_b << 3);
        const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
        if (h.opcode == 0xE8 || (h.opcode == 0xFF && (h.modrm_reg == 2 || h.modrm_reg == 4))) {
            if (h.opcode == 0xE8 && viewInRcx) calls.emplace_back(RelTarget(i), i.at + h.len);
            for (const int r : {kRax, kRcx, kRdx, kR8, kR9, 10, 11}) canvas[r] = false;
            viewInRcx = false;
            continue;
        }
        if ((h.opcode == 0x8B || h.opcode == 0x89) && reg3 && h.rex_w) {
            const int to = h.opcode == 0x8B ? R : M, from = h.opcode == 0x8B ? M : R;
            canvas[to] = canvas[from];
            if (to == kRcx) viewInRcx = false;
            continue;
        }
        if (h.opcode == 0x8B && !reg3 && h.rex_w && R == kRcx) {
            const int base = BaseOf(h);
            viewInRcx = base >= 0 && canvas[base] && Disp(h) == sceneViewOffset;
            canvas[kRcx] = false;
            continue;
        }
        std::vector<int> written = Written(h);
        if (h.opcode >= 0x58 && h.opcode <= 0x5F) written.push_back((h.opcode & 7) | (h.rex_b << 3));
        for (const int r : written) {
            canvas[r] = false;
            if (r == kRcx) viewInRcx = false;
        }
    }
    if (calls.size() != 1) {
        char offset[16];
        std::snprintf(offset, sizeof offset, "%x", static_cast<unsigned>(sceneViewOffset));
        result.why = "UCanvas::execDeProject at " + Hex(exec, module.base) + " makes " + std::to_string(calls.size()) +
                     " direct calls with the canvas's SceneView (+0x" + offset + ") in rcx, not one";
        return result;
    }
    result.found = CanvasDeproject{calls[0].first, calls[0].second};
    return result;
}

ScriptNativeResult FindScriptNative(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code,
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
    std::array<std::optional<std::int64_t>, 16> loaded{};
    std::size_t n = 0;
    for (const Insn& i : Decode(mem, code, exec)) {
        if (++n > 40) break;
        const hde64s& h = i.h;
        const int R = h.modrm_reg | (h.rex_r << 3);
        const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
        if (h.opcode == 0x0F && h.opcode2 == 0xB6 && !reg3 && h.modrm_mod == 0) {
            const int base = BaseOf(h);
            if (base >= 0 && loaded[base]) {
                result.found = ScriptNative{exec, static_cast<std::int32_t>(*loaded[base])};
                return result;
            }
        }
        if (h.opcode == 0xE8 || h.opcode == 0xFF) break;
        if (h.opcode == 0x8B && !reg3 && h.rex_w && BaseOf(h) >= 0 && !RipRelative(h)) {
            loaded[R] = Disp(h);
            continue;
        }
        for (const int r : Written(h)) loaded[r].reset();
    }
    result.why = name + " at " + Hex(exec, module.base) + " reads no bytecode byte through a pointer it loaded";
    return result;
}

ExecVirtualResult FindExecVirtual(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t exec) {
    ExecVirtualResult r;
    // Registers holding the object the exec runs on, and its vtable.
    std::set<int> self{kRcx}, table;
    // The stack slot r8 points at (lea r8, [rsp+d]) for the next argument
    // read off the script frame, the slots those reads filled, and the slot
    // rdx was last loaded from (-1: something else).
    std::int64_t pendingArg = -1, rdxFrom = -1, xmm1From = -1;
    std::set<int> zeroed;  // xmm registers xorps cleared
    std::vector<std::int64_t> args;
    std::vector<std::uint32_t> slots;
    const auto stackDisp = [](const hde64s& h) -> std::optional<std::int64_t> {
        // [rsp + disp]: SIB with base rsp and no index.
        if (!(h.flags & F_SIB) || h.modrm_mod == 3 || (h.sib_base | (h.rex_b << 3)) != kRsp ||
            (h.sib_index | (h.rex_x << 3)) != kRsp)
            return std::nullopt;
        return h.modrm_mod == 0 ? 0
               : h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8)
                                  : static_cast<std::int32_t>(h.disp.disp32);
    };
    for (const Insn& i : Decode(mem, code, exec)) {
        const hde64s& h = i.h;
        const int R = h.modrm_reg | (h.rex_r << 3);
        const int M = h.modrm_rm | (h.rex_b << 3);
        const bool modrm = (h.flags & F_MODRM) != 0;
        const bool sib = (h.flags & F_SIB) != 0;
        const bool ripRelative = modrm && h.modrm_mod == 0 && h.modrm_rm == 5;
        if (h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xCC) break;
        const bool movss = h.opcode == 0x0F && h.p_rep == 0xF3 && modrm && h.modrm_mod != 3;
        if (h.opcode == 0x0F && h.opcode2 == 0x57 && modrm && h.modrm_mod == 3 && R == M && !h.p_66) {
            zeroed.insert(R);  // xorps x, x
        } else if (movss && h.opcode2 == 0x11 && zeroed.count(R) && stackDisp(h)) {
            // movss [rsp + d], zero: the argument's slot cleared before the read.
        } else if (movss && h.opcode2 == 0x10 && R == 1 && stackDisp(h) &&
                   std::find(args.begin(), args.end(), *stackDisp(h)) != args.end()) {
            xmm1From = *stackDisp(h);  // movss xmm1, [rsp + d]: a float argument
            zeroed.erase(1);
        } else if (h.opcode == 0x0F && ((h.opcode2 >= 0x10 && h.opcode2 <= 0x17) || (h.opcode2 >= 0x28 && h.opcode2 <= 0x2F) ||
                                        (h.opcode2 >= 0x51 && h.opcode2 <= 0x7F) || h.opcode2 == 0xC2 ||
                                        h.opcode2 == 0xC6 || h.opcode2 >= 0xD0)) {
            r.why = "the exec handles floating point values, which a detour of the method may not hand on";
            return r;
        }
        const bool call = h.opcode == 0xFF && modrm && h.modrm_reg == 2;
        if (call && h.modrm_mod != 3 && !sib && !ripRelative && table.count(M)) {
            // call [vtable + disp]: the C++ method, which must take the one
            // argument read off the frame, in rdx.
            const std::int64_t disp = h.modrm_mod == 0 ? 0
                                      : h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8)
                                                         : static_cast<std::int32_t>(h.disp.disp32);
            if (disp < 0 || disp % 8) {
                r.why = "the exec calls through the object's vtable at an offset that is no slot";
                return r;
            }
            if (zeroed.count(1) || zeroed.count(2) || zeroed.count(3)) {
                r.why = "the exec hands its method a float zero, which a detour of the method may not hand on";
                return r;
            }
            const bool pointer = args.size() == 1 && rdxFrom == args[0] && xmm1From < 0;
            const bool single = args.size() == 1 && xmm1From == args[0];
            if (!pointer && !single) {
                r.why = "the exec's call through the object's vtable is not handed the one argument it reads (" +
                        std::to_string(args.size()) + " read)";
                return r;
            }
            r.argument = single ? ExecVirtualResult::Argument::Float : ExecVirtualResult::Argument::Pointer;
            slots.push_back(static_cast<std::uint32_t>(disp));
        } else if (call && sib && h.sib_scale == 3 && pendingArg >= 0) {
            // call [GNatives + op*8]: one argument read into [rsp + pendingArg].
            args.push_back(pendingArg);
            pendingArg = -1;
        }
        bool handled = false;
        if (h.rex_w && modrm && (h.opcode == 0x8B || h.opcode == 0x89) && h.modrm_mod == 3) {
            // mov reg, reg: the object or its vtable copied.
            const int dst = h.opcode == 0x8B ? R : M, src = h.opcode == 0x8B ? M : R;
            const bool isSelf = self.count(src) > 0, isTable = table.count(src) > 0;
            self.erase(dst);
            table.erase(dst);
            if (isSelf) self.insert(dst);
            if (isTable) table.insert(dst);
            if (dst == kRdx) rdxFrom = -1;
            handled = true;
        } else if (h.rex_w && modrm && h.opcode == 0x8B && h.modrm_mod == 0 && !sib && h.modrm_rm != 5 &&
                   self.count(M)) {
            // mov reg, [object]: its vtable.
            self.erase(R);
            table.insert(R);
            if (R == kRdx) rdxFrom = -1;
            handled = true;
        } else if (h.rex_w && modrm && h.opcode == 0x8B && R == kRdx && stackDisp(h)) {
            self.erase(kRdx);
            table.erase(kRdx);
            rdxFrom = *stackDisp(h);
            handled = true;
        } else if (h.rex_w && modrm && h.opcode == 0x8D && R == kR8 && stackDisp(h)) {
            self.erase(kR8);
            table.erase(kR8);
            pendingArg = *stackDisp(h);
            handled = true;
        }
        if (!handled)
            for (const int w : Written(h)) {
                self.erase(w);
                table.erase(w);
                if (w == kRdx) rdxFrom = -1;
                if (w == kR8) pendingArg = -1;
            }
        if (h.opcode == 0xE8 || call) {
            for (const int v : {kRax, kRcx, kRdx, kR8, kR9, 10, 11}) {
                self.erase(v);
                table.erase(v);
            }
            rdxFrom = -1;
            pendingArg = -1;
            xmm1From = -1;
            zeroed.clear();
        }
    }
    if (slots.size() != 1) {
        r.why = slots.empty() ? "the exec makes no call through the object's vtable"
                              : "the exec makes " + std::to_string(slots.size()) + " calls through the object's vtable";
        return r;
    }
    r.slot = slots[0];
    return r;
}

TextUserResult FindTextUser(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code, const std::string& text) {
    TextUserResult r;
    std::set<std::uintptr_t> at;
    for (const NativeName& n : FindNativeNames(mem, module, {text})) {
        if (!n.delimited) continue;
        // FindNativeNames starts a name it finds after "int" at the "int".
        const bool wide = n.spelled.size() >= 9 && n.spelled.compare(n.spelled.size() - 9, 9, " (UTF-16)") == 0;
        at.insert(n.at + (n.spelled.rfind("int", 0) == 0 && text.rfind("int", 0) != 0 ? (wide ? 6 : 3) : 0));
    }
    if (at.empty()) {
        r.why = "the build spells no string \"" + text + "\"";
        return r;
    }
    std::set<std::uintptr_t> users;
    for (const cameraunlock::memory::Range& range : module.code) {
        const std::vector<std::uint8_t> b = Bytes(mem, range);
        // lea r64, [rip + disp32]: REX.W (r8-r15 too), 8D, mod 00 rm 101.
        for (std::size_t i = 0; i + 7 <= b.size(); ++i) {
            if ((b[i] != 0x48 && b[i] != 0x4C) || b[i + 1] != 0x8D || (b[i + 2] & 0xC7) != 0x05) continue;
            std::int32_t disp = 0;
            std::memcpy(&disp, &b[i + 3], 4);
            const std::uintptr_t insn = range.begin + i;
            if (!at.count(insn + 7 + static_cast<std::int64_t>(disp))) continue;
            if (const std::uintptr_t root = code.RootOf(insn)) users.insert(root);
        }
    }
    if (users.size() != 1) {
        r.why = std::to_string(users.size()) + " functions take the address of \"" + text + "\", not one";
        return r;
    }
    r.fn = *users.begin();
    return r;
}

#endif  // _WIN64

}  // namespace uht::ue3
