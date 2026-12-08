// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <iterator>
#include <set>
#include <tuple>
#include <stdexcept>
#include <utility>
#include <vector>

namespace uht::arx::found {
namespace {

using code::Insn;

// The camera setup's constants, as floats' bits: the eye's 900 and 4340, the
// pitch's 3 and the yaw's 268 (arx-fatalis-headtracking's notes, on the
// engine's camera).
constexpr std::uint32_t k900 = 0x44610000, k4340 = 0x4587A000, k3 = 0x40400000, k268 = 0x43860000;
// And the screen centre it starts at, 320 by 240.
constexpr std::uint32_t kCentreX = 320, kCentreY = 240;
// How far from the eye's z store the setup's other writes sit.
constexpr std::uintptr_t kSetupReach = 0x200;
// The line walk's step limit, 20000 / 1.5 as a float.
constexpr std::uint32_t kRayStepLimit = 0x46505555;
// The player's interface flags with the combat mode cleared, as "SETPLAYERCONTROLS OFF" masks them.
constexpr std::uint32_t kCombatModeCleared = 0xFFBF;

std::string Hex(std::uintptr_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%08X", static_cast<unsigned>(v));
    return b;
}

[[noreturn]] void Fail(const std::string& what) { throw std::runtime_error(what); }

bool Text(const code::Code& c, std::uintptr_t a) { return c.image().text.Holds(a); }
bool Data(const code::Code& c, std::uintptr_t a) { return c.image().data.Holds(a); }

// The address an instruction reads or writes with no register in it: a
// [disp32] operand, or the moffs of A0-A3 (which the decoder gives as an immediate).
std::optional<std::uintptr_t> Abs(const Insn& in) {
    if (in.IsAbsolute()) return static_cast<std::uintptr_t>(static_cast<std::uint32_t>(in.disp));
    if (in.opcode >= 0xA0 && in.opcode <= 0xA3 && in.has_imm) return static_cast<std::uint32_t>(in.imm);
    return std::nullopt;
}

bool Prefixed(const Insn& in, std::uint8_t prefix) { return *static_cast<const std::uint8_t*>(code::Bytes(in.rva)) == prefix; }

bool OperandSize16(const Insn& in) { return Prefixed(in, 0x66); }

// mov dword ptr [at], imm32.
bool StoresImm(const Insn& in, std::uintptr_t at, std::uint32_t value) {
    return in.opcode == 0xC7 && in.IsAbsolute() && Abs(in) == at && in.has_imm && static_cast<std::uint32_t>(in.imm) == value;
}

// and eax, imm (or ax, imm), in any of its encodings: the immediate.
std::optional<std::uint32_t> AndsEax(const Insn& in) {
    if ((in.opcode == 0x83 || in.opcode == 0x81) && in.reg == 4 && in.mod == 3 && in.rm == code::kEax && in.has_imm)
        return static_cast<std::uint32_t>(in.imm);
    if (in.opcode == 0x25 && in.has_imm) return static_cast<std::uint32_t>(in.imm);
    return std::nullopt;
}

// mov [abs], r32 (or A3): the address stored to.
std::optional<std::uintptr_t> StoreOfReg(const Insn& in) {
    if ((in.opcode == 0x89 && in.IsAbsolute()) || in.opcode == 0xA3) return Abs(in);
    return std::nullopt;
}

// mov r32, [abs]: the register loaded, or -1.
int LoadedReg(const Insn& in) {
    if (in.opcode == 0x8B && in.IsAbsolute()) return in.reg;
    if (in.opcode == 0xA1) return code::kEax;
    return -1;
}

// `n` instructions from `start`, decoded one after another whatever they do.
std::vector<Insn> Straight(std::uintptr_t start, std::size_t n) {
    std::vector<Insn> out;
    for (std::uintptr_t at = start; out.size() < n;) {
        const std::optional<Insn> in = code::Decode(at);
        if (!in) break;
        out.push_back(*in);
        at = code::Next(*in);
    }
    return out;
}

// Whether `in` may change the general register `r`. Anything not known to
// leave r alone counts as a write, so a read that walks back past it refuses
// rather than taking an older value.
bool WritesReg(const Insn& in, int r) {
    const unsigned op = in.opcode;
    // An 8-bit register: al, cl, dl, bl, then ah, ch, dh, bh in the same four.
    const auto byteReg = [](int k) { return k < 4 ? k : k - 4; };
    if (code::Call(in) || code::IndirectCall(in)) return r == code::kEax || r == code::kEcx || r == code::kEdx || r == code::kEsp;
    if (code::Ret(in) || (op >= 0x50 && op <= 0x57) || op == 0x68 || op == 0x6A || (op == 0xFF && in.has_modrm && in.reg == 6))
        return r == code::kEsp;
    if (code::Jump(in) || code::ConditionalJump(in) || code::IndirectJump(in) || code::Int3(in)) return false;
    if (in.map == 1) {
        const unsigned op2 = in.opcode2;
        if (!in.has_modrm) return op2 >= 0xC8 && op2 <= 0xCF ? static_cast<int>(op2 & 7) == r : true;
        // The reg field is the destination.
        switch (op2) {
            case 0xAF: case 0xB6: case 0xB7: case 0xBE: case 0xBF: case 0x2C: case 0x2D: case 0x50: case 0xBC: case 0xBD: case 0xC5:
            case 0xD7:
                return in.reg == r;
            case 0xC1:
                return in.reg == r || (in.mod == 3 && in.rm == r);
            case 0xB1:
                return r == code::kEax || (in.mod == 3 && in.rm == r);
            case 0xB0:
                return r == code::kEax || (in.mod == 3 && byteReg(in.rm) == r);
            case 0xC0:
                return byteReg(in.reg) == r || (in.mod == 3 && byteReg(in.rm) == r);
            default:
                break;
        }
        if (op2 >= 0x40 && op2 <= 0x4F) return in.reg == r;
        if (op2 == 0x7E) return !Prefixed(in, 0xF3) && in.mod == 3 && in.rm == r;
        // Compares, tests and SSE work leave the general registers alone.
        switch (op2) {
            case 0xA3: case 0x1F: case 0x18: case 0xAE:
                return false;
            case 0xBA:
                if (in.reg == 4) return false;
                break;
            default:
                break;
        }
        if (op2 >= 0x10 && op2 <= 0x7F) return false;
        if (op2 >= 0xC2 && op2 != 0xC7) return false;
        // The rest write their r/m operand, and a memory operand is no register.
        if (in.mod != 3) return false;
        return (op2 >= 0x90 && op2 <= 0x9F ? byteReg(in.rm) : in.rm) == r;
    }
    if (!in.has_modrm) {
        switch (op) {
            case 0x3C: case 0x3D: case 0xA8: case 0xA9: case 0xA2: case 0xA3: case 0x90: case 0x9B: case 0x9E: case 0xFC: case 0xFD:
                return false;
            case 0x04: case 0x05: case 0x0C: case 0x0D: case 0x14: case 0x15: case 0x1C: case 0x1D: case 0x24: case 0x25: case 0x2C:
            case 0x2D: case 0x34: case 0x35: case 0xA0: case 0xA1: case 0x98: case 0x9F:
                return r == code::kEax;
            case 0x99:
                return r == code::kEdx;
            default:
                break;
        }
        if ((op >= 0xB8 && op <= 0xBF) || (op >= 0x40 && op <= 0x4F) || (op >= 0x58 && op <= 0x5F)) return static_cast<int>(op & 7) == r;
        if (op >= 0xB0 && op <= 0xB7) return byteReg(static_cast<int>(op & 7)) == r;
        if (op >= 0x91 && op <= 0x97) return static_cast<int>(op & 7) == r || r == code::kEax;
        return true;
    }
    // The reg field is the destination.
    switch (op) {
        case 0x03: case 0x0B: case 0x13: case 0x1B: case 0x23: case 0x2B: case 0x33: case 0x69: case 0x6B: case 0x8B: case 0x8D:
            return in.reg == r;
        case 0x02: case 0x0A: case 0x12: case 0x1A: case 0x22: case 0x2A: case 0x32: case 0x8A:
            return byteReg(in.reg) == r;
        case 0x86:
            return byteReg(in.reg) == r || (in.mod == 3 && byteReg(in.rm) == r);
        case 0x87:
            return in.reg == r || (in.mod == 3 && in.rm == r);
        case 0xC4: case 0xC5:
            return in.reg == r;
        default:
            break;
    }
    // Compares and tests leave the general registers alone.
    switch (op) {
        case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x84: case 0x85:
            return false;
        case 0x80: case 0x81: case 0x83:
            if (in.reg == 7) return false;
            break;
        case 0xF6: case 0xF7:
            if (in.reg == 0 || in.reg == 1) return false;
            if (in.reg >= 4) return r == code::kEax || (op == 0xF7 && r == code::kEdx);
            break;
        case 0xFF:
            if (in.reg == 4) return false;
            break;
        default:
            break;
    }
    if (op >= 0xD8 && op <= 0xDF) return op == 0xDF && in.mod == 3 && in.reg == 4 && r == code::kEax;
    // The rest write their r/m operand, and a memory operand is no register.
    if (in.mod != 3) return false;
    const bool byteOp = op == 0x00 || op == 0x08 || op == 0x10 || op == 0x18 || op == 0x20 || op == 0x28 || op == 0x30 ||
                        op == 0x80 || op == 0x88 || op == 0xC0 || op == 0xC6 || op == 0xD0 || op == 0xD2 || op == 0xF6 || op == 0xFE;
    return (byteOp ? byteReg(in.rm) : in.rm) == r;
}

// Whether `in` may put something new in the SSE register `x`. Stores and
// compares name x only as a source; anything else that names it as its
// destination counts.
bool SseWrites(const Insn& in, int x) {
    if (!in.has_modrm || in.map != 1 || in.opcode2 < 0x10) return false;
    const unsigned op2 = in.opcode2;
    if ((op2 >= 0x40 && op2 <= 0x4F) || (op2 >= 0x90 && op2 <= 0xC1) || op2 == 0x18 || op2 == 0x1F || op2 == 0x2C || op2 == 0x2D ||
        op2 == 0x50 || op2 == 0xC3 || op2 == 0xC5 || op2 == 0xC7 || op2 == 0xD7 || op2 == 0x2E || op2 == 0x2F)
        return false;
    switch (op2) {
        case 0x11: case 0x13: case 0x17: case 0x29: case 0x2B: case 0x7F: case 0xE7:
            return in.mod == 3 && in.rm == x;
        case 0xD6:
            return (in.mod == 3 && in.rm == x) || (Prefixed(in, 0xF3) && in.reg == x);
        case 0x71: case 0x72: case 0x73:
            return in.mod == 3 && in.rm == x;
        case 0x7E:
            return Prefixed(in, 0xF3) && in.reg == x;
        default:
            return in.reg == x;
    }
}

// The nearest instruction before body[i] that changes `reg`, in the code's
// order (not followed through its branches), or -1.
int LastDef(const std::vector<Insn>& body, std::size_t i, int reg) {
    for (std::size_t j = i; j-- > 0;)
        if (WritesReg(body[j], reg)) return static_cast<int>(j);
    return -1;
}

// mov r, [base + disp] (no index) at body[i], else nothing.
std::optional<std::int32_t> FieldLoad(const Insn& in, int& base) {
    if (in.opcode != 0x8B || !in.HasMemory() || in.base < 0 || in.index >= 0) return std::nullopt;
    base = in.base;
    return static_cast<std::int32_t>(in.disp);
}

// The global `reg` was last loaded from before body[i], when that is what
// last changed it.
std::optional<std::uintptr_t> GlobalIn(const std::vector<Insn>& body, std::size_t i, int reg) {
    const int d = LastDef(body, i, reg);
    if (d < 0 || LoadedReg(body[d]) != reg) return std::nullopt;
    return Abs(body[d]);
}

// The fields of the register `base` that the SSE register `x`, as body[from]
// leaves it, is stored to before anything else is put in it.
std::set<std::int32_t> StoredFrom(const std::vector<Insn>& body, std::size_t from, int x, int base) {
    std::set<std::int32_t> out;
    for (std::size_t k = from + 1; k < body.size(); ++k) {
        const Insn& in = body[k];
        if (code::Call(in) || code::IndirectCall(in) || code::Ret(in)) break;
        if ((in.map == 1 && in.opcode2 == 0x11) && in.HasMemory() && in.base == base && in.index < 0 && in.reg == x)
            out.insert(static_cast<std::int32_t>(in.disp));
        else if (SseWrites(in, x)) break;
    }
    return out;
}

// movss x, [base + disp] with no index.
bool LoadsFloat(const Insn& in) { return (in.map == 1 && in.opcode2 == 0x10) && Prefixed(in, 0xF3) && in.HasMemory() && in.base >= 0 && in.index < 0; }

// The corners a function copies from a polygon, taking a position off each:
//   movss x, [poly+corner]; subss x, [other+position]; movss [poly+screen], x
// the x's all taking off the same field, the first corner copied so and its
// screen vertex at `corners` and `screen`, `count` of them `step` apart.
struct CornerCopies {
    std::int32_t corners = 0, screen = 0, step = 0;
    int count = 0;
};

std::optional<CornerCopies> CopiesCorners(const std::vector<Insn>& body) {
    std::vector<std::tuple<std::int32_t, std::int32_t, std::int32_t>> copies;  // (corner, screen, position)
    for (std::size_t i = 0; i + 2 < body.size(); ++i) {
        const Insn& load = body[i];
        const Insn& sub = body[i + 1];
        const Insn& store = body[i + 2];
        if (!LoadsFloat(load) || load.base == code::kEsp || load.base == code::kEbp) continue;
        if ((sub.map != 1 || sub.opcode2 != 0x5C) || !sub.HasMemory() || sub.reg != load.reg || sub.base < 0 || sub.base == load.base || sub.index >= 0) continue;
        if ((store.map != 1 || store.opcode2 != 0x11) || !store.HasMemory() || store.reg != load.reg || store.base != load.base || store.index >= 0) continue;
        copies.emplace_back(static_cast<std::int32_t>(load.disp), static_cast<std::int32_t>(store.disp), static_cast<std::int32_t>(sub.disp));
    }
    if (copies.empty()) return std::nullopt;
    // The x's take off the position's first float, the y's and z's the next two.
    const std::int32_t position = std::get<2>(*std::min_element(copies.begin(), copies.end(), [](const auto& l, const auto& r) {
        return std::get<2>(l) < std::get<2>(r);
    }));
    std::set<std::pair<std::int32_t, std::int32_t>> xs;
    for (const auto& [corner, screen, at] : copies)
        if (at == position) xs.insert({corner, screen});
    if (xs.size() < 2) return std::nullopt;
    CornerCopies out;
    out.corners = xs.begin()->first;
    out.screen = xs.begin()->second;
    out.step = std::next(xs.begin())->first - out.corners;
    out.count = static_cast<int>(xs.size());
    int k = 0;
    for (const auto& [corner, screen] : xs) {
        if (corner != out.corners + k * out.step || screen != out.screen + k * out.step) return std::nullopt;
        ++k;
    }
    if (out.step < 12) return std::nullopt;
    return out;
}

// The functions with an instruction that names `value`.
std::set<std::uintptr_t> FunctionsNaming(const code::Code& c, std::uint32_t value) {
    std::set<std::uintptr_t> out;
    for (const std::uintptr_t site : c.Naming(value))
        if (const std::uintptr_t f = c.FunctionOf(site)) out.insert(f);
    return out;
}

// Whether the camera setup near `near` stores `value` at `at`.
bool SetupStores(const code::Code& c, std::uintptr_t near, std::uintptr_t at, std::uint32_t value) {
    for (const std::uintptr_t site : c.Naming(static_cast<std::uint32_t>(at))) {
        if (site + kSetupReach < near || site > near + kSetupReach) continue;
        if (StoresImm(code::Decode(site).value(), at, value)) return true;
    }
    return false;
}

// Whether the camera setup near `near` writes `at` at all.
bool SetupWrites(const code::Code& c, std::uintptr_t near, std::uintptr_t at) {
    const auto sites = c.Naming(static_cast<std::uint32_t>(at));
    return std::any_of(sites.begin(), sites.end(), [&](std::uintptr_t s) { return s + kSetupReach >= near && s <= near + kSetupReach; });
}

struct Setup {
    std::uintptr_t camera = 0, playerAngles = 0, eyeZStore = 0;
    std::uint32_t size = 0;
    CameraLayout layout;
};

// The setup's copy of the camera it fills, after the call that makes it
// active: mov ecx, n; mov esi, camera; ... rep movsd. The camera's size, or 0.
std::uint32_t CopiedSize(std::uintptr_t from, std::uintptr_t camera) {
    const std::vector<Insn> walk = Straight(from, 40);
    for (std::size_t i = 1; i < walk.size(); ++i) {
        if (walk[i].opcode != 0xBE || static_cast<std::uint32_t>(walk[i].imm) != camera || walk[i - 1].opcode != 0xB9) continue;
        const Insn& count = walk[i - 1];
        for (std::size_t k = i + 1; k < walk.size() && k < i + 4; ++k)
            if (walk[k].opcode == 0xA5 && Prefixed(walk[k], 0xF3))
                return static_cast<std::uint32_t>(count.imm_raw) * 4;
    }
    return 0;
}

// The fields of `camera` the setup near `near` stores `first` and then
// `second` in, one after the other.
std::set<std::int32_t> SetupPair(const code::Code& c, std::uintptr_t near, std::uintptr_t camera, std::uint32_t size, std::uint32_t first,
                                 std::uint32_t second) {
    std::set<std::int32_t> out;
    for (const std::uintptr_t site : c.Naming(first)) {
        const Insn in = code::Decode(site).value();
        if (in.opcode != 0xC7 || !in.IsAbsolute() || static_cast<std::uint32_t>(in.imm) != first || site + kSetupReach < near || site > near + kSetupReach) continue;
        const std::uintptr_t at = *Abs(in);
        if (at < camera || at + 8 > camera + size) continue;
        if (SetupStores(c, near, at + 4, second)) out.insert(static_cast<std::int32_t>(at - camera));
    }
    return out;
}

// The player camera's setup: the one store of 4340 to the camera the call
// after it makes active (the last address pushed before that call), at the
// eye's z, with 900 stored to the eye's x and 3 and 268 to the camera's pitch
// and yaw. The same lines set the player's own pitch and yaw to 3 and 268
// (and his desired ones, kept after them in the player's record).
Setup FindSetup(const code::Code& c) {
    std::vector<Setup> found;
    std::vector<std::uintptr_t> uncopied;
    for (const std::uintptr_t site : c.Naming(k4340)) {
        const Insn in = code::Decode(site).value();
        if (in.opcode != 0xC7 || !in.IsAbsolute()) continue;
        const std::vector<Insn> walk = Straight(site, 80);
        const auto call = std::find_if(walk.begin(), walk.end(), [](const Insn& w) { return code::Call(w); });
        if (call == walk.end()) continue;
        std::optional<std::uintptr_t> camera;
        for (const Insn& b : c.Before(site, 40)) {
            if (code::Call(b)) camera.reset();
            if (b.opcode == 0x68 && Data(c, static_cast<std::uint32_t>(b.imm))) camera = static_cast<std::uint32_t>(b.imm);
        }
        for (auto w = walk.begin(); w != call; ++w)
            if (w->opcode == 0x68 && Data(c, static_cast<std::uint32_t>(w->imm))) camera = static_cast<std::uint32_t>(w->imm);
        if (!camera || *Abs(in) < *camera + 8) continue;
        const std::uint32_t size = CopiedSize(code::Next(*call), *camera);
        if (size == 0) {
            uncopied.push_back(site);
            continue;
        }
        const std::int32_t eye = static_cast<std::int32_t>(*Abs(in) - 8 - *camera);
        if (static_cast<std::uint32_t>(eye) + 12 > size || !SetupStores(c, site, *camera + eye, k900)) continue;
        const std::set<std::int32_t> angles = SetupPair(c, site, *camera, size, k3, k268);
        const std::set<std::int32_t> centres = SetupPair(c, site, *camera, size, kCentreX, kCentreY);
        if (angles.size() != 1 || centres.size() != 1) continue;
        std::vector<std::uintptr_t> yaws;
        for (const std::uintptr_t s : c.Naming(k268)) {
            const Insn y = code::Decode(s).value();
            if (y.opcode != 0xC7 || !y.IsAbsolute() || (*Abs(y) >= *camera && *Abs(y) < *camera + size)) continue;
            if (s + kSetupReach < site || s > site + kSetupReach) continue;
            if (SetupStores(c, site, *Abs(y) - 4, k3)) yaws.push_back(*Abs(y));
        }
        if (yaws.empty()) continue;
        Setup setup{*camera, *std::min_element(yaws.begin(), yaws.end()) - 4, site, size};
        setup.layout.eye = eye;
        setup.layout.angles = *angles.begin();
        setup.layout.centre = *centres.begin();
        found.push_back(setup);
    }
    if (found.empty() && !uncopied.empty())
        Fail("the camera filled with an eye z of 4340 at " + Hex(uncopied[0]) + " is not copied with rep movsd after the call that makes it "
             "active, so its size is not known");
    if (found.size() != 1)
        Fail(std::to_string(found.size()) + " places fill the camera they then make active with an eye of (900, ?, 4340), a pitch and yaw of "
             "3 and 268 and a screen centre of (320, 240), not the player camera's one");
    return found[0];
}

// The active camera's setter: the first call the setup makes after it has
// filled the camera, a function that keeps its one argument in a global. And
// the depth setter, the call after it, which stores its argument, the far
// plane, into the camera that global holds before it works anything out
// from it.
void FindActivate(Setup& s, Core& core) {
    const auto walk = Straight(s.eyeZStore, 80);
    auto call = std::find_if(walk.begin(), walk.end(), [](const Insn& in) { return code::Call(in); });
    if (call == walk.end()) Fail("the player camera's setup at " + Hex(s.eyeZStore) + " calls nothing once it has filled the camera");
    const std::uintptr_t sac = call->target;
    std::optional<std::uintptr_t> active;
    bool readsArgument = false;
    for (const Insn& in : Straight(sac, 12)) {
        if (in.HasMemory() && ((in.base == code::kEbp && in.disp == 8) || (in.base == code::kEsp && in.disp == 4))) readsArgument = true;
        if (const auto at = StoreOfReg(in)) active = at;
        if (code::Ret(in)) break;
    }
    if (!active || !readsArgument)
        Fail("the call at " + Hex(call->rva) + " after the player camera's setup does not keep its argument in a global, as the active camera's setter does");
    const auto next = std::find_if(call + 1, walk.end(), [](const Insn& in) { return code::Call(in); });
    std::optional<std::int32_t> depth;
    if (next != walk.end()) {
        int loaded = -1, argument = -1;
        for (const Insn& in : Straight(next->target, 24)) {
            if (code::Ret(in)) break;
            if (LoadsFloat(in) && in.base == code::kEbp && in.disp == 8) {
                argument = in.reg;
                continue;
            }
            if (LoadedReg(in) >= 0) loaded = Abs(in) == *active ? LoadedReg(in) : (LoadedReg(in) == loaded ? -1 : loaded);
            if (argument >= 0 && loaded >= 0 && (in.map == 1 && in.opcode2 == 0x11) && in.HasMemory() && in.base == loaded && in.index < 0 && in.reg == argument) {
                depth = static_cast<std::int32_t>(in.disp);
                break;
            }
            if (argument >= 0 && SseWrites(in, argument)) argument = -1;
        }
    }
    if (!depth || *depth < 0 || static_cast<std::uint32_t>(*depth) + 4 > s.size)
        Fail("the call after the active camera's setter in the player camera's setup does not store its argument in the active camera, as "
             "the depth setter does with the far plane");
    s.layout.depth = *depth;
    core.activate = sac;
    core.activeCamera = *active;
}

// What the camera's preparation makes of a camera: the focal it reads; and,
// which only the roll needs, the fields it keeps each of the pitch's and the
// yaw's sines and cosines in (in the camera's transform part and in copies of
// its own), the fields it keeps the roll's in, and the fields it keeps the
// screen's centre in, x and y (the projections' among them), as floats.
// `why` says why those were not read, or is "".
struct Prepared {
    std::int32_t focal = 0;
    std::vector<std::set<std::int32_t>> turn;
    std::set<std::int32_t> roll, centreX, centreY;
    std::string why;
    bool operator==(const Prepared&) const = default;
};

// The turn, roll and centre fields the camera's preparation, read in `body`
// through `camera`, stores what it works out from its angles into, after the
// pitch's read at body[pitch] and the roll's at body[roll], into `p`. Why
// not, or "".
std::string PreparedFields(const std::vector<Insn>& body, int camera, std::size_t pitch, std::size_t roll, Prepared& p) {
    std::vector<std::size_t> centres;
    for (std::size_t i = pitch; i < body.size(); ++i) {
        const Insn& in = body[i];
        if (code::Ret(in)) break;
        if ((in.map == 1 && in.opcode2 == 0x5B) && in.mod == 3 && Prefixed(in, 0x0F)) centres.push_back(i);
        if ((in.map != 1 || in.opcode2 != 0x5A) || in.mod != 3 || !Prefixed(in, 0xF2) || !centres.empty()) continue;
        const std::set<std::int32_t> fields = StoredFrom(body, i, in.reg, camera);
        if (fields.empty()) return "a sine or cosine at " + Hex(in.rva) + " is not stored in the camera";
        if (i > roll) p.roll.insert(fields.begin(), fields.end());
        else p.turn.push_back(fields);
    }
    if (p.turn.size() != 4 || p.roll.empty() || centres.size() < 2)
        return std::to_string(p.turn.size()) + " of the pitch's and yaw's sines and cosines, " + std::to_string(p.roll.size()) +
               " of the roll's fields and " + std::to_string(centres.size()) + " screen centre conversions are kept, not 4, some and 2";
    p.centreX = StoredFrom(body, centres[0], body[centres[0]].reg, camera);
    p.centreY = StoredFrom(body, centres[1], body[centres[1]].reg, camera);
    if (p.centreX.empty() || p.centreY.empty()) return "the screen's centre, x or y, is not stored in the camera";
    return {};
}

// The camera's preparation, read in `body`: the function that loads its
// camera's focal and multiplies it by a global (the screen's width ratio),
// then loads its pitch, yaw and roll one after another, each multiplied by
// the same global (degrees to radians), stores the sines and cosines it takes
// of them into the camera, and converts the screen centre's two whole numbers
// to floats it stores there too.
std::optional<Prepared> ReadsPrepare(const std::vector<Insn>& body, const CameraLayout& layout) {
    int camera = -1;
    std::uintptr_t deg = 0;
    std::size_t at[3] = {};
    for (int k = 0; k < 3; ++k) {
        bool found = false;
        for (std::size_t i = 0; i + 1 < body.size() && !found; ++i) {
            const Insn& in = body[i];
            const Insn& scale = body[i + 1];
            if (!LoadsFloat(in) || in.disp != layout.angles + 4 * k || (scale.map != 1 || scale.opcode2 != 0x59) || scale.reg != in.reg || !scale.IsAbsolute()) continue;
            if (k == 0) {
                camera = in.base;
                deg = *Abs(scale);
            } else if (in.base != camera || *Abs(scale) != deg || i <= at[k - 1]) {
                continue;
            }
            at[k] = i;
            found = true;
        }
        if (!found) return std::nullopt;
    }
    Prepared p;
    std::set<std::int32_t> focals;
    for (std::size_t i = 0; i + 1 < at[0]; ++i)
        if (LoadsFloat(body[i]) && body[i].base == camera && (body[i + 1].map == 1 && body[i + 1].opcode2 == 0x59) && body[i + 1].reg == body[i].reg &&
            body[i + 1].IsAbsolute() && *Abs(body[i + 1]) != deg)
            focals.insert(static_cast<std::int32_t>(body[i].disp));
    if (focals.size() != 1) return std::nullopt;
    p.focal = *focals.begin();
    const auto reads = [&](std::int32_t field) {
        return std::any_of(body.begin(), body.end(),
                           [&](const Insn& in) { return in.opcode == 0x8B && in.HasMemory() && in.base == camera && in.index < 0 && in.disp == field; });
    };
    if (!reads(layout.centre) || !reads(layout.centre + 4)) p.why = "it does not read the screen's centre the setup stores";
    else p.why = PreparedFields(body, camera, at[0], at[2], p);
    if (!p.why.empty()) {
        p.turn.clear();
        p.roll.clear();
        p.centreX.clear();
        p.centreY.clear();
    }
    return p;
}

Prepared FindPrepare(const code::Code& c, const Setup& s) {
    if (static_cast<std::uint32_t>(s.layout.angles) + 12 > s.size)
        Fail("the player camera's angles at +" + Hex(static_cast<std::uint32_t>(s.layout.angles)) + " run past its " + Hex(s.size) +
             " bytes");
    std::vector<Prepared> found;
    for (const std::uintptr_t f : FunctionsNaming(c, static_cast<std::uint32_t>(s.layout.angles + 8)))
        if (const auto p = ReadsPrepare(c.Body(f, 400), s.layout)) found.push_back(*p);
    if (found.empty() || std::any_of(found.begin(), found.end(), [&](const Prepared& p) { return p.focal != found[0].focal; }))
        Fail(std::to_string(found.size()) + " functions read a camera's focal and then its pitch, yaw and roll, not the camera's "
             "preparation's one way");
    Prepared& p = found[0];
    const auto inCamera = [&](const std::set<std::int32_t>& fields) {
        return std::all_of(fields.begin(), fields.end(), [&](std::int32_t f) { return f >= 0 && static_cast<std::uint32_t>(f) + 4 <= s.size; });
    };
    bool inside = inCamera(p.roll) && inCamera(p.centreX) && inCamera(p.centreY);
    for (const std::set<std::int32_t>& turn : p.turn) inside = inside && inCamera(turn);
    if (std::any_of(found.begin(), found.end(), [&](const Prepared& o) { return !(o == p); }))
        p.why = std::to_string(found.size()) + " copies of the camera's preparation keep the sines, cosines and screen centre in different fields";
    else if (!p.why.empty())
        p.why = "the camera's preparation's sines, cosines and screen centre were not read: " + p.why;
    else if (!inside)
        p.why = "the camera's preparation keeps a sine, cosine or the screen centre outside the camera's " + Hex(s.size) + " bytes";
    if (found[0].focal < 0 || static_cast<std::uint32_t>(found[0].focal) + 4 > s.size || !SetupWrites(c, s.eyeZStore, s.camera + found[0].focal))
        Fail("the player camera's setup at " + Hex(s.eyeZStore) + " does not set the focal the camera's preparation reads, at +" +
             Hex(static_cast<std::uint32_t>(found[0].focal)));
    return found[0];
}

// The frame's render sets the player's camera active in one place, right
// after the branch that sets the master camera instead and marks the view as
// not the player's: a call of the setter with the master camera, a store of
// 1 to the other view flag and a jump past the next call, which pushes the
// player's camera and calls the setter.
// The function that holds it is the DANAE class's render (the exe's RTTI
// name).
void FindRender(const code::Code& c, Core& core) {
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> sites;  // (call, the other view flag)
    for (const std::uintptr_t site : c.CallsTo(core.activate)) {
        const std::optional<Insn> push = c.Previous(site);
        if (!push || push->opcode != 0x68 || static_cast<std::uint32_t>(push->imm) != core.camera) continue;
        const std::optional<Insn> jump = c.Previous(push->rva);
        if (!jump || !code::Jump(*jump)) continue;
        const std::optional<Insn> mark = c.Previous(jump->rva);
        if (!mark || mark->opcode != 0xC7 || !mark->IsAbsolute() || mark->imm != 1) continue;
        const std::optional<Insn> other = c.Previous(mark->rva);
        if (!other || !code::Call(*other) || other->target != core.activate) continue;
        sites.push_back({site, *Abs(*mark)});
    }
    if (sites.size() != 1)
        Fail(std::to_string(sites.size()) + " calls set the player's camera active right after a master camera, not the frame render's one");
    core.render = c.FunctionOf(sites[0].first);
    core.otherView = sites[0].second;
    for (const std::uintptr_t vtable : c.Vtables(".?AVDANAE@@")) {
        const auto entries = c.Entries(vtable);
        if (std::find(entries.begin(), entries.end(), core.render) != entries.end()) return;
    }
    Fail("the function at " + Hex(core.render) + " that sets the player's camera active is not a member of the DANAE class, as its render is");
}

// The "SETPLAYERCONTROLS" command's handler. Turning the controls off clears
// the combat mode in the player's interface flags (a 16-bit and with 0xFFBF)
// and sets the flag, which both branches first compare with 0.
// or word ptr [interface], imm: the immediate, or nothing.
std::optional<std::uint32_t> SetsFlag(const Insn& in, std::uintptr_t interface) {
    if ((in.opcode == 0x81 || in.opcode == 0x83) && in.reg == 1 && OperandSize16(in) && Abs(in) == interface && in.has_imm)
        return static_cast<std::uint32_t>(in.imm) & 0xFFFF;
    return std::nullopt;
}

// test byte ptr [interface], imm: the immediate, or nothing.
std::optional<std::uint32_t> TestsFlag(const Insn& in, std::uintptr_t interface) {
    if (in.opcode == 0xF6 && in.reg == 0 && Abs(in) == interface && in.has_imm) return static_cast<std::uint32_t>(in.imm_raw);
    return std::nullopt;
}

bool OneBit(std::uint32_t v) { return v && !(v & (v - 1)) && v <= 0xFFFF; }

// The player's interface flags that mean a panel is over the world
// (discover.h, Controls). Why not, or "".
std::string FindPanels(const code::Code& c, std::uintptr_t interface, std::uintptr_t bars, std::uint16_t& panels) {
    // The book's open and close sends "BOOK_OPEN" as it sets the book's flag.
    const auto bookOpen = c.Strings("BOOK_OPEN");
    if (bookOpen.size() != 1) return "\"BOOK_OPEN\" is in the image " + std::to_string(bookOpen.size()) + " times, not once";
    std::set<std::uintptr_t> bookFunctions;
    std::set<std::uint32_t> book;
    for (const std::uintptr_t f : FunctionsNaming(c, static_cast<std::uint32_t>(bookOpen[0])))
        for (const Insn& in : c.Body(f))
            if (const auto bit = SetsFlag(in, interface)) {
                book.insert(*bit);
                bookFunctions.insert(f);
            }
    if (book.size() != 1 || bookFunctions.size() != 1 || !OneBit(*book.begin()))
        return "the functions that send \"BOOK_OPEN\" set " + std::to_string(book.size()) + " of the player's interface flags, not the book's one";
    // The note's open closes an open note first (it tests its own flag in its
    // first instructions), closes the book through the book's function, and
    // sets its flag: the flag moved into EAX, then or'd into the interface flags.
    std::set<std::uint32_t> note;
    std::set<std::uintptr_t> callers;
    for (const std::uintptr_t call : c.CallsTo(*bookFunctions.begin()))
        if (const std::uintptr_t f = c.FunctionOf(call)) callers.insert(f);
    for (const std::uintptr_t f : callers) {
        const std::vector<Insn> body = c.Body(f);
        std::optional<std::uint32_t> tested;
        for (std::size_t i = 0; i < body.size() && i < 8 && !tested; ++i) tested = TestsFlag(body[i], interface);
        if (!tested) continue;
        for (std::size_t i = 1; i < body.size(); ++i)
            if (body[i].opcode == 0x09 && body[i].reg == code::kEax && OperandSize16(body[i]) && Abs(body[i]) == interface &&
                body[i - 1].opcode == 0xB8 &&
                static_cast<std::uint32_t>(body[i - 1].imm_raw) == *tested)
                note.insert(*tested);
    }
    if (note.size() != 1 || !OneBit(*note.begin()))
        return std::to_string(note.size()) + " callers of the book's open and close set the flag they first test, not the note's open alone";
    // "STEALNPC": the interface flags loaded, the flag moved into a register and the two tested.
    const auto steal = c.Strings("STEALNPC");
    if (steal.size() != 1) return "\"STEALNPC\" is in the image " + std::to_string(steal.size()) + " times, not once";
    std::set<std::uint32_t> stealing;
    for (const std::uintptr_t ref : c.Naming(static_cast<std::uint32_t>(steal[0]))) {
        const std::vector<Insn> after = Straight(ref, 40);
        for (std::size_t i = 2; i < after.size(); ++i) {
            const Insn& load = after[i - 2];
            const Insn& flag = after[i - 1];
            const Insn& test = after[i];
            const bool loads = (load.opcode == 0xA1 || load.opcode == 0x8B) && OperandSize16(load) && Abs(load) == interface;
            const int reg = static_cast<int>(flag.opcode) - 0xB8;
            if (loads && flag.opcode >= 0xB8 && flag.opcode <= 0xBF && test.opcode == 0x85 && test.mod == 3 && OperandSize16(test) &&
                ((test.reg == reg && test.rm == code::kEax) || (test.rm == reg && test.reg == code::kEax)))
                stealing.insert(static_cast<std::uint32_t>(flag.imm_raw));
        }
    }
    if (stealing.size() != 1 || !OneBit(*stealing.begin()))
        return "the \"STEALNPC\" command tests " + std::to_string(stealing.size()) + " of the player's interface flags, not the stealing window's one";
    // The bars' function closes each inventory that is open:
    //   and ax, ~flag; mov word ptr [interface], ax
    std::vector<std::uint32_t> cleared;
    const std::vector<Insn> barsBody = c.Body(bars, 200);
    for (std::size_t i = 0; i + 1 < barsBody.size(); ++i) {
        const Insn& in = barsBody[i];
        const Insn& store = barsBody[i + 1];
        const bool stored = store.opcode == 0xA3 && OperandSize16(store) && Abs(store) == interface;
        const auto mask = AndsEax(in);
        if (mask && OperandSize16(in) && OneBit(~*mask & 0xFFFF) && stored) cleared.push_back(~*mask & 0xFFFF);
    }
    if (cleared.size() != 2)
        return "the cinematic bars' function at " + Hex(bars) + " clears " + std::to_string(cleared.size()) + " flags, not the two inventories'";
    const std::uint32_t all = *book.begin() | *note.begin() | *stealing.begin() | cleared[1];
    if (std::popcount(all) != 4 || (all & cleared[0]))
        return "the book's, the note's, the stealing window's and the two inventories' flags are not five different flags";
    panels = static_cast<std::uint16_t>(all);
    return {};
}

Part<Controls> FindControls(const code::Code& c, std::uintptr_t playerAngles, const Part<Cinemascope>& cinemascope) {
    Part<Controls> out;
    if (!cinemascope.value) {
        out.why = "the cinematic bars' function, which closes the inventories, was not found: " + cinemascope.why;
        return out;
    }
    const auto names = c.Strings("SETPLAYERCONTROLS");
    if (names.size() != 1) {
        out.why = "\"SETPLAYERCONTROLS\" is in the image " + std::to_string(names.size()) + " times, not once";
        return out;
    }
    std::vector<Controls> found;
    for (const std::uintptr_t ref : c.Naming(static_cast<std::uint32_t>(names[0]))) {
        std::set<std::uintptr_t> compared;
        std::optional<std::uintptr_t> interface;
        int after = 0;
        for (const Insn& in : Straight(ref, 160)) {
            if (!interface) {
                const bool cmpZero = in.opcode == 0x83 && in.reg == 7 && in.IsAbsolute() && in.has_imm && in.imm == 0;
                const bool cmpReg = in.opcode == 0x39 && in.IsAbsolute();
                if (cmpZero || cmpReg) compared.insert(*Abs(in));
                if ((in.opcode == 0x81 || in.opcode == 0x83) && in.reg == 4 && in.IsAbsolute() && in.has_imm && (in.imm & 0xFFFF) == kCombatModeCleared) interface = Abs(in);
                continue;
            }
            if (++after > 8) break;
            const auto stored = StoreOfReg(in);
            const bool storedOne = in.opcode == 0xC7 && in.IsAbsolute() && in.imm == 1;
            if ((stored && compared.count(*stored)) || (storedOne && compared.count(*Abs(in)))) {
                found.push_back({stored ? *stored : *Abs(in), *interface});
                break;
            }
        }
    }
    if (found.size() != 1) {
        out.why = "the \"SETPLAYERCONTROLS\" command's handler does not clear the combat mode and set one flag it compares, as this backend knows it";
        return out;
    }
    // The interface flags sit in the player's record, a little after his angles.
    if (found[0].interface < playerAngles || found[0].interface > playerAngles + 0x400) {
        out.why = "the field \"SETPLAYERCONTROLS\" clears the combat mode in, at " + Hex(found[0].interface) + ", is not in the player's record";
        return out;
    }
    out.why = FindPanels(c, found[0].interface, cinemascope.value->bars, found[0].panels);
    if (out.why.empty()) out.value = found[0];
    return out;
}

// The "CINEMASCOPE" command's handler calls the function that puts the bars
// up, whose first store sets the flag to 1.
Part<Cinemascope> FindCinemascope(const code::Code& c) {
    Part<Cinemascope> out;
    const auto names = c.Strings("CINEMASCOPE");
    if (names.size() != 1) {
        out.why = "\"CINEMASCOPE\" is in the image " + std::to_string(names.size()) + " times, not once";
        return out;
    }
    std::set<std::uintptr_t> flags, bars;
    for (const std::uintptr_t ref : c.Naming(static_cast<std::uint32_t>(names[0]))) {
        for (const Insn& in : Straight(ref, 80)) {
            if (!code::Call(in) || !Text(c, in.target)) continue;
            std::optional<std::uintptr_t> flag;
            for (const Insn& f : Straight(in.target, 6))
                if (f.opcode == 0xC7 && f.IsAbsolute() && f.has_imm && f.imm == 1 && Data(c, *Abs(f))) {
                    flag = Abs(f);
                    break;
                }
            if (flag) {
                flags.insert(*flag);
                bars.insert(in.target);
                break;
            }
        }
    }
    if (flags.size() != 1 || bars.size() != 1) {
        out.why = "the \"CINEMASCOPE\" command's handler calls no function that sets one flag to 1 first, as the one putting the bars up does";
        return out;
    }
    out.value = Cinemascope{*flags.begin(), *bars.begin()};
    return out;
}

// The crosshair's texture is the global the result of loading
// "graph\interface\cursors\cruz.bmp" is stored in. Its one reader draws it (or
// the round target in its place, from the same register) with the engine's
// bitmap draw: the first call after the texture is pushed.
Part<Crosshair> FindCrosshair(const code::Code& c) {
    Part<Crosshair> out;
    const auto names = c.Strings("graph\\interface\\cursors\\cruz.bmp");
    if (names.size() != 1) {
        out.why = "the crosshair's file name is in the image " + std::to_string(names.size()) + " times, not once";
        return out;
    }
    // The load's result is stored after the next call's arguments are pushed,
    // which leave EAX alone.
    std::set<std::uintptr_t> textures;
    for (const std::uintptr_t ref : c.Naming(static_cast<std::uint32_t>(names[0]))) {
        bool called = false;
        for (const Insn& in : Straight(ref, 8)) {
            if (!called) {
                called = code::Call(in);
                continue;
            }
            const auto at = StoreOfReg(in);
            if (at && (in.opcode == 0xA3 || in.reg == code::kEax) && Data(c, *at)) {
                textures.insert(*at);
                break;
            }
            const bool push = (in.opcode >= 0x50 && in.opcode <= 0x57) || in.opcode == 0x68 || in.opcode == 0x6A || (in.opcode == 0xFF && in.reg == 6);
            if (!push) break;
        }
    }
    if (textures.size() != 1) {
        out.why = std::to_string(textures.size()) + " globals keep the crosshair's texture once it is loaded, not one";
        return out;
    }
    const std::uintptr_t texture = *textures.begin();
    std::vector<Crosshair> found;
    for (const std::uintptr_t site : c.Naming(static_cast<std::uint32_t>(texture))) {
        const Insn load = code::Decode(site).value();
        const int reg = LoadedReg(load);
        if (reg < 0) continue;
        bool pushed = false;
        for (const Insn& in : Straight(code::Next(load), 60)) {
            if (code::Ret(in)) break;
            if (in.opcode == 0x50u + static_cast<unsigned>(reg)) pushed = true;
            else if (pushed && code::Call(in) && Text(c, in.target)) {
                found.push_back({in.target, code::Next(in)});
                break;
            }
        }
    }
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " readers of the crosshair's texture go on to draw it, not one";
        return out;
    }
    out.value = found[0];
    return out;
}

// In mouse look the game puts the mouse at the screen's centre (two 16-bit
// stores, to the mouse global and 2 past it) and asks the object pick what is
// there, pushing 1 and the mouse global's address before the call.
Part<Pick> FindPick(const code::Code& c) {
    Part<Pick> out;
    std::vector<Pick> found;
    c.Sweep(14, [&](std::span<const Insn> w) {
        const Insn& call = w.back();
        if (!code::Call(call) || !Text(c, call.target)) return;
        std::optional<std::uintptr_t> pushed;
        bool one = false;
        std::set<std::uintptr_t> stored;
        for (std::size_t i = 0; i + 1 < w.size(); ++i) {
            const Insn& in = w[i];
            if (code::Call(in)) {
                pushed.reset();
                one = false;
                stored.clear();
                continue;
            }
            if (in.opcode == 0x68 && Data(c, static_cast<std::uint32_t>(in.imm))) pushed = static_cast<std::uint32_t>(in.imm);
            if (in.opcode == 0x6A && in.imm == 1) one = true;
            if (const auto at = StoreOfReg(in); at && OperandSize16(in)) stored.insert(*at);
        }
        if (pushed && one && stored.count(*pushed) && stored.count(*pushed + 2)) found.push_back({call.target, code::Next(call), *pushed});
    });
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " calls ask what is under a mouse just put at the screen's centre, not the mouse look pick's one";
        return out;
    }
    out.value = found[0];
    return out;
}

