// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <vector>

namespace uht::creation::code {
namespace {

// The last store `init` makes into [rcx + disp] before rcx is first written,
// by disp.
std::map<std::int64_t, const Insn*> RcxStores(const Insns& body) {
    std::map<std::int64_t, const Insn*> out;
    for (const Insn& in : body) {
        if (in.IsMem(kRcx) && in.opcode != 0x8D && !ReadsMemory(in)) out[in.disp] = &in;
        if (insn::Clobbers(in, kRcx) || insn::IsRet(in)) break;
    }
    return out;
}

// Whether `body` reads `reg` as it came in (a pointer argument, dereferenced
// or copied) before anything writes it.
bool ReadsArgument(const Insns& body, int reg) {
    for (const Insn& in : body) {
        if (in.HasMemory() && (in.base == reg || in.index == reg)) return true;
        if (in.has_modrm && in.mod == 3 && ((in.opcode == 0x8B && in.rm == reg) || (in.opcode == 0x89 && in.reg == reg))) return true;
        if (insn::Clobbers(in, reg) || insn::IsRet(in)) return false;
    }
    return false;
}

bool IsImmStore(const Insn* in, std::int64_t imm, bool word) {
    return in && in->opcode == 0xC7 && !in->rex_w && in->opsize16 == word && in->has_imm && (in->imm & (word ? 0xFFFF : 0xFFFFFFFF)) == imm;
}

bool IsByteStore(const Insn* in) { return in && in->map == 0 && (in->opcode == 0x88 || in->opcode == 0xC6); }

// What a dword of the pick's buffer, of the init's stack, of an xmm register
// or of a general register holds as the init is followed in a line: the
// arguments it came from, and whether anything but a copy, a shuffle, a
// select or a product with a constant went into it. No sources and not
// derived is zero. `mask` marks a comparison's result.
enum : std::uint32_t { kFromFilter = 1, kFromOrigin = 2, kFromDirection = 4, kFromLength = 8, kFromConstant = 16, kFromUnknown = 32 };

struct Lane {
    std::uint32_t from = 0;
    bool derived = false;
    bool mask = false;
    bool Zero() const { return from == 0 && !derived; }
    // `arg` alone, perhaps scaled by a constant.
    bool Only(std::uint32_t arg) const { return !derived && (from & ~kFromConstant) == arg; }
};

constexpr Lane kUnknownLane{kFromUnknown, true, false};
constexpr Lane kConstantLane{kFromConstant, false, false};

Lane Join(Lane a, Lane b, bool derived) { return {a.from | b.from, derived || a.derived || b.derived, false}; }

using Lanes = std::array<Lane, 4>;

struct InitLanes {
    std::map<std::int64_t, Lane> buffer;  // [rcx + d], one per dword stored whole
    std::set<std::int64_t> zeroVectors;   // 16-byte stores of zero into the buffer, by d
    std::set<std::int64_t> written;       // every byte of the buffer stored to
    std::set<std::int64_t> zeroBytes;     // bytes of the buffer whose last store was a zero
    std::map<std::int64_t, std::uint32_t> lastStore;  // the RVA of the last store to each byte of the buffer
};

// The memory operands the init follower lets through: the loads it models or
// that only read (compares, tests, widening loads) and the stores it models.
// Anything else touching memory may write it unseen.
bool FollowedMemoryOp(const Insn& in) {
    if (in.map == 0) {
        switch (in.opcode) {
            case 0x88: case 0x89: case 0x8B: case 0x8D: case 0xC6: case 0xC7: case 0x63:
            case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x84: case 0x85:
                return true;
            case 0x80: case 0x81: case 0x83:
                return (in.reg & 7) == 7;
            case 0xF6: case 0xF7:
                return (in.reg & 7) == 0;
            default:
                return false;
        }
    }
    switch (in.opcode2) {
        case 0x10: case 0x11: case 0x14: case 0x15: case 0x28: case 0x29: case 0x6F: case 0x7F: case 0xC2: case 0xC6:
        case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: case 0x58: case 0x59: case 0x5C:
        case 0x5D: case 0x5E: case 0x5F: case 0xDB: case 0xDF: case 0xEB: case 0xEF: case 0xB6: case 0xB7: case 0xBE: case 0xBF:
        case 0x0D: case 0x18: case 0x1F:
            return true;
        default:
            return false;
    }
}

// Follows the init (branch-free, as the Fallout 4 builds have it) from entry
// to its ret: rcx is the buffer, edx the filter, r8 and r9 point at the
// origin and direction, and the fifth argument, [entry rsp + 0x28], is the
// length. Anything it does not model that writes memory, or that it cannot
// tell the effect of, stops it.
bool FollowInit(const Insns& body, InitLanes& out, std::string& why) {
    std::array<Lanes, 16> xmm;
    for (Lanes& x : xmm) x.fill(kUnknownLane);
    std::array<Lane, 16> gpr;
    gpr.fill(kUnknownLane);
    gpr[kRdx] = {kFromFilter, false, false};
    std::map<std::int64_t, Lane> stack;  // by dword, relative to rsp at entry
    stack[0x28] = {kFromLength, false, false};
    std::int64_t rsp = 0;
    bool rcxLive = true;
    const auto stop = [&](const char* what, const Insn& in) {
        char b[160];
        std::snprintf(b, sizeof(b), "%s at 0x%X", what, in.rva);
        why = b;
        return false;
    };
    const auto memLane = [&](const Insn& in, std::int64_t extra) -> Lane {
        if (in.IsRipRelative()) return kConstantLane;
        if (in.index != Insn::kNone) return kUnknownLane;
        const std::int64_t d = in.disp + extra;
        if (in.base == kR8 && (d == 0 || d == 4 || d == 8)) return {kFromOrigin, false, false};
        if (in.base == kR9 && (d == 0 || d == 4 || d == 8)) return {kFromDirection, false, false};
        if (in.base == kRsp) {
            const auto it = stack.find(rsp + d);
            return it == stack.end() ? kUnknownLane : it->second;
        }
        if (in.base == kRcx && rcxLive) {
            const auto it = out.buffer.find(d);
            return it == out.buffer.end() ? kUnknownLane : it->second;
        }
        return kUnknownLane;
    };
    const auto memLanes = [&](const Insn& in) {
        Lanes l;
        for (std::size_t i = 0; i < 4; ++i) l[i] = memLane(in, 4 * static_cast<std::int64_t>(i));
        return l;
    };
    const auto forget = [](std::map<std::int64_t, Lane>& to, std::int64_t at, int bytes) {
        for (auto it = to.begin(); it != to.end();) it = it->first < at + bytes && at < it->first + 4 ? to.erase(it) : std::next(it);
    };
    // A store of `bytes` from `lanes`, one per dword. Whatever it overlaps is
    // forgotten first, and a store of under 4 bytes leaves its dword unknown.
    // False for a store anywhere but the stack or the buffer.
    const auto store = [&](const Insn& in, const Lane* lanes, int bytes) {
        if (in.index != Insn::kNone) return false;
        std::map<std::int64_t, Lane>* to = nullptr;
        std::int64_t at = in.disp;
        if (in.base == kRsp) {
            to = &stack;
            at += rsp;
        } else if (in.base == kRcx && rcxLive) {
            to = &out.buffer;
            for (int b = 0; b < bytes; ++b) {
                out.written.insert(at + b);
                out.lastStore[at + b] = in.rva;
                if (lanes[bytes < 4 ? 0 : b / 4].Zero()) out.zeroBytes.insert(at + b);
                else out.zeroBytes.erase(at + b);
            }
            for (auto it = out.zeroVectors.begin(); it != out.zeroVectors.end();)
                it = *it < at + bytes && at < *it + 16 ? out.zeroVectors.erase(it) : std::next(it);
            bool zero = bytes == 16;
            for (int i = 0; zero && i < 4; ++i) zero = lanes[i].Zero();
            if (zero) out.zeroVectors.insert(at);
        } else {
            return false;
        }
        forget(*to, at, bytes);
        if (bytes < 4) (*to)[at & ~std::int64_t{3}] = kUnknownLane;
        for (int i = 0; i < bytes / 4; ++i) (*to)[at + 4 * i] = lanes[i];
        return true;
    };
    for (const Insn& in : body) {
        if (insn::IsRet(in)) return true;
        if (in.vex || in.map >= 2) return stop("VEX or SSE4 code, which is not followed,", in);
        if (in.relative || (in.map == 0 && in.opcode == 0xFF && in.has_modrm && (in.reg & 7) >= 2 && (in.reg & 7) <= 5))
            return stop("a branch or a call", in);
        // A8 and A9 among the string instructions are test al/eax, imm, which the walk follows.
        if (in.map == 0 && ((in.opcode >= 0xA4 && in.opcode <= 0xAF && in.opcode != 0xA8 && in.opcode != 0xA9) ||
                            (in.opcode >= 0xD8 && in.opcode <= 0xDF)))
            return stop("a string or x87 instruction", in);
        if (in.map == 1 && !in.has_modrm) return stop("an instruction with no operands it can follow", in);
        if (in.HasMemory() && !FollowedMemoryOp(in)) return stop("a memory operand of an instruction that is not followed", in);
        if (in.map == 0 && in.opcode >= 0x50 && in.opcode <= 0x5F) {
            const auto r = static_cast<std::size_t>((in.opcode & 7) | (in.rex_b ? 8 : 0));
            if (in.opcode < 0x58) {
                rsp -= 8;
                forget(stack, rsp, 8);
                stack[rsp] = gpr[r];
            } else {
                if (r == kRsp) return stop("pop rsp", in);
                const auto it = stack.find(rsp);
                gpr[r] = it == stack.end() ? kUnknownLane : it->second;
                rsp += 8;
            }
            continue;
        }
        if (in.map == 0 && (in.opcode == 0x81 || in.opcode == 0x83) && in.rex_w && in.mod == 3 && in.rm == kRsp && in.has_imm &&
            ((in.reg & 7) == 0 || (in.reg & 7) == 5)) {
            rsp += (in.reg & 7) == 0 ? in.imm : -in.imm;
            continue;
        }
        if (in.map == 1) {
            const std::uint8_t op = in.opcode2;
            const bool scalar = in.rep == 0xF3 && (op == 0x10 || op == 0x11 || op == 0x51 || op == 0x52 || op == 0x53 || op == 0x58 ||
                                                   op == 0x59 || op == 0x5C || op == 0x5D || op == 0x5E || op == 0x5F || op == 0xC2);
            const bool reg = in.mod == 3;
            if (op == 0x0D || op == 0x18 || op == 0x1F) continue;  // prefetch, nop
            Lanes& d = xmm[in.reg];
            const Lanes s = reg ? xmm[in.rm] : memLanes(in);
            const auto each = [&](auto f) {
                for (std::size_t i = 0; i < (scalar ? 1u : 4u); ++i) d[i] = f(d[i], s[i]);
            };
            const bool plain = !in.opsize16 && in.rep != 0xF2;
            if ((op == 0x10 && plain) || (op == 0x28 && plain && !scalar) || (op == 0x6F && (in.opsize16 || in.rep == 0xF3))) {
                if (scalar && reg) d[0] = s[0];
                else if (scalar) d = {s[0], Lane{}, Lane{}, Lane{}};
                else d = s;
            } else if ((op == 0x11 && plain) || (op == 0x29 && plain && in.rep == 0) || (op == 0x7F && (in.opsize16 || in.rep == 0xF3))) {
                const Lanes v = xmm[in.reg];
                if (reg) {
                    if (scalar) xmm[in.rm][0] = v[0];
                    else xmm[in.rm] = v;
                } else if (!store(in, v.data(), scalar ? 4 : 16)) {
                    return stop("a store neither onto the stack nor into the buffer", in);
                }
            } else if (op == 0x14 && !in.opsize16 && in.rep == 0) {
                d = {d[0], s[0], d[1], s[1]};
            } else if (op == 0x15 && !in.opsize16 && in.rep == 0) {
                d = {d[2], s[2], d[3], s[3]};
            } else if (op == 0xC6 && !in.opsize16 && in.rep == 0 && in.has_imm) {
                const auto k = static_cast<std::uint32_t>(in.imm);
                d = {d[k & 3], d[(k >> 2) & 3], s[(k >> 4) & 3], s[(k >> 6) & 3]};
            } else if (op == 0x59 && plain) {
                // A product stays the argument only where the other side is a constant.
                each([](Lane a, Lane b) { return Join(a, b, a.from != kFromConstant && b.from != kFromConstant); });
            } else if ((op == 0x51 || op == 0x52 || op == 0x53) && plain) {
                each([](Lane, Lane b) { return Lane{b.from, true, false}; });
            } else if ((op == 0x58 || op == 0x5C || op == 0x5D || op == 0x5E || op == 0x5F) && plain) {
                each([](Lane a, Lane b) { return Join(a, b, true); });
            } else if (op == 0xC2 && plain) {
                each([](Lane a, Lane b) { return Lane{a.from | b.from, true, true}; });
            } else if ((op == 0x57 || (op == 0xEF && in.opsize16)) && in.rep == 0 && reg && in.rm == in.reg) {
                d.fill(Lane{});
            } else if (in.rep == 0 && (op == 0x54 || op == 0x56 || op == 0x57 || (in.opsize16 && (op == 0xDB || op == 0xEB || op == 0xEF)))) {
                // or, xor: a zero side leaves the other as it was.
                const bool keep = op == 0x56 || op == 0x57 || op == 0xEB || op == 0xEF;
                for (std::size_t i = 0; i < 4; ++i)
                    d[i] = keep && d[i].Zero() ? s[i] : keep && s[i].Zero() ? d[i] : Join(d[i], s[i], true);
            } else if (in.rep == 0 && (op == 0x55 || (in.opsize16 && op == 0xDF))) {
                // ~mask & value: the value where the mask is a comparison's.
                for (std::size_t i = 0; i < 4; ++i) d[i] = d[i].mask ? s[i] : Join(d[i], s[i], true);
            } else if (op == 0x50 && reg && in.rep == 0 && !in.opsize16) {
                const Lanes& m = xmm[in.rm];
                gpr[in.reg] = Join(Join(m[0], m[1], true), Join(m[2], m[3], true), true);
            } else if (in.opsize16 && (op == 0x71 || op == 0x72 || op == 0x73) && reg) {
                for (Lane& l : xmm[in.rm]) l = {l.from, true, false};
            } else if (!reg && !ReadsMemory(in)) {
                return stop("a store that is not followed", in);
            } else {
                for (int r = 0; r < 16; ++r)
                    if (insn::Clobbers(in, r)) gpr[static_cast<std::size_t>(r)] = kUnknownLane;
                d.fill(kUnknownLane);
                if (reg) xmm[in.rm].fill(kUnknownLane);
            }
            if (insn::Clobbers(in, kRcx)) rcxLive = false;
            if (insn::Clobbers(in, kRsp)) return stop("rsp moved in a way not followed", in);
            continue;
        }
        const int bytes = in.rex_w ? 8 : in.opsize16 ? 2 : 4;
        const auto immLane = [&] { return in.imm == 0 ? Lane{} : kConstantLane; };
        if (in.opcode >= 0xB8 && in.opcode <= 0xBF) {
            gpr[static_cast<std::size_t>((in.opcode & 7) | (in.rex_b ? 8 : 0))] = immLane();
        } else if (in.opcode == 0xC7 && in.mod == 3) {
            gpr[in.rm] = immLane();
        } else if ((in.opcode == 0x31 || in.opcode == 0x33 || in.opcode == 0x29 || in.opcode == 0x2B) && in.mod == 3 && in.reg == in.rm) {
            gpr[in.rm] = Lane{};
        } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && !in.opsize16) {
            gpr[static_cast<std::size_t>(to)] = gpr[in.opcode == 0x8B ? in.rm : in.reg];
        } else if (in.opcode == 0x8B && in.HasMemory() && !in.rex_w && !in.opsize16) {
            gpr[in.reg] = memLane(in, 0);
        } else if ((in.opcode == 0x89 || in.opcode == 0xC7 || in.opcode == 0x88 || in.opcode == 0xC6) && in.HasMemory()) {
            const bool byte = in.opcode == 0x88 || in.opcode == 0xC6;
            const Lane v = in.opcode == 0xC7 || in.opcode == 0xC6 ? immLane() : gpr[in.reg];
            const Lane pair[2] = {v, v.Zero() ? Lane{} : kUnknownLane};
            if (!store(in, pair, byte ? 1 : bytes)) return stop("a store neither onto the stack nor into the buffer", in);
        } else if ((in.opcode == 0x81 || in.opcode == 0x83) && in.mod == 3 && ((in.reg & 7) == 1 || (in.reg & 7) == 4)) {
            gpr[in.rm] = {gpr[in.rm].from, true, false};
        } else {
            for (int r = 0; r < 16; ++r)
                if (insn::Clobbers(in, r)) gpr[static_cast<std::size_t>(r)] = kUnknownLane;
        }
        if (insn::Clobbers(in, kRcx)) rcxLive = false;
        if (insn::Clobbers(in, kRsp)) return stop("rsp moved in a way not followed", in);
    }
    why = "no ret within what was decoded of it";
    return false;
}

// How many bytes at its memory operand `in` reads or writes, at most.
std::int64_t AccessWidth(const Insn& in) {
    if (in.map == 0) {
        switch (in.opcode) {
            case 0x88: case 0x8A: case 0xC6: case 0x80: case 0x38: case 0x3A: case 0x84: case 0xF6: case 0x86: case 0xFE:
                return 1;
            default:
                return in.rex_w ? 8 : in.opsize16 ? 2 : 4;
        }
    }
    if (in.map == 1 && (in.opcode2 == 0xB6 || in.opcode2 == 0xBE)) return 1;
    if (in.map == 1 && (in.opcode2 == 0xB7 || in.opcode2 == 0xBF)) return 2;
    return 16;
}

// The registers holding a pointer a function was handed in `arg`, before
// each of its instructions, followed in a line through 64-bit register
// copies; and which registers were written since the call before.
struct Carried {
    std::vector<std::array<bool, 16>> holds;
    std::vector<std::array<bool, 16>> setSinceCall;

