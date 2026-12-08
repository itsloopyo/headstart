// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace uht::iw::found {
namespace {

using code::Insn;
using code::U32;

constexpr unsigned kMovEaxMoffs = 0xA1, kMovMoffsEax = 0xA3, kMovEaxImm = 0xB8, kMovEdiImm = 0xBF;
constexpr unsigned kMovLoad = 0x8B, kMovStore = 0x89, kLea = 0x8D, kJmp = 0xE9, kPushImm32 = 0x68, kPushImm8 = 0x6A;
constexpr unsigned kPushReg = 0x50, kPopReg = 0x58, kMovRegImm = 0xB8, kGroup5 = 0xFF, kRetNear = 0xC3;
constexpr unsigned kJmpShort = 0xEB, kXorRm = 0x31, kXorReg = 0x33;
constexpr unsigned kAluImm8 = 0x83, kAluImm32 = 0x81, kAluByteImm = 0x80, kImulImm32 = 0x69, kJg = 0x7F;
constexpr unsigned kX87Single = 0xD9, kX87Double = 0xDC, kX87First = 0xD8, kX87Last = 0xDF;
// The /digit of the x87 and group 1 (0x80, 0x81, 0x83) opcodes.
constexpr int kFld = 0, kFmul = 1, kFst = 2, kFstp = 3, kCmpSlash = 7, kAddSlash = 0, kSubSlash = 5, kPushSlash = 6;

// How far each search reads.
constexpr std::size_t kSceneBody = 40, kAfterName = 20, kHandlerBody = 120, kCalcBody = 120, kBeforeJmp = 40, kAfterTest = 40,
                      kSkipBuilderBody = 4, kPopWithin = 3, kAfterFov = 120, kBesideOrigin = 8;
// How far past the refdef's origin the axes are looked for.
constexpr std::uint32_t kAxesWithin = 0x100;

std::string Hex(std::uintptr_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

double F64(std::uintptr_t at) {
    double d;
    std::memcpy(&d, reinterpret_cast<const void*>(at), sizeof d);
    return d;
}

// mov eax,[abs] or mov r,[abs]: the register loaded from `global`, or -1.
int LoadsFrom(const Insn& in, std::uintptr_t global) {
    if (in.opcode == kMovEaxMoffs && in.has_imm && static_cast<std::uint32_t>(in.imm) == global) return code::kEax;
    if (in.opcode == kMovLoad && in.IsAbsolute() && static_cast<std::uint32_t>(in.disp) == global) return in.reg;
    return -1;
}

// mov [abs],eax in either encoding: the global, or nothing.
std::optional<std::uintptr_t> StoresEax(const Insn& in) {
    if (in.opcode == kMovMoffsEax && in.has_imm) return static_cast<std::uint32_t>(in.imm);
    if (in.opcode == kMovStore && in.IsAbsolute() && in.reg == code::kEax) return static_cast<std::uint32_t>(in.disp);
    return std::nullopt;
}

// Whether `in` puts a new value in `reg` the plain ways: mov, lea, pop.
bool Sets(const Insn& in, int reg) {
    if (in.opcode == kMovRegImm + static_cast<unsigned>(reg) || in.opcode == kPopReg + static_cast<unsigned>(reg)) return true;
    if ((in.opcode == kMovLoad || in.opcode == kLea) && in.has_modrm && in.reg == reg) return true;
    return in.opcode == kMovStore && in.mod == 3 && in.rm == reg;
}

// Whether a function's body stores a float (fst or fstp) to [reg+disp].
bool StoresFloatAt(const std::vector<Insn>& body, int reg, std::int32_t disp) {
    return std::any_of(body.begin(), body.end(), [&](const Insn& in) {
        return in.opcode == kX87Single && (in.reg == kFst || in.reg == kFstp) && in.HasMemory() && in.base == reg && in.index < 0 &&
               in.disp == disp;
    });
}

// The conventions a detour relies on: every return pops no stack arguments,
// and each of `inputs` arrives set by the caller (the body never sets it).
bool Keeps(const std::vector<Insn>& body, std::initializer_list<int> inputs) {
    for (const Insn& in : body) {
        if (code::Ret(in) && in.opcode != kRetNear) return false;
        for (const int r : inputs)
            if (Sets(in, r)) return false;
    }
    return true;
}

// The starts of the NUL-terminated strings in .rdata that hold `text`
// (the whole string, which may begin with a control character before it).
std::vector<std::uintptr_t> StringsHolding(const code::Code& code, const std::string& text) {
    std::vector<std::uintptr_t> out;
    const code::Range r = code.image().rdata;
    const auto* p = reinterpret_cast<const char*>(r.begin);
    const std::size_t n = text.size();
    for (std::uintptr_t o = 0; o + n + 1 <= r.end - r.begin; ++o) {
        if (std::memcmp(p + o, text.data(), n) != 0 || p[o + n] != '\0') continue;
        std::uintptr_t s = o;
        while (s > 0 && p[s - 1] != '\0' && static_cast<unsigned char>(p[s - 1]) < 0x20 && o - s < 4) --s;
        out.push_back(r.begin + s);
    }
    return out;
}

// Every 4-aligned dword in .rdata and .data that holds `value`.
std::vector<std::uintptr_t> PointersTo(const code::Code& code, std::uintptr_t value) {
    std::vector<std::uintptr_t> out;
    for (const code::Range& r : {code.image().rdata, code.image().data})
        for (std::uintptr_t at = (r.begin + 3) & ~std::uintptr_t{3}; at + 4 <= r.end; at += 4)
            if (U32(at) == value) out.push_back(at);
    return out;
}

// A script function's handler: the script function table's entries are
// {name, handler, developer}, so the dword after a pointer to the name.
std::uintptr_t ScriptHandler(const code::Code& code, const char* name, std::string& why) {
    std::set<std::uintptr_t> handlers;
    for (const std::uintptr_t s : code.Strings(name))
        for (const std::uintptr_t ref : PointersTo(code, s)) {
            const std::uintptr_t f = U32(ref + 4);
            if (code.image().text.Holds(f) && code.Starts(f)) handlers.insert(f);
        }
    if (handlers.size() != 1) {
        why = std::string("the script function \"") + name + "\" has " + std::to_string(handlers.size()) + " handlers in the script tables, not one";
        return 0;
    }
    return *handlers.begin();
}

// The globals a console variable is kept in: where its registration
// (`mov edi, name; ... call Dvar_Register...`) stores what the call returns.
std::set<std::uintptr_t> DvarGlobals(const code::Code& code, const char* name) {
    std::set<std::uintptr_t> globals;
    for (const std::uintptr_t s : code.Strings(name))
        for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(s))) {
            const Insn first = code::Decode(at).value();
            if (first.opcode != kMovEdiImm) continue;
            bool called = false;
            std::uintptr_t cur = code::Next(first);
            for (std::size_t i = 0; i < kAfterName; ++i) {
                const std::optional<Insn> next = code::Decode(cur);
                if (!next) break;
                const Insn& in = *next;
                if (code::Ret(in) || in.opcode == kJmp || in.opcode == kJmpShort) break;
                if (code::Call(in)) {
                    if (called) break;
                    called = true;
                } else if (called) {
                    if (const auto g = StoresEax(in); g && code.image().data.Holds(*g)) {
                        globals.insert(*g);
                        break;
                    }
                    const bool zeroes = (in.opcode == kXorRm || in.opcode == kXorReg) && in.mod == 3 && in.reg == code::kEax && in.rm == code::kEax;
                    if (Sets(in, code::kEax) || zeroes) break;
                }
                cur = code::Next(in);
            }
        }
    return globals;
}

