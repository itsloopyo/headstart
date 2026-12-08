// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <tuple>

namespace uht::cdc::found {
namespace {

using code::Insn;
using code::U32;

constexpr unsigned kMovLoad = 0x8B;    // mov r32, r/m32
constexpr unsigned kMovStoreImm = 0xC7;  // mov r/m32, imm32
constexpr unsigned kLea = 0x8D;
constexpr unsigned kPushImm32 = 0x68, kPushImm8 = 0x6A, kPushEax = 0x50;
constexpr unsigned kMovEcxImm = 0xB9;
constexpr unsigned kJmp = 0xE9, kJe = 0x74, kTest = 0x85;
constexpr unsigned kX87Single = 0xD9;  // /0 fld m32, /3 fstp m32
constexpr unsigned kX87Double = 0xDC;  // /1 fmul m64
// Second bytes of 0F xx opcodes.
constexpr unsigned kMovapsLoad = 0x28, kMovapsStore = 0x29, kSqrtss = 0x51, kMul = 0x59, kSub = 0x5C, kShufps = 0xC6;
constexpr unsigned kMovsd = 0xA5;
constexpr int kFld = 0, kFstp = 3, kFmul = 1, kJmpSlash = 4;
// The returned matrix's position row: the fourth of its four rows of four floats.
constexpr std::int32_t kPositionRow = 0x30;

// How far into a function each search reads.
constexpr std::size_t kUpdateBody = 400, kAimBody = 160, kRenderLook = 3, kAfterFov = 12, kAfterBinding = 14, kHandlerBody = 8,
                      kShortBody = 8;

bool TwoByte(const Insn& in, unsigned op2) { return in.map == 1 && in.opcode2 == op2; }

std::string Hex(std::uintptr_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

bool LoadOff(const Insn& in, int base, int& reg, std::int32_t& disp) {
    if (in.opcode != kMovLoad || !in.HasMemory() || in.base != base || in.index >= 0) return false;
    reg = in.reg;
    disp = static_cast<std::int32_t>(in.disp);
    return true;
}

// mov dst,src in either encoding (8B /r or 89 /r).
bool MovRegReg(const Insn& in, int dst, int src) {
    if (in.mod != 3 || !in.has_modrm) return false;
    if (in.opcode == kMovLoad) return in.reg == dst && in.rm == src;
    return in.opcode == 0x89 && in.rm == dst && in.reg == src;
}
bool AddEsp(const Insn& in) { return in.opcode == 0x83 && in.mod == 3 && in.rm == code::kEsp && in.reg == 0; }

bool CallsRegister(const Insn& in, int reg) { return code::CallRegister(in) && in.rm == reg; }
bool JumpsRegister(const Insn& in, int reg) { return in.opcode == 0xFF && in.reg == kJmpSlash && in.mod == 3 && in.rm == reg; }
bool FstpTo(const Insn& in) { return in.opcode == kX87Single && in.reg == kFstp && in.HasMemory(); }

// mov ecx,[ecx+A]; mov r,[ecx]; mov r2,[r+S]; jmp r2: a member that hands the
// call on to the object at A, at its slot S.
std::optional<std::pair<std::int32_t, std::int32_t>> Forwarder(const code::Code& code, std::uintptr_t f) {
    const std::vector<Insn> b = code.Body(f, kShortBody);
    if (b.size() < 4) return std::nullopt;
    int r0 = -1, r1 = -1, r2 = -1;
    std::int32_t held = 0, zero = 0, slot = 0;
    if (!LoadOff(b[0], code::kEcx, r0, held) || r0 != code::kEcx) return std::nullopt;
    if (!LoadOff(b[1], code::kEcx, r1, zero) || zero != 0) return std::nullopt;
    if (!LoadOff(b[2], r1, r2, slot) || !JumpsRegister(b[3], r2)) return std::nullopt;
    return std::make_pair(held, slot);
}

// lea eax,[ecx+d]; ret: a member that returns the address of its field d.
std::optional<std::int32_t> FieldAddress(const code::Code& code, std::uintptr_t f) {
    const std::vector<Insn> b = code.Body(code.Through(f), kShortBody);
    if (b.size() < 2 || b[0].opcode != kLea || b[0].reg != code::kEax || b[0].base != code::kEcx || b[0].index >= 0 || !code::Ret(b[1]))
        return std::nullopt;
    return static_cast<std::int32_t>(b[0].disp);
}

// fld dword [abs]; ret: a getter of a float global.
std::optional<std::uintptr_t> FloatGetter(const code::Code& code, std::uintptr_t f) {
    const std::vector<Insn> b = code.Body(f, kShortBody);
    if (b.size() < 2 || b[0].opcode != kX87Single || b[0].reg != kFld || !b[0].IsAbsolute() || !code::Ret(b[1])) return std::nullopt;
    return static_cast<std::uint32_t>(b[0].disp);
}

// The first return of `f` pops `bytes` of arguments: the detour that stands
// in for it is declared with that many. Only the first: a body read to the
// next known start can run on into code that follows without padding.
bool Pops(const code::Code& code, std::uintptr_t f, std::uint32_t bytes) {
    for (const Insn& in : code.Body(f))
        if (code::Ret(in)) return in.opcode == 0xC3 ? bytes == 0 : in.imm_raw == bytes;
    return false;
}

// mov a,[b+P]; mov c,[a]; mov d,[c+slot]; ...; call d: the member that hands
// its call on to the object at P, at the same slot.
std::optional<std::int32_t> HandsOn(const code::Code& code, std::uintptr_t f, std::uint32_t slot) {
    const std::vector<Insn> b = code.Body(f, 40);
    for (std::size_t i = 0; i + 2 < b.size(); ++i) {
        const Insn& in = b[i];
        if (in.opcode != kMovLoad || !in.HasMemory() || in.index >= 0 || in.base < 0 || in.base == code::kEsp) continue;
        int c = -1, d = -1;
        std::int32_t zero = -1, s = 0;
        if (!LoadOff(b[i + 1], in.reg, c, zero) || zero != 0 || !LoadOff(b[i + 2], c, d, s) || static_cast<std::uint32_t>(s) != slot) continue;
        for (std::size_t j = i + 3; j < b.size() && j < i + 9; ++j)
            if (CallsRegister(b[j], d)) return static_cast<std::int32_t>(in.disp);
    }
    return std::nullopt;
}

std::uintptr_t OneVtable(const code::Code& code, const char* type, std::string& why) {
    const std::vector<std::uintptr_t> v = code.Vtables(type);
    if (v.size() != 1) {
        why = std::string("the class ") + type + " has " + std::to_string(v.size()) + " vtables, not one";
        return 0;
    }
    return v[0];
}

// Update is the manager's member that asks the active camera for its field
// of view and stores the tangent of half of it on the manager:
//   mov ecx,[esi+active]; mov r,[ecx]; mov r2,[r+fovSlot]; call r2
//   fmul (by one half) ... call tan ... fstp dword [esi+tanHalfFov]
bool ReadUpdate(const code::Code& code, std::uintptr_t f, std::uint32_t active, Camera& c, std::uintptr_t& copy) {
    const std::vector<Insn> b = code.Body(f, kUpdateBody);
    for (std::size_t i = 0; i + 3 < b.size(); ++i) {
        int r0 = -1, r1 = -1, r2 = -1;
        std::int32_t a = 0, zero = 0, slot = 0;
        if (!LoadOff(b[i], code::kEsi, r0, a) || r0 != code::kEcx || static_cast<std::uint32_t>(a) != active) continue;
        if (!LoadOff(b[i + 1], code::kEcx, r1, zero) || zero != 0) continue;
        if (!LoadOff(b[i + 2], r1, r2, slot)) continue;
        // The view matrix read: ... call r2; push eax; mov ecx,edi; call copy.
        for (std::size_t j = i + 3; j < b.size() && j < i + 5; ++j) {
            if (!CallsRegister(b[j], r2)) continue;
            if (j + 3 < b.size() && b[j + 1].opcode == kPushEax && code::Call(b[j + 3]) && !copy) copy = b[j + 3].target;
            bool tan = false;
            for (std::size_t k = j + 1; k < b.size() && k < j + kAfterFov; ++k) {
                if (code::Call(b[k])) tan = true;
                if (tan && FstpTo(b[k]) && b[k].base == code::kEsi && b[k].index < 0) {
                    c.fovSlot = static_cast<std::uint32_t>(slot);
                    c.tanHalfFov = static_cast<std::uint32_t>(b[k].disp);
                    return copy != 0;
                }
            }
            break;
        }
    }
    return false;
}

// Whether `in` may change register `r`: any instruction that writes it, and a
// call, which may change EAX, ECX and EDX. A byte form's register 4..7 is
// ah..bh, which changes 0..3. An instruction it does not know counts as
// writing every register.
bool MayWrite(const Insn& in, int r) {
    const bool twoByte = in.map == 1;
    const unsigned op = in.opcode, op2 = in.opcode2;
    if (code::Call(in) || (op == 0xFF && in.reg == 2)) return r == code::kEax || r == code::kEcx || r == code::kEdx;
    if (op == kJmp || op == 0xEB || (op >= 0x70 && op <= 0x7F) || (twoByte && op2 >= 0x80 && op2 <= 0x8F) || (op == 0xFF && in.reg == 4) ||
        code::Ret(in))
        return false;
    const auto names = [&](int x, bool byteForm) { return x == r || (byteForm && x >= 4 && x - 4 == r); };
    const bool byteForm = !twoByte && (op & 1) == 0 && (op <= 0x3F || op == 0x84 || op == 0x86 || op == 0x88 || op == 0x8A || op == 0xC0 ||
                                                         op == 0xC6 || op == 0xD0 || op == 0xD2 || op == 0xF6 || op == 0xFE || op == 0x80);
    const bool rm = in.has_modrm && in.mod == 3 && names(in.rm, byteForm || (twoByte && op2 >= 0x90 && op2 <= 0x9F));
    const bool reg = in.has_modrm && names(in.reg, byteForm);
    const int ext = in.reg;
    if (twoByte) {
        if (op2 >= 0x40 && op2 <= 0x4F) return reg;
        if (op2 >= 0x90 && op2 <= 0x9F) return rm;
        switch (op2) {
            case 0xAF: case 0xB6: case 0xB7: case 0xBC: case 0xBD: case 0xBE: case 0xBF: case 0x2C: case 0x2D:
            case 0x50: case 0xD7: case 0xC5:
                return in.has_modrm && in.reg == r;
            default:
                // The SSE forms that write only xmm registers.
                return !(op2 >= 0x10 && op2 <= 0x17) && !(op2 >= 0x28 && op2 <= 0x2F) && !(op2 >= 0x51 && op2 <= 0x7D) && op2 != 0x7F &&
                       !(op2 >= 0xC2 && op2 <= 0xC6) && op2 < 0xD0;
        }
    }
    if (op >= 0x50 && op <= 0x57) return false;
    if (op >= 0x40 && op <= 0x5F) return (op & 7) == static_cast<unsigned>(r);
    if (op >= 0xB0 && op <= 0xB7) return names(static_cast<int>(op & 7), true);
    if (op >= 0xB8 && op <= 0xBF) return static_cast<int>(op - 0xB8) == r;
    if (op >= 0x91 && op <= 0x97) return r == code::kEax || r == static_cast<int>(op - 0x90);
    if (op >= 0xD8 && op <= 0xDF) return op == 0xDF && in.mod == 3 && ext == 4 && r == code::kEax;  // fnstsw ax
    switch (op) {
        case 0x00: case 0x01: case 0x08: case 0x09: case 0x10: case 0x11: case 0x18: case 0x19:
        case 0x20: case 0x21: case 0x28: case 0x29: case 0x30: case 0x31: case 0x88: case 0x89:
        case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: case 0xC6: case 0xC7: case 0x8F:
            return rm;
        case 0x02: case 0x03: case 0x0A: case 0x0B: case 0x12: case 0x13: case 0x1A: case 0x1B:
        case 0x22: case 0x23: case 0x2A: case 0x2B: case 0x32: case 0x33: case 0x69: case 0x6B:
        case 0x8A: case 0x8B: case 0x8D:
            return reg;
        case 0x86: case 0x87: return reg || rm;
        case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x84: case 0x85: case 0xA8: case 0xA9:
        case 0x68: case 0x6A: case 0x90: case 0xA2: case 0xA3: case 0xF5: case 0xF8: case 0xF9: case 0xFC: case 0xFD:
            return false;
        case 0x04: case 0x05: case 0x0C: case 0x0D: case 0x14: case 0x15: case 0x1C: case 0x1D:
        case 0x24: case 0x25: case 0x2C: case 0x2D: case 0x34: case 0x35: case 0xA0: case 0xA1: case 0x98:
            return r == code::kEax;
        case 0x99: return r == code::kEdx;
        case 0x80: case 0x81: case 0x83: return ext != 7 && rm;
        case 0xF6: case 0xF7:
            if (ext <= 1) return false;
            if (ext <= 3) return rm;
            return r == code::kEax || r == code::kEdx;
        case 0xFE: case 0xFF: return ext <= 1 ? rm : ext != 6;
        default:
            return true;
    }
}

// The trace's arguments a caller pushes between b[from] and the call at
// b[call], the last pushed first: kind, start, end, hit, ignore list, count.
// Each one pushed from a `lea r,[esp+x]` is the stack address it names, as an
// offset from esp after the call (the trace pops its arguments); the others
// nothing. Empty unless all six are pushed there and nothing else moves esp.
std::vector<std::optional<std::int32_t>> TraceArgs(const std::vector<Insn>& b, std::size_t from, std::size_t call) {
    constexpr std::size_t kArgs = 6;
    std::vector<std::optional<std::int32_t>> pushed;
    std::map<int, std::int32_t> lea;
    for (std::size_t k = from; k < call; ++k) {
        const Insn& in = b[k];
        if (in.opcode >= 0x50 && in.opcode <= 0x57) {
            const auto it = lea.find(static_cast<int>(in.opcode - 0x50));
            pushed.push_back(it == lea.end() ? std::nullopt : std::optional<std::int32_t>(it->second));
            continue;
        }
        if (in.opcode == kPushImm8 || in.opcode == kPushImm32 || (in.opcode == 0xFF && in.reg == 6)) {
            pushed.push_back(std::nullopt);
            continue;
        }
        if (MayWrite(in, code::kEsp)) return {};
        for (auto it = lea.begin(); it != lea.end();) it = MayWrite(in, it->first) ? lea.erase(it) : std::next(it);
        if (in.opcode == kLea && in.base == code::kEsp && in.index < 0)
            lea[in.reg] = static_cast<std::int32_t>(in.disp) - static_cast<std::int32_t>(pushed.size()) * 4;
    }
    if (pushed.size() != kArgs) return {};
    std::reverse(pushed.begin(), pushed.end());
    return pushed;
}

// A 16-byte stack row the code after a trace call reads into an xmm register
// and then subtracts the row at `start` from, or multiplies by a number
// broadcast to all four lanes. `row` is an offset from esp after the call.
struct RowUse {
    std::int32_t row = 0;
    bool minusStart = false, scaled = false;
};

// The row uses after the trace call at b[call], up to the next call, jump or return.
std::vector<RowUse> RowsAfter(const std::vector<Insn>& b, std::size_t call, std::int32_t start) {
    std::vector<RowUse> out;
    std::map<int, std::int32_t> rows;
    std::set<int> broadcast;
    std::int32_t pushed = 0;
    for (std::size_t k = call + 1; k < b.size() && k < call + 40; ++k) {
        const Insn& in = b[k];
        if (code::Call(in) || code::Ret(in) || in.opcode == kJmp || in.opcode == 0xEB || in.opcode == 0xFF) break;
        if ((in.opcode >= 0x50 && in.opcode <= 0x57) || in.opcode == kPushImm8 || in.opcode == kPushImm32) {
            pushed += 4;
            continue;
        }
        // Only SSE register writes matter here; a movaps store writes memory.
        if (in.map != 1 || !in.has_modrm || in.opcode2 == kMovapsStore) continue;
        const int dst = in.reg;
        if (in.opcode2 == kMovapsLoad && in.HasMemory() && in.base == code::kEsp && in.index < 0) {
            rows[dst] = static_cast<std::int32_t>(in.disp) - pushed;
            broadcast.erase(dst);
            continue;
        }
        if (in.opcode2 == kMovapsLoad && in.mod == 3) {
            if (const auto it = rows.find(in.rm); it != rows.end()) rows[dst] = it->second;
            else rows.erase(dst);
            if (broadcast.count(in.rm)) broadcast.insert(dst);
            else broadcast.erase(dst);
            continue;
        }
        if (in.opcode2 == kShufps && in.mod == 3 && in.rm == dst && in.has_imm && in.imm == 0) {
            rows.erase(dst);
            broadcast.insert(dst);
            continue;
        }
        if ((in.opcode2 == kSub || in.opcode2 == kMul) && in.mod == 3) {
            const auto a = rows.find(dst), c = rows.find(in.rm);
            if (in.opcode2 == kSub && a != rows.end() && c != rows.end() && c->second == start) out.push_back({a->second, true, false});
            if (in.opcode2 == kMul && a != rows.end() && broadcast.count(in.rm)) out.push_back({a->second, false, true});
            if (in.opcode2 == kMul && c != rows.end() && broadcast.count(dst)) out.push_back({c->second, false, true});
        }
        rows.erase(dst);
        broadcast.erase(dst);
    }
    return out;
}

// The hit record the aim cast passes the trace it calls at b[call], from its
// pushes from b[from]: the room up to the next argument above it on the stack,
// and the row it measures the hit from.
std::optional<Hit> AimHit(const std::vector<Insn>& b, std::size_t from, std::size_t call, std::string& why) {
    const auto args = TraceArgs(b, from, call);
    if (args.empty() || !args[1] || !args[3]) {
        why = "the aim cast does not push the trace its six arguments, its start and its hit record off its own stack";
        return std::nullopt;
    }
    const std::int32_t hit = *args[3], start = *args[1];
    std::optional<std::int32_t> next;
    for (const auto& a : args)
        if (a && *a > hit && (!next || *a < *next)) next = *a;
    if (!next) {
        why = "the aim cast passes the trace nothing above its hit record on the stack, so the record's room is not known";
        return std::nullopt;
    }
    std::set<std::int32_t> points;
    for (const RowUse& u : RowsAfter(b, call, start))
        if (u.minusStart) points.insert(u.row - hit);
    Hit h;
    h.size = static_cast<std::uint32_t>(*next - hit);
    if (h.size > kMaxHitBytes) {
        why = "the aim cast leaves its hit record " + std::to_string(h.size) + " bytes, more than the " + std::to_string(kMaxHitBytes) +
              " a trace's record could need";
        return std::nullopt;
    }
    if (points.size() != 1 || *points.begin() < 0 || static_cast<std::uint32_t>(*points.begin()) + 16 > h.size) {
        why = "the aim cast subtracts its start from " + std::to_string(points.size()) + " rows of the hit record, not one inside it";
        return std::nullopt;
    }
    h.point = static_cast<std::uint32_t>(*points.begin());
    return h;
}

// The aim cast: it reads the player camera's world transform (copied out as
// sixteen dwords), then runs the collision world's trace
//   mov ecx,[world]; mov eax,[ecx]; mov eax,[eax+traceSlot]; push ...; push kind; call eax
// and turns the distance to the hit into metres: sqrtss; fmul qword [1/unitsPerMetre].
struct AimShape {
    Trace trace;
    std::uint32_t worldSlot = 0;
    std::optional<Hit> hit;
    std::string hitWhy;
};

std::optional<AimShape> ReadAim(const code::Code& code, std::uintptr_t f) {
    const std::vector<Insn> b = code.Body(f, kAimBody);
    AimShape s;
    s.trace.aimCast = f;
    std::size_t i = 0;
    // The world transform: call r; ... mov ecx,16 ... rep movsd, the last vcall before it.
    for (; i < b.size() && !s.worldSlot; ++i) {
        if (b[i].opcode != kMovsd) continue;
        for (std::size_t j = i; j-- > 0 && j + 6 > i;) {
            if (!code::CallRegister(b[j])) continue;
            int r = -1;
            std::int32_t slot = 0;
            if (j > 0 && b[j - 1].base >= 0 && LoadOff(b[j - 1], b[j - 1].base, r, slot) && r == b[j].rm) s.worldSlot = static_cast<std::uint32_t>(slot);
            break;
        }
    }
    if (!s.worldSlot) return std::nullopt;
    for (; i + 3 < b.size(); ++i) {
        int r0 = -1, r1 = -1;
        std::int32_t zero = 0, slot = 0;
        if (!(b[i].opcode == kMovLoad && b[i].reg == code::kEcx && b[i].IsAbsolute())) continue;
        if (!LoadOff(b[i + 1], code::kEcx, r0, zero) || zero != 0 || !LoadOff(b[i + 2], r0, r1, slot)) continue;
        for (std::size_t j = i + 3; j + 1 < b.size() && j < i + 16; ++j) {
            if (!(b[j].opcode == kPushImm32 && b[j].has_imm && CallsRegister(b[j + 1], r1))) continue;
            s.trace.world = static_cast<std::uint32_t>(b[i].disp);
            s.trace.traceSlot = static_cast<std::uint32_t>(slot);
            s.trace.kind = static_cast<std::uint32_t>(b[j].imm_raw);
            s.hit = AimHit(b, i + 3, j + 1, s.hitWhy);
            bool root = false;
            for (std::size_t k = j + 2; k < b.size() && k < j + 40; ++k) {
                if (TwoByte(b[k], kSqrtss)) root = true;
                if (root && b[k].opcode == kX87Double && b[k].reg == kFmul && b[k].IsAbsolute()) {
                    double scale = 0;
                    std::memcpy(&scale, reinterpret_cast<const void*>(static_cast<std::uint32_t>(b[k].disp)), sizeof scale);
                    if (!(scale > 0)) return std::nullopt;
                    s.trace.unitsPerMetre = 1.0 / scale;
                    return s;
                }
            }
            return std::nullopt;
        }
    }
    return std::nullopt;
}

// Every place the manager is fetched and one of its members called on it:
//   call getter; mov r,[eax]; mov ecx,eax; (add esp,n;) mov r2,[r+slot]; call r2
struct ManagerCall {
    std::uintptr_t getter = 0, call = 0, ret = 0;
    std::uint32_t slot = 0;
};

std::vector<ManagerCall> ManagerCalls(const code::Code& code) {
    std::vector<ManagerCall> out;
    code.Sweep(7, [&](const std::vector<Insn>& w) {
        if (w.size() < 5 || !code::CallRegister(w.back())) return;
        const int fn = w.back().rm;
        std::size_t k = w.size() - 2;
        if (AddEsp(w[k])) --k;
        int r = -1, vt = -1;
        std::int32_t slot = 0, zero = 0;
        if (w[k].base < 0 || !LoadOff(w[k], w[k].base, r, slot) || r != fn) return;
        const int vtReg = w[k].base;
        if (k > 0 && AddEsp(w[k - 1])) --k;
        if (k < 3) return;
        if (!MovRegReg(w[k - 1], code::kEcx, code::kEax)) return;
        if (!LoadOff(w[k - 2], code::kEax, vt, zero) || zero != 0 || vt != vtReg) return;
        if (!code::Call(w[k - 3])) return;
        out.push_back({w[k - 3].target, w.back().rva, code::Next(w.back()), static_cast<std::uint32_t>(slot)});
    });
    return out;
}

// Which of the world reads build the drawn view (Camera::renderReads). A read
// belongs to the drawn view when the function it is in
//  (a) projects a point with it: the engine's world-to-screen opens with
//      fld dword [global]; movaps xmm,[eax+0x30], the returned transform's
//      position row, straight after the read;
//  (b) copies it into a global matrix with the copy Update copies the view
//      matrix with: push eax; mov ecx,global; call copy (the render camera);
//  (c) or asks the manager for three or more different members: the render
//      camera's set-up, and the cursor's pick ray, a Scaleform movie's member
//      that takes a point on the screen back into the world and so has to go
//      through the view on the screen. Both read the world transform, the
//      near plane and the field of view together.
// Every read in such a function is a render read. The rest (two members at
// most, none of them projected or copied) are aim and gameplay.
struct RenderSearch {
    std::set<std::uintptr_t> reads;
    std::set<std::uintptr_t> copying;  // the (b) functions
    std::set<std::uintptr_t> asking;   // the (c) functions
    std::set<std::uintptr_t> projecting;  // the (a) functions
};

RenderSearch FindRenderReads(const code::Code& code, const std::vector<ManagerCall>& calls, std::uint32_t worldSlot, std::uintptr_t copy) {
    RenderSearch s;
    std::set<std::uintptr_t> getters;
    for (const ManagerCall& c : calls)
        if (c.slot == worldSlot) getters.insert(c.getter);
    std::map<std::uintptr_t, std::set<std::uint32_t>> slots;
    std::map<std::uintptr_t, std::vector<std::uintptr_t>> reads;
    std::set<std::uintptr_t> render;
    for (const ManagerCall& c : calls) {
        if (!getters.count(c.getter)) continue;
        const std::uintptr_t f = code.FunctionOf(c.call);
        if (!f) continue;
        slots[f].insert(c.slot);
        if (c.slot != worldSlot) continue;
        reads[f].push_back(c.ret);
        std::vector<Insn> after;
        for (std::uintptr_t at = c.ret; after.size() < kRenderLook;) {
            const std::optional<Insn> in = code::Decode(at);
            if (!in) break;
            after.push_back(*in);
            at = code::Next(*in);
        }
        // fld dword [abs]; movaps xmm,[eax+position row]: the projection's opening.
        const bool projects = after.size() >= 2 && after[0].opcode == kX87Single && after[0].reg == kFld && after[0].IsAbsolute() &&
                              TwoByte(after[1], kMovapsLoad) && after[1].base == code::kEax && after[1].disp == kPositionRow;
        const bool copies =
            after.size() == 3 && after[0].opcode == kPushEax && after[1].opcode == kMovEcxImm && code::Call(after[2]) && after[2].target == copy;
        if (projects || copies) render.insert(f);
        if (copies) s.copying.insert(f);
        if (projects) s.projecting.insert(f);
    }
    for (const auto& [f, set] : slots)
        if (set.size() >= 3 && reads.count(f)) render.insert(f), s.asking.insert(f);
    for (const std::uintptr_t f : render)
        for (const std::uintptr_t r : reads[f]) s.reads.insert(r);
    return s;
}

Camera FindCamera(const code::Code& code, const AimShape& aim, const std::vector<ManagerCall>& calls, RenderSearch& search) {
    std::string why;
    const std::uintptr_t manager = OneVtable(code, ".?AVCameraManager@@", why);
    if (!manager) throw std::runtime_error(why);
    Camera c;
    c.playerCamera = OneVtable(code, ".?AVPlayerCamera@@", why);
    if (!c.playerCamera) throw std::runtime_error(why);
    c.worldSlot = aim.worldSlot;
    const std::vector<std::uintptr_t> cam = code.Entries(c.playerCamera);
    if (c.worldSlot % 4 || c.worldSlot / 4 >= cam.size()) throw std::runtime_error("the aim cast's camera slot is past the player camera's vtable");
    const auto member = FieldAddress(code, cam[c.worldSlot / 4]);
    if (!member) throw std::runtime_error("the player camera's world slot " + Hex(c.worldSlot) + " does not return a field's address");
    c.worldMember = static_cast<std::uint32_t>(*member);

    const std::vector<std::uintptr_t> entries = code.Entries(manager);
    std::set<std::int32_t> held;
    std::vector<std::uint32_t> worldForwarders;
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (const auto f = Forwarder(code, entries[i])) {
            held.insert(f->first);
            if (static_cast<std::uint32_t>(f->second) == c.worldSlot) worldForwarders.push_back(static_cast<std::uint32_t>(i * 4));
        }
    if (held.size() != 1) throw std::runtime_error("the camera manager hands calls on to " + std::to_string(held.size()) + " members, not one active camera");
    c.active = static_cast<std::uint32_t>(*held.begin());
    if (worldForwarders.size() != 1)
        throw std::runtime_error("the camera manager hands the world slot on from " + std::to_string(worldForwarders.size()) + " members, not one");
    c.managerWorldSlot = worldForwarders[0];

    std::vector<std::uintptr_t> updates;
    Camera found = c;
    std::uintptr_t copy = 0;
    for (const std::uintptr_t e : entries) {
        Camera t = c;
        std::uintptr_t cp = 0;
        if (ReadUpdate(code, e, c.active, t, cp)) updates.push_back(e), found = t, copy = cp;
    }
    if (updates.size() != 1)
        throw std::runtime_error(std::to_string(updates.size()) + " camera manager members store the tangent of the camera's field of view, not one");
    found.update = updates[0];
    search = FindRenderReads(code, calls, found.managerWorldSlot, copy);
    if (search.reads.empty()) throw std::runtime_error("no world read builds the drawn view, so the aim would follow the head");
    found.renderReads = search.reads;
    return found;
}

// The near plane: in the functions that copy the render camera, the first
// float stored to a global straight after a manager member returns.
// The aspect: the float global behind a getter (fld [g]; ret) the (c)
// functions call.
Part<Frame> FindFrame(const code::Code& code, const RenderSearch& search) {
    Part<Frame> out;
    Frame f;
    std::set<std::uintptr_t> nears;
    for (const std::uintptr_t fn : search.copying) {
        const std::vector<Insn> b = code.Body(fn, kUpdateBody);
        for (std::size_t i = 0; i + 1 < b.size(); ++i)
            if (code::CallRegister(b[i]) && FstpTo(b[i + 1]) && b[i + 1].IsAbsolute()) {
                nears.insert(static_cast<std::uint32_t>(b[i + 1].disp));
                break;
            }
    }
    std::set<std::uintptr_t> aspects;
    for (const std::uintptr_t fn : search.asking)
        for (const Insn& in : code.Body(fn, kUpdateBody))
            if (code::Call(in))
                if (const auto g = FloatGetter(code, in.target)) aspects.insert(*g);
    if (nears.size() != 1) out.why = std::to_string(nears.size()) + " globals take the render camera's near plane, not one";
    else if (aspects.size() != 1) out.why = std::to_string(aspects.size()) + " float getters are read with the field of view, not one aspect";
    else {
        f.nearPlane = *nears.begin();
        f.aspect = *aspects.begin();
        out.value = f;
    }
    return out;
}

// Update fetches the player: mov ecx,[context]; call getter; mov r,[eax+member],
// where the getter is mov eax,[ecx+i]; mov eax,[ecx+eax*4]; ret.
Part<Player> FindPlayer(const code::Code& code, std::uintptr_t update) {
    Part<Player> out;
    const std::vector<Insn> b = code.Body(update, kUpdateBody);
    std::set<std::tuple<std::uintptr_t, std::uint32_t, std::uint32_t>> seen;
    for (std::size_t i = 0; i + 2 < b.size(); ++i) {
        if (!(b[i].opcode == kMovLoad && b[i].reg == code::kEcx && b[i].IsAbsolute() && code::Call(b[i + 1]))) continue;
        int r = -1;
        std::int32_t member = 0;
        if (!LoadOff(b[i + 2], code::kEax, r, member)) continue;
        const std::vector<Insn> g = code.Body(b[i + 1].target, kShortBody);
        if (g.size() < 3 || g[0].opcode != kMovLoad || g[0].base != code::kEcx || g[0].index >= 0 || g[0].reg != code::kEax || g[1].opcode != kMovLoad ||
            g[1].base != code::kEcx || g[1].index != code::kEax || g[1].scale != 4 || g[1].disp != 0 || !code::Ret(g[2]))
            continue;
        seen.insert({static_cast<std::uint32_t>(b[i].disp), static_cast<std::uint32_t>(g[0].disp), static_cast<std::uint32_t>(member)});
    }
    if (seen.size() != 1) {
        out.why = "the camera manager's update fetches the player " + std::to_string(seen.size()) + " ways, not one";
        return out;
    }
    const auto& [context, slot, member] = *seen.begin();
    out.value = Player{context, slot, member};
    return out;
}

// The start of the function holding `at` that some pointer in .rdata names
// (a virtual member whose class has no RTTI), or 0.
std::uintptr_t PointedStart(const code::Code& code, std::uintptr_t at) {
    const code::Range& r = code.image().rdata;
    std::uintptr_t best = 0;
    for (std::uintptr_t p = r.begin; p + 4 <= r.end; p += 4) {
        const std::uintptr_t v = U32(p);
        if (v <= at && at - v < 0x400 && v > best) best = v;
    }
    return best;
}

// Where in .rdata the pointer to `f` is, when one pointer names it.
std::uintptr_t PointerTo(const code::Code& code, std::uintptr_t f) {
    const code::Range& r = code.image().rdata;
    std::uintptr_t at = 0;
    for (std::uintptr_t p = r.begin; p + 4 <= r.end; p += 4)
        if (U32(p) == f) {
            if (at) return 0;
            at = p;
        }
    return at;
}

// The reticle controller's update: its one member that runs the aim cast,
// taking one argument (dt). Why not, or "".
std::string ReticleUpdate(const code::Code& code, const AimShape& aim, Reticle& r) {
    std::string why;
    const std::uintptr_t controller = OneVtable(code, ".?AVNsReticleMovieController@@", why);
    if (!controller) return why;
    std::vector<std::uintptr_t> updates;
    for (const std::uintptr_t e : code.Entries(controller))
        for (const Insn& in : code.Body(e, 600))
            if (code::Call(in) && in.target == aim.trace.aimCast) {
                updates.push_back(e);
                break;
            }
    if (updates.size() != 1) return std::to_string(updates.size()) + " reticle controller members run the aim cast, not one";
    r.update = updates[0];
    if (!Pops(code, r.update, 4)) return "the reticle controller's update does not take one argument (dt) as the detour does";
    return {};
}

// The movie's stage: a function that asks the movie at [esi+movie] for its
// visible rect (mov ecx,[esi+m]; mov edx,[ecx]; mov edx,[edx+rect]; call edx)
// and twice for its stage size (mov ecx,[esi+m]; call stage).
// It is the one that places a world point on the movie's stage: it calls
// the one caller of a world-to-screen projection (a render read (a)).
// Why not, or "".
std::string MovieStage(const code::Code& code, const RenderSearch& search, Reticle& r) {
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uintptr_t>> stages;
    std::set<std::uintptr_t> helpers;
    for (const std::uintptr_t w2s : search.projecting) {
        std::set<std::uintptr_t> wrappers;
        for (const std::uintptr_t at : code.CallsTo(w2s)) wrappers.insert(code.FunctionOf(at));
        if (wrappers.size() != 1) continue;
        for (const std::uintptr_t at : code.CallsTo(*wrappers.begin())) helpers.insert(code.FunctionOf(at));
    }
    for (const std::uintptr_t h : helpers) {
        const std::vector<Insn> b = code.Body(h, 400);
        std::map<std::pair<std::int32_t, std::uintptr_t>, int> sizes;
        std::set<std::pair<std::int32_t, std::int32_t>> rects;
        for (std::size_t i = 0; i + 1 < b.size(); ++i) {
            int r0 = -1;
            std::int32_t m = 0;
            if (!LoadOff(b[i], code::kEsi, r0, m) || r0 != code::kEcx) continue;
            // The movie's next call, before anything else is put in ECX.
            int vt = -1, fn = -1;
            std::int32_t slot = 0;
            for (std::size_t j = i + 1; j < b.size() && j < i + 8; ++j) {
                const Insn& in = b[j];
                int to = -1;
                std::int32_t d = 0;
                if (code::Call(in)) {
                    ++sizes[{m, in.target}];
                    break;
                }
                if (fn >= 0 && CallsRegister(in, fn)) {
                    rects.insert({m, slot});
                    break;
                }
                if (vt < 0 && LoadOff(in, code::kEcx, to, d) && d == 0) vt = to;
                else if (vt >= 0 && fn < 0 && LoadOff(in, vt, to, d)) fn = to, slot = d;
                else if (in.has_modrm && in.mod == 3 && (in.opcode == kMovLoad || in.opcode == kLea) && in.reg == code::kEcx) break;
                else if (in.opcode == kLea && in.reg == code::kEcx) break;
            }
        }
        for (const auto& [ms, n] : sizes)
            for (const auto& [m, slot] : rects)
                if (n >= 2 && ms.first == m) stages.insert({static_cast<std::uint32_t>(m), static_cast<std::uint32_t>(slot), ms.second});
    }
    if (stages.size() != 1) return std::to_string(stages.size()) + " functions read a movie's visible rect and stage size, not one";
    std::tie(r.movie, r.visibleRectSlot, r.stageSize) = *stages.begin();
    return {};
}

// The GFx value's layout, from Scaleform's own switch on a value's type, one
// of whose cases puts the value's number on the x87. The switch loads the type
// off the value, bounds it and jumps through a table indexed by it; the type
// is only moved between registers and masked by `and` on the way, so type k
// takes case k, and that case loads a double off the value. The type's and
// the number's offsets are read off the load and the case (dxhr.exe
// 0x843598). Why not, or "".
std::string GfxNumber(const code::Code& code, Reticle& r) {
    std::set<std::tuple<std::int32_t, std::uint32_t, std::int32_t>> found;
    const code::Image& image = code.image();
    code.Sweep(1, [&](const std::vector<Insn>& at) {
        const Insn& jump = at.back();
        if (!(jump.opcode == 0xFF && jump.reg == kJmpSlash && jump.HasMemory() && jump.base < 0 && jump.index >= 0 && jump.scale == 4)) return;
        std::optional<std::uint32_t> last;
        int value = -1;
        std::int32_t type = 0;
        // Back from the jump: the compare of its index, then the load of it,
        // followed through moves and masks, with nothing else writing it.
        int index = jump.index;
        std::uint32_t mask = ~0u;
        const std::vector<Insn> before = code.Before(jump.rva, 8);
        for (std::size_t k = before.size(); k-- > 0;) {
            const Insn& in = before[k];
            const bool onIndex = in.has_modrm && in.mod == 3 && in.rm == index && in.has_imm;
            if (!last && (in.opcode == 0x83 || in.opcode == 0x81) && in.reg == 7 && onIndex) {
                last = static_cast<std::uint32_t>(in.imm);
                continue;
            }
            if ((in.opcode == 0x83 || in.opcode == 0x81) && in.reg == 4 && onIndex) {
                mask &= static_cast<std::uint32_t>(in.imm);
                continue;
            }
            if (in.has_modrm && in.mod == 3 && ((in.opcode == kMovLoad && in.reg == index) || (in.opcode == 0x89 && in.rm == index))) {
                index = in.opcode == kMovLoad ? in.rm : in.reg;
                continue;
            }
            if (in.opcode == kMovLoad && in.reg == index && in.HasMemory() && in.base >= 0 && in.base != code::kEsp && in.index < 0) {
                value = in.base;
                type = static_cast<std::int32_t>(in.disp);
                break;
            }
            if (MayWrite(in, index)) return;
        }
        if (!last || value < 0 || *last > 64 || (*last & ~mask) != 0) return;
        const std::uintptr_t table = static_cast<std::uint32_t>(jump.disp);
        for (std::uint32_t k = 0; k <= *last; ++k) {
            const std::uintptr_t entry = table + 4 * k;
            if (!image.text.Holds(entry) && !image.rdata.Holds(entry)) return;
            const std::uintptr_t target = U32(entry);
            if (!image.text.Holds(target)) return;
            const std::optional<Insn> c = code::Decode(target);
            if (c && c->opcode == 0xDD && c->reg == kFld && c->HasMemory() && c->base == value && c->index < 0)
                found.insert({type, k, static_cast<std::int32_t>(c->disp)});
        }
    });
    if (found.size() != 1) return std::to_string(found.size()) + " switches on a value's type load its number as a double, not one";
    const auto [type, kind, number] = *found.begin();
    if (type < 0 || number < 0 || (number < type + 4 && type < number + 8))
        return "the value's type at " + Hex(static_cast<std::uint32_t>(type)) + " and its number at " + Hex(static_cast<std::uint32_t>(number)) + " overlap";
    if (type + 4 > static_cast<std::int32_t>(kGfxValueBytes) || number + 8 > static_cast<std::int32_t>(kGfxValueBytes))
        return "the value's type at " + Hex(static_cast<std::uint32_t>(type)) + " or its number at " + Hex(static_cast<std::uint32_t>(number)) +
               " lies past the " + std::to_string(kGfxValueBytes) + " bytes the reticle builds it in";
    r.gfxType = static_cast<std::uint32_t>(type);
    r.gfxNumberType = kind;
    r.gfxNumber = static_cast<std::uint32_t>(number);
    return {};
}

// Scaleform's SetVariable names its own error text; the GFx movie's
// vtable is where the pointer to it is, from the start of that table.
// Why not, or "".
std::string GfxSetVariable(const code::Code& code, Reticle& r) {
    const std::vector<std::uintptr_t> texts = code.Strings("Error: NULL pathToVar passed to SetVariable/SetDouble()\n");
    if (texts.size() != 1) return "Scaleform's SetVariable error text is in the image " + std::to_string(texts.size()) + " times, not once";
    const std::vector<std::uintptr_t> naming = code.Naming(static_cast<std::uint32_t>(texts[0]));
    std::set<std::uintptr_t> setters;
    for (const std::uintptr_t at : naming)
        if (const std::uintptr_t f = PointedStart(code, at)) setters.insert(f);
    if (setters.size() != 1) return std::to_string(setters.size()) + " functions name Scaleform's SetVariable error, not one";
    r.gfxSetVariable = *setters.begin();
    const std::uintptr_t slotAt = PointerTo(code, r.gfxSetVariable);
    if (!slotAt) return "Scaleform's SetVariable is not in one vtable";
    std::uintptr_t table = slotAt;
    while (code.image().text.Holds(U32(table - 4))) table -= 4;
    r.gfxSlot = static_cast<std::uint32_t>(slotAt - table);
    return {};
}

// The movie's member that hands SetVariable on: mov edx,[esp+8];
// mov ecx,[ecx+gfx]; mov eax,[ecx]; mov eax,[eax+gfxSlot]; push 1; ... call eax.
// Why not, or "".
std::string MovieSetVariable(const code::Code& code, Reticle& r) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> wrappers;
    const std::vector<std::uintptr_t> movie = code.Entries(r.movieVtable);
    for (std::size_t i = 0; i < movie.size(); ++i) {
        const std::vector<Insn> b = code.Body(movie[i], kShortBody);
        if (b.size() < 5) continue;
        int r0 = -1, r1 = -1, r2 = -1;
        std::int32_t g = 0, zero = 0, slot = 0;
        if (!LoadOff(b[1], code::kEcx, r0, g) || r0 != code::kEcx || !LoadOff(b[2], code::kEcx, r1, zero) || zero != 0) continue;
        if (!LoadOff(b[3], r1, r2, slot) || static_cast<std::uint32_t>(slot) != r.gfxSlot) continue;
        if (!(b[4].opcode == kPushImm8 && b[4].imm == 1)) continue;
        wrappers.push_back({static_cast<std::uint32_t>(i * 4), static_cast<std::uint32_t>(g)});
    }
    if (wrappers.size() != 1) return std::to_string(wrappers.size()) + " movie members hand Scaleform's SetVariable on, not one";
    std::tie(r.setVariableSlot, r.gfxMovie) = wrappers[0];
    r.setVariable = movie[r.setVariableSlot / 4];
    if (r.visibleRectSlot % 4 || r.visibleRectSlot / 4 >= movie.size()) return "the visible rect slot is past the movie's vtable";
    r.visibleRect = movie[r.visibleRectSlot / 4];
    return {};
}

// The child movie's two slots, which hand both on to one parent member.
// Why not, or "".
std::string ChildMovie(const code::Code& code, Reticle& r) {
    std::string why;
    r.childVtable = OneVtable(code, ".?AVScaleformChildMovieInstance@@", why);
    if (!r.childVtable) return why;
    const std::vector<std::uintptr_t> child = code.Entries(r.childVtable);
    if (std::max(r.setVariableSlot, r.visibleRectSlot) / 4 >= child.size()) return "the child movie's vtable is shorter than the movie's";
    r.childSetVariable = child[r.setVariableSlot / 4];
    r.childVisibleRect = child[r.visibleRectSlot / 4];
    const std::optional<std::int32_t> setsOn = HandsOn(code, r.childSetVariable, r.setVariableSlot);
    const std::optional<std::int32_t> readsOn = HandsOn(code, r.childVisibleRect, r.visibleRectSlot);
    if (!setsOn || setsOn != readsOn || *setsOn <= 0) return "the child movie does not hand SetVariable and its visible rect on to one parent member";
    r.parent = static_cast<std::uint32_t>(*setsOn);
    return {};
}

Part<Reticle> FindReticle(const code::Code& code, const AimShape& aim, const RenderSearch& search) {
    Part<Reticle> out;
    Reticle r;
    out.why = ReticleUpdate(code, aim, r);
    if (out.why.empty()) r.movieVtable = OneVtable(code, ".?AVScaleformMovieInstance@@", out.why);
    if (out.why.empty()) out.why = MovieStage(code, search, r);
    if (out.why.empty()) out.why = GfxSetVariable(code, r);
    if (out.why.empty()) out.why = GfxNumber(code, r);
    if (out.why.empty()) out.why = MovieSetVariable(code, r);
    if (out.why.empty()) out.why = ChildMovie(code, r);
    if (out.why.empty()) out.value = r;
    return out;
}

// The "ironsightleave" binding: push "ironsightleave"; ...; mov [eax+n], handler,
// where the handler asks push state; call isInState. The player entity hands
// that call to its controller: mov ecx,[ecx+controller]; test ecx,ecx; je; jmp isInState.
Part<Sights> FindSights(const code::Code& code) {
    Part<Sights> out;
    std::set<std::pair<std::uintptr_t, std::uint32_t>> asks;
    for (const std::uintptr_t s : code.Strings("ironsightleave"))
        for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(s))) {
            std::uintptr_t p = at;
            for (std::size_t n = 0; n < kAfterBinding; ++n) {
                const std::optional<Insn> in = code::Decode(p);
                if (!in) break;
                p = code::Next(*in);
                const std::uint32_t handler = static_cast<std::uint32_t>(in->imm);
                if (!(in->opcode == kMovStoreImm && in->HasMemory() && in->has_imm && code.image().text.Holds(handler))) continue;
                const std::vector<Insn> h = code.Body(handler, kHandlerBody);
                for (std::size_t i = 0; i + 1 < h.size(); ++i)
                    if (h[i].opcode == kPushImm8 && code::Call(h[i + 1])) asks.insert({h[i + 1].target, static_cast<std::uint32_t>(h[i].imm)});
                break;
            }
        }
    if (asks.size() != 1) {
        out.why = "the ironsightleave binding asks " + std::to_string(asks.size()) + " player states, not one";
        return out;
    }
    Sights s;
    std::tie(s.isInState, s.state) = *asks.begin();
    std::set<std::uint32_t> offsets;
    std::set<std::uintptr_t> thunks;
    code.Sweep(4, [&](const std::vector<Insn>& w) {
        if (w.size() < 4 || w[3].opcode != kJmp || w[3].target != s.isInState) return;
        int r = -1;
        std::int32_t d = 0;
        if (!LoadOff(w[0], code::kEcx, r, d) || r != code::kEcx) return;
        if (!(w[1].opcode == kTest && w[1].mod == 3 && w[1].reg == code::kEcx && w[1].rm == code::kEcx && w[2].opcode == kJe)) return;
        offsets.insert(static_cast<std::uint32_t>(d));
        thunks.insert(w[0].rva);
    });
    if (offsets.size() != 1) {
        out.why = std::to_string(offsets.size()) + " members hand the player state query to a controller, not one";
        return out;
    }
    s.controller = *offsets.begin();
    // That member is called on the player's pawn, which gameplay fetches from
    // the player's instance with a cdecl getter: push instance; call pawnOf;
    // ...; mov ecx,eax; call thunk. The getter most such calls go through.
    std::map<std::uintptr_t, int> producers;
    for (const std::uintptr_t thunk : thunks)
        for (const std::uintptr_t at : code.CallsTo(thunk)) {
            // Back from the call: the mov ecx,eax that sets its this, then the call
            // whose result that is.
            const std::vector<Insn> before = code.Before(at, 8);
            std::size_t i = before.size();
            while (i > 0 && !MovRegReg(before[i - 1], code::kEcx, code::kEax)) --i;
            while (i > 0 && !code::Call(before[i - 1])) --i;
            if (i > 0) ++producers[before[i - 1].target];
        }
    std::uintptr_t best = 0;
    int most = 0, next = 0;
    for (const auto& [f, n] : producers)
        if (n > most) next = most, most = n, best = f;
        else if (n > next) next = n;
    if (!best || most < 2 * next) {
        out.why = "no one getter hands the player's pawn to the state query (" + std::to_string(most) + " calls against " + std::to_string(next) + ")";
        return out;
    }
    s.pawnOf = best;
    s.controllerVtable = OneVtable(code, ".?AVNsPlayerController@@", out.why);
    if (!s.controllerVtable) return out;
    out.value = s;
    return out;
}

