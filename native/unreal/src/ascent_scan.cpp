// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_scan.h"

#if defined(_WIN64)
#include "hde/hde64.h"
#endif

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace uht::ascent {
namespace {

std::vector<std::uint8_t> Bytes(const cameraunlock::memory::Memory& mem, cameraunlock::memory::Range r) {
    std::vector<std::uint8_t> out(r.end - r.begin);
    if (out.empty() || !mem.Read(r.begin, out.data(), out.size())) out.clear();
    return out;
}

std::uint32_t U32(const std::uint8_t* at) {
    std::uint32_t v = 0;
    std::memcpy(&v, at, 4);
    return v;
}

std::int32_t I32(const std::uint8_t* at) {
    std::int32_t v = 0;
    std::memcpy(&v, at, 4);
    return v;
}

bool Matches(const std::uint8_t* at, std::initializer_list<int> pattern) {
    std::size_t i = 0;
    for (const int byte : pattern) {
        if (byte >= 0 && at[i] != byte) return false;
        ++i;
    }
    return true;
}

// Every place in `r` the pattern (-1 for any byte) starts, read a chunk at a
// time with the chunks overlapping by the pattern's length.
std::vector<std::uintptr_t> Find(const cameraunlock::memory::Memory& mem, cameraunlock::memory::Range r, std::initializer_list<int> pattern) {
    std::vector<std::uintptr_t> hits;
    constexpr std::size_t kChunk = 0x100000;
    const std::size_t n = pattern.size();
    for (std::uintptr_t at = r.begin; at + n <= r.end; at += kChunk) {
        const auto b = Bytes(mem, {at, std::min<std::uintptr_t>(r.end, at + kChunk + n - 1)});
        for (std::size_t i = 0; i + n <= b.size() && i < kChunk; ++i)
            if (Matches(b.data() + i, pattern)) hits.push_back(at + i);
    }
    return hits;
}

std::vector<std::uintptr_t> FindInCode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::initializer_list<int> pattern) {
    std::vector<std::uintptr_t> hits;
    for (const cameraunlock::memory::Range& r : module.code) {
        const auto found = Find(mem, r, pattern);
        hits.insert(hits.end(), found.begin(), found.end());
    }
    return hits;
}

bool IsFunctionStart(const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module, std::uintptr_t at) {
    return module.InCode(at) && code.RootOf(at) == at;
}

// Where a relative call goes whose disp32 is at `disp`; 0 when it does not read.
std::uintptr_t RelativeTarget(const cameraunlock::memory::Memory& mem, std::uintptr_t disp) {
    std::int32_t rel = 0;
    if (!mem.Get(disp, rel)) return 0;
    return disp + 4 + static_cast<std::intptr_t>(rel);
}

// A disp32 operand with a base register and no SIB byte.
bool BaseDisplacement(std::uint8_t modrm) { return (modrm & 0xc0) == 0x80 && (modrm & 7) != 4; }

// The first `size` bytes of the unwind entry that opens at `root`, or fewer
// where the entry is shorter.
cameraunlock::memory::Range Opening(const cameraunlock::memory::CodeMap& code, std::uintptr_t root, std::size_t size) {
    const cameraunlock::memory::Range part = code.PartAt(root);
    return {root, root + std::min<std::uintptr_t>(part.end - part.begin, size)};
}

// Every relative call to `target` in the module's code.
std::vector<std::uintptr_t> CallsTo(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t target) {
    std::vector<std::uintptr_t> calls;
    constexpr std::size_t kChunk = 0x100000, kCallLength = 5;
    for (const cameraunlock::memory::Range& r : module.code)
        for (std::uintptr_t at = r.begin; at + kCallLength <= r.end; at += kChunk) {
            const auto b = Bytes(mem, {at, std::min<std::uintptr_t>(r.end, at + kChunk + kCallLength - 1)});
            for (std::size_t i = 0; i + kCallLength <= b.size() && i < kChunk; ++i)
                if (b[i] == 0xe8 && at + i + kCallLength + static_cast<std::intptr_t>(I32(&b[i + 1])) == target) calls.push_back(at + i);
        }
    return calls;
}

// The functions `function` calls with a relative call, in any of its parts.
std::set<std::uintptr_t> DirectCallees(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                       std::uintptr_t function) {
    std::set<std::uintptr_t> callees;
    for (const cameraunlock::memory::Range& part : code.Parts(function))
        for (const std::uintptr_t at : Find(mem, part, {0xe8, -1, -1, -1, -1})) {
            const std::uintptr_t callee = RelativeTarget(mem, at + 1);
            if (IsFunctionStart(code, module, callee)) callees.insert(callee);
        }
    return callees;
}

}  // namespace