// A variable registered twice (by the client and the client game) is the same
// dvar_t in both, so the first global is taken. The current value's offset is
// read off the code that loads the global and tests or loads a member of it.
Part<Dvar> FindDvar(const code::Code& code, const char* name) {
    Part<Dvar> out;
    const std::set<std::uintptr_t> globals = DvarGlobals(code, name);
    if (globals.empty()) {
        out.why = std::string("no registration of \"") + name + "\" stores its dvar in a global";
        return out;
    }
    Dvar d;
    d.global = *globals.begin();
    // What the code reads from the dvar_t: mov r,[global] then cmp/fld [r+X].
    std::map<std::int32_t, int> members;
    for (const std::uintptr_t g : globals)
        for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(g))) {
            const Insn load = code::Decode(at).value();
            const int reg = LoadsFrom(load, g);
            if (reg < 0) continue;
            const std::optional<Insn> next = code::Decode(code::Next(load));
            if (!next) continue;
            const Insn& use = *next;
            if (!use.HasMemory() || use.base != reg || use.index >= 0 || !use.has_disp) continue;
            const bool compares = (use.opcode == kAluImm8 || use.opcode == kAluByteImm || use.opcode == kAluImm32) && use.reg == kCmpSlash;
            const bool loadsFloat = use.opcode == kX87Single && use.reg == kFld;
            if (compares || loadsFloat) ++members[static_cast<std::int32_t>(use.disp)];
        }
    if (members.size() != 1) {
        out.why = std::string("the reads of \"") + name + "\" use " + std::to_string(members.size()) + " different members of it, not one";
        return out;
    }
    d.current = static_cast<std::uint32_t>(members.begin()->first);
    out.value = d;
    return out;
}

// The refdef's tangents of half the FOV: the one pair of floats stored to two
// places 4 bytes apart in the refdef before its origin (`fstp dword [a];
// fstp dword [a+4]`) after a read of cg_fov, or after a call to a function
// that reads it, before the next return or jump. The first stored is the
// horizontal one, as the refdef keeps them.
std::uintptr_t FindTangents(const code::Code& code, const Dvar& fov, std::uintptr_t refdef, std::uintptr_t origin) {
    std::set<std::uintptr_t> after, readers;
    for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(fov.global)))
        if (LoadsFrom(code::Decode(at).value(), fov.global) >= 0) {
            after.insert(at);
            if (const std::uintptr_t f = code.FunctionOf(at)) readers.insert(f);
        }
    for (const std::uintptr_t f : readers)
        for (const std::uintptr_t call : code.CallsTo(f)) after.insert(call);
    const auto storesGlobal = [&](const Insn& in) {
        if (in.opcode != kX87Single || in.reg != kFstp || !in.IsAbsolute()) return false;
        const std::uintptr_t at = static_cast<std::uint32_t>(in.disp);
        return at >= refdef && at + 4 <= origin;
    };
    std::set<std::uintptr_t> found;
    for (const std::uintptr_t at : after) {
        Insn prev = code::Decode(at).value();
        std::uintptr_t cur = code::Next(prev);
        for (std::size_t i = 0; i < kAfterFov; ++i) {
            const std::optional<Insn> next = code::Decode(cur);
            if (!next) break;
            const Insn& in = *next;
            if (code::Ret(in) || in.opcode == kJmp || in.opcode == kJmpShort) break;
            if (storesGlobal(prev) && storesGlobal(in) && static_cast<std::uint32_t>(in.disp) == static_cast<std::uint32_t>(prev.disp) + 4)
                found.insert(static_cast<std::uint32_t>(prev.disp));
            prev = in;
            cur = code::Next(in);
        }
    }
    if (found.size() != 1)
        throw std::runtime_error("the code that reads cg_fov stores " + std::to_string(found.size()) +
                                 " pairs of floats 4 bytes apart into the refdef before its origin, not one");
    return *found.begin();
}