    bool Base(std::size_t k, const Insn& in) const {
        return in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && holds[k][static_cast<std::size_t>(in.base)];
    }
    // The call at k is handed the pointer in `reg`, set for it since the call before.
    bool Hands(std::size_t k, int reg) const {
        return holds[k][static_cast<std::size_t>(reg)] && setSinceCall[k][static_cast<std::size_t>(reg)];
    }
};

Carried FollowArgument(const Insns& body, int arg) {
    Carried h;
    std::array<bool, 16> holds{}, set{};
    holds[static_cast<std::size_t>(arg)] = true;
    for (const Insn& in : body) {
        h.holds.push_back(holds);
        h.setSinceCall.push_back(set);
        const int to = insn::RegRegDst(in);
        const bool copy = to != Insn::kNone && in.rex_w && holds[static_cast<std::size_t>(in.opcode == 0x8B ? in.rm : in.reg)];
        const bool call = insn::IsCall(in) || (in.map == 0 && in.opcode == 0xFF && in.has_modrm && (in.reg & 7) == 2);
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) {
                holds[static_cast<std::size_t>(r)] = false;
                set[static_cast<std::size_t>(r)] = true;
            }
        if (copy) holds[static_cast<std::size_t>(to)] = true;
        if (call) set.fill(false);
    }
    return h;
}

}  // namespace