std::set<std::uintptr_t> FindMoveDirection(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                           std::uint32_t minSpeedModifiersNum, std::uint32_t defaultSpeed) {
    // How far into the function MinSpeedModifiers' count is loaded.
    constexpr std::size_t kOpening = 0x46;
    std::set<std::uintptr_t> roots;
    // movss xmm8, [r8+4]
    for (const std::uintptr_t at : FindInCode(mem, module, {0xf3, 0x45, 0x0f, 0x10, 0x40, 0x04}))
        if (code.PartAt(at).Contains(at, 6))
            if (const std::uintptr_t root = code.RootOf(at)) roots.insert(root);
    std::set<std::uintptr_t> out;
    for (const std::uintptr_t root : roots) {
        bool loads = false, scales = false;
        // mov r32, [rcx+disp32], or movsxd r64, [rcx+disp32] (Steam build 26652125)
        const cameraunlock::memory::Range opening = Opening(code, root, kOpening);
        const auto head = Bytes(mem, opening);
        for (std::size_t i = 0; i + 6 <= head.size(); ++i) {
            const bool mov = head[i] == 0x8b;
            const bool movsxd = head[i] == 0x63 && i > 0 && (head[i - 1] & 0xf9) == 0x48;
            if ((mov || movsxd) && (head[i + 1] & 0xc7) == 0x81 && U32(&head[i + 2]) == minSpeedModifiersNum) loads = true;
        }
        if (!loads) continue;
        // mulss xmm, [reg+disp32]
        for (const cameraunlock::memory::Range& part : code.Parts(root)) {
            const auto b = Bytes(mem, part);
            for (std::size_t i = 0; i + 8 <= b.size(); ++i)
                if (Matches(&b[i], {0xf3, 0x0f, 0x59}) && BaseDisplacement(b[i + 3]) && U32(&b[i + 4]) == defaultSpeed)
                    scales = true;
        }
        if (scales) out.insert(root);
    }
    return out;
}

std::map<std::uintptr_t, std::uintptr_t> FindAimYaw(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                                    std::uint32_t controlMode, std::uint8_t gamepad) {
    std::map<std::uintptr_t, std::uintptr_t> out;
    // ControlMode read as a byte into a register, tested for zero and compared
    // with `gamepad`, then the four kept arguments moved back into r9, r8, rdx
    // and rcx for a call. The compiler picks the register ControlMode is read
    // into and the four the arguments are kept in, and builds differ in both.
    constexpr std::size_t kLength = 33, kMoves = 16;
    // How far into the function its four arguments are moved to the registers kept.
    constexpr std::size_t kPrologue = 0x60;
    for (const std::uintptr_t at : FindInCode(mem, module, {0x0f, 0xb6, -1, -1, -1, -1, -1, 0x85, -1, 0x74, -1, 0x83, -1, -1,
                                                            0x75, -1,   -1,   -1, -1, -1, -1, -1, -1, -1,   -1, -1,   -1, -1,
                                                            0xe8, -1,   -1,   -1, -1})) {
        std::uint8_t b[kLength];
        if (!mem.Read(at, b, kLength)) continue;
        if (!BaseDisplacement(b[2]) || U32(&b[3]) != controlMode || b[13] != gamepad) continue;
        // A REX.R prefix would make the movzx write r8d-r15d, not the register test and cmp read.
        std::uint8_t prefix = 0;
        if (mem.Get(at - 1, prefix) && (prefix & 0xf4) == 0x44) continue;
        const int r = (b[2] >> 3) & 7;
        if (b[8] != (0xc0 | r << 3 | r) || b[12] != (0xf8 | r)) continue;
        // mov r64, r64 (REX.W 8B /r, register form): the argument registers in
        // order and the register each is taken from.
        struct Move { int to, from; };
        Move moves[4];
        bool handsOn = true;
        constexpr int kArgs[4] = {9, 8, 2, 1};
        for (std::size_t k = 0; k < 4 && handsOn; ++k) {
            const std::uint8_t* m = &b[kMoves + 3 * k];
            moves[k] = {((m[0] >> 2) & 1) << 3 | ((m[2] >> 3) & 7), (m[0] & 1) << 3 | (m[2] & 7)};
            handsOn = (m[0] & 0xf8) == 0x48 && m[1] == 0x8b && (m[2] & 0xc0) == 0xc0 && moves[k].to == kArgs[k];
        }
        if (!handsOn) continue;
        if (!code.PartAt(at).Contains(at, kLength)) continue;
        const std::uintptr_t callee = at + kLength + static_cast<std::intptr_t>(I32(&b[29]));
        if (!IsFunctionStart(code, module, callee)) continue;
        // The registers handed on are the function's own four arguments, each
        // kept by a mov from its argument register in the prologue.
        const std::uintptr_t root = code.RootOf(at);
        const cameraunlock::memory::Range prologue = Opening(code, root, kPrologue);
        bool kept = true;
        for (const Move& m : moves) {
            const int rex = 0x48 | (m.from >= 8 ? 4 : 0) | (m.to >= 8 ? 1 : 0);
            kept = kept && !Find(mem, prologue, {rex, 0x8b, 0xc0 | (m.from & 7) << 3 | (m.to & 7)}).empty();
        }
        if (kept) out.emplace(root, callee);
    }
    return out;
}