// The address an instruction puts in a register or on the stack as a value:
// `mov r, imm32`, `push imm32` or `lea r, [abs]`.
std::optional<std::uint32_t> AddressLoaded(const Insn& in) {
    if (((in.opcode >= kMovRegImm && in.opcode < kMovRegImm + 8) || in.opcode == kPushImm32) && in.has_imm) return static_cast<std::uint32_t>(in.imm_raw);
    if (in.opcode == kLea && in.IsAbsolute()) return static_cast<std::uint32_t>(in.disp);
    return std::nullopt;
}

bool Branches(const Insn& in) {
    return code::Call(in) || code::Ret(in) || in.opcode == kJmp || in.opcode == kJmpShort || (in.opcode >= 0x70 && in.opcode <= 0x7F) || (in.map == 1 && in.opcode2 >= 0x80 && in.opcode2 <= 0x8F) ||
           (in.opcode == kGroup5 && (in.reg == 2 || in.reg == 4));
}

// The refdef's axes: wherever the game hands a call the origin's address, the
// other address past the origin it hands the same call, between the call and
// the branch or call before. Every such call hands the same one.
std::uintptr_t FindAxes(const code::Code& code, std::uintptr_t origin) {
    std::set<std::uintptr_t> found;
    for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(origin))) {
        const Insn site = code::Decode(at).value();
        if (AddressLoaded(site) != std::optional<std::uint32_t>(static_cast<std::uint32_t>(origin))) continue;
        std::vector<Insn> window;
        for (const Insn& in : code.Before(at, kBesideOrigin)) {
            if (Branches(in)) window.clear();
            else window.push_back(in);
        }
        bool called = false;
        std::uintptr_t cur = code::Next(site);
        for (std::size_t i = 0; i < kBesideOrigin; ++i) {
            const std::optional<Insn> next = code::Decode(cur);
            if (!next) break;
            const Insn& in = *next;
            if (code::Call(in)) {
                called = true;
                break;
            }
            if (Branches(in)) break;
            window.push_back(in);
            cur = code::Next(in);
        }
        if (!called) continue;
        for (const Insn& in : window)
            if (const auto a = AddressLoaded(in); a && *a > origin && *a <= origin + kAxesWithin) found.insert(*a);
    }
    if (found.size() != 1)
        throw std::runtime_error("the calls handed the refdef's origin (" + Hex(origin) + ") are handed " + std::to_string(found.size()) +
                                 " other addresses past it, not one (the view's axes)");
    if (*found.begin() < origin + 12) throw std::runtime_error("the view's axes (" + Hex(*found.begin()) + ") overlap the origin (" + Hex(origin) + ")");
    return *found.begin();
}