// test byte ptr [reg+disp], imm, the base not esp or ebp.
bool TestsByte(const Insn& in) {
    return in.opcode == 0xF6 && in.reg == 0 && in.HasMemory() && in.base >= 0 && in.base != code::kEsp && in.base != code::kEbp && in.index < 0 &&
           in.has_imm;
}

// The flags of a polygon's type the player's sphere collision passes, in the
// functions that read the level's global `background`:
// the type loaded, tested for the passable flags, and later tested for the quad flag,
// where passable holds `seeThrough` and more. Why not, or "".
std::string PassableFlags(const code::Code& c, std::uintptr_t background, Polygons& p) {
    std::set<std::uint32_t> passable;
    for (const std::uintptr_t f : FunctionsNaming(c, static_cast<std::uint32_t>(background))) {
        const std::vector<Insn> body = c.Body(f);
        for (std::size_t i = 0; i + 1 < body.size(); ++i) {
            const Insn& load = body[i];
            const Insn& test = body[i + 1];
            if (load.opcode != 0x8B || !load.HasMemory() || load.base < 0 || load.index >= 0 || load.disp != p.type) continue;
            const auto flags = static_cast<std::uint32_t>(test.imm_raw);
            if (test.opcode != 0xF7 || test.reg != 0 || test.mod != 3 || test.rm != load.reg || !(flags & p.seeThrough) || flags == p.seeThrough)
                continue;
            const bool quad = std::any_of(body.begin() + i + 2, body.begin() + std::min(body.size(), i + 12), [&](const Insn& in) {
                return in.opcode == 0xF6 && in.reg == 0 && in.mod == 3 && in.rm == load.reg && in.imm_raw == p.quad;
            });
            if (quad) passable.insert(flags);
        }
    }
    if (passable.size() != 1)
        return std::to_string(passable.size()) + " sets of flags are passed where the level's readers test a polygon's type and then its "
               "quad flag, not the player's sphere collision's one";
    p.passable = *passable.begin();
    return {};
}