bool FindCellPick(const Image& img, const Analysis& an, const std::string& text, CellPick& out, Fail& fail) {
    std::set<std::uint32_t> users;
    for (std::uint32_t at : Strings(img, text))
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(at))
            if (const std::uint32_t fn = an.PrimaryOf(r.site)) users.insert(fn);
    if (users.size() != 1)
        return fail("cell pick: expected one function to use the text \"%s\", found %zu (%s)", text.c_str(), users.size(),
                    List(users).c_str());
    const std::uint32_t command = *users.begin();
    const Insns& body = an.Function(command);
    const auto calls = Calls(body);
    // The pick: rcx = [global object + member], rdx = a stack buffer.
    struct Found {
        std::size_t index;  // into calls
        int frame;          // rbp or rsp
        std::int64_t buffer;
        std::uint32_t global;
        std::int64_t member;
    };
    std::vector<Found> picks;
    for (std::size_t c = 0; c < calls.size(); ++c) {
        const CallSite& site = calls[c].second;
        const Insn* cell = site.writer[kRcx];
        const Insn* buffer = site.writer[kRdx];
        if (!cell || !insn::IsMovRegFromMem(*cell, kRcx) || cell->index != Insn::kNone || cell->base < 0 || cell->base >= 16)
            continue;
        const Insn* object = site.writer[cell->base];
        if (!object || !insn::IsMovRegFromMem(*object, cell->base) || !object->IsRipRelative() ||
            !img.Data().Contains(object->RipTarget(), 8))
            continue;
        int frame = Insn::kNone;
        if (LeaOf(buffer, kRdx, kRbp)) frame = kRbp;
        else if (LeaOf(buffer, kRdx, kRsp)) frame = kRsp;
        else continue;
        picks.push_back({c, frame, buffer->disp, object->RipTarget(), cell->disp});
    }
    if (picks.size() != 1)
        return fail("cell pick: expected one call in 0x%X handed a global object's member and a stack buffer, found %zu", command,
                    picks.size());
    const Found& p = picks.front();
    if (p.index == 0) return fail("cell pick: nothing in 0x%X is called before the pick at 0x%X", command, calls[p.index].first);
    const Insn& pickCall = body[calls[p.index].first];
    const Insn& initCall = body[calls[p.index - 1].first];
    if (!insn::IsCall(pickCall) || !insn::IsCall(initCall))
        return fail("cell pick: the pick or the call before it in 0x%X is a jump, not a call", command);
    if (!LeaOf(calls[p.index - 1].second.writer[kRcx], kRcx, p.frame) || calls[p.index - 1].second.writer[kRcx]->disp != p.buffer)
        return fail("cell pick: the call 0x%X before the pick 0x%X is not handed the pick's buffer", initCall.target, pickCall.target);

    // The init must be handed the ray: a constructor that takes no origin or
    // direction does not pass.
    const Insns initBody = an.Body(initCall.target);
    if (!ReadsArgument(initBody, kR8) || !ReadsArgument(initBody, kR9))
        return fail("cell pick: the init 0x%X does not read the origin and direction it is handed in r8 and r9", initCall.target);
    InitLanes lanes;
    std::string why;
    if (!FollowInit(initBody, lanes, why)) return fail("cell pick: the init 0x%X is not followed to its end: %s", initCall.target, why.c_str());
    const auto stores = RcxStores(initBody);
    const auto onlyFrom = [&](std::uint32_t arg) {
        std::set<std::int64_t> at;
        for (const auto& [d, lane] : lanes.buffer)
            if (lane.Only(arg)) at.insert(d);
        return at;
    };
    // Stores of `imm` that are still what their bytes hold when the init returns.
    const auto immAt = [&](std::int64_t imm, bool word) {
        std::set<std::int64_t> at;
        for (const auto& [d, in] : stores) {
            if (!IsImmStore(in, imm, word)) continue;
            bool last = true;
            for (std::int64_t b = d; b < d + (word ? 2 : 4); ++b) last = last && lanes.lastStore[b] == in->rva;
            if (last) at.insert(d);
        }
        return at;
    };
    const auto written = [&](std::int64_t d, int bytes) {
        for (int b = 0; b < bytes; ++b)
            if (!lanes.written.count(d + b)) return false;
        return true;
    };
    const std::int64_t extent = lanes.written.empty() ? 0 : *lanes.written.rbegin() + 1;
    if (lanes.written.empty() || *lanes.written.begin() < 0)
        return fail("cell pick: the init 0x%X writes nothing of the buffer, or writes before its start", initCall.target);
    const std::set<std::int64_t> filters = onlyFrom(kFromFilter), lengths = onlyFrom(kFromLength);
    const std::set<std::int64_t> hitDistances = immAt(0x7F7FFFEE, false), budgets = immAt(0x101, true);
    if (filters.size() != 1)
        return fail("cell pick: expected the init 0x%X to store the filter it is handed in edx in one dword, found %zu (%s)", initCall.target,
                    filters.size(), List(filters).c_str());
    if (lengths.size() != 1)
        return fail("cell pick: expected the init 0x%X to store the length it is handed fifth in one dword, found %zu (%s)", initCall.target,
                    lengths.size(), List(lengths).c_str());
    if (hitDistances.size() != 1)
        return fail("cell pick: expected the init 0x%X to set one hit distance to 0x7F7FFFEE, found %zu (%s)", initCall.target,
                    hitDistances.size(), List(hitDistances).c_str());
    if (budgets.size() != 1)
        return fail("cell pick: expected the init 0x%X to set one budget word to 0x101, found %zu (%s)", initCall.target, budgets.size(),
                    List(budgets).c_str());
    if (lanes.zeroVectors.size() != 2)
        return fail("cell pick: expected the init 0x%X to zero two vectors for the hit, found %zu (%s)", initCall.target,
                    lanes.zeroVectors.size(), List(lanes.zeroVectors).c_str());

    // The pick: its world cast is the one call handed the buffer in rdx;
    // after it the pick masks the hit's layer out of the hit filter, and hands
    // the buffer in rcx to the call that tests the hit.
    const Insns pickBody = an.Body(pickCall.target);
    const Carried inPick = FollowArgument(pickBody, kRdx);
    std::set<std::uint32_t> casts, testers;
    std::set<std::int64_t> hitFilters;
    bool cast = false;
    for (std::size_t k = 0; k < pickBody.size(); ++k) {
        const Insn& in = pickBody[k];
        if (insn::IsCall(in) || (in.opcode == 0xE9 && in.relative)) {
            if (inPick.Hands(k, kRdx)) {
                casts.insert(in.target);
                cast = true;
            } else if (cast && inPick.Hands(k, kRcx)) {
                testers.insert(in.target);
            }
        }
        if (!cast || in.opcode != 0x8B || in.rex_w || in.opsize16 || !inPick.Base(k, in)) continue;
        for (std::size_t j = k + 1; j < pickBody.size() && j <= k + 3; ++j) {
            const Insn& m = pickBody[j];
            if (((m.opcode == 0x83 || m.opcode == 0x81) && m.mod == 3 && (m.reg & 7) == 4 && m.rm == in.reg && m.imm == 0x7F) ||
                (m.opcode == 0x25 && in.reg == kRax && m.imm == 0x7F)) {
                hitFilters.insert(in.disp);
                break;
            }
            if (insn::Clobbers(m, in.reg)) break;
        }
    }
    if (casts.size() != 1)
        return fail("cell pick: expected the pick 0x%X to hand its buffer in rdx to one call, found %zu (%s)", pickCall.target, casts.size(),
                    List(casts).c_str());
    if (hitFilters.size() != 1)
        return fail("cell pick: expected the pick 0x%X to mask one dword of its buffer with 0x7F after the world cast, found %zu (%s)",
                    pickCall.target, hitFilters.size(), List(hitFilters).c_str());
    if (testers.empty()) return fail("cell pick: the pick 0x%X hands its buffer in rcx to nothing after the world cast", pickCall.target);

    // The skipped byte: the world cast sets it to 1 when the budget is spent.
    const std::uint32_t castFn = *casts.begin();
    const Insns castBody = an.Body(castFn);
    const Carried inCast = FollowArgument(castBody, kRdx);
    // How far into the buffer the pick's own code reaches, beside the init.
    std::int64_t reach = extent;
    const auto reaches = [&](const Insns& b, const Carried& c) {
        for (std::size_t k = 0; k < b.size(); ++k)
            if (c.Base(k, b[k])) reach = std::max(reach, b[k].disp + AccessWidth(b[k]));
    };
    reaches(pickBody, inPick);
    reaches(castBody, inCast);
    std::set<std::int64_t> skipped;
    for (std::size_t k = 0; k < castBody.size(); ++k) {
        const Insn& in = castBody[k];
        if (in.map == 0 && in.opcode == 0xC6 && (in.reg & 7) == 0 && in.imm == 1 && inCast.Base(k, in) && IsByteStore(stores.count(in.disp) ? stores.at(in.disp) : nullptr) &&
            lanes.zeroBytes.count(in.disp))
            skipped.insert(in.disp);
    }
    if (skipped.size() != 1)
        return fail("cell pick: expected the world cast 0x%X to set to 1 one byte of the buffer the init clears, found %zu (%s)", castFn,
                    skipped.size(), List(skipped).c_str());

    // The world the command releases after the pick: a qword read from the
    // buffer whose live word is compared next, then the dword holding its
    // count in the low half below that word taken down by a cmpxchg, and a
    // slot of the vtable read from it called.
    struct Release {
        std::int64_t world, live, count, slot;
        bool operator<(const Release& o) const { return std::tie(world, live, count, slot) < std::tie(o.world, o.live, o.count, o.slot); }
    };
    std::set<Release> releases;
    std::set<std::int64_t> reads;  // 16-byte loads from the buffer after the pick
    const std::size_t from = calls[p.index].first + 1;
    for (std::size_t k = from; k < body.size(); ++k) {
        const Insn& in = body[k];
        if (in.map == 1 && in.IsMem(p.frame) && (in.opcode2 == 0x28 || (in.opcode2 == 0x10 && in.rep == 0)) &&
            lanes.zeroVectors.count(in.disp - p.buffer))
            reads.insert(in.disp - p.buffer);
        if (!(in.opcode == 0x8B && in.rex_w && in.IsMem(p.frame))) continue;
        const std::int64_t d = in.disp - p.buffer;
        if (d < 0 || d >= extent) continue;
        std::array<bool, 16> world{}, vtable{};
        world[in.reg] = true;
        Release r{d, -1, -1, -1};
        for (std::size_t i = k + 1; i < body.size() && i <= k + 32 && r.slot < 0; ++i) {
            const Insn& x = body[i];
            const bool onWorld = x.HasMemory() && x.index == Insn::kNone && x.base >= 0 && x.base < 16 && world[x.base];
            if (r.live < 0) {
                if (i > k + 4) break;
                if (onWorld && x.map == 0 && x.opsize16 && (x.opcode == 0x39 || x.opcode == 0x3B || x.opcode == 0x85 ||
                                                            ((x.opcode == 0x83 || x.opcode == 0x81) && (x.reg & 7) == 7)))
                    r.live = x.disp;
            } else if (r.count < 0) {
                if (onWorld && x.map == 1 && x.opcode2 == 0xB1 && !x.opsize16 && !x.rex_w) r.count = x.disp;
            } else if (x.map == 0 && x.opcode == 0xFF && (x.reg & 7) == 2 && x.HasMemory() && x.index == Insn::kNone && x.base >= 0 &&
                       x.base < 16 && vtable[x.base] && world[kRcx] && x.disp >= 0 && x.disp % 8 == 0) {
                r.slot = x.disp / 8;
                break;
            }
            const int to = insn::RegRegDst(x);
            const bool copy = to != Insn::kNone && x.rex_w && world[x.opcode == 0x8B ? x.rm : x.reg];
            const bool loadsVtable = r.count >= 0 && insn::IsMovRegFromMem(x, x.reg) && onWorld && x.disp == 0;
            for (int g = 0; g < 16; ++g)
                if (insn::Clobbers(x, g)) world[g] = vtable[g] = false;
            if (copy) world[to] = true;
            if (loadsVtable) vtable[x.reg] = true;
        }
        if (r.live < 0) continue;
        if (r.count < 0 || r.slot < 0 || r.live != r.count + 2)
            return fail("cell pick: 0x%X compares the word at +0x%llX of what it reads from +0x%llX of the buffer, but does not release it "
                        "there by a cmpxchg of the dword below that word and a call through its vtable",
                        command, static_cast<unsigned long long>(r.live), static_cast<unsigned long long>(d));
        releases.insert(r);
    }
    if (releases.size() != 1) {
        std::string list;
        for (const Release& r : releases)
            list += (list.empty() ? "" : ", ") + Hex(static_cast<std::uint64_t>(r.world)) + " live " + Hex(static_cast<std::uint64_t>(r.live)) +
                    " count " + Hex(static_cast<std::uint64_t>(r.count)) + " slot " + std::to_string(r.slot);
        return fail("cell pick: expected 0x%X to release one world from the pick's buffer one way, found %zu (%s)", command, releases.size(),
                    list.c_str());
    }
    const Release world = *releases.begin();
    if (!written(world.world, 8))
        return fail("cell pick: 0x%X releases the world at +0x%llX, which the init does not clear", command,
                    static_cast<unsigned long long>(world.world));

    // The hit: the dword a call the pick hands its buffer compares with 0
    // before it reads the world.
    std::set<std::int64_t> hits;
    for (std::uint32_t t : testers) {
        const Insns tb = an.Body(t);
        const Carried inTester = FollowArgument(tb, kRcx);
        reaches(tb, inTester);
        std::set<std::int64_t> tested;
        for (std::size_t k = 0; k < tb.size(); ++k) {
            const Insn& in = tb[k];
            if (in.map == 0 && (in.opcode == 0x83 || in.opcode == 0x81) && (in.reg & 7) == 7 && in.imm == 0 && !in.rex_w && !in.opsize16 &&
                inTester.Base(k, in))
                tested.insert(in.disp);
            if (in.opcode == 0x8B && in.rex_w && inTester.Base(k, in) && in.disp == world.world) {
                hits.insert(tested.begin(), tested.end());
                break;
            }
        }
    }
    if (hits.size() != 1)
        return fail("cell pick: expected the pick 0x%X's calls (%s) to test one dword of the buffer before reading the world, found %zu (%s)",
                    pickCall.target, List(testers).c_str(), hits.size(), List(hits).c_str());

    // The normal: of the two vectors the init zeroes, the one the command
    // does not place its object at.
    if (reads.size() != 1)
        return fail("cell pick: expected 0x%X to read back one of the vectors the init zeroes (%s), found %zu (%s)", command,
                    List(lanes.zeroVectors).c_str(), reads.size(), List(reads).c_str());
    std::int64_t normal = -1;
    for (std::int64_t v : lanes.zeroVectors)
        if (v != *reads.begin()) normal = v;

    out = {};
    out.hitFilterAt = static_cast<std::uint64_t>(*hitFilters.begin());
    out.hitAt = static_cast<std::uint64_t>(*hits.begin());
    if (!written(*hitFilters.begin(), 4) || !written(*hits.begin(), 4))
        return fail("cell pick: the init 0x%X does not clear the hit filter +0x%llX and the hit +0x%llX", initCall.target,
                    static_cast<unsigned long long>(out.hitFilterAt), static_cast<unsigned long long>(out.hitAt));
    out.init = initCall.target;
    out.pick = pickCall.target;
    out.player = p.global;
    out.cellAt = static_cast<std::uint64_t>(p.member);
    out.worldAt = static_cast<std::uint64_t>(world.world);
    out.filterAt = static_cast<std::uint64_t>(*filters.begin());
    out.lengthAt = static_cast<std::uint64_t>(*lengths.begin());
    out.normalAt = static_cast<std::uint64_t>(normal);
    out.hitDistanceAt = static_cast<std::uint64_t>(*hitDistances.begin());
    out.budgetAt = static_cast<std::uint64_t>(*budgets.begin());
    out.skippedAt = static_cast<std::uint64_t>(*skipped.begin());
    out.extent = static_cast<std::uint64_t>(reach);
    out.worldLiveAt = static_cast<std::uint64_t>(world.live);
    out.worldCountAt = static_cast<std::uint64_t>(world.count);
    out.worldReleaseSlot = static_cast<std::uint64_t>(world.slot);
    return true;
}

}  // namespace uht::creation::code