// The renderer's scene: R_RenderScene names its error text, and the one jump
// to it that is handed a global refdef in eax ends the client game's 3D draw.
Scene FindScene(const code::Code& code, const Dvar& fov) {
    std::set<std::uintptr_t> renderScenes;
    for (const std::uintptr_t s : StringsHolding(code, "R_RenderScene: NULL worldmodel"))
        for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(s)))
            if (const std::uintptr_t f = code.FunctionOf(at)) renderScenes.insert(f);
    if (renderScenes.size() != 1)
        throw std::runtime_error("R_RenderScene: its error text is named in " + std::to_string(renderScenes.size()) + " functions, not one");
    Scene scene;
    scene.renderScene = *renderScenes.begin();

    // Where it reads the origin: mov esi,eax; ... fld dword [esi+origin], the first.
    const std::vector<Insn> body = code.Body(scene.renderScene, kSceneBody);
    int refReg = -1;
    for (const Insn& in : body) {
        if (in.opcode == kMovStore && in.mod == 3 && in.reg == code::kEax) refReg = in.rm;
        else if (in.opcode == kMovLoad && in.mod == 3 && in.rm == code::kEax) refReg = in.reg;
        else if (refReg >= 0 && in.opcode == kX87Single && in.reg == kFld && in.HasMemory() && in.base == refReg && in.index < 0 && in.has_disp) {
            scene.origin = static_cast<std::uint32_t>(in.disp);
            break;
        }
    }
    if (!scene.origin) throw std::runtime_error("R_RenderScene (" + Hex(scene.renderScene) + ") reads no float from the refdef it is handed in eax");

    // The jump (or call) to it after `mov eax, global`, with nothing between
    // but x87 loads and stores to memory and the stack pointer's adjustment,
    // none of which can change eax.
    std::set<std::pair<std::uintptr_t, std::uintptr_t>> sites;
    code.Sweep(kBeforeJmp, [&](const std::vector<Insn>& w) {
        const Insn& last = w.back();
        if ((last.opcode != kJmp && !code::Call(last)) || last.target != scene.renderScene) return;
        for (auto it = w.rbegin() + 1; it != w.rend(); ++it) {
            if (it->opcode == kMovEaxImm && it->has_imm && code.image().data.Holds(static_cast<std::uint32_t>(it->imm_raw))) {
                sites.emplace(code.FunctionOf(last.rva), static_cast<std::uint32_t>(it->imm_raw));
                break;
            }
            const bool x87 = it->opcode >= kX87First && it->opcode <= kX87Last && it->mod != 3;
            const bool movesEsp = (it->opcode == kAluImm8 || it->opcode == kAluImm32) && it->mod == 3 && it->rm == code::kEsp;
            if (!x87 && !movesEsp) break;
        }
    });
    if (sites.size() != 1)
        throw std::runtime_error("R_RenderScene (" + Hex(scene.renderScene) + ") is handed a global refdef from " + std::to_string(sites.size()) +
                                 " places, not one");
    scene.drawActive = sites.begin()->first;
    scene.refdef = sites.begin()->second;
    if (!scene.drawActive) throw std::runtime_error("the jump to R_RenderScene is in no known function");

    const std::uintptr_t origin = scene.refdef + scene.origin;
    const std::uintptr_t tanX = FindTangents(code, fov, scene.refdef, origin);
    scene.tanX = static_cast<std::uint32_t>(tanX - scene.refdef);
    scene.tanY = scene.tanX + 4;
    scene.axes = static_cast<std::uint32_t>(FindAxes(code, origin) - scene.refdef);
    return scene;
}

// The function that tests cg_drawCrosshair is the client game's "should the
// crosshair be drawn" (handed the predicted player state); its one caller is
// the crosshair's draw, which places the crosshair with the first call after
// it that multiplies by -320 and -240 (the virtual screen's half width and
// height, negated). That draw puts the crosshair where the placement says only
// while cg_crosshairDynamic is on, and at the centre otherwise; it reads
// cg_crosshairDynamic itself, and is cdecl with one argument.
void FindCrosshair(const code::Code& code, const Part<Dvar>& drawCrosshair, Part<Crosshair>& out, std::uintptr_t& playerState) {
    if (!drawCrosshair.value) {
        out.why = "cg_drawCrosshair was not found: " + drawCrosshair.why;
        return;
    }
    std::set<std::uintptr_t> should;
    for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(drawCrosshair.value->global)))
        if (LoadsFrom(code::Decode(at).value(), drawCrosshair.value->global) >= 0)
            if (const std::uintptr_t f = code.FunctionOf(at)) should.insert(f);
    std::vector<std::uintptr_t> callers;
    for (const std::uintptr_t f : should)
        for (const std::uintptr_t c : code.CallsTo(f)) callers.push_back(c);
    if (callers.size() != 1) {
        out.why = "the functions that read cg_drawCrosshair are called from " + std::to_string(callers.size()) + " places, not one";
        return;
    }
    const std::uintptr_t site = callers.front();
    // push playerState; call should
    const std::optional<Insn> push = code.Previous(site);
    if (push && push->opcode == kPushImm32 && code.image().data.Holds(static_cast<std::uint32_t>(push->imm_raw))) playerState = static_cast<std::uint32_t>(push->imm_raw);
    std::uintptr_t cur = code::Next(code::Decode(site).value());
    for (std::size_t i = 0; i < kAfterTest; ++i) {
        const std::optional<Insn> next = code::Decode(cur);
        if (!next) break;
        const Insn& in = *next;
        if (code::Ret(in)) break;
        cur = code::Next(in);
        if (!code::Call(in)) continue;
        double sx = 0, sy = 0;
        for (const Insn& b : code.Body(in.target, kCalcBody)) {
            if (b.opcode != kX87Double || b.reg != kFmul || !b.IsAbsolute() || !code.image().rdata.Holds(static_cast<std::uint32_t>(b.disp))) continue;
            const double v = F64(static_cast<std::uint32_t>(b.disp));
            if (v == -320.0) sx = v;
            else if (v == -240.0) sy = v;
        }
        if (sx == 0 || sy == 0) continue;
        // Its detour runs it with the registers the caller set, then writes
        // through edi and esi, so those must be the outputs it is handed.
        const std::vector<Insn> calc = code.Body(in.target);
        if (!StoresFloatAt(calc, code::kEdi, 0) || !StoresFloatAt(calc, code::kEsi, 0) || !Keeps(calc, {code::kEdi, code::kEsi})) {
            out.why = "the crosshair's placement (" + Hex(in.target) + ") does not write x to the [edi] and y to the [esi] it is handed, with no stack arguments";
            return;
        }
        const std::uintptr_t draw = code.FunctionOf(site);
        const std::vector<std::uintptr_t> drawCalls = code.CallsTo(draw);
        if (drawCalls.size() != 1) {
            out.why = "the crosshair's draw (" + Hex(draw) + ") is called from " + std::to_string(drawCalls.size()) + " places, not one";
            return;
        }
        const std::optional<Insn> pop = code::Decode(code::Next(code::Decode(drawCalls.front()).value()));
        if (!(pop && pop->opcode == kAluImm8 && pop->reg == kAddSlash && pop->mod == 3 && pop->rm == code::kEsp && pop->imm == 4)) {
            out.why = "the call to the crosshair's draw (" + Hex(drawCalls.front()) + ") is not followed by popping its one argument";
            return;
        }
        const Part<Dvar> dynamic = FindDvar(code, "cg_crosshairDynamic");
        if (!dynamic.value) {
            out.why = "cg_crosshairDynamic was not found: " + dynamic.why;
            return;
        }
        bool readInDraw = false;
        for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(dynamic.value->global)))
            if (LoadsFrom(code::Decode(at).value(), dynamic.value->global) >= 0 && code.FunctionOf(at) == draw) readInDraw = true;
        if (!readInDraw) {
            out.why = "the crosshair's draw (" + Hex(draw) + ") does not read cg_crosshairDynamic";
            return;
        }
        out.value = Crosshair{in.target, sx, sy, draw, *dynamic.value};
        return;
    }
    out.why = "no call after the crosshair test (" + Hex(site) + ") scales by -320 and -240";
}

