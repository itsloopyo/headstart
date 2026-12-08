// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace uht::creation::code {

bool FindSkyCamera(const Image& img, const Analysis& an, const std::string& skyClass, const std::string& cameraClass,
                   std::uint32_t& out, Fail& fail) {
    std::uint32_t sky = 0, cameras = 0;
    if (!Singleton(img, an, skyClass, sky, fail) || !Singleton(img, an, cameraClass, cameras, fail)) return false;
    // What each register holds as each function that reads the sky's global
    // is followed in a straight line.
    enum Held : std::uint8_t { kNothing, kSky, kCameras, kCamera };
    std::set<std::uint32_t> found, walked;
    for (const cameraunlock::memory::x64::Ref& r : an.RipTo(sky)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn || !walked.insert(fn).second) continue;
        std::array<Held, 16> held{};
        for (const Insn& in : an.Function(fn)) {
            const bool tail = in.opcode == 0xE9 && in.relative && an.PrimaryOf(in.target) != fn;
            if ((insn::IsCall(in) || tail) && held[kRcx] == kSky && held[kRdx] == kCamera) found.insert(in.target);
            if (insn::IsCall(in) || IsIndirectCall(in)) {
                const bool asked = held[kRcx] == kCameras;
                for (int reg = 0; reg < 16; ++reg)
                    if (insn::Clobbers(in, reg)) held[reg] = kNothing;
                if (asked) held[kRax] = kCamera;
                continue;
            }
            if (EndsBlock(in)) {
                held.fill(kNothing);
                continue;
            }
            Held result = kNothing;
            int dst = Insn::kNone;
            if (insn::IsMovRegFromMem(in, in.reg) && in.IsRipRelative()) {
                dst = in.reg;
                result = in.RipTarget() == sky ? kSky : in.RipTarget() == cameras ? kCameras : kNothing;
            } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
                dst = to;
                result = held[in.opcode == 0x8B ? in.rm : in.reg];
            }
            for (int reg = 0; reg < 16; ++reg)
                if (insn::Clobbers(in, reg)) held[reg] = kNothing;
            if (dst != Insn::kNone) held[dst] = result;
        }
    }
    if (found.size() != 1)
        return fail("sky camera: expected one function handed the %s singleton and the camera the %s singleton gives, found %zu (%s)",
                    skyClass.c_str(), cameraClass.c_str(), found.size(), List(found).c_str());
    out = *found.begin();
    return true;
}

bool FindCameraConvert(const Image& img, const Analysis& an, const std::string& cameraClass, std::uint32_t& out, Fail& fail) {
    std::uint32_t cameras = 0;
    if (!Singleton(img, an, cameraClass, cameras, fail)) return false;
    // What each register holds as each function that reads the singleton is
    // followed in a straight line: the singleton, a member read from it, or
    // what a call handed that member in rcx returned.
    enum Held : std::uint8_t { kNothing, kCameras, kMember, kCamera };
    std::set<std::uint32_t> found, walked;
    for (const cameraunlock::memory::x64::Ref& r : an.RipTo(cameras)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn || !walked.insert(fn).second) continue;
        std::array<Held, 16> held{};
        for (const Insn& in : an.Function(fn)) {
            const bool tail = in.opcode == 0xE9 && in.relative && an.PrimaryOf(in.target) != fn;
            if ((insn::IsCall(in) || tail) && held[kR8] == kCamera) found.insert(in.target);
            if (insn::IsCall(in) || IsIndirectCall(in)) {
                const bool asked = held[kRcx] == kMember;
                for (int reg = 0; reg < 16; ++reg)
                    if (insn::Clobbers(in, reg)) held[reg] = kNothing;
                if (asked) held[kRax] = kCamera;
                continue;
            }
            if (EndsBlock(in)) {
                held.fill(kNothing);
                continue;
            }
            Held result = kNothing;
            int dst = Insn::kNone;
            if (insn::IsMovRegFromMem(in, in.reg) && in.IsRipRelative()) {
                dst = in.reg;
                result = in.RipTarget() == cameras ? kCameras : kNothing;
            } else if (insn::IsMovRegFromMem(in, in.reg) && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
                       held[in.base] == kCameras) {
                dst = in.reg;
                result = kMember;
            } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
                dst = to;
                result = held[in.opcode == 0x8B ? in.rm : in.reg];
            }
            for (int reg = 0; reg < 16; ++reg)
                if (insn::Clobbers(in, reg)) held[reg] = kNothing;
            if (dst != Insn::kNone) held[dst] = result;
        }
    }
    if (found.size() != 1)
        return fail("camera conversion: expected one function handed in r8 the camera a member of the %s singleton gives, found %zu (%s)",
                    cameraClass.c_str(), found.size(), List(found).c_str());
    out = *found.begin();
    return true;
}