// The grid the line walk reads, in its `body`: the global it loads the
// level from, and the level's grid (discover.h, Grid) and the stride and
// type of its polygons, with the see-through flag the walk passes. Why not,
// or "".
std::string ReadsGrid(const code::Code& c, const std::vector<Insn>& body, std::uintptr_t& background, Grid& g, Polygons& p) {
    // A field of the level: [r + field], r last loaded from a global in .data.
    std::set<std::uintptr_t> levels;
    const auto levelField = [&](std::size_t i, int reg) -> std::optional<std::int32_t> {
        const int d = LastDef(body, i, reg);
        if (d < 0) return std::nullopt;
        const Insn& load = body[d];
        if (load.opcode != 0x8B || !load.HasMemory() || load.base < 0 || load.index >= 0) return std::nullopt;
        const auto global = GlobalIn(body, static_cast<std::size_t>(d), load.base);
        if (!global || !Data(c, *global)) return std::nullopt;
        levels.insert(*global);
        return static_cast<std::int32_t>(load.disp);
    };
    // The short of the level that `reg` holds at body[i] (less one, maybe).
    const auto sizeIn = [&](std::size_t i, int reg) -> std::optional<std::int32_t> {
        int d = LastDef(body, i, reg);
        if (d >= 0 && body[d].opcode == 0x48u + static_cast<unsigned>(reg)) d = LastDef(body, static_cast<std::size_t>(d), reg);
        if (d < 0 || (body[d].map != 1 || body[d].opcode2 != 0xBF) || !body[d].HasMemory() || body[d].base < 0 || body[d].index >= 0) return std::nullopt;
        const auto global = GlobalIn(body, static_cast<std::size_t>(d), body[d].base);
        if (!global || !Data(c, *global)) return std::nullopt;
        levels.insert(*global);
        return static_cast<std::int32_t>(body[d].disp);
    };
    // The float of the level a whole cell held in `reg` at body[i] was cut from:
    //   movss x, [level+scale]; mulss x, ...; cvttss2si reg, x
    const auto scaleIn = [&](std::size_t i, int reg) -> std::optional<std::int32_t> {
        const int d = LastDef(body, i, reg);
        if (d < 0 || (body[d].map != 1 || body[d].opcode2 != 0x2C) || body[d].mod != 3) return std::nullopt;
        const int x = body[d].rm;
        for (std::size_t m = static_cast<std::size_t>(d); m-- > 0;) {
            const Insn& in = body[m];
            if (!SseWrites(in, x)) continue;
            if (in.map == 1 && in.opcode2 == 0x59) continue;
            if (!LoadsFloat(in)) return std::nullopt;
            const auto global = GlobalIn(body, m, in.base);
            if (!global || !Data(c, *global)) return std::nullopt;
            levels.insert(*global);
            return static_cast<std::int32_t>(in.disp);
        }
        return std::nullopt;
    };
    // A cell's whole number held under the grid's size along its axis:
    // cmp cell, size - 1, pairing each scale with its size.
    std::set<std::pair<std::int32_t, std::int32_t>> axes;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        if ((in.opcode != 0x3B && in.opcode != 0x39) || in.mod != 3) continue;
        for (const auto [a, b] : {std::pair{in.reg, in.rm}, std::pair{in.rm, in.reg}}) {
            const auto scale = scaleIn(i, a);
            const auto size = sizeIn(i, b);
            if (scale && size) axes.insert({*scale, *size});
        }
    }
    // A cell read: a lea of a + a*k, then a read of [cells + c*s + field],
    // where a is z * width + x (the level's 16-bit width, multiplied by z and
    // x added) and cells was loaded from the level.
    std::set<std::int32_t> widths, cells, sizes, counts, lists, strides;
    std::set<std::pair<std::int32_t, std::uint32_t>> seeThrough;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& lea = body[i];
        if (lea.opcode != 0x8D || !lea.HasMemory() || lea.base < 0 || lea.base != lea.index || lea.disp != 0) continue;
        int d = LastDef(body, i, lea.base);
        if (d >= 0 && body[d].opcode == 0x03 && body[d].mod == 3 && body[d].reg == lea.base) d = LastDef(body, static_cast<std::size_t>(d), lea.base);
        if (d >= 0 && (body[d].map == 1 && body[d].opcode2 == 0xAF) && body[d].reg == lea.base)
            if (const auto w = sizeIn(static_cast<std::size_t>(d), lea.base)) widths.insert(*w);
        for (std::size_t j = i + 1; j < body.size() && j < i + 8; ++j) {
            const Insn& in = body[j];
            if (WritesReg(in, lea.reg) && !(in.HasMemory() && in.index == lea.reg)) break;
            if (!in.HasMemory() || in.index != lea.reg || in.base < 0) continue;
            const auto field = levelField(j, in.base);
            if (!field) continue;
            cells.insert(*field);
            sizes.insert((lea.scale + 1) * in.scale);
            if (OperandSize16(in) && (in.opcode == 0x39 || in.opcode == 0x3B || in.opcode == 0x83 || in.opcode == 0x81))
                counts.insert(static_cast<std::int32_t>(in.disp));
            // The cell's polygons loaded, the polygon's offset added and its type byte tested for the see-through flag.
            if (in.opcode == 0x8B && j + 2 < body.size() && body[j + 1].opcode == 0x03 && body[j + 1].mod == 3 && body[j + 1].reg == in.reg &&
                TestsByte(body[j + 2]) && body[j + 2].base == in.reg) {
                lists.insert(static_cast<std::int32_t>(in.disp));
                seeThrough.insert({static_cast<std::int32_t>(body[j + 2].disp), static_cast<std::uint32_t>(body[j + 2].imm_raw)});
                // add offset, stride, before the loop goes back for the next.
                const int offset = body[j + 1].rm;
                for (std::size_t k = j + 3; k < body.size(); ++k) {
                    const Insn& step = body[k];
                    if ((code::Jump(step) || code::ConditionalJump(step)) && step.target <= in.rva) break;
                    if ((step.opcode == 0x81 || step.opcode == 0x83) && step.mod == 3 && step.reg == 0 && step.rm == offset && step.has_imm)
                        strides.insert(step.opcode == 0x81 && step.opsize16 ? static_cast<std::uint16_t>(step.imm) : static_cast<std::int32_t>(step.imm));
                }
            }
        }
    }
    if (levels.size() != 1) return "the line walk reads its grid through " + std::to_string(levels.size()) + " globals, not one level";
    if (axes.size() != 2 || widths.size() != 1 || cells.size() != 1 || sizes.size() != 1 || counts.size() != 1 || lists.size() != 1 ||
        strides.size() != 1 || seeThrough.size() != 1)
        return "the line walk reads " + std::to_string(axes.size()) + " axes, " + std::to_string(widths.size()) + " row lengths, " +
               std::to_string(cells.size()) + " cell lists " + std::to_string(sizes.size()) + " cell sizes, " + std::to_string(counts.size()) +
               " polygon counts, " + std::to_string(lists.size()) + " polygon lists, " + std::to_string(strides.size()) +
               " polygon strides and " + std::to_string(seeThrough.size()) + " see-through flags, not one grid";
    const auto xAxis = std::find_if(axes.begin(), axes.end(), [&](const auto& a) { return a.second == *widths.begin(); });
    if (xAxis == axes.end() || axes.begin()->first == std::next(axes.begin())->first || axes.begin()->second == std::next(axes.begin())->second)
        return "the grid's row length the line walk multiplies by is not the size it holds one of its cells under";
    const auto zAxis = xAxis == axes.begin() ? std::next(axes.begin()) : axes.begin();
    background = *levels.begin();
    g.width = xAxis->second;
    g.xScale = xAxis->first;
    g.depth = zAxis->second;
    g.zScale = zAxis->first;
    g.cells = *cells.begin();
    g.cellSize = *sizes.begin();
    g.cellPolyCount = *counts.begin();
    g.cellPolys = *lists.begin();
    if (g.cellPolyCount < 0 || g.cellPolyCount + 2 > g.cellSize || g.cellPolys < 0 || g.cellPolys + 4 > g.cellSize)
        return "a cell's polygon count at +" + Hex(static_cast<std::uint32_t>(g.cellPolyCount)) + " or its list at +" +
               Hex(static_cast<std::uint32_t>(g.cellPolys)) + " is not inside a cell of " + Hex(static_cast<std::uint32_t>(g.cellSize));
    p.size = *strides.begin();
    p.type = seeThrough.begin()->first;
    p.seeThrough = seeThrough.begin()->second;
    return {};
}