// The function the crosshair's draw is called from, when the one call to the
// 3D view's draw comes straight after a call to it.
void FindHudDraw(const code::Code& code, const Scene& scene, const Part<Crosshair>& crosshair, Part<std::uintptr_t>& out) {
    if (!crosshair.value) {
        out.why = "the crosshair's draw was not found: " + crosshair.why;
        return;
    }
    const std::uintptr_t hud = code.FunctionOf(code.CallsTo(crosshair.value->draw).front());
    if (const std::size_t calls = code.CallsTo(hud).size(); calls != 1) {
        out.why = "the HUD's draw (" + Hex(hud) + ") is called from " + std::to_string(calls) + " places, not one";
        return;
    }
    const std::vector<std::uintptr_t> drawActiveCalls = code.CallsTo(scene.drawActive);
    if (drawActiveCalls.size() != 1) {
        out.why = "the 3D view's draw (" + Hex(scene.drawActive) + ") is called from " + std::to_string(drawActiveCalls.size()) + " places, not one";
        return;
    }
    const std::optional<Insn> before = code.Previous(drawActiveCalls.front());
    if (!before || !code::Call(*before) || before->target != hud) {
        out.why = "the call to the 3D view's draw (" + Hex(drawActiveCalls.front()) + ") does not come straight after a call to the HUD's draw (" + Hex(hud) + ")";
        return;
    }
    out.value = hud;
}

void FindNamePopup(const code::Code& code, const Part<std::uintptr_t>& hudDraw, Part<NamePopup>& out) {
    if (!hudDraw.value) {
        out.why = "the HUD's draw was not found: " + hudDraw.why;
        return;
    }
    const std::set<std::uintptr_t> globals = DvarGlobals(code, "friendlyNameFontSize");
    if (globals.empty()) {
        out.why = "no registration of \"friendlyNameFontSize\" stores its dvar in a global";
        return;
    }
    std::set<std::uintptr_t> readers;
    for (const std::uintptr_t g : globals)
        for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(g)))
            if (LoadsFrom(code::Decode(at).value(), g) >= 0)
                if (const std::uintptr_t f = code.FunctionOf(at)) readers.insert(f);
    std::vector<NamePopup> found;
    for (const std::uintptr_t f : readers) {
        const std::vector<std::uintptr_t> calls = code.CallsTo(f);
        if (calls.size() != 1 || code.FunctionOf(calls.front()) != *hudDraw.value) continue;
        std::set<std::uintptr_t> texts;
        for (const Insn& in : code.Body(f)) {
            if (!code::Call(in)) continue;
            const std::optional<Insn> pop = code::Decode(code::Next(in));
            if (pop && pop->opcode == kAluImm8 && pop->reg == kAddSlash && pop->mod == 3 && pop->rm == code::kEsp && pop->imm == 0x2C)
                texts.insert(in.target);
        }
        if (texts.size() == 1) found.push_back({f, *texts.begin()});
    }
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " functions called from the HUD's draw read \"friendlyNameFontSize\" and draw text with one call that pops 0x2c bytes, not one";
        return;
    }
    out.value = found.front();
}