// The hit record, with its normal: the row the other callers of the aim
// cast's trace that scale a row of their record by a number agree on.
Part<Hit> FindHit(const code::Code& code, const AimShape& aim) {
    Part<Hit> out;
    if (!aim.hit) {
        out.why = aim.hitWhy;
        return out;
    }
    Hit h = *aim.hit;
    std::set<std::int32_t> rows;
    for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(aim.trace.world))) {
        const std::vector<Insn> head = code.Body(at, 24);
        int r0 = -1, r1 = -1;
        std::int32_t zero = 0, slot = 0;
        if (head.size() < 4 || !(head[0].opcode == kMovLoad && head[0].reg == code::kEcx && head[0].IsAbsolute())) continue;
        if (!LoadOff(head[1], code::kEcx, r0, zero) || zero != 0 || !LoadOff(head[2], r0, r1, slot) ||
            static_cast<std::uint32_t>(slot) != aim.trace.traceSlot)
            continue;
        std::size_t call = 3;
        while (call < head.size() && !CallsRegister(head[call], r1)) ++call;
        if (call == head.size()) continue;
        const std::vector<Insn> b = code.Body(at, call + 40);
        const auto args = TraceArgs(b, 3, call);
        if (args.empty() || !args[1] || !args[3]) continue;
        for (const RowUse& u : RowsAfter(b, call, *args[1]))
            if (u.scaled) rows.insert(u.row - *args[3]);
    }
    if (rows.size() == 1 && *rows.begin() >= 0 && static_cast<std::uint32_t>(*rows.begin()) + 16 <= h.size &&
        std::abs(*rows.begin() - static_cast<std::int32_t>(h.point)) >= 16)
        h.normal = static_cast<std::uint32_t>(*rows.begin());
    else
        h.normalWhy = std::to_string(rows.size()) + " rows of the hit record are scaled by a number after the trace, not one inside it beside the point";
    out.value = h;
    return out;
}