// The level the line walk reads (discover.h, Level).
Part<Level> FindLevel(const code::Code& c) {
    Part<Level> out;
    std::set<std::uintptr_t> functions;
    const code::Range& r = c.image().rdata;
    for (std::uintptr_t at = r.begin; at + 4 <= r.end; at += 4) {
        if (code::U32(at) != kRayStepLimit) continue;
        functions.merge(FunctionsNaming(c, static_cast<std::uint32_t>(at)));
    }
    if (functions.size() != 1) {
        out.why = std::to_string(functions.size()) + " functions read the float 20000 / 1.5, not the line walk alone";
        return out;
    }
    const std::uintptr_t walk = *functions.begin();
    const std::vector<Insn> body = c.Body(walk);
    Level level;
    level.walk = walk;
    out.why = ReadsGrid(c, body, level.background, level.grid, level.polygons);
    if (!out.why.empty()) {
        out.why += " (the line walk at " + Hex(walk) + ")";
        return out;
    }
    Polygons& polygons = level.polygons;
    // The polygon test it calls copies the polygon whole (a rep movsd of
    // size / 4 dwords) and hands the copy to a function that takes the camera's
    // position off each corner, and reads the fourth only for a quad, after a
    // byte test of the polygon's type for the quad flag.
    std::set<std::tuple<std::int32_t, std::int32_t, int>> corners;
    std::set<std::uint32_t> quads;
    for (const Insn& call : body) {
        if (!code::Call(call) || !Text(c, call.target)) continue;
        const std::vector<Insn> test = c.Body(call.target, 400);
        const bool copies = std::any_of(test.begin(), test.end(), [&](const Insn& in) {
            return in.opcode == 0xB9 && static_cast<std::int32_t>(in.imm_raw) * 4 == polygons.size;
        });
        if (!copies) continue;
        for (const Insn& inner : test) {
            if (!code::Call(inner) || !Text(c, inner.target)) continue;
            const std::vector<Insn> project = c.Body(inner.target, 400);
            const auto copy = CopiesCorners(project);
            // Every polygon has its first three corners; only a quad's fourth is copied apart from them.
            if (!copy || copy->count != 3) continue;
            corners.insert({copy->corners, copy->step, copy->count});
            for (const Insn& in : project)
                if (TestsByte(in) && in.disp == polygons.type && OneBit(static_cast<std::uint32_t>(in.imm_raw))) quads.insert(static_cast<std::uint32_t>(in.imm_raw));
        }
    }
    if (corners.size() != 1) {
        out.why = "the polygon test the line walk (" + Hex(walk) + ") calls reads a polygon's four corners " + std::to_string(corners.size()) +
                  " ways, not one";
        return out;
    }
    polygons.corners = std::get<0>(*corners.begin());
    polygons.cornerSize = std::get<1>(*corners.begin());
    if (polygons.type < 0 || polygons.type + 4 > polygons.corners || polygons.corners + 4 * polygons.cornerSize > polygons.size) {
        out.why = "the line walk (" + Hex(walk) + ") reads a polygon's type at +" + Hex(static_cast<std::uint32_t>(polygons.type)) +
                  " and its corners at +" + Hex(static_cast<std::uint32_t>(polygons.corners)) + ", not inside a polygon of " +
                  Hex(static_cast<std::uint32_t>(polygons.size)) + " bytes";
        return out;
    }
    if (quads.size() != 1 || *quads.begin() == polygons.seeThrough) {
        out.why = "the polygon test the line walk (" + Hex(walk) + ") calls tests " + std::to_string(quads.size()) +
                  " flags of a polygon's type before its corners, not the quad flag alone";
        return out;
    }
    polygons.quad = *quads.begin();
    out.why = PassableFlags(c, level.background, polygons);
    if (!out.why.empty()) return out;
    out.value = level;
    return out;
}

