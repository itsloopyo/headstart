// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <vector>

// The 64-bit IW engine (Modern Warfare 2's single player). Nothing here names
// an address: each part is found from a string the game registers or a script
// function's name, then by the shape of the code that uses it. The shapes were
// read off iw4sp.exe (Steam build 25374375, 2026-11-17) and are what
// tests/iw_tests.cpp checks against the executable when IW_IW4SP_EXE names it.
namespace uht::iw::found {
namespace {

using code::Insn;

constexpr std::uint8_t kMovStore = 0x89, kMovLoad = 0x8B, kLea = 0x8D, kImul = 0x69, kAluImm8 = 0x83, kAddStore = 0x01, kAddLoad = 0x03;
constexpr std::uint8_t kMovRegImm = 0xB8, kPopReg = 0x58, kMovMemImm = 0xC7, kJg = 0x7F, kJcc32 = 0x80, kJmp = 0xE9;
constexpr std::uint8_t kMovss = 0x10, kMovssStore = 0x11, kMulss = 0x59, kDivss = 0x5E, kXorps = 0x57;
constexpr int kCmpSlash = 7, kAddSlash = 0;

// How far each search reads.
constexpr std::size_t kAfterName = 24, kUseWithin = 8, kBeforeJmp = 5, kTailWithin = 0x100, kBesideOrigin = 8;
// How far past the refdef's origin the axes are looked for.
constexpr std::uintptr_t kAxesWithin = 0x100;

std::string Hex(std::uintptr_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

// mov r64, [rip+global]: the register, or -1.
int LoadsFrom(const Insn& in, std::uintptr_t global) {
    return in.opcode == kMovLoad && in.rexW && in.Rip() == global ? in.reg : -1;
}

// mov [rip+global], rax: the global, or nothing.
std::optional<std::uintptr_t> StoresRax(const Insn& in) {
    if (in.opcode == kMovStore && in.rexW && in.reg == code::kRax) return in.Rip();
    return std::nullopt;
}

// lea r64, [rip+address] into `reg`: the address, or nothing.
std::optional<std::uintptr_t> LeaInto(const Insn& in, int reg) {
    if (in.opcode == kLea && in.rexW && in.reg == reg) return in.Rip();
    return std::nullopt;
}

// mov r64, src between registers, in either encoding: the destination, or -1.
int CopyOf(const Insn& in, int src) {
    if (!in.rexW || !in.modrm || in.mod != 3) return -1;
    if (in.opcode == kMovStore && in.reg == src) return in.rm;
    if (in.opcode == kMovLoad && in.rm == src) return in.reg;
    return -1;
}

// Whether `in` puts a new value in the general register `reg` the plain ways.
bool Sets(const Insn& in, int reg) {
    if (!in.modrm) return (in.opcode >= kMovRegImm && in.opcode < kMovRegImm + 8 && in.reg == reg) || (in.opcode >= kPopReg && in.opcode < kPopReg + 8 && in.reg == reg);
    if ((in.opcode == kMovLoad || in.opcode == kLea || in.opcode == 0x63 || (in.opcode == 0x0F && (in.opcode2 == 0xB6 || in.opcode2 == 0xB7))) && in.reg == reg) return true;
    return in.opcode == kMovStore && in.mod == 3 && in.rm == reg;
}

bool ScalarRip(const Insn& in, std::uint8_t op, std::uintptr_t at) { return in.Scalar(op) && in.Rip() == at; }

std::optional<float> ScalarConstant(const code::Code& code, const Insn& in, std::uint8_t op) {
    if (!in.Scalar(op)) return std::nullopt;
    const auto at = in.Rip();
    if (!at || !code.image().rdata.Holds(*at)) return std::nullopt;
    return code::F32(*at);
}

// Whether a function's entry reads one of the float argument registers
// (xmm0 to xmm3) before it writes it, up to its first call or exit: a detour
// that forwards the four integer argument registers alone would lose it.
bool ReadsFloatArguments(const std::vector<Insn>& entry) {
    // SSE moves into the register in ModRM.reg, which they do not read (movq
    // xmm, xmm/m64 is F3 0F 7E).
    static const std::set<std::uint8_t> kWrites = {0x10, 0x12, 0x16, 0x28, 0x2A, 0x5A, 0x5B, 0x6E};
    // Stores of the register in ModRM.reg.
    static const std::set<std::uint8_t> kStores = {0x11, 0x13, 0x17, 0x29, 0x2B, 0x7E, 0xD6};
    // Compares, which set flags only.
    static const std::set<std::uint8_t> kCompares = {0x2E, 0x2F};
    const auto sse = [](std::uint8_t op) { return (op >= 0x10 && op <= 0x17) || (op >= 0x28 && op <= 0x2F) || (op >= 0x50 && op <= 0x7F) || op == 0xC2 || op == 0xC6 || op == 0xD6; };
    bool written[4] = {};
    const auto reads = [&](int x) { return x >= 0 && x < 4 && !written[x]; };
    const auto write = [&](int x) {
        if (x >= 0 && x < 4) written[x] = true;
    };
    for (const Insn& in : entry) {
        // What hde64 cannot decode (VEX, C4 and C5) or this scan does not
        // follow (the 0F 38 and 0F 3A maps) is taken as a read.
        if (in.error || in.opcode == 0xC4 || in.opcode == 0xC5) return true;
        if (in.opcode == 0x0F && (in.opcode2 == 0x38 || in.opcode2 == 0x3A)) return true;
        if (in.Call() || in.Ret() || in.Jmp()) break;
        if (in.opcode != 0x0F || !in.modrm || !sse(in.opcode2)) continue;
        const int rmXmm = in.mod == 3 ? in.rm : -1;
        if (in.opcode2 == 0x7E && in.prefixF3) {
            if (reads(rmXmm)) return true;
            write(in.reg);
        } else if (kStores.count(in.opcode2)) {
            if (reads(in.reg)) return true;
            // movd r32, xmm writes a general register.
            if (in.opcode2 != 0x7E) write(rmXmm);
        } else if (kWrites.count(in.opcode2)) {
            // movd and cvtsi2ss read a general register in rm.
            if (in.opcode2 != 0x6E && in.opcode2 != 0x2A && reads(rmXmm)) return true;
            write(in.reg);
        } else if (kCompares.count(in.opcode2)) {
            if (reads(in.reg) || reads(rmXmm)) return true;
        } else if (in.opcode2 == 0x50) {
            // movmskps r32, xmm: the general register is in reg.
            if (reads(rmXmm)) return true;
        } else if (in.opcode2 == kXorps && in.mod == 3 && in.reg == in.rm) {
            write(in.reg);
        } else {
            if (reads(in.reg) || reads(rmXmm)) return true;
            write(in.reg);
        }
    }
    return false;
}

// The global a console variable is kept in: where its registration
// (`lea rcx, name; ... call <the registration>; mov [global], rax`) stores what
// the call returns. A variable registered twice is the same variable in both,
// so the first global is taken. The current value's offset is read off the
// code that loads the global and then reads a member of it.
Part<Dvar> FindDvar(const code::Code& code, const char* name) {
    Part<Dvar> out;
    std::set<std::uintptr_t> globals;
    for (const std::uintptr_t s : code.Strings(name))
        for (const std::uintptr_t at : code.Naming(s)) {
            const Insn first = code::Decode(at);
            if (LeaInto(first, code::kRcx) != s) continue;
            bool called = false;
            std::uintptr_t cur = first.Next();
            for (std::size_t i = 0; i < kAfterName; ++i) {
                const Insn in = code::Decode(cur);
                if (in.error || in.Ret()) break;
                if (in.Call()) {
                    if (called) break;
                    called = true;
                } else if (called) {
                    if (const auto g = StoresRax(in); g && code.image().data.Holds(*g)) {
                        globals.insert(*g);
                        break;
                    }
                }
                cur = in.Next();
            }
        }
    if (globals.empty()) {
        out.why = std::string("no registration of \"") + name + "\" stores its dvar in a global";
        return out;
    }
    Dvar d;
    d.global = *globals.begin();
    std::set<std::int32_t> members;
    for (const std::uintptr_t g : globals)
        for (const std::uintptr_t at : code.Naming(g)) {
            const Insn load = code::Decode(at);
            const int reg = LoadsFrom(load, g);
            if (reg < 0) continue;
            std::uintptr_t cur = load.Next();
            for (std::size_t i = 0; i < kUseWithin; ++i) {
                const Insn in = code::Decode(cur);
                if (in.error || in.Call() || in.Ret() || in.Jmp()) break;
                if (in.At(reg)) {
                    members.insert(in.disp);
                    break;
                }
                if (Sets(in, reg)) break;
                cur = in.Next();
            }
        }
    if (members.size() != 1) {
        out.why = std::string("the reads of \"") + name + "\" use " + std::to_string(members.size()) + " different members of it, not one";
        return out;
    }
    d.current = static_cast<std::uint32_t>(*members.begin());
    out.value = d;
    return out;
}

// The refdef's tangents of half the FOV: the one call in code that reads
// cg_fov handed `lea r8, tanX; lea r9, tanY` with tanY 4 bytes past tanX (the
// FOV's tangents, written into the refdef).
std::uintptr_t FindTangents(const code::Code& code, const Dvar& fov) {
    std::set<std::uintptr_t> readers;
    for (const std::uintptr_t at : code.Naming(fov.global))
        if (LoadsFrom(code::Decode(at), fov.global) >= 0)
            if (const std::uintptr_t f = code.FunctionOf(at)) readers.insert(f);
    std::set<std::uintptr_t> found;
    for (const std::uintptr_t f : readers) {
        std::optional<std::uintptr_t> r8, r9;
        for (const Insn& in : code.Body(f)) {
            if (const auto a = LeaInto(in, code::kR8)) r8 = a;
            if (const auto a = LeaInto(in, code::kR9)) r9 = a;
            if (!in.Call()) continue;
            if (r8 && r9 && *r9 == *r8 + 4 && code.image().data.Holds(*r8)) found.insert(*r8);
            r8.reset();
            r9.reset();
        }
    }
    if (found.size() != 1)
        throw std::runtime_error("the code that reads cg_fov hands " + std::to_string(found.size()) + " pairs of the FOV's tangents to be written, not one");
    return *found.begin();
}

// lea r64, [rip+address] into any register: the address, or nothing.
std::optional<std::uintptr_t> LeaRip(const Insn& in) {
    if (in.opcode == kLea && in.rexW) return in.Rip();
    return std::nullopt;
}

// The refdef's axes: wherever the game hands a call the origin's address
// (`lea r, origin`), the other address past the origin it hands the same
// call, between the call and the branch or call before. Every such call hands
// the same one.
std::uintptr_t FindAxes(const code::Code& code, std::uintptr_t origin) {
    const auto branches = [](const Insn& in) {
        return in.Call() || in.Ret() || in.Jmp() || (in.opcode >= 0x70 && in.opcode <= 0x7F) || (in.opcode == 0x0F && in.opcode2 >= kJcc32 && in.opcode2 < kJcc32 + 16) ||
               (in.opcode == 0xFF && (in.reg == 2 || in.reg == 4));
    };
    std::set<std::uintptr_t> found;
    for (const std::uintptr_t at : code.Naming(origin)) {
        if (LeaRip(code::Decode(at)) != origin) continue;
        const std::uintptr_t f = code.FunctionOf(at);
        if (!f) continue;
        const std::vector<Insn> body = code.Body(f);
        const auto site = std::find_if(body.begin(), body.end(), [&](const Insn& in) { return in.at == at; });
        if (site == body.end()) continue;
        std::vector<Insn> window;
        for (auto it = site; it != body.begin() && site - it < static_cast<std::ptrdiff_t>(kBesideOrigin);) {
            --it;
            if (branches(*it)) break;
            window.push_back(*it);
        }
        bool called = false;
        for (auto it = site + 1; it != body.end() && it - site <= static_cast<std::ptrdiff_t>(kBesideOrigin); ++it) {
            if (it->Call()) {
                called = true;
                break;
            }
            if (branches(*it)) break;
            window.push_back(*it);
        }
        if (!called) continue;
        for (const Insn& in : window)
            if (const auto a = LeaRip(in); a && *a > origin && *a <= origin + kAxesWithin) found.insert(*a);
    }
    if (found.size() != 1)
        throw std::runtime_error("the calls handed the refdef's origin (" + Hex(origin) + ") are handed " + std::to_string(found.size()) +
                                 " other addresses past it, not one (the view's axes)");
    if (*found.begin() < origin + 12) throw std::runtime_error("the view's axes (" + Hex(*found.begin()) + ") overlap the origin (" + Hex(origin) + ")");
    return *found.begin();
}

// The client game's draw of the 3D view ends `lea rcx, refdef; (add rsp, n;
// pop r)...; jmp`, where what it jumps to first reads a float off the refdef
// it is handed in rcx: the origin, which lies past the FOV's tangents. The
// refdef starts at or before the tangents: a pointer into the middle of it,
// which the game also hands on elsewhere, is not the refdef.
Scene FindScene(const code::Code& code, const Dvar& fov) {
    const std::uintptr_t tanX = FindTangents(code, fov);
    std::set<std::tuple<std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uint32_t>> sites;
    for (std::uintptr_t back = 0; back <= kTailWithin; back += 4) {
        const std::uintptr_t refdef = tanX - back;
        for (const std::uintptr_t at : code.Naming(refdef)) {
            const Insn lea = code::Decode(at);
            if (LeaInto(lea, code::kRcx) != refdef) continue;
            std::uintptr_t cur = lea.Next();
            for (std::size_t i = 0; i < kBeforeJmp; ++i) {
                const Insn in = code::Decode(cur);
                if (in.opcode == kJmp) {
                    // Its first float read off the refdef it is handed, in rcx
                    // or a register rcx is copied to.
                    std::set<int> refs = {code::kRcx};
                    for (const Insn& t : code.Entry(in.target)) {
                        if (t.Call() || t.Ret() || t.error) break;
                        for (const int r : std::set<int>(refs))
                            if (const int copy = CopyOf(t, r); copy >= 0) refs.insert(copy);
                        if (t.Scalar(kMovss) && t.Memory() && t.index == Insn::kNone && refs.count(t.base)) {
                            if (t.disp >= 0 && refdef + static_cast<std::uintptr_t>(t.disp) >= tanX + 8 && static_cast<std::uintptr_t>(t.disp) <= kTailWithin)
                                sites.emplace(code.FunctionOf(at), refdef, in.target, static_cast<std::uint32_t>(t.disp));
                            break;
                        }
                    }
                    break;
                }
                const bool movesRsp = in.opcode == kAluImm8 && in.rexW && in.mod == 3 && in.rm == code::kRsp && in.reg == kAddSlash;
                const bool pops = !in.modrm && in.opcode >= kPopReg && in.opcode < kPopReg + 8;
                if (!movesRsp && !pops) break;
                cur = in.Next();
            }
        }
    }
    if (sites.size() != 1)
        throw std::runtime_error("a refdef holding the FOV's tangents (" + Hex(tanX) + ") is handed on by a tail jump from " + std::to_string(sites.size()) +
                                 " places, not one");
    Scene scene;
    std::tie(scene.drawActive, scene.refdef, scene.renderScene, scene.origin) = *sites.begin();
    scene.tanX = static_cast<std::uint32_t>(tanX - scene.refdef);
    scene.tanY = scene.tanX + 4;
    scene.axes = static_cast<std::uint32_t>(FindAxes(code, scene.refdef + scene.origin) - scene.refdef);
    if (!scene.drawActive || !code.Starts(scene.drawActive)) throw std::runtime_error("the tail jump that hands on the refdef is in no known function");
    if (ReadsFloatArguments(code.Entry(scene.drawActive)))
        throw std::runtime_error("the client game's draw of the 3D view (" + Hex(scene.drawActive) + ") reads a float argument, which its detour does not hand on");
    return scene;
}

// The crosshair's draw is the one function that reads cg_crosshairDynamic
// (it places the crosshair where `calc` says only while that is on). `calc` is
// the one function it calls that scales by -320 and -240, and it writes x
// (the -320 one) through its second argument and y through its third.
void FindCrosshair(const code::Code& code, Part<Crosshair>& out) {
    const Part<Dvar> dynamic = FindDvar(code, "cg_crosshairDynamic");
    if (!dynamic.value) {
        out.why = "cg_crosshairDynamic was not found: " + dynamic.why;
        return;
    }
    std::set<std::uintptr_t> draws;
    for (const std::uintptr_t at : code.Naming(dynamic.value->global))
        if (LoadsFrom(code::Decode(at), dynamic.value->global) >= 0)
            if (const std::uintptr_t f = code.FunctionOf(at)) draws.insert(f);
    if (draws.size() != 1) {
        out.why = "cg_crosshairDynamic is read in " + std::to_string(draws.size()) + " functions, not one";
        return;
    }
    const std::uintptr_t draw = *draws.begin();
    if (ReadsFloatArguments(code.Entry(draw))) {
        out.why = "the crosshair's draw (" + Hex(draw) + ") reads a float argument, which its detour does not hand on";
        return;
    }
    std::set<std::uintptr_t> calcs;
    for (const Insn& in : code.Body(draw)) {
        if (!in.Call() || !code.Starts(in.target)) continue;
        bool x = false, y = false;
        for (const Insn& b : code.Body(in.target)) {
            const auto c = ScalarConstant(code, b, kMulss);
            if (c == -320.0f) x = true;
            else if (c == -240.0f) y = true;
        }
        if (x && y) calcs.insert(in.target);
    }
    if (calcs.size() != 1) {
        out.why = "the crosshair's draw (" + Hex(draw) + ") calls " + std::to_string(calcs.size()) + " functions that scale by -320 and -240, not one";
        return;
    }
    const std::uintptr_t calc = *calcs.begin();
    if (ReadsFloatArguments(code.Entry(calc))) {
        out.why = "the crosshair's placement (" + Hex(calc) + ") reads a float argument, which its detour does not hand on";
        return;
    }
    int xReg = -1, yReg = -1;
    float scale = 0;
    bool xStored = false, yStored = false;
    for (const Insn& in : code.Body(calc)) {
        if (const int c = CopyOf(in, code::kRdx); c >= 0 && xReg < 0) xReg = c;
        if (const int c = CopyOf(in, code::kR8); c >= 0 && yReg < 0) yReg = c;
        if (const auto c = ScalarConstant(code, in, kMulss); c == -320.0f || c == -240.0f) scale = *c;
        if (in.Scalar(kMovssStore) && in.disp == 0) {
            if (xReg >= 0 && in.At(xReg) && scale == -320.0f) xStored = true;
            if (yReg >= 0 && in.At(yReg) && scale == -240.0f) yStored = true;
        }
    }
    if (!xStored || !yStored) {
        out.why = "the crosshair's placement (" + Hex(calc) + ") does not write x scaled by -320 through its second argument and y scaled by -240 through its third";
        return;
    }
    out.value = Crosshair{calc, -320.0, -240.0, draw, *dynamic.value};
}

// A script function's handler: the script function tables' entries are
// {name, handler, developer}, so the qword after a pointer to the name.
std::uintptr_t ScriptHandler(const code::Code& code, const char* name, std::string& why) {
    std::set<std::uintptr_t> handlers;
    for (const std::uintptr_t s : code.Strings(name))
        for (const std::uintptr_t ref : code.PointersTo(s)) {
            const code::Range& in = code.image().rdata.Holds(ref) ? code.image().rdata : code.image().data;
            if (!in.Holds(ref + 15)) continue;
            const std::uintptr_t f = static_cast<std::uintptr_t>(code::U64(ref + 8));
            if (code.image().text.Holds(f) && code.Starts(f)) handlers.insert(f);
        }
    if (handlers.size() != 1) {
        why = std::string("the script function \"") + name + "\" has " + std::to_string(handlers.size()) + " handlers in the script tables, not one";
        return 0;
    }
    return *handlers.begin();
}

// "playerads": imul r, r, size; lea t, entities; add r, t; ... mov c, [r+client]; movss xmm, [c+ads].
struct EntityRead {
    std::uintptr_t entities = 0;
    std::uint32_t size = 0, client = 0, member = 0;
};
std::optional<EntityRead> ReadPlayerAds(const code::Code& code, std::uintptr_t handler) {
    EntityRead e;
    int entReg = -1, clientReg = -1, tableReg = -1;
    std::uintptr_t table = 0;
    for (const Insn& in : code.Body(handler)) {
        if (entReg < 0 && in.opcode == kImul && in.rexW && in.mod == 3 && in.hasImm && in.imm > 0) {
            entReg = in.reg;
            e.size = static_cast<std::uint32_t>(in.imm);
        } else if (entReg >= 0 && !e.entities && in.opcode == kLea && in.rexW && in.Rip() && code.image().data.Holds(*in.Rip())) {
            tableReg = in.reg;
            table = *in.Rip();
        } else if (tableReg >= 0 && !e.entities && in.rexW && in.mod == 3 &&
                   ((in.opcode == kAddStore && in.reg == tableReg && in.rm == entReg) || (in.opcode == kAddLoad && in.reg == entReg && in.rm == tableReg))) {
            e.entities = table;
        } else if (e.entities && clientReg < 0 && in.opcode == kMovLoad && in.rexW && in.At(entReg)) {
            e.client = static_cast<std::uint32_t>(in.disp);
            clientReg = in.reg;
        } else if (clientReg >= 0 && in.Scalar(kMovss) && in.At(clientReg)) {
            e.member = static_cast<std::uint32_t>(in.disp);
            return e;
        }
    }
    return std::nullopt;
}

// "isalive": cmp dword [r+health], 0; jg.
std::optional<std::uint32_t> ReadIsAlive(const code::Code& code, std::uintptr_t handler) {
    std::set<std::uint32_t> found;
    const std::vector<Insn> b = code.Body(handler);
    for (std::size_t i = 0; i + 1 < b.size(); ++i) {
        const Insn& cmp = b[i];
        const Insn& j = b[i + 1];
        const bool jg = j.opcode == kJg || (j.opcode == 0x0F && j.opcode2 == kJcc32 + 0xF);
        if (cmp.opcode == kAluImm8 && cmp.reg == kCmpSlash && !cmp.rexW && cmp.Memory() && cmp.index == Insn::kNone && cmp.base != Insn::kRip &&
            cmp.hasImm && cmp.imm == 0 && jg)
            found.insert(static_cast<std::uint32_t>(cmp.disp));
    }
    if (found.size() != 1) return std::nullopt;
    return *found.begin();
}

void FindSightsAndLife(const code::Code& code, Part<Sights>& sights, Part<Life>& life) {
    std::string why;
    const std::uintptr_t ads = ScriptHandler(code, "playerads", why);
    if (!ads) {
        sights.why = life.why = why;
        return;
    }
    const std::optional<EntityRead> adsRead = ReadPlayerAds(code, ads);
    if (!adsRead) {
        sights.why = life.why = "\"playerads\" (" + Hex(ads) + ") reads no player state through the entity array";
        return;
    }
    sights.value = Sights{adsRead->entities, adsRead->client, adsRead->member};
    const std::uintptr_t alive = ScriptHandler(code, "isalive", why);
    const std::optional<std::uint32_t> health = alive ? ReadIsAlive(code, alive) : std::nullopt;
    if (!alive) life.why = why;
    else if (!health) life.why = "\"isalive\" (" + Hex(alive) + ") does not test one health member above 0";
    else life.value = Life{adsRead->entities, adsRead->size, adsRead->client, *health};
}

// `lea rcx, [rsp+n]` or `lea rcx, [rbp+n]`: the frame register and n.
std::optional<std::pair<int, std::int32_t>> OnFrameInRcx(const Insn& in) {
    if (in.opcode == kLea && in.rexW && in.reg == code::kRcx && in.Memory() && in.index == Insn::kNone && (in.base == code::kRsp || in.base == code::kRbp))
        return std::make_pair(in.base, in.disp);
    return std::nullopt;
}

// What a handler reads of results it handed a call at `site` on its frame
// (`frame` + `start`), up to its first return after the call: the first float
// it reads of them, and the places past their start whose address it takes.
// The frame register does not move in a function's body.
struct ResultReads {
    std::optional<std::int32_t> firstFloat;
    std::set<std::int32_t> addressesPast;
};
ResultReads ReadResults(const std::vector<Insn>& body, std::uintptr_t site, int frame, std::int32_t start) {
    ResultReads out;
    bool after = false;
    for (const Insn& in : body) {
        if (!after) {
            after = in.at == site;
            continue;
        }
        if (in.Ret()) break;
        if (!in.At(frame)) continue;
        const std::int32_t at = in.disp - start;
        const bool readsFloat = in.Scalar(kMovss) || in.Scalar(kMulss) || in.Scalar(kDivss) || (in.opcode == 0x0F && (in.opcode2 == 0x2E || in.opcode2 == 0x2F));
        if (readsFloat && at >= 0 && !out.firstFloat) out.firstFloat = at;
        if (in.opcode == kLea && in.rexW && at > 0) out.addressesPast.insert(at);
    }
    return out;
}

// "bullettrace"'s trace: the one call it makes with its contents mask as the
// fifth argument (`mov [rsp+0x20], r32`, the register set by `mov r32, mask`)
// and null as the sixth (`mov qword [rsp+0x28], 0`), and nothing stored at
// [rsp+0x30], where a seventh would go. The register's first
// value is the mask with characters; the handler swaps in the one without
// when its caller asks for no characters.
void FindTrace(const code::Code& code, Part<Trace>& out) {
    std::string why;
    const std::uintptr_t bullet = ScriptHandler(code, "bullettrace", why);
    if (!bullet) {
        out.why = why;
        return;
    }
    std::map<int, std::uint32_t> firstValue;
    std::optional<std::uint32_t> mask;
    std::optional<std::pair<int, std::int32_t>> results;
    bool nullSixth = false, seventh = false;
    // (trace, mask, frame register, results on it), and a call site of each.
    std::map<std::tuple<std::uintptr_t, std::uint32_t, int, std::int32_t>, std::uintptr_t> calls;
    const std::vector<Insn> body = code.Body(bullet);
    for (const Insn& in : body) {
        if (!in.modrm && in.opcode >= kMovRegImm && in.opcode < kMovRegImm + 8 && !in.rexW && in.hasImm)
            firstValue.emplace(in.reg, static_cast<std::uint32_t>(in.imm));
        if (in.opcode == kMovStore && !in.rexW && in.At(code::kRsp) && in.disp == 0x20)
            if (const auto it = firstValue.find(in.reg); it != firstValue.end()) mask = it->second;
        if (in.opcode == kMovMemImm && in.rexW && in.At(code::kRsp) && in.disp == 0x28 && in.hasImm && in.imm == 0) nullSixth = true;
        if ((in.opcode == kMovStore || in.opcode == kMovMemImm || in.Scalar(kMovssStore)) && in.At(code::kRsp) && in.disp == 0x30) seventh = true;
        if (const auto r = OnFrameInRcx(in)) results = r;
        else if (Sets(in, code::kRcx)) results.reset();
        if (!in.Call()) continue;
        if (mask && nullSixth && !seventh && results && code.Starts(in.target)) calls.emplace(std::make_tuple(in.target, *mask, results->first, results->second), in.at);
        mask.reset();
        results.reset();
        nullSixth = seventh = false;
    }
    if (calls.size() != 1) {
        out.why = "\"bullettrace\" (" + Hex(bullet) + ") makes " + std::to_string(calls.size()) +
                  " calls with a contents mask, a null sixth argument and its results on its frame in rcx, not one";
        return;
    }
    const auto& [key, site] = *calls.begin();
    const auto [trace, traceMask, frame, start] = key;
    const ResultReads reads = ReadResults(body, site, frame, start);
    const std::optional<std::int32_t> fraction = reads.firstFloat;
    if (!fraction) {
        out.why = "\"bullettrace\" (" + Hex(bullet) + ") reads no float of its trace's results";
        return;
    }
    // "physicstrace" runs its own trace into the same results: the one of its
    // calls handed a place on its frame in rcx that it then reads a float of
    // reads the fraction at the same place.
    const std::uintptr_t physics = ScriptHandler(code, "physicstrace", why);
    if (!physics) {
        out.why = why;
        return;
    }
    const std::vector<Insn> physicsBody = code.Body(physics);
    std::set<std::int32_t> physicsFirst;
    std::optional<std::pair<int, std::int32_t>> handed;
    for (const Insn& in : physicsBody) {
        if (const auto r = OnFrameInRcx(in)) handed = r;
        else if (Sets(in, code::kRcx)) handed.reset();
        if (!in.Call()) continue;
        if (handed)
            if (const auto first = ReadResults(physicsBody, in.at, handed->first, handed->second).firstFloat) physicsFirst.insert(*first);
        handed.reset();
    }
    if (physicsFirst != std::set<std::int32_t>{*fraction}) {
        out.why = "\"physicstrace\" (" + Hex(physics) + ") does not first read its trace's results where \"bullettrace\" does";
        return;
    }
    const std::set<std::int32_t>& past = reads.addressesPast;
    std::set<std::int32_t> normals;
    for (const std::int32_t at : past)
        if (at > *fraction) normals.insert(at);
    if (normals.size() != 1) {
        out.why = "\"bullettrace\" (" + Hex(bullet) + ") hands on " + std::to_string(normals.size()) + " places in its trace's results past the fraction, not one (the normal)";
        return;
    }
    const auto normal = static_cast<std::uint32_t>(*normals.begin());
    if (normal + 12 > kTraceResultsRoom) {
        out.why = "the trace's normal (+" + std::to_string(normal) + ") is past the room kept for its results";
        return;
    }
    out.value = Trace{trace, traceMask, static_cast<std::uint32_t>(*fraction), normal};
}

// The HUD's projection of a point in the world: the one function that hands
// the refdef's axes on in rdx (`lea rdx, axes`, to turn the point into the
// view) and divides by both of the refdef's tangents. The screen placement it
// is handed in rdx is copied to a register, off which it reads exactly two
// floats, 4 bytes apart: the width and the height it places in.
void FindHudProjection(const code::Code& code, const Scene& scene, const Part<Crosshair>& crosshair, Part<HudProjection>& out) {
    const std::uintptr_t tanX = scene.refdef + scene.tanX, tanY = scene.refdef + scene.tanY, axes = scene.refdef + scene.axes;
    std::set<std::uintptr_t> candidates;
    for (const std::uintptr_t at : code.Naming(axes))
        if (LeaInto(code::Decode(at), code::kRdx) == axes)
            if (const std::uintptr_t f = code.FunctionOf(at); f && !(crosshair.value && f == crosshair.value->calc)) candidates.insert(f);
    std::vector<HudProjection> found;
    for (const std::uintptr_t f : candidates) {
        bool byX = false, byY = false;
        int placement = -1;
        std::set<std::int32_t> reads;
        for (const Insn& in : code.Body(f)) {
            if (ScalarRip(in, kDivss, tanX)) byX = true;
            if (ScalarRip(in, kDivss, tanY)) byY = true;
            if (const int c = CopyOf(in, code::kRdx); c >= 0 && placement < 0) placement = c;
            if (placement >= 0 && (in.Scalar(kMovss) || in.Scalar(kMulss)) && in.At(placement)) reads.insert(in.disp);
        }
        if (!byX || !byY) continue;
        if (reads.size() != 2 || *reads.rbegin() != *reads.begin() + 4 || *reads.begin() < 0) continue;
        if (!code.Starts(f) || ReadsFloatArguments(code.Entry(f))) continue;
        found.push_back({f, static_cast<std::uint32_t>(*reads.begin())});
    }
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " functions turn a point by the refdef's axes and divide by both its tangents, not one";
        return;
    }
    out.value = found.front();
}

}  // namespace

Found Discover(const code::Code& code) {
    Found f;
    f.image = code.image();
    f.paused = FindDvar(code, "cl_paused");
    f.fov = FindDvar(code, "cg_fov");
    if (!f.fov.value) throw std::runtime_error("the refdef is found through cg_fov, which was not found: " + f.fov.why);
    f.scene = FindScene(code, *f.fov.value);
    FindCrosshair(code, f.crosshair);
    FindSightsAndLife(code, f.sights, f.life);
    FindTrace(code, f.trace);
    FindHudProjection(code, f.scene, f.crosshair, f.hud);
    return f;
}

}  // namespace uht::iw::found