// The Ascent is 64-bit only, and so is the decoder this reads code with.
#if defined(_WIN64)
std::optional<std::size_t> FindAimStick(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t gamepadAim) {
    constexpr std::size_t kKeepWithin = 0x40;
    constexpr int kRdx = 2;
    // The function's unwind parts are read in address order as one run of
    // code: Steam build 26652125 gives the gamepad's aim a first part of 0x27
    // bytes and keeps rdx in rbp in the part after it.
    std::vector<cameraunlock::memory::Range> parts = code.Parts(gamepadAim);
    std::sort(parts.begin(), parts.end(), [](const auto& l, const auto& r) { return l.begin < r.begin; });
    std::optional<int> kept;
    std::set<std::uint8_t> reads;
    bool ended = false;
    for (std::size_t p = 0; p < parts.size() && !ended; ++p) {
        // A cold part placed below the function's start is not its opening.
        if (parts[p].begin < gamepadAim) continue;
        // The decoder may look up to 15 bytes past an instruction cut off at the end.
        std::vector<std::uint8_t> b = Bytes(mem, parts[p]);
        const std::size_t size = b.size();
        if (!size) return std::nullopt;
        b.resize(size + 16);
        for (std::size_t i = 0; i < size && !ended;) {
            hde64s h{};
            const unsigned len = hde64_disasm(b.data() + i, &h);
            if (!len || (h.flags & F_ERROR) || i + len > size) return std::nullopt;
            i += len;
            const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
            const int R = h.modrm_reg | (h.rex_r << 3), M = h.modrm_rm | (h.rex_b << 3);
            if (!kept) {
                // mov r64, rdx in the opening, either encoding.
                if (h.rex_w && reg3 && h.opcode == 0x8B && M == kRdx) kept = R;
                else if (h.rex_w && reg3 && h.opcode == 0x89 && R == kRdx) kept = M;
                if (kept && (*kept == kRdx || (*kept & 7) == 4)) return std::nullopt;
                if (!kept && parts[p].begin + i - gamepadAim >= kKeepWithin) return std::nullopt;
                continue;
            }
            // movss xmm, [kept+disp8]
            if (h.opcode == 0x0F && h.opcode2 == 0x10 && (h.flags & F_PREFIX_REP) == F_PREFIX_REPX && !h.p_66 &&
                h.modrm_mod == 1 && M == *kept) {
                reads.insert(h.disp.disp8);
                continue;
            }
            // Anything that loads the register ends what it holds.
            const bool loads = (h.flags & F_MODRM) && R == *kept &&
                               (h.opcode == 0x8B || h.opcode == 0x8D || h.opcode == 0x63 || h.opcode == 0x33);
            const bool movedInto = reg3 && (h.opcode == 0x89 || h.opcode == 0x31) && M == *kept;
            const bool immediate = h.opcode >= 0xB8 && h.opcode <= 0xBF && ((h.opcode & 7) | (h.rex_b << 3)) == *kept;
            const bool popped = h.opcode >= 0x58 && h.opcode <= 0x5F && ((h.opcode & 7) | (h.rex_b << 3)) == *kept;
            ended = loads || movedInto || immediate || popped || h.opcode == 0xC3;
        }
    }
    if (!kept || reads.size() != 2 || *reads.begin() % 4 || *reads.rbegin() != *reads.begin() + 4) return std::nullopt;
    return *reads.begin() / 4;
}
#endif