bool FindShipPilot(const Image& img, const Analysis& an, const std::string& text, ShipPilot& out, Fail& fail) {
    std::set<std::uint32_t> users;
    for (std::uint32_t at : Strings(img, text))
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(at))
            if (const std::uint32_t fn = an.PrimaryOf(r.site)) users.insert(fn);
    if (users.size() != 1)
        return fail("ship pilot: expected one function to use the text \"%s\", found %zu (%s)", text.c_str(), users.size(),
                    List(users).c_str());
    // The console command: its first call asks the pilot of the ship it was
    // handed in r8.
    std::uint32_t pilot = 0;
    std::array<bool, 16> holdsShip{};
    holdsShip[kR8] = true;
    for (const Insn& in : an.Function(*users.begin())) {
        if (insn::IsCall(in)) {
            if (!holdsShip[kRcx])
                return fail("ship pilot: the function using \"%s\" first calls 0x%X with something other than its ship", text.c_str(),
                            in.target);
            pilot = in.target;
            break;
        }
        if (IsIndirectCall(in)) break;
        const int to = insn::RegRegDst(in);
        const bool held = to != Insn::kNone && in.rex_w && holdsShip[in.opcode == 0x8B ? in.rm : in.reg];
        for (int reg = 0; reg < 16; ++reg)
            if (insn::Clobbers(in, reg)) holdsShip[reg] = false;
        if (held) holdsShip[to] = true;
    }
    if (!pilot) return fail("ship pilot: the function using \"%s\" calls nothing before a call through a pointer", text.c_str());
    // The pilot first loads the player, the one it hands back in rax when
    // the ship is the player's.
    const Insns body = an.Body(pilot);
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        if (insn::IsMovRegFromMem(in, in.reg) && in.IsRipRelative()) {
            if (!img.Data().Contains(in.RipTarget(), 8))
                return fail("ship pilot: 0x%X first loads 0x%X, which is not a global", pilot, in.RipTarget());
            bool handed = false;
            for (std::size_t j = i + 1; j < body.size() && !handed; ++j) handed = insn::IsMovRegReg(body[j], kRax, in.reg);
            if (!handed) return fail("ship pilot: 0x%X never hands back the global 0x%X it first loads", pilot, in.RipTarget());
            out.pilot = pilot;
            out.player = in.RipTarget();
            return true;
        }
        if (insn::IsCall(in) || IsIndirectCall(in) || EndsBlock(in)) break;
    }
    return fail("ship pilot: 0x%X loads no global before its first call or jump", pilot);
}