std::optional<AimShape> FindAim(const code::Code& code, std::string& why) {
    std::vector<AimShape> found;
    std::set<std::uintptr_t> tried;
    code.Sweep(1, [&](const std::vector<Insn>& w) {
        if (!TwoByte(w.back(), kSqrtss)) return;
        const std::uintptr_t f = code.FunctionOf(w.back().rva);
        if (!f || !tried.insert(f).second) return;
        if (auto s = ReadAim(code, f)) found.push_back(*s);
    });
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " functions read the camera, trace the world and measure the hit, not one aim cast";
        return std::nullopt;
    }
    return found[0];
}

}  // namespace

Found Discover(const code::Code& code) {
    Found f;
    std::string aimWhy;
    const std::optional<AimShape> aim = FindAim(code, aimWhy);
    if (!aim) throw std::runtime_error(aimWhy);
    const std::vector<ManagerCall> calls = ManagerCalls(code);
    RenderSearch search;
    f.camera = FindCamera(code, *aim, calls, search);
    if (!Pops(code, f.camera.update, 0)) throw std::runtime_error("the camera manager's update takes arguments, and the detour takes none");
    f.frame = FindFrame(code, search);
    f.trace = aim->trace;
    f.hit = FindHit(code, *aim);
    f.player = FindPlayer(code, f.camera.update);
    f.reticle = FindReticle(code, *aim, search);
    f.sights = FindSights(code);
    return f;
}

}  // namespace uht::cdc::found