std::set<std::uintptr_t> FindCameraQuery(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                         std::uintptr_t thunk, std::uint32_t field) {
    // How far into the thunk its call is looked for, and how far into what it
    // calls the load of the field, which is seven bytes long.
    constexpr std::size_t kThunkOpening = 0x40, kCalleeOpening = 0x20, kLoadLength = 7;
    std::set<std::uintptr_t> out;
    for (const std::uintptr_t at : Find(mem, {thunk, thunk + kThunkOpening}, {0xe8, -1, -1, -1, -1})) {
        const std::uintptr_t target = RelativeTarget(mem, at + 1);
        if (!IsFunctionStart(code, module, target)) continue;
        // mov r64, [rcx+field] within its first instructions.
        const auto head = Bytes(mem, {target, target + kCalleeOpening + kLoadLength - 1});
        for (std::size_t i = 0; i + kLoadLength <= head.size(); ++i)
            if ((head[i] == 0x48 || head[i] == 0x4c) && head[i + 1] == 0x8b && (head[i + 2] & 0xc7) == 0x81 &&
                U32(&head[i + 3]) == field)
                out.insert(target);
    }
    return out;
}

namespace {

// In the function that updates a marker: the call of `mov [rcx+disp32], dl; ret`,
// and the call after it, with nothing between them but its argument.
void FindTakeIcon(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                  std::uintptr_t update, RadarCalls& out) {
    for (const cameraunlock::memory::Range& part : code.Parts(update))
        // call set; mov rcx, r64; call takeIcon
        for (const std::uintptr_t at : Find(mem, part, {0xe8, -1, -1, -1, -1, -1, 0x8b, -1, 0xe8, -1, -1, -1, -1})) {
            const std::uintptr_t set = RelativeTarget(mem, at + 1), take = RelativeTarget(mem, at + 9);
            const auto b = Bytes(mem, {set, set + 7});
            if (b.size() != 7 || !Matches(b.data(), {0x88, 0x91, -1, -1, -1, -1, 0xc3}) || !IsFunctionStart(code, module, take)) continue;
            out.outOfRange.insert(U32(&b[2]));
            out.takeIcon.insert(take);
        }
}

}  // namespace

RadarCalls FindRadarCalls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                          std::uintptr_t rotation, std::uintptr_t point, std::uint32_t indicatorCamera) {
    constexpr std::size_t kCallLength = 5;
    const std::vector<std::uintptr_t> rotationCalls = CallsTo(mem, module, rotation), pointCalls = CallsTo(mem, module, point);
    RadarCalls out;
    for (const std::uintptr_t at : rotationCalls) {
        const std::uintptr_t asks = code.RootOf(at);
        if (!asks) continue;
        std::set<std::uintptr_t> placers;
        for (const std::uintptr_t call : CallsTo(mem, module, asks)) placers.insert(code.RootOf(call));
        placers.erase(0);
        for (const std::uintptr_t ask : pointCalls)
            if (placers.count(code.RootOf(ask))) {
                out.point.insert(ask + kCallLength);
                out.rotation.insert(at + kCallLength);
                out.place.insert(asks);
                FindTakeIcon(mem, code, module, code.RootOf(ask), out);
            }
        for (const cameraunlock::memory::Range& part : code.Parts(asks)) {
            const auto b = Bytes(mem, part);
            // lea rcx, [reg+CoopCamera], the weak pointer it resolves the camera from
            for (std::size_t i = 0; i + 7 <= b.size(); ++i)
                if ((b[i] & 0xfe) == 0x48 && b[i + 1] == 0x8d && BaseDisplacement(b[i + 2]) && (b[i + 2] & 0x38) == 0x08 &&
                    U32(&b[i + 3]) == indicatorCamera)
                    out.rotation.insert(at + kCallLength);
        }
    }
    return out;
}