namespace {

// Follows `fn` with `at` holding, for each register, its offset into the
// object, and raises `span` past each read through one; a direct call or tail
// jump handed the object is followed `depth` more deep. Registers are kept
// over calls: a callee the compiler knows may leave a volatile one alone, and
// keeping too much reads too far, which only makes the copy larger.
using Walked = std::set<std::pair<std::uint32_t, std::array<std::optional<std::int64_t>, 16>>>;
bool ReadSpanFrom(const Analysis& an, std::uint32_t fn, const Insns& body, std::size_t from, std::array<std::optional<std::int64_t>, 16> at,
                  int depth, bool dropAtCalls, Walked& walked, std::int64_t& span, Fail& fail);

bool ReadSpan(const Analysis& an, std::uint32_t fn, std::array<std::optional<std::int64_t>, 16> at, int depth, Walked& walked,
              std::int64_t& span, Fail& fail) {
    if (!walked.insert({fn, at}).second) return true;
    const Insns body = an.IsPrimary(fn) ? an.Function(fn) : an.Body(fn);
    if (body.empty()) return fail("camera reads: 0x%X does not decode", fn);
    return ReadSpanFrom(an, fn, body, 0, at, depth, false, walked, span, fail);
}

// As ReadSpan, from the instruction at `from` of `fn`'s `body`; with
// `dropAtCalls`, a call leaves no caller-saved register holding the object.
bool ReadSpanFrom(const Analysis& an, std::uint32_t fn, const Insns& body, std::size_t from, std::array<std::optional<std::int64_t>, 16> at,
                  int depth, bool dropAtCalls, Walked& walked, std::int64_t& span, Fail& fail) {
    for (std::size_t i = from; i < body.size(); ++i) {
        const Insn& in = body[i];
        const bool tail = in.opcode == 0xE9 && in.relative && an.PrimaryOf(in.target) != fn;
        if (insn::IsCall(in) || tail) {
            std::array<std::optional<std::int64_t>, 16> args{};
            bool any = false;
            for (const int r : {kRcx, kRdx, kR8, kR9})
                if (at[r]) {
                    args[r] = at[r];
                    any = true;
                }
            if (any) {
                if (depth == 0) return fail("camera reads: the camera is handed on deeper than the calls followed, to 0x%X", in.target);
                if (!ReadSpan(an, in.target, args, depth - 1, walked, span, fail)) return false;
            }
            if (dropAtCalls)
                for (int r = 0; r < 16; ++r)
                    if (insn::Clobbers(in, r)) at[r].reset();
            continue;
        }
        if (IsIndirectCall(in) && (at[kRcx] || at[kRdx] || at[kR8] || at[kR9]))
            return fail("camera reads: 0x%X hands the camera to a call through a pointer", in.rva);
        std::optional<std::int64_t> result;
        int dst = Insn::kNone;
        if (in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && at[in.base]) {
            // 32 bytes: the widest read, a ymm register.
            span = (std::max)(span, *at[in.base] + in.disp + 32);
            if (in.opcode == 0x8D && in.rex_w) {
                dst = in.reg;
                result = *at[in.base] + in.disp;
            }
        } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
            dst = to;
            result = at[in.opcode == 0x8B ? in.rm : in.reg];
        }
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) at[r].reset();
        if (dst != Insn::kNone) at[dst] = result;
    }
    return true;
}

}  // namespace

bool CameraReadSpan(const Analysis& an, std::uint32_t fn, int cameraReg, std::size_t& out, Fail& fail) {
    std::array<std::optional<std::int64_t>, 16> at{};
    at[cameraReg] = 0;
    std::set<std::pair<std::uint32_t, std::array<std::optional<std::int64_t>, 16>>> walked;
    std::int64_t span = 0;
    if (!ReadSpan(an, fn, at, 3, walked, span, fail)) return false;
    if (span <= 0) return fail("camera reads: 0x%X reads nothing of its camera", fn);
    out = static_cast<std::size_t>((span + 15) & ~std::int64_t{15});
    return true;
}