// "playerads": imul r,r,size; add r,entities; ... mov r2,[r+client]; fld dword [r2+ads].
struct EntityRead {
    std::uintptr_t entities = 0;
    std::uint32_t size = 0, client = 0, member = 0;
};
std::optional<EntityRead> ReadPlayerAds(const code::Code& code, std::uintptr_t handler) {
    EntityRead e;
    int entReg = -1, clientReg = -1;
    const std::vector<Insn> b = code.Body(handler, kHandlerBody);
    for (std::size_t i = 0; i < b.size(); ++i) {
        const Insn& in = b[i];
        if (in.opcode == kImulImm32 && in.mod == 3 && in.has_imm && i + 1 < b.size()) {
            const Insn& add = b[i + 1];
            if (add.opcode == kAluImm32 && add.reg == kAddSlash && add.mod == 3 && add.rm == in.reg && code.image().data.Holds(static_cast<std::uint32_t>(add.imm_raw))) {
                e.size = static_cast<std::uint32_t>(in.imm_raw);
                e.entities = static_cast<std::uint32_t>(add.imm_raw);
                entReg = in.reg;
            }
        } else if (entReg >= 0 && in.opcode == kMovLoad && in.HasMemory() && in.base == entReg && in.index < 0 && in.has_disp) {
            e.client = static_cast<std::uint32_t>(in.disp);
            clientReg = in.reg;
        } else if (clientReg >= 0 && in.opcode == kX87Single && in.reg == kFld && in.HasMemory() && in.base == clientReg && in.has_disp) {
            e.member = static_cast<std::uint32_t>(in.disp);
            return e;
        }
    }
    return std::nullopt;
}

// "isalive": cmp dword [r+health], 0; jg.
std::optional<std::uint32_t> ReadIsAlive(const code::Code& code, std::uintptr_t handler) {
    std::set<std::uint32_t> found;
    const std::vector<Insn> b = code.Body(handler, kHandlerBody);
    for (std::size_t i = 0; i + 1 < b.size(); ++i)
        if (b[i].opcode == kAluImm8 && b[i].reg == kCmpSlash && b[i].HasMemory() && b[i].index < 0 && b[i].has_disp && b[i].imm == 0 && b[i + 1].opcode == kJg)
            found.insert(static_cast<std::uint32_t>(b[i].disp));
    if (found.size() != 1) return std::nullopt;
    return *found.begin();
}

bool Pushes(const Insn& in) {
    return in.opcode == kPushImm32 || in.opcode == kPushImm8 || (in.opcode >= kPushReg && in.opcode <= kPushReg + 7) || (in.opcode == kGroup5 && in.reg == kPushSlash);
}

// A trace call in a script handler: the pushes since the call before it, the
// `mov eax, zero`, the `lea edi, [esp+results]` and the call. `edi` is the
// value of the handler's first `mov edi, imm`, for a mask pushed from edi.
struct TraceCall {
    std::uintptr_t at = 0, target = 0, zero = 0, skip = 0;
    std::vector<Insn> pushes;
    std::optional<std::uint32_t> edi;
    // [esp+n] in the lea, and how many of the pushes came before it.
    std::optional<std::pair<std::int32_t, std::size_t>> results;
};
std::vector<TraceCall> TraceCalls(const code::Code& code, std::uintptr_t handler) {
    std::vector<TraceCall> out;
    const std::vector<Insn> b = code.Body(handler, kHandlerBody);
    std::vector<Insn> pushes;
    std::optional<std::uint32_t> edi, eax;
    std::optional<std::pair<std::int32_t, std::size_t>> results;
    std::uintptr_t lastCall = 0;
    for (const Insn& in : b) {
        // The first: "bullettrace" sets the mask with characters, then swaps
        // in the one without when its caller asks for no characters.
        if (in.opcode == kMovEdiImm && in.has_imm && !edi) edi = static_cast<std::uint32_t>(in.imm_raw);
        if (in.opcode == kMovEaxImm && in.has_imm) eax = static_cast<std::uint32_t>(in.imm_raw);
        else if (in.has_modrm && in.mod == 3 && in.reg == code::kEax && in.opcode == kMovLoad) eax.reset();
        if (in.opcode == kLea && in.reg == code::kEdi && in.HasMemory() && in.base == code::kEsp && in.index < 0)
            results.emplace(static_cast<std::int32_t>(in.disp), pushes.size());
        else if (Sets(in, code::kEdi)) results.reset();
        if (Pushes(in)) pushes.push_back(in);
        if (!code::Call(in)) continue;
        if (pushes.size() == 8 && eax && code.image().rdata.Holds(*eax))
            out.push_back({in.rva, in.target, *eax, lastCall, pushes, edi, results});
        pushes.clear();
        eax.reset();
        results.reset();
        lastCall = in.target;
    }
    return out;
}

// What a handler reads of the trace's results after the call: the first float
// it reads from them (loaded, or taken into an x87 sum, product or compare),
// and the places past their start whose address it takes.
// esp is placed by the pushes still pending at each instruction: the trace
// call's own until they are popped, then each call's arguments until they are
// popped; a branch target starts with none pending. Read up to the first
// return, or until the frame is let go.
struct ResultReads {
    std::optional<std::int32_t> firstFloat;
    std::set<std::int32_t> addressesPast;
};
ResultReads ReadResults(const code::Code& code, std::uintptr_t handler, const TraceCall& call) {
    const std::vector<Insn> b = code.Body(handler);
    std::set<std::uintptr_t> targets;
    for (const Insn& in : b)
        if (in.target && !code::Call(in)) targets.insert(in.target);
    ResultReads out;
    std::int32_t pending = static_cast<std::int32_t>(call.pushes.size());
    // Where the results start relative to esp with nothing pending.
    const std::int32_t start = call.results->first - 4 * static_cast<std::int32_t>(call.results->second);
    bool after = false;
    for (const Insn& in : b) {
        if (!after) {
            after = in.rva == call.at;
            continue;
        }
        if (code::Ret(in)) break;
        if (targets.count(in.rva)) pending = 0;
        if (in.HasMemory() && in.base == code::kEsp && in.index < 0) {
            const std::int32_t at = static_cast<std::int32_t>(in.disp) - 4 * pending - start;
            const bool readsFloat = (in.opcode == kX87Single && in.reg == kFld) || in.opcode == kX87First;
            if (readsFloat && at >= 0 && !out.firstFloat) out.firstFloat = at;
            if (in.opcode == kLea && at > 0) out.addressesPast.insert(at);
        }
        if (Pushes(in)) ++pending;
        else if (!in.has_modrm && in.opcode >= kPopReg && in.opcode < kPopReg + 8) --pending;
        else if ((in.opcode == kAluImm8 || in.opcode == kAluImm32) && in.mod == 3 && in.rm == code::kEsp && (in.reg == kAddSlash || in.reg == kSubSlash))
            pending += (in.reg == kAddSlash ? -1 : 1) * (static_cast<std::int32_t>(in.opcode == kAluImm32 ? static_cast<std::uint32_t>(in.imm_raw) : static_cast<std::uint32_t>(in.imm)) / 4);
        if (pending < 0) break;
    }
    return out;
}