// A set of fields that are x, y and z floats one after another: the first.
std::optional<std::int32_t> Vector3(const std::set<std::int32_t>& fields) {
    if (fields.size() != 3 || *std::next(fields.begin()) != *fields.begin() + 4 || *fields.rbegin() != *fields.begin() + 8) return std::nullopt;
    return *fields.begin();
}

std::nullopt_t Unread(std::string& why, const std::string& what) {
    why = what;
    return std::nullopt;
}

// How the sphere collision, `body`, walks the objects' list (discover.h,
// ObjectLayout), and the list: a global whose next one, the length, the walk
// compares with. Nothing when its code is not that shape, and `why` when it
// walks a list but not so.
std::optional<Objects> ReadsObjects(const code::Code& c, const std::vector<Insn>& body, std::string& why) {
    std::set<std::uintptr_t> lengths;
    for (const Insn& in : body)
        if ((in.opcode == 0x39 || in.opcode == 0x3B) && in.IsAbsolute()) lengths.insert(*Abs(in));
    if (lengths.empty()) return std::nullopt;
    // The list a register holds at body[i]: the global it was last loaded from.
    const auto listIn = [&](std::size_t i, int reg) -> std::optional<std::uintptr_t> {
        const auto g = GlobalIn(body, i, reg);
        if (!g || !Data(c, *g) || !lengths.count(*g + 4)) return std::nullopt;
        return g;
    };
    // An entry's field: [list + i + field] or [i + list + field].
    const auto entry = [&](std::size_t i) -> std::optional<std::uintptr_t> {
        const Insn& in = body[i];
        if (!in.HasMemory() || in.base < 0 || in.index < 0 || in.scale != 1) return std::nullopt;
        if (const auto g = listIn(i, in.base)) return g;
        return listIn(i, in.index);
    };
    std::set<std::uintptr_t> lists;
    std::set<std::int32_t> shown, objects, entrySizes;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        const auto list = entry(i);
        if (!list) continue;
        lists.insert(*list);
        if (in.opcode == 0x83 && in.reg == 7 && in.imm == 1) shown.insert(static_cast<std::int32_t>(in.disp));
        if (in.opcode == 0x8B && i + 1 < body.size() && body[i + 1].opcode == 0x85 && body[i + 1].mod == 3 && body[i + 1].reg == in.reg &&
            body[i + 1].rm == in.reg)
            objects.insert(static_cast<std::int32_t>(in.disp));
    }
    if (lists.size() != 1 || shown.size() != 1 || objects.size() != 1) {
        if (lists.size() == 1) why = "it reads " + std::to_string(shown.size()) + " shown flags and " + std::to_string(objects.size()) + " objects of a list's entries";
        return std::nullopt;
    }
    const std::uintptr_t list = *lists.begin();
    ObjectLayout o;
    o.entryShown = *shown.begin();
    o.entryObject = *objects.begin();
    // The step to the next entry: add i, size, just before the compare with the length.
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        if ((in.opcode != 0x83 && in.opcode != 0x81) || in.mod != 3 || in.reg != 0 || in.rm == code::kEsp || !in.has_imm) continue;
        for (std::size_t k = i + 1; k < body.size() && k < i + 5; ++k)
            if (Abs(body[k]) == list + 4)
                entrySizes.insert(in.opcode == 0x81 && in.opsize16 ? static_cast<std::uint16_t>(in.imm) : static_cast<std::int32_t>(in.imm));
    }
    if (entrySizes.size() != 1) return Unread(why, "no one step to the next entry before the compare with the length");
    o.entrySize = *entrySizes.begin();
    // The register an entry's object is in at body[i]: mov r, [entry + object].
    const auto objectIn = [&](std::size_t i, int reg) {
        const int d = LastDef(body, i, reg);
        return d >= 0 && body[d].opcode == 0x8B && body[d].reg == reg && entry(static_cast<std::size_t>(d)) && body[d].disp == o.entryObject;
    };
    // The field of an object a register was last loaded from at body[i].
    const auto objectField = [&](std::size_t i, int reg) -> std::optional<std::int32_t> {
        const int d = LastDef(body, i, reg);
        int base = -1;
        if (d < 0 || body[d].reg != reg) return std::nullopt;
        const auto field = FieldLoad(body[d], base);
        if (!field || !objectIn(static_cast<std::size_t>(d), base)) return std::nullopt;
        return field;
    };
    std::set<std::int32_t> meshes, vertices, vertexSizes, worlds, faceLists, corners, faceCounts, faceSizes, lows, highs;
    // The field of a mesh a register was last loaded from at body[i], for a
    // mesh kept in the object's field `mesh`.
    const auto meshField = [&](std::size_t i, int reg, std::int32_t mesh) -> std::optional<std::int32_t> {
        const int d = LastDef(body, i, reg);
        int base = -1;
        if (d < 0 || body[d].reg != reg) return std::nullopt;
        const auto field = FieldLoad(body[d], base);
        if (!field || objectField(static_cast<std::size_t>(d), base) != mesh) return std::nullopt;
        return field;
    };
    // A vertex: shl c, k; add c, id; ... [vertices + c*4 + world], vertices
    // loaded from a mesh, the mesh from an object.
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        if (!in.HasMemory() || in.base < 0 || in.index < 0 || in.scale != 4) continue;
        std::optional<std::uint32_t> shift;
        bool added = false;
        for (std::size_t k = i; k-- > 0 && k + 10 > i;) {
            const Insn& b = body[k];
            if (b.opcode == 0x03 && b.reg == in.index) added = true;
            if (b.opcode == 0xC1 && b.reg == 4 && b.mod == 3 && b.rm == in.index) {
                shift = static_cast<std::uint32_t>(b.imm_raw);
                break;
            }
        }
        if (!shift || !added || *shift > 8) continue;
        const int d = LastDef(body, i, in.base);
        int mesh = -1;
        if (d < 0 || body[d].reg != in.base) continue;
        const auto listField = FieldLoad(body[d], mesh);
        if (!listField) continue;
        const auto field = objectField(static_cast<std::size_t>(d), mesh);
        if (!field) continue;
        meshes.insert(*field);
        vertices.insert(*listField);
        vertexSizes.insert(static_cast<std::int32_t>(((1u << *shift) + 1) * 4));
        worlds.insert(static_cast<std::int32_t>(in.disp));
    }
    if (meshes.size() != 1 || vertices.size() != 1 || vertexSizes.size() != 1)
        return Unread(why, "its vertex reads go through " + std::to_string(meshes.size()) + " meshes, " +
                               std::to_string(vertices.size()) + " vertex lists and " + std::to_string(vertexSizes.size()) +
                               " vertex sizes");
    o.mesh = *meshes.begin();
    o.vertices = *vertices.begin();
    o.vertexSize = *vertexSizes.begin();
    const auto world = Vector3(worlds);
    if (!world) return Unread(why, "its vertex reads are not of three floats one after another");
    o.vertexWorld = *world;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        // A face's corner: movzx r, word ptr [faces + f + corner], faces loaded from the mesh.
        if ((in.map == 1 && in.opcode2 == 0xB7) && in.HasMemory()) {
            for (const int reg : {in.base, in.index}) {
                if (reg < 0) continue;
                if (const auto faces = meshField(i, reg, o.mesh); faces && *faces != o.vertices) {
                    faceLists.insert(*faces);
                    corners.insert(static_cast<std::int32_t>(in.disp));
                }
            }
        }
        // The face count: cmp [mesh+count], r (either way round), just after the step to the next face.
        if ((in.opcode == 0x39 || in.opcode == 0x3B) && in.HasMemory() && in.base >= 0 && in.index < 0 && objectField(i, in.base) == o.mesh) {
            const std::int32_t count = static_cast<std::int32_t>(in.disp);
            for (std::size_t k = i; k-- > 0 && k + 5 > i;) {
                const Insn& b = body[k];
                if ((b.opcode == 0x83 || b.opcode == 0x81) && b.mod == 3 && b.reg == 0 && b.rm != code::kEsp && b.has_imm) {
                    faceCounts.insert(count);
                    faceSizes.insert(b.opcode == 0x81 && b.opsize16 ? static_cast<std::uint16_t>(b.imm) : static_cast<std::int32_t>(b.imm));
                }
            }
        }
        // The bounds: movss x, [object+bound]; subss x, radius (the low) or
        // addss x, radius (the high), the next use of x, a load or two later.
        if (LoadsFloat(in) && objectIn(i, in.base)) {
            for (std::size_t k = i + 1; k < body.size() && k < i + 4; ++k) {
                const Insn& next = body[k];
                if (next.reg != in.reg && !(next.mod == 3 && next.rm == in.reg)) continue;
                if (next.mod == 3 && next.reg == in.reg && (next.map == 1 && next.opcode2 == 0x5C)) lows.insert(static_cast<std::int32_t>(in.disp));
                if (next.mod == 3 && next.reg == in.reg && (next.map == 1 && next.opcode2 == 0x58)) highs.insert(static_cast<std::int32_t>(in.disp));
                break;
            }
        }
    }
    if (faceLists.size() != 1 || faceCounts.size() != 1 || faceSizes.size() != 1)
        return Unread(why, "its face reads go through " + std::to_string(faceLists.size()) + " face lists, " +
                               std::to_string(faceCounts.size()) + " face counts and " + std::to_string(faceSizes.size()) +
                               " face steps");
    o.faces = *faceLists.begin();
    o.faceCount = *faceCounts.begin();
    o.faceSize = *faceSizes.begin();
    const auto low = Vector3(lows), high = Vector3(highs);
    if (!low || !high)
        return Unread(why, "its bounds take a radius off " + std::to_string(lows.size()) + " fields and add one to " +
                               std::to_string(highs.size()) + ", not three floats one after another each");
    if (corners.size() != 3 || *std::next(corners.begin()) != *corners.begin() + 2 || *corners.rbegin() != *corners.begin() + 4)
        return Unread(why, "a face's corners are read from " + std::to_string(corners.size()) +
                               " fields, not three words one after another");
    o.boundsMin = *low;
    o.boundsMax = *high;
    o.faceCorners = *corners.begin();
    // The rest of the walk's reads and tests.
    std::set<int> objectRegs;
    for (std::size_t i = 0; i < body.size(); ++i)
        if (body[i].opcode == 0x8B && entry(i) && body[i].disp == o.entryObject) objectRegs.insert(body[i].reg);
    if (objectRegs.size() != 1) return Unread(why, "it loads an entry's object into " + std::to_string(objectRegs.size()) + " registers");
    const int object = *objectRegs.begin();
    std::set<std::int32_t> numbers, flags;
    std::set<std::uint32_t> character, noCollisions, fixed;
    std::set<std::pair<std::int32_t, std::uint32_t>> faces;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        // cmp [list + i + number], r or 0.
        const bool compares = in.opcode == 0x39 || in.opcode == 0x3B || (in.opcode == 0x83 && in.reg == 7 && in.imm == 0);
        if (compares && entry(i) && in.disp != o.entryObject && in.disp != o.entryShown) numbers.insert(static_cast<std::int32_t>(in.disp));
        // The face's type tested for the hidden flag and branched on, then its first corner read.
        if (in.opcode == 0xF7 && in.reg == 0 && in.HasMemory() && in.base >= 0 && in.index < 0 && i + 2 < body.size() && code::ConditionalJump(body[i + 1])) {
            const Insn& corner = body[i + 2];
            if ((corner.map == 1 && corner.opcode2 == 0xB7) && corner.HasMemory() && corner.base == in.base && corner.index < 0)
                faces.insert({static_cast<std::int32_t>(in.disp - (corner.disp - o.faceCorners)),
                              static_cast<std::uint32_t>(in.imm_raw)});
        }
        if (in.opcode != 0x8B || !in.HasMemory() || in.base != object || in.index >= 0 || i + 4 >= body.size()) continue;
        const Insn& copy = body[i + 1];
        if (copy.opcode != 0x8B || copy.mod != 3 || copy.reg != code::kEax || copy.rm != in.reg) continue;
        const Insn& a = body[i + 2];
        const Insn& b = body[i + 3];
        const Insn& d = body[i + 4];
        // The character flag masked in EAX and branched on, then the no-collision flag tested.
        const auto npc = AndsEax(a);
        if (npc && !OperandSize16(a) && code::ConditionalJump(b) && d.opcode == 0xF7 && d.reg == 0 && d.mod == 3 && d.rm == in.reg) {
            flags.insert(static_cast<std::int32_t>(in.disp));
            character.insert(*npc);
            noCollisions.insert(static_cast<std::uint32_t>(d.imm_raw));
        }
        // Masked by the walk's flags argument, then the fixed flag tested in AL.
        if (a.opcode == 0x23 && a.reg == code::kEax && a.HasMemory() && a.base == code::kEbp && b.opcode == 0xA8) {
            flags.insert(static_cast<std::int32_t>(in.disp));
            fixed.insert(static_cast<std::uint32_t>(b.imm_raw));
        }
    }
    if (numbers.size() != 1 || flags.size() != 1 || character.size() != 1 || noCollisions.size() != 1 || fixed.size() != 1 || faces.size() != 1)
        return Unread(why, "it reads " + std::to_string(numbers.size()) + " entry numbers, " + std::to_string(flags.size()) +
                               " object flags, " + std::to_string(character.size()) + " character flags, " +
                               std::to_string(noCollisions.size()) + " no-collision flags, " + std::to_string(fixed.size()) +
                               " fixed flags and " + std::to_string(faces.size()) + " face types");
    o.number = *numbers.begin();
    o.flags = *flags.begin();
    o.character = *character.begin();
    o.noCollisions = *noCollisions.begin();
    o.fixed = *fixed.begin();
    o.faceType = faces.begin()->first;
    o.hidden = faces.begin()->second;
    const bool bits = OneBit(o.character) && OneBit(o.noCollisions) && OneBit(o.fixed) && OneBit(o.hidden) &&
                      std::popcount(o.character | o.noCollisions | o.fixed) == 3;
    const auto inside = [](std::int32_t field, std::int32_t bytes, std::int32_t size) { return field >= 0 && field + bytes <= size; };
    if (!bits || !inside(o.number, 4, o.entrySize) || !inside(o.entryObject, 4, o.entrySize) || !inside(o.entryShown, 4, o.entrySize) ||
        !inside(o.faceType, 4, o.faceCorners) || !inside(o.faceCorners, 6, o.faceSize) || !inside(o.vertexWorld, 12, o.vertexSize))
        return Unread(why, "its flags are not single bits, or a field is outside its record");
    return Objects{list, list + 4, o};
}