namespace {

// What a straight-line walk of a function knows of a register: where in the
// function's own frame it points (an offset from rsp at entry), a global it
// was loaded from, the camera a member of that global holds, or a field of
// that camera (an offset into it) it was loaded with.
struct Held {
    enum Kind : std::uint8_t { kNothing, kFrame, kGlobal, kCamera, kField } kind = kNothing;
    std::int64_t value = 0;  // the frame offset or the field
    std::uint32_t global = 0;
    std::int64_t member = 0;
};

// An SSE or AVX instruction whose memory or rm operand is where it writes.
bool IsXmmStore(const Insn& in) {
    return in.map == 1 && (in.opcode2 == 0x11 || in.opcode2 == 0x13 || in.opcode2 == 0x17 || in.opcode2 == 0x29 ||
                           in.opcode2 == 0x2B || in.opcode2 == 0x7F || in.opcode2 == 0xD6 || in.opcode2 == 0xE7);
}

// What a function stores in its own frame: camera fields copied there, by
// frame offset, as (global, member, field), and pointers to its own frame;
// and each direct call handed a frame address in rcx, with what the frame
// held then (the function may use the same slots for other things later).
using Fields = std::map<std::int64_t, std::tuple<std::uint32_t, std::int64_t, std::int64_t>>;
struct Copies {
    Fields floats;
    std::map<std::int64_t, std::int64_t> pointers;
    struct Call {
        std::uint32_t target;
        std::int64_t rcx;
        Fields floats;
        std::map<std::int64_t, std::int64_t> pointers;
    };
    std::vector<Call> calls;
};

// Follows `fn` in a straight line from its entry. The stack pointer is kept
// through the prologue's pushes and allocation and put back to the body's
// after each jump or return; registers are dropped there. What the frame
// holds is kept throughout, as the entry block's stores stand for the rest
// until something is written over them.
void Walk(const Analysis& an, std::uint32_t fn, Copies& out) {
    std::array<Held, 16> gpr{}, xmm{};
    std::optional<std::int64_t> rsp = 0, body;
    const auto frameOf = [&](int base) -> std::optional<std::int64_t> {
        if (base == kRsp) return rsp;
        if (base >= 0 && base < 16 && gpr[base].kind == Held::kFrame) return gpr[base].value;
        return std::nullopt;
    };
    for (const Insn& in : an.Function(fn)) {
        if (insn::IsCall(in)) {
            if (const auto at = frameOf(kRcx); at && in.target) out.calls.push_back({in.target, *at, out.floats, out.pointers});
            for (int r = 0; r < 16; ++r)
                if (r != kRsp && insn::Clobbers(in, r)) gpr[r] = {};
            xmm.fill({});
            continue;
        }
        if (EndsBlock(in) || IsIndirectCall(in)) {
            gpr.fill({});
            xmm.fill({});
            if (EndsBlock(in)) rsp = body;
            continue;
        }
        if (in.map == 0 && !in.has_modrm && in.opcode >= 0x50 && in.opcode <= 0x5F) {
            if (rsp) *rsp += in.opcode < 0x58 ? -8 : 8;
            if (in.opcode >= 0x58) gpr[(in.opcode & 7) | (in.rex_b ? 8 : 0)] = {};
            continue;
        }
        if (in.map == 0 && (in.opcode == 0x81 || in.opcode == 0x83) && in.rex_w && in.has_modrm && in.mod == 3 && in.rm == kRsp &&
            in.has_imm) {
            if (rsp && (in.reg & 7) == 5) *rsp -= in.imm;
            else if (rsp && (in.reg & 7) == 0) *rsp += in.imm;
            else rsp.reset();
            if (!body && (in.reg & 7) == 5) body = rsp;
            continue;
        }
        Held result;
        int dst = Insn::kNone;
        bool toXmm = false;
        if (in.map == 0 && in.opcode == 0x8D && in.rex_w && in.HasMemory() && in.index == Insn::kNone) {
            dst = in.reg;
            if (const auto f = frameOf(in.base)) result = {Held::kFrame, *f + in.disp};
        } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
            dst = to;
            const int from = in.opcode == 0x8B ? in.rm : in.reg;
            result = from == kRsp ? (rsp ? Held{Held::kFrame, *rsp} : Held{}) : gpr[from];
        } else if (in.map == 0 && in.opcode == 0x8B && in.HasMemory() && in.index == Insn::kNone) {
            dst = in.reg;
            if (in.rex_w && in.IsRipRelative()) result = {Held::kGlobal, 0, in.RipTarget()};
            else if (in.rex_w && in.base >= 0 && in.base < 16 && gpr[in.base].kind == Held::kGlobal)
                result = {Held::kCamera, 0, gpr[in.base].global, in.disp};
            else if (!in.rex_w && !in.opsize16 && in.base >= 0 && in.base < 16 && gpr[in.base].kind == Held::kCamera)
                result = {Held::kField, in.disp, gpr[in.base].global, gpr[in.base].member};
        } else if (in.map == 1 && in.opcode2 == 0x10 && (in.rep == 0xF3 || in.rep == 0xF2) && in.HasMemory()) {
            // movss or movsd from memory: a camera field, 4 or 8 bytes.
            dst = in.reg;
            toXmm = true;
            if (in.index == Insn::kNone && in.base >= 0 && in.base < 16 && gpr[in.base].kind == Held::kCamera)
                result = {Held::kField, in.disp, gpr[in.base].global, gpr[in.base].member};
        }
        // Stores into the frame: camera fields, and pointers into the frame.
        // Any other write there drops what the bytes held.
        const bool lea = in.map == 0 && in.opcode == 0x8D;
        if (in.HasMemory() && in.index == Insn::kNone && !lea && !ReadsMemory(in)) {
            if (const auto at = frameOf(in.base)) {
                const std::int64_t slot = *at + in.disp;
                const bool movss = in.map == 1 && in.opcode2 == 0x11 && in.rep == 0xF3;
                const bool movsd = in.map == 1 && in.opcode2 == 0x11 && in.rep == 0xF2;
                const bool mov32 = in.map == 0 && in.opcode == 0x89 && !in.rex_w && !in.opsize16;
                const bool mov64 = in.map == 0 && in.opcode == 0x89 && in.rex_w;
                const Held& from = movss || movsd ? xmm[in.reg] : gpr[in.reg];
                // What the write overlaps: a float or a pointer starting in it
                // or running into it. A write of unknown width counts as 16.
                const std::int64_t width = movss || mov32 ? 4 : movsd || mov64 ? 8 : 16;
                for (std::int64_t k = -7; k < width; ++k) {
                    if (k > -4) out.floats.erase(slot + k);
                    out.pointers.erase(slot + k);
                }
                if ((movss || movsd || mov32) && from.kind == Held::kField) {
                    out.floats[slot] = {from.global, from.member, from.value};
                    if (movsd) out.floats[slot + 4] = {from.global, from.member, from.value + 4};
                } else if (mov64 && from.kind == Held::kFrame) {
                    out.pointers[slot] = from.value;
                }
            }
        }
        if (in.vex || in.map == 1) {
            // What an SSE or AVX instruction writes of the xmm registers.
            if (in.has_modrm && !IsXmmStore(in)) xmm[in.reg] = {};
            else if (in.has_modrm && in.mod == 3) xmm[in.rm] = {};
        }
        for (int r = 0; r < 16; ++r)
            if (r != kRsp && insn::Clobbers(in, r)) gpr[r] = {};
        if (dst != kRsp && insn::Clobbers(in, kRsp)) rsp.reset();
        if (dst != Insn::kNone) {
            if (toXmm) xmm[dst] = result;
            else if (dst == kRsp) rsp = result.kind == Held::kFrame ? std::optional<std::int64_t>(result.value) : std::nullopt;
            else gpr[dst] = result;
        }
    }
}