// The skip builder's shape: cmp edx, imm32; mov [ecx], edx.
bool IsSkipBuilder(const code::Code& code, std::uintptr_t f) {
    const std::vector<Insn> b = code.Body(f, kSkipBuilderBody);
    return b.size() >= 2 && b[0].opcode == kAluImm32 && b[0].reg == kCmpSlash && b[0].mod == 3 && b[0].rm == code::kEdx && b[1].opcode == kMovStore &&
           b[1].HasMemory() && b[1].base == code::kEcx && b[1].reg == code::kEdx && !b[1].has_disp;
}

std::optional<std::uint32_t> PushedValue(const Insn& push, const std::optional<std::uint32_t>& edi) {
    if (push.opcode == kPushImm32) return static_cast<std::uint32_t>(push.imm_raw);
    if (push.opcode == kPushImm8) return static_cast<std::uint32_t>(push.imm);
    if (push.opcode == kPushReg + code::kEdi) return edi;
    return std::nullopt;
}

// The sights and the player's entity, both read through "playerads"'s walk of
// the entity array; the sights' player state is the one the crosshair's test
// is handed (`playerState`, 0 when it was not found).
void FindSightsAndLife(const code::Code& code, std::uintptr_t playerState, const Part<Crosshair>& crosshair, Part<Sights>& sights,
                       Part<Life>& life) {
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
    if (!playerState)
        sights.why = crosshair.why.empty() ? "the crosshair's test is not handed the predicted player state as an address"
                                           : "the predicted player state was not found beside the crosshair's test: " + crosshair.why;
    else sights.value = Sights{playerState, adsRead->member};
    const std::uintptr_t alive = ScriptHandler(code, "isalive", why);
    const std::optional<std::uint32_t> health = alive ? ReadIsAlive(code, alive) : std::nullopt;
    if (!alive) life.why = why;
    else if (!health) life.why = "\"isalive\" (" + Hex(alive) + ") does not test one health member above 0";
    else life.value = Life{adsRead->entities, adsRead->size, adsRead->client, *health};
}

void FindTrace(const code::Code& code, Part<Trace>& out) {
    std::string why;
    const std::uintptr_t bullet = ScriptHandler(code, "bullettrace", why);
    const std::uintptr_t physics = bullet ? ScriptHandler(code, "physicstrace", why) : 0;
    if (!bullet || !physics) {
        out.why = why;
        return;
    }
    const std::vector<TraceCall> a = TraceCalls(code, bullet), b = TraceCalls(code, physics);
    std::vector<std::pair<TraceCall, TraceCall>> both;
    for (const TraceCall& x : a)
        for (const TraceCall& y : b)
            if (x.target == y.target && x.zero == y.zero) both.emplace_back(x, y);
    if (both.size() != 1) {
        out.why = "\"bullettrace\" and \"physicstrace\" share " + std::to_string(both.size()) + " trace calls, not one";
        return;
    }
    const TraceCall& bt = both.front().first;
    if (!IsSkipBuilder(code, bt.skip)) {
        out.why = "the call before \"bullettrace\"'s trace (" + Hex(bt.skip) + ") does not build a skip record";
        return;
    }
    Trace t;
    t.trace = bt.target;
    t.zero = bt.zero;
    t.skip = bt.skip;
    // Pushed right to left: flags 3, 2, 1, mask, then the skip, end, maxs and start.
    const auto value = [](const TraceCall& c, int i) { return PushedValue(c.pushes[static_cast<std::size_t>(i)], c.edi); };
    const auto mask = value(bt, 3);
    if (!mask) {
        out.why = "\"bullettrace\"'s contents mask is not pushed as a value";
        return;
    }
    t.mask = *mask;
    // A line: the zero vector as the box's maxs as well as its mins (eax).
    if (PushedValue(bt.pushes[6], bt.edi) != std::optional<std::uint32_t>(bt.zero)) {
        out.why = "\"bullettrace\" does not pass its zero vector (" + Hex(bt.zero) + ") as the box's maxs as well as its mins";
        return;
    }
    for (int i = 0; i < 3; ++i)
        if (reinterpret_cast<const float*>(bt.zero)[i] != 0.0f) {
            out.why = "\"bullettrace\"'s box (" + Hex(bt.zero) + ") is not the zero vector";
            return;
        }
    for (int i = 0; i < 3; ++i) {
        const auto flag = value(bt, 2 - i);
        if (!flag || *flag > 1) {
            out.why = "\"bullettrace\"'s flags are not pushed as 0 or 1";
            return;
        }
        t.flags[i] = *flag;
    }
    // Both handlers read the fraction first, at the same place; "bullettrace"
    // alone hands on the normal, by its address.
    const TraceCall& pt = both.front().second;
    if (!bt.results || !pt.results) {
        out.why = "\"bullettrace\" or \"physicstrace\" does not hand its trace the results as [esp+n] in edi";
        return;
    }
    const ResultReads br = ReadResults(code, bullet, bt), pr = ReadResults(code, physics, pt);
    if (!br.firstFloat || br.firstFloat != pr.firstFloat) {
        out.why = "\"bullettrace\" and \"physicstrace\" do not first read the same float of the trace's results";
        return;
    }
    t.fraction = static_cast<std::uint32_t>(*br.firstFloat);
    std::set<std::int32_t> normals;
    for (const std::int32_t at : br.addressesPast)
        if (at > *br.firstFloat) normals.insert(at);
    if (normals.size() != 1) {
        out.why = "\"bullettrace\" hands on " + std::to_string(normals.size()) + " places in the trace's results past the fraction, not one (the normal)";
        return;
    }
    t.normal = static_cast<std::uint32_t>(*normals.begin());
    if (t.normal + 12 > kTraceResultsRoom) {
        out.why = "the trace's normal (+" + std::to_string(t.normal) + ") is past the room kept for its results";
        return;
    }
    out.value = t;
}