// The objects' list and how it is read, from the one reader of the level's
// global that walks it as the sphere collision does.
Part<Objects> FindObjects(const code::Code& c, const Part<Level>& level) {
    Part<Objects> out;
    if (!level.value) {
        out.why = "the level, whose readers the objects' walk is found among, was not found: " + level.why;
        return out;
    }
    std::vector<std::pair<std::uintptr_t, Objects>> found;
    std::string unread;
    for (const std::uintptr_t f : FunctionsNaming(c, static_cast<std::uint32_t>(level.value->background))) {
        std::string why;
        if (const auto o = ReadsObjects(c, c.Body(f), why)) found.push_back({f, *o});
        else if (!why.empty()) unread += "; " + Hex(f) + ": " + why;
    }
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " of the level's readers walk a list of objects through their entries, bounds, meshes, faces "
                  "and vertices, not the sphere collision alone" + unread;
        return out;
    }
    out.value = found[0].second;
    return out;
}

// The projection matrix (a D3DMATRIX): its _22 is 0x14 after its _11.
constexpr std::uintptr_t kMatrix22 = 0x14;
// IDirect3DDevice7's SetTransform and GetTransform, by their offsets in its
// table, and D3DTRANSFORMSTATE_VIEW and _PROJECTION.
constexpr std::int32_t kSetTransform = 0x2C, kGetTransform = 0x30;
constexpr std::uint32_t kViewState = 2, kProjectionState = 3;
constexpr std::uint32_t kOne = 0x3F800000;  // 1.0f