// Where in the frame three floats copied from fields `field`, +4 and +8 of
// one camera start; each such camera's (global, member) is collected.
std::set<std::int64_t> Triples(const Fields& floats, std::int64_t field, std::set<std::pair<std::uint32_t, std::int64_t>>& cameras) {
    std::set<std::int64_t> out;
    for (const auto& [at, f] : floats) {
        const auto& [g, m, v] = f;
        if (v != field) continue;
        const auto next = [&, g = g, m = m](std::int64_t k) {
            const auto it = floats.find(at + k);
            return it != floats.end() && std::get<0>(it->second) == g && std::get<1>(it->second) == m &&
                   std::get<2>(it->second) == field + k;
        };
        if (next(4) && next(8)) {
            out.insert(at);
            cameras.insert({g, m});
        }
    }
    return out;
}

}  // namespace

bool FindTargetPicker(const Image& img, const Analysis& an, const std::string& text, std::int64_t forwardAt, std::int64_t eyeAt,
                      TargetPicker& out, Fail& fail) {
    std::set<std::uint32_t> users;
    for (std::uint32_t at : Strings(img, text))
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(at))
            if (const std::uint32_t fn = an.PrimaryOf(r.site)) users.insert(fn);
    if (users.size() != 1)
        return fail("target picker: expected one function to use the text \"%s\", found %zu (%s)", text.c_str(), users.size(),
                    List(users).c_str());
    std::set<std::uint32_t> callees;
    for (const Insn& in : an.Function(*users.begin()))
        if (insn::IsCall(in) && in.target) callees.insert(in.target);
    std::vector<TargetPicker> found;
    for (const std::uint32_t fn : callees) {
        if (!an.IsPrimary(fn)) continue;
        Copies c;
        Walk(an, fn, c);
        // Each call handed a context holding pointers to one copy of a
        // camera's forward and one of its eye, as the frame stood then.
        std::set<std::pair<std::uint32_t, std::int64_t>> cameras;
        std::map<std::uint32_t, std::pair<int, int>> slots;
        bool clash = false;
        for (const Copies::Call& call : c.calls) {
            std::set<std::pair<std::uint32_t, std::int64_t>> seen;
            const std::set<std::int64_t> forward = Triples(call.floats, forwardAt, seen), eye = Triples(call.floats, eyeAt, seen);
            if (forward.size() != 1 || eye.size() != 1 || seen.size() != 1) continue;
            const std::int64_t f = *forward.begin(), e = *eye.begin();
            int eyeSlot = -1, forwardSlot = -1;
            // The context: the pointers stored one after another from where rcx points.
            for (int k = 0; k < 16; ++k) {
                const auto it = call.pointers.find(call.rcx + 8 * k);
                if (it == call.pointers.end()) break;  // the context ends at the first slot holding no pointer into the frame
                if (it->second == e) eyeSlot = k;
                if (it->second == f) forwardSlot = k;
            }
            if (eyeSlot < 0 || forwardSlot < 0) continue;
            cameras.insert(*seen.begin());
            const auto [it, added] = slots.emplace(call.target, std::pair<int, int>{eyeSlot, forwardSlot});
            if (!added && it->second != std::pair<int, int>{eyeSlot, forwardSlot}) clash = true;
        }
        if (clash) return fail("target picker: 0x%X hands one scorer its copies in different places", fn);
        if (cameras.size() > 1) return fail("target picker: 0x%X hands its scorers copies of %zu cameras", fn, cameras.size());
        if (slots.empty()) continue;
        TargetPicker p;
        p.pick = fn;
        p.global = cameras.begin()->first;
        p.member = static_cast<std::uint64_t>(cameras.begin()->second);
        for (const auto& [target, s] : slots) p.scorers.push_back({target, s.first, s.second});
        found.push_back(p);
    }
    if (found.size() != 1) {
        std::set<std::uint32_t> fns;
        for (const TargetPicker& p : found) fns.insert(p.pick);
        return fail("target picker: expected one call of the function using \"%s\" to copy a camera's forward and eye from a global's "
                    "member and hand both to its scorers, found %zu (%s)",
                    text.c_str(), found.size(), List(fns).c_str());
    }
    TargetPicker p = found[0];
    if (!img.Data().Contains(p.global, 8)) return fail("target picker: its camera's global 0x%X is not in .data", p.global);
    // Every call reads one dword back from what it hands back and keeps it
    // in a global: a held pick hands back its result with that dword set.
    if (!an.RipTo(p.pick).empty()) return fail("target picker: 0x%X has its address taken", p.pick);
    const std::uint64_t va = img.PointerBase() + p.pick;
    if (!img.Find(img.Rdata(), &va, sizeof(va), 8).empty() || !img.Find(img.Data(), &va, sizeof(va), 8).empty())
        return fail("target picker: 0x%X is held in data, so something may call it through a pointer", p.pick);
    for (const cameraunlock::memory::x64::Ref& r : an.RelTo(p.pick)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn) return fail("target picker: 0x%X reaches it from outside any function", r.site);
        const Insns& body = an.Function(fn);
        const std::size_t k = Analysis::IndexOf(body, r.site);
        if (k == SIZE_MAX || k + 2 >= body.size() || !insn::IsCall(body[k]))
            return fail("target picker: 0x%X reaches it other than by a call", r.site);
        const Insn& load = body[k + 1];
        const Insn& keep = body[k + 2];
        if (load.map != 0 || load.opcode != 0x8B || load.rex_w || load.opsize16 || !load.HasMemory() || load.base != kRax ||
            load.index != Insn::kNone || load.disp != 0)
            return fail("target picker: the call at 0x%X does not read one dword back from what it hands back", r.site);
        if (keep.map != 0 || keep.opcode != 0x89 || keep.rex_w || keep.opsize16 || !keep.IsRipRelative() || keep.reg != load.reg ||
            !img.Data().Contains(keep.RipTarget(), 4))
            return fail("target picker: the call at 0x%X does not keep the dword it reads back in a global", r.site);
        p.callers.push_back({body[k].rva + body[k].len, keep.RipTarget()});
    }
    if (p.callers.empty()) return fail("target picker: nothing calls 0x%X", p.pick);
    // The globals it writes itself, each plainly stored.
    for (const Insn& in : an.Function(p.pick)) {
        if (!in.HasMemory() || !in.IsRipRelative() || (in.map == 0 && in.opcode == 0x8D)) continue;
        if (ChangesInPlace(in)) return fail("target picker: 0x%X changes the global 0x%X in place", in.rva, in.RipTarget());
        if (ReadsMemory(in)) continue;
        std::uint8_t bytes = 0;
        if (in.map == 0 && (in.opcode == 0x88 || in.opcode == 0xC6)) bytes = 1;
        else if (in.map == 0 && (in.opcode == 0x89 || in.opcode == 0xC7)) bytes = in.rex_w ? 8 : in.opsize16 ? 2 : 4;
        else return fail("target picker: 0x%X writes the global 0x%X from a vector register", in.rva, in.RipTarget());
        if (!img.Data().Contains(in.RipTarget(), bytes))
            return fail("target picker: 0x%X writes 0x%X, which is not in .data", in.rva, in.RipTarget());
        bool again = false;
        for (const TargetPicker::Store& st : p.stores) again = again || (st.global == in.RipTarget() && st.bytes == bytes);
        if (!again) p.stores.push_back({in.RipTarget(), bytes});
    }
    out = p;
    return true;
}