std::set<std::uintptr_t> FindAimPointQuery(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                           std::uintptr_t fireEndPointThunk) {
    std::set<std::uintptr_t> out;
    for (const std::uintptr_t callee : DirectCallees(mem, code, module, fireEndPointThunk))
        for (const cameraunlock::memory::Range& part : code.Parts(callee))
            // lea r8, [rcx+disp32]; lea rdx, [rsp+disp8]; call
            for (const std::uintptr_t at :
                 Find(mem, part, {0x4c, 0x8d, 0x81, -1, -1, -1, -1, 0x48, 0x8d, 0x54, 0x24, -1, 0xe8, -1, -1, -1, -1})) {
                const std::uintptr_t query = RelativeTarget(mem, at + 13);
                if (IsFunctionStart(code, module, query)) out.insert(query);
            }
    return out;
}

std::set<std::uintptr_t> FindFireStartPoint(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                            std::uintptr_t fireStartPointThunk, std::uintptr_t aimPointQuery) {
    const std::set<std::uintptr_t> fromQuery = DirectCallees(mem, code, module, aimPointQuery);
    std::set<std::uintptr_t> out;
    for (const std::uintptr_t callee : DirectCallees(mem, code, module, fireStartPointThunk))
        if (fromQuery.count(callee)) out.insert(callee);
    return out;
}

std::set<std::uintptr_t> FindWidgetPlacement(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                             std::uintptr_t setPositionThunk) {
    // The placement is two calls below the thunk in Steam build 26652125.
    constexpr int kCallsDeep = 3;
    // How far into the function its four arguments are kept.
    constexpr std::size_t kPrologue = 0x40;
    const auto dropsDepthSign = [&](std::uintptr_t function) {
        for (const cameraunlock::memory::Range& part : code.Parts(function))
            // movaps depth', depth; andps depth', mask; comiss depth', [rip+disp32]; ja +3; movaps depth, one
            if (!Find(mem, part, {0x0f, 0x28, -1, 0x0f, 0x54, -1, 0x0f, 0x2f, -1, -1, -1, -1, -1, 0x77, 0x03, 0x0f, 0x28, -1}).empty())
                return true;
        return false;
    };
    // mov r64, r64 out of rcx, rdx, r8 and r9, either encoding, for a function of four arguments. The
    // detour writes through the fourth, so a function of fewer must not be taken.
    const auto keepsFour = [&](std::uintptr_t function) {
        // PartAt gives only the first unwind part, and the opening may run on into the next.
        const auto b = Bytes(mem, {function, function + kPrologue});
        std::set<int> kept;
        for (std::size_t i = 0; i + 3 <= b.size(); ++i) {
            if ((b[i] & 0xf8) != 0x48 || (b[i + 2] & 0xc0) != 0xc0) continue;
            const int reg = ((b[i] >> 2) & 1) << 3 | ((b[i + 2] >> 3) & 7), rm = (b[i] & 1) << 3 | (b[i + 2] & 7);
            if (b[i + 1] == 0x8b) kept.insert(rm);
            else if (b[i + 1] == 0x89) kept.insert(reg);
        }
        return kept.count(1) && kept.count(2) && kept.count(8) && kept.count(9);
    };
    std::set<std::uintptr_t> seen{setPositionThunk}, level{setPositionThunk}, out;
    for (int depth = 0; depth < kCallsDeep; ++depth) {
        std::set<std::uintptr_t> next;
        for (const std::uintptr_t function : level)
            for (const std::uintptr_t callee : DirectCallees(mem, code, module, function)) {
                if (dropsDepthSign(callee) && function != setPositionThunk && keepsFour(function)) out.insert(function);
                if (seen.insert(callee).second) next.insert(callee);
            }
        level = std::move(next);
    }
    return out;
}

}  // namespace uht::ascent