// For each instruction of a function, the registers (a bit each) that hold
// the active camera as it runs, followed straight down the code: a register
// holds it from a load of the global until something else is moved or loaded
// into it, or a call leaves it changed.
std::vector<unsigned> CameraRegs(const std::vector<Insn>& body, std::uintptr_t active) {
    std::vector<unsigned> out(body.size());
    unsigned held = 0;
    for (std::size_t i = 0; i < body.size(); ++i) {
        out[i] = held;
        const Insn& in = body[i];
        if (code::Call(in) || code::IndirectCall(in)) held &= ~((1u << code::kEax) | (1u << code::kEcx) | (1u << code::kEdx));
        else if (const int r = LoadedReg(in); r >= 0) held = Abs(in) == active ? held | (1u << r) : held & ~(1u << r);
        else if ((in.opcode == 0x8B || in.opcode == 0x8D) && in.has_modrm) held &= ~(1u << in.reg);
        else if (in.opcode >= 0xB8 && in.opcode <= 0xBF) held &= ~(1u << (in.opcode - 0xB8));
    }
    return out;
}

bool ThroughCamera(const Insn& in, unsigned regs) { return in.HasMemory() && in.index < 0 && in.base >= 0 && ((regs >> in.base) & 1u); }

bool ReadsThrough(const std::vector<Insn>& body, const std::vector<unsigned>& regs, std::int32_t at) {
    for (std::size_t i = 0; i < body.size(); ++i)
        if (ThroughCamera(body[i], regs[i]) && body[i].disp == at) return true;
    return false;
}

bool ReadsAny(const std::vector<Insn>& body, const std::vector<unsigned>& regs, const std::set<std::int32_t>& fields) {
    return std::any_of(fields.begin(), fields.end(), [&](std::int32_t at) { return ReadsThrough(body, regs, at); });
}

// mulss x, [at].
bool MultipliesBy(const Insn& in, std::uintptr_t at) { return (in.map == 1 && in.opcode2 == 0x59) && in.IsAbsolute() && Abs(in) == at; }

// movss [base + index + disp], x (or with no index).
bool StoresFloat(const Insn& in, int base, int index, std::int32_t disp) {
    return (in.map == 1 && in.opcode2 == 0x11) && in.HasMemory() && in.base == base && in.index == index && in.disp == disp;
}

// Whether MinHook's jump can go at `site`: the five bytes it overwrites are
// whole instructions that branch nowhere, and no branch in the function lands
// inside them. A function whose code is not read as far as the site fails.
bool Patchable(const code::Code& c, std::uintptr_t site) {
    std::uintptr_t end = site;
    while (end < site + 5) {
        const std::optional<Insn> decoded = code::Decode(end);
        if (!decoded) return false;
        const Insn& in = *decoded;
        if (code::Call(in) || code::Jump(in) || code::ConditionalJump(in) || code::Ret(in) || code::IndirectCall(in) || code::IndirectJump(in)) return false;
        end = code::Next(in);
    }
    const std::vector<Insn> body = c.Body(c.FunctionOf(site));
    if (body.empty() || code::Next(body.back()) < end) return false;
    return std::none_of(body.begin(), body.end(), [&](const Insn& in) {
        return (code::Jump(in) || code::ConditionalJump(in)) && in.target > site && in.target < end;
    });
}

// The projections with no roll are the short leaf functions that take two
// arguments, load the active camera, read one of the fields the camera's
// preparation keeps each of the pitch's and the yaw's sines and cosines in
// and none of the roll's, add the screen's centre, and scale by the projection matrix's _11
// and _22. The portal test and the object draw project inline with the same
// matrix; their sites are where the last corner, or the vertex, has its
// screen y: for a portal, the address after a store of 1.0 that the jump
// following the last corner's y store skips over; for an object, just past the two
// float stores to the vertex off ESI + ECX (at +0xC and +4) that follow its
// scale by _22 and the camera centre's y added.
// The screen frustum's build calls the view matrix build and hands the matrix
// straight to the device as its view (push 2; call SetTransform), then reads
// the projection back (push 3; call GetTransform).

struct NoRoll {
    std::uintptr_t matrix = 0;
    std::int32_t centre = 0;
};

// The projection matrix's _11 that `f` scales by, and the field of the camera
// it adds the screen's centre from, when `f` is a projection with no roll.
std::optional<NoRoll> NoRollProjection(const code::Code& c, std::uintptr_t f, std::uintptr_t active, const Prepared& prepared) {
    const std::vector<Insn> body = c.Body(f, 200);
    if (body.empty() || body.size() >= 200 || body.back().opcode != 0xC3) return std::nullopt;
    if (std::any_of(body.begin(), body.end(), [](const Insn& in) { return code::Call(in) || code::IndirectCall(in); })) return std::nullopt;
    const auto argument = [&](std::int32_t at) {
        return std::any_of(body.begin(), body.end(), [&](const Insn& in) { return in.HasMemory() && in.base == code::kEbp && in.index < 0 && in.disp == at; });
    };
    const std::vector<unsigned> camera = CameraRegs(body, active);
    bool shape = argument(8) && argument(0xC) && !ReadsAny(body, camera, prepared.roll);
    for (const std::set<std::int32_t>& turn : prepared.turn) shape = shape && ReadsAny(body, camera, turn);
    if (!shape) return std::nullopt;
    // The screen x and y go to out's first two floats, each stored after
    // the centre's x or y is added: movss [out], x and movss [out+4], y.
    std::optional<int> outReg;
    for (const Insn& in : body)
        if (in.opcode == 0x8B && in.HasMemory() && in.base == code::kEbp && in.index < 0 && in.disp == 0xC) outReg = in.reg;
    const auto storedAfterCentre = [&](std::int32_t centre, std::int32_t at) {
        bool added = false;
        for (std::size_t i = 0; i < body.size(); ++i) {
            added = added || ((body[i].map == 1 && body[i].opcode2 == 0x58) && ThroughCamera(body[i], camera[i]) && body[i].disp == centre);
            if (added && outReg && StoresFloat(body[i], *outReg, -1, at)) return true;
        }
        return false;
    };
    std::set<std::int32_t> centres;
    for (const std::int32_t x : prepared.centreX)
        if (prepared.centreY.count(x + 4) && storedAfterCentre(x, 0) && storedAfterCentre(x + 4, 4)) centres.insert(x);
    if (centres.size() != 1) return std::nullopt;
    std::optional<std::uintptr_t> matrix;
    for (const Insn& in : body)
        if ((in.map == 1 && in.opcode2 == 0x59) && in.IsAbsolute() && Data(c, *Abs(in)) &&
            std::any_of(body.begin(), body.end(), [&](const Insn& o) { return MultipliesBy(o, *Abs(in) + kMatrix22); }))
            matrix = Abs(in);
    if (!matrix) return std::nullopt;
    return NoRoll{*matrix, *centres.begin()};
}