bool FindLockAngle(const Image& img, const Analysis& an, const std::string& cameraClass, std::uint32_t pilot, std::int64_t forwardAt,
                   std::int64_t eyeAt, LockAngle& out, Fail& fail) {
    std::uint32_t cameras = 0;
    if (!Singleton(img, an, cameraClass, cameras, fail)) return false;
    std::set<std::uint32_t> walked;
    std::vector<LockAngle> found;
    for (const cameraunlock::memory::x64::Ref& r : an.RelTo(pilot)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn || !walked.insert(fn).second) continue;
        // The ship arrives in rcx and goes to the pilot first; then the
        // camera one call on the singleton gives is read at its forward and
        // eye, before anything else is asked of the singleton.
        enum Kind : std::uint8_t { kNothing, kShip, kCameras, kCamera };
        std::array<Kind, 16> held{};
        held[kRcx] = kShip;
        bool pilotFirst = false, first = true, forward = false, eye = false;
        LockAngle a;
        for (const Insn& in : an.Function(fn)) {
            if (insn::IsCall(in) || IsIndirectCall(in)) {
                if (first) pilotFirst = insn::IsCall(in) && in.target == pilot && held[kRcx] == kShip;
                first = false;
                if (!pilotFirst) break;
                const bool asked = insn::IsCall(in) && held[kRcx] == kCameras;
                if (asked && a.camera) break;
                for (int reg = 0; reg < 16; ++reg)
                    if (insn::Clobbers(in, reg)) held[reg] = kNothing;
                if (asked) {
                    held[kRax] = kCamera;
                    a.camera = in.target;
                    a.cameraReturn = in.rva + in.len;
                }
                continue;
            }
            if (in.opcode == 0xC3 || in.opcode == 0xC2) break;
            if (in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && held[in.base] == kCamera && ReadsMemory(in)) {
                if (in.disp == forwardAt) forward = true;
                if (in.disp == eyeAt) eye = true;
            }
            if (forward && eye) break;
            Kind result = kNothing;
            int dst = Insn::kNone;
            if (insn::IsMovRegFromMem(in, in.reg) && in.IsRipRelative()) {
                dst = in.reg;
                result = in.RipTarget() == cameras ? kCameras : kNothing;
            } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
                dst = to;
                result = held[in.opcode == 0x8B ? in.rm : in.reg];
            }
            for (int reg = 0; reg < 16; ++reg)
                if (insn::Clobbers(in, reg)) held[reg] = kNothing;
            if (dst != Insn::kNone) held[dst] = result;
        }
        if (pilotFirst && a.camera && forward && eye) {
            a.angle = fn;
            found.push_back(a);
        }
    }
    if (found.size() != 1) {
        std::set<std::uint32_t> fns;
        for (const LockAngle& a : found) fns.insert(a.angle);
        return fail("lock angle: expected one function to hand its ship to the pilot first and then read the forward and eye of the "
                    "camera a call on the %s singleton gives, found %zu (%s)",
                    cameraClass.c_str(), found.size(), List(fns).c_str());
    }
    LockAngle a = found[0];
    // What it reads of the camera from where the call hands it back.
    const Insns& body = an.Function(a.angle);
    const std::size_t k = Analysis::IndexOf(body, a.cameraReturn);
    if (k == SIZE_MAX) return fail("lock angle: 0x%X has no instruction at its camera call's return 0x%X", a.angle, a.cameraReturn);
    std::array<std::optional<std::int64_t>, 16> at{};
    at[kRax] = 0;
    Walked spanWalked;
    std::int64_t span = 0;
    if (!ReadSpanFrom(an, a.angle, body, k, at, 3, true, spanWalked, span, fail)) return false;
    if (span <= 0) return fail("lock angle: 0x%X reads nothing of its camera", a.angle);
    a.cameraSpan = static_cast<std::size_t>((span + 15) & ~std::int64_t{15});
    out = a;
    return true;
}

}  // namespace uht::creation::code