// The HUD's projection of a point in the world: the one function other than
// the crosshair's that divides by the refdef's two tangents (read from the
// refdef global itself), scales y by -240, x by an aspect global times 480,
// and writes the two to [edi] and [edi+4]. Each caller pops its one argument.
void FindHudProjection(const code::Code& code, const Scene& scene, const Part<Crosshair>& crosshair, Part<HudProjection>& out) {
    const std::uintptr_t tanX = scene.refdef + scene.tanX, tanY = scene.refdef + scene.tanY;
    std::set<std::uintptr_t> candidates;
    for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(tanY)))
        if (const std::uintptr_t f = code.FunctionOf(at); f && !(crosshair.value && f == crosshair.value->calc)) candidates.insert(f);
    std::vector<HudProjection> found;
    for (const std::uintptr_t f : candidates) {
        bool readsX = false, scalesY = false, writesX = false, writesY = false;
        std::uintptr_t aspect = 0;
        const std::vector<Insn> b = code.Body(f);
        for (std::size_t i = 0; i < b.size(); ++i) {
            const Insn& in = b[i];
            if (in.IsAbsolute() && static_cast<std::uint32_t>(in.disp) == tanX) readsX = true;
            if (in.opcode == kX87Double && in.reg == kFmul && in.IsAbsolute() && code.image().rdata.Holds(static_cast<std::uint32_t>(in.disp))) {
                const double v = F64(static_cast<std::uint32_t>(in.disp));
                if (v == -240.0) scalesY = true;
                if (v == 480.0 && i > 0 && b[i - 1].opcode == kX87Single && b[i - 1].reg == kFld && b[i - 1].IsAbsolute())
                    aspect = static_cast<std::uint32_t>(b[i - 1].disp);
            }
            if (in.opcode == kX87Single && in.reg == kFstp && in.HasMemory() && in.base == code::kEdi && in.index < 0) {
                if (in.disp == 0) writesX = true;
                else if (in.disp == 4) writesY = true;
            }
        }
        if (!readsX || !scalesY || !aspect || !writesX || !writesY || !Keeps(b, {code::kEdi})) continue;
        const std::vector<std::uintptr_t> calls = code.CallsTo(f);
        // cdecl with one argument: each caller pops 4 bytes within a few instructions.
        const bool popsOne = !calls.empty() && std::all_of(calls.begin(), calls.end(), [](std::uintptr_t c) {
            std::uintptr_t at = code::Next(code::Decode(c).value());
            for (std::size_t i = 0; i < kPopWithin; ++i, at = code::After(at)) {
                const std::optional<Insn> in = code::Decode(at);
                if (in && in->opcode == kAluImm8 && in->reg == kAddSlash && in->mod == 3 && in->rm == code::kEsp && in->imm == 4) return true;
            }
            return false;
        });
        if (popsOne) found.push_back({f, aspect});
    }
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " functions besides the crosshair's project through the refdef's tangents onto the HUD, not one";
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

    std::uintptr_t playerState = 0;
    const Part<Dvar> drawCrosshair = FindDvar(code, "cg_drawCrosshair");
    FindCrosshair(code, drawCrosshair, f.crosshair, playerState);

    FindSightsAndLife(code, playerState, f.crosshair, f.sights, f.life);
    FindTrace(code, f.trace);
    FindHudProjection(code, f.scene, f.crosshair, f.hud);
    FindHudDraw(code, f.scene, f.crosshair, f.hudDraw);
    FindNamePopup(code, f.hudDraw, f.namePopup);
    return f;
}

}  // namespace uht::iw::found