// The projections with no roll among the active camera's `readers`, into
// `r`, and the projection matrix's _22 they all scale by. Why not, or "".
std::string RollProjections(const code::Code& c, const std::set<std::uintptr_t>& readers, std::uintptr_t active, const Prepared& prepared,
                            Roll& r, std::uintptr_t& scale22) {
    std::set<std::uintptr_t> matrices;
    std::set<std::int32_t> centres;
    for (const std::uintptr_t f : readers) {
        const std::optional<NoRoll> p = NoRollProjection(c, f, active, prepared);
        if (!p) continue;
        r.projections.push_back(f);
        matrices.insert(p->matrix);
        centres.insert(p->centre);
    }
    if (r.projections.empty() || r.projections.size() > kMostRollSites || matrices.size() != 1 || centres.size() != 1)
        return std::to_string(r.projections.size()) + " projections with no roll read the active camera's transform, through " +
               std::to_string(matrices.size()) + " projection matrices and " + std::to_string(centres.size()) +
               " screen centres, not 1 to " + std::to_string(kMostRollSites) + " through one of each";
    scale22 = *matrices.begin() + kMatrix22;
    r.projectedCentre = *centres.begin();
    return {};
}

// The portal test's and the object draw's sites, in the functions that scale
// by `scale22` and never read the camera's roll, into `r`. Why not, or "".
std::string RollSites(const code::Code& c, std::uintptr_t active, const Prepared& prepared, std::uintptr_t scale22, Roll& r) {
    const std::set<std::uintptr_t> projecting = FunctionsNaming(c, static_cast<std::uint32_t>(scale22));
    std::vector<std::uintptr_t> objects;
    std::set<std::int32_t> views;
    std::set<std::tuple<std::int32_t, std::int32_t, std::int32_t>> corners;  // (polygon's, screen, step)
    for (const std::uintptr_t f : projecting) {
        const std::vector<Insn> body = c.Body(f);
        const std::vector<unsigned> camera = CameraRegs(body, active);
        if (ReadsAny(body, camera, prepared.roll)) continue;
        const std::optional<CornerCopies> copies = CopiesCorners(body);
        for (std::size_t i = 6; i < body.size(); ++i) {
            const Insn& in = body[i];
            if (in.opcode == 0xC7 && in.HasMemory() && in.base == code::kEsi && in.index < 0 && static_cast<std::uint32_t>(in.imm) == kOne) {
                const Insn& jump = body[i - 1];
                if (!code::Jump(jump) || jump.target != code::Next(in) || !StoresFloat(body[i - 2], code::kEsi, -1, static_cast<std::int32_t>(in.disp - 4))) continue;
                // The last corner's screen x, the last of those the portal test copies alike.
                const std::int32_t last = static_cast<std::int32_t>(in.disp - 8);
                if (!copies || copies->screen + (copies->count - 1) * copies->step != last) continue;
                const std::int32_t first = copies->corners + (copies->count - 4) * copies->step;
                r.portals.push_back(code::Next(in));
                corners.insert({first, last - 3 * copies->step, copies->step});
                continue;
            }
            const bool esiEcx = (in.base == code::kEsi && in.index == code::kEcx) || (in.base == code::kEcx && in.index == code::kEsi);
            if (!esiEcx || in.scale != 1 || !StoresFloat(in, in.base, in.index, 4) || !StoresFloat(body[i - 1], in.base, in.index, 0xC)) continue;
            bool scaled = false, centred = false;
            for (std::size_t k = i - 6; k < i - 1; ++k) {
                scaled = scaled || MultipliesBy(body[k], scale22);
                centred = centred || ((body[k].map == 1 && body[k].opcode2 == 0x58) && ThroughCamera(body[k], camera[k]) && body[k].disp == r.projectedCentre + 4);
            }
            if (!scaled || !centred) continue;
            // The view's x and y, read from the vertex and scaled by _11 and
            // _22, and stored there before.
            std::set<std::int32_t> found;
            for (std::size_t k = i > 80 ? i - 80 : 0; k + 1 < i; ++k) {
                const Insn& load = body[k];
                const bool vertex = (load.base == in.base && load.index == in.index) || (load.base == in.index && load.index == in.base);
                if ((load.map != 1 || load.opcode2 != 0x10) || !load.HasMemory() || !vertex || load.scale != 1 || !MultipliesBy(body[k + 1], scale22) || body[k + 1].reg != load.reg)
                    continue;
                const std::int32_t view = static_cast<std::int32_t>(load.disp - 4);
                bool scaledX = false, storedX = false, storedY = false;
                for (std::size_t m = i > 80 ? i - 80 : 0; m + 1 < i; ++m) {
                    const Insn& x = body[m];
                    const bool same = (x.base == in.base && x.index == in.index) || (x.base == in.index && x.index == in.base);
                    if (!x.HasMemory() || !same || x.scale != 1) continue;
                    scaledX = scaledX || ((x.map == 1 && x.opcode2 == 0x10) && x.disp == view && MultipliesBy(body[m + 1], scale22 - kMatrix22));
                    storedX = storedX || ((x.map == 1 && x.opcode2 == 0x11) && x.disp == view);
                    storedY = storedY || ((x.map == 1 && x.opcode2 == 0x11) && x.disp == view + 4);
                }
                if (scaledX && storedX && storedY) found.insert(view);
            }
            if (found.size() != 1) continue;
            objects.push_back(code::Next(in));
            views.insert(*found.begin());
        }
    }
    if (r.portals.empty() || r.portals.size() > kMostRollSites || corners.size() != 1)
        return std::to_string(r.portals.size()) + " places finish projecting a portal's corners, copied " + std::to_string(corners.size()) +
               " ways, not 1 to " + std::to_string(kMostRollSites) + " one way";
    const auto [polygonCorners, screen, step] = *corners.begin();
    r.portalCorners = screen;
    r.portalCornerSize = step;
    // The portal tests step through the room's portals by their record's
    // size: imul r, [list + i*4], size.
    std::set<std::pair<std::int32_t, std::uint32_t>> quads;
    std::set<std::uint32_t> records;
    for (const std::uintptr_t site : r.portals)
        for (const Insn& in : c.Body(c.FunctionOf(site))) {
            if (TestsByte(in) && in.base == code::kEsi && OneBit(static_cast<std::uint32_t>(in.imm_raw)))
                quads.insert({static_cast<std::int32_t>(in.disp), static_cast<std::uint32_t>(in.imm_raw)});
            if (in.opcode == 0x69 && in.HasMemory() && in.index >= 0 && in.scale == 4 && in.has_imm)
                records.insert(static_cast<std::uint32_t>(in.imm_raw));
        }
    if (records.size() != 1 || screen < 0 || static_cast<std::uint32_t>(screen + 4 * step) > *records.begin())
        return "the portal tests step through " + std::to_string(records.size()) + " record sizes, not one that holds the four screen "
               "corners at +" + Hex(static_cast<std::uint32_t>(screen)) + ", " + Hex(static_cast<std::uint32_t>(step)) + " apart";
    if (quads.size() != 1 || quads.begin()->first < 0 || quads.begin()->first + 4 > polygonCorners)
        return "the portal tests read " + std::to_string(quads.size()) + " flags of a portal's type, not the quad flag alone";
    r.portalType = quads.begin()->first;
    r.portalQuad = quads.begin()->second;
    if (objects.size() != 1 || views.size() != 1)
        return std::to_string(objects.size()) + " places finish projecting an object's vertex with its view kept beside it, not one";
    r.object = objects[0];
    r.vertexView = *views.begin();
    return {};
}

// The view matrix build and the screen frustum's call to it, in the active
// camera's `readers`, into `r`. Why not, or "".
std::string RollViewMatrix(const code::Code& c, const std::set<std::uintptr_t>& readers, Roll& r) {
    std::set<std::pair<std::uintptr_t, std::uintptr_t>> views;
    for (const std::uintptr_t f : readers) {
        const std::vector<Insn> body = c.Body(f);
        for (std::size_t i = 0; i < body.size(); ++i) {
            const Insn& call = body[i];
            if (!code::Call(call) || !Text(c, call.target)) continue;
            int step = 0;
            for (std::size_t k = i + 1; k < body.size() && k < i + 20 && step < 4 && !code::Call(body[k]); ++k) {
                const Insn& in = body[k];
                const bool push = in.opcode == 0x6A && in.has_imm;
                const bool device = code::IndirectCall(in) && in.HasMemory() && in.base >= 0 && in.index < 0;
                if ((step == 0 && push && in.imm == kViewState) || (step == 1 && device && in.disp == kSetTransform) ||
                    (step == 2 && push && in.imm == kProjectionState) || (step == 3 && device && in.disp == kGetTransform))
                    ++step;
            }
            if (step == 4) views.insert({call.target, code::Next(call)});
        }
    }
    if (views.size() != 1)
        return std::to_string(views.size()) + " calls make a view matrix the device is given straight after, not the screen frustum's one";
    r.viewMatrix = views.begin()->first;
    r.viewReturnsTo = views.begin()->second;
    return {};
}

// Why a portal or object site of `r` cannot take MinHook's jump, or "".
std::string UnpatchableSite(const code::Code& c, const Roll& r) {
    std::vector<std::uintptr_t> sites = r.portals;
    sites.push_back(r.object);
    for (const std::uintptr_t site : sites)
        if (!Patchable(c, site)) return "a projection site at " + Hex(site) + " cannot take a jump: its first five bytes branch or are branched into";
    return {};
}

Part<Roll> FindRoll(const code::Code& c, std::uintptr_t active, const Prepared& prepared, std::uint32_t cameraSize) {
    Part<Roll> out;
    if (!prepared.why.empty()) {
        out.why = prepared.why;
        return out;
    }
    Roll r;
    const std::set<std::uintptr_t> readers = FunctionsNaming(c, static_cast<std::uint32_t>(active));
    std::uintptr_t scale22 = 0;
    out.why = RollProjections(c, readers, active, prepared, r, scale22);
    if (out.why.empty() && (r.projectedCentre < 0 || static_cast<std::uint32_t>(r.projectedCentre) + 8 > cameraSize))
        out.why = "the projections add a screen centre at +" + Hex(static_cast<std::uint32_t>(r.projectedCentre)) +
                  ", outside the camera's " + Hex(cameraSize) + " bytes";
    if (out.why.empty()) out.why = RollSites(c, active, prepared, scale22, r);
    if (out.why.empty()) out.why = RollViewMatrix(c, readers, r);
    if (out.why.empty()) out.why = UnpatchableSite(c, r);
    if (out.why.empty()) out.value = r;
    return out;
}

Found* g_found = nullptr;

}  // namespace

Found Discover(const code::Code& c) {
    Found f;
    Setup setup = FindSetup(c);
    f.core.camera = setup.camera;
    f.core.playerAngles = setup.playerAngles;
    FindActivate(setup, f.core);
    const Prepared prepared = FindPrepare(c, setup);
    f.core.layout = setup.layout;
    f.core.layout.focal = prepared.focal;
    FindRender(c, f.core);
    f.cinemascope = FindCinemascope(c);
    f.controls = FindControls(c, f.core.playerAngles, f.cinemascope);
    f.crosshair = FindCrosshair(c);
    f.pick = FindPick(c);
    f.level = FindLevel(c);
    f.objects = FindObjects(c, f.level);
    f.roll = FindRoll(c, f.core.activeCamera, prepared, setup.size);
    return f;
}

const Found& Get() { return *g_found; }

void Install(Found found) { g_found = new Found(std::move(found)); }

}  // namespace uht::arx::found
