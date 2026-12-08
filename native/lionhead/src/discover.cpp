// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

namespace uht::lionhead::found {
namespace {

using code::Insn;

constexpr unsigned kPushImm32 = 0x68;     // push imm32
constexpr unsigned kMovR32Imm32 = 0xB8;   // mov r32, imm32 (B8+r)
constexpr unsigned kMovRm32Imm32 = 0xC7;  // mov r/m32, imm32

std::string Hex(std::uintptr_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%08X", static_cast<unsigned>(v));
    return b;
}

[[noreturn]] void Fail(const std::string& what) { throw std::runtime_error(what); }

// The address an instruction reads or writes with no register in it: a
// [disp32] operand, or the moffs of A0-A3 (which the decoder gives as an
// immediate).
std::optional<std::uintptr_t> Abs(const Insn& in) {
    if (in.IsAbsolute()) return static_cast<std::uintptr_t>(static_cast<std::uint32_t>(in.disp));
    if (in.opcode >= 0xA0 && in.opcode <= 0xA3 && in.has_imm) return static_cast<std::uint32_t>(in.imm);
    return std::nullopt;
}

bool IsAt(const Insn& in, std::uintptr_t at) {
    const auto a = Abs(in);
    return a && *a == at;
}

// x87 by its opcode and the /reg of its memory operand.
bool X87Mem(const Insn& in, unsigned op, int reg) { return in.opcode == op && in.HasMemory() && in.reg == reg; }
bool FldAbs(const Insn& in) { return X87Mem(in, 0xD9, 0) && in.IsAbsolute(); }
bool FstpAbs(const Insn& in, std::uintptr_t at) { return X87Mem(in, 0xD9, 3) && IsAt(in, at); }
bool X87(const Insn& in) { return in.opcode >= 0xD8 && in.opcode <= 0xDF; }

// mov [abs], r32: the register stored, or -1.
int StoredReg(const Insn& in) {
    if (in.opcode == 0x89 && in.IsAbsolute()) return in.reg;
    if (in.opcode == 0xA3) return code::kEax;
    return -1;
}
// mov r32, [abs]: the register loaded, or -1.
int LoadedReg(const Insn& in) {
    if (in.opcode == 0x8B && in.IsAbsolute()) return in.reg;
    if (in.opcode == 0xA1) return code::kEax;
    return -1;
}

// The bytes of stack arguments a function's returns pop: 0 for ret, n for
// ret n. The returns are the ones its code reaches from its start, through
// its branches (a function's end is not marked, and the next one can follow
// it with no padding). Every one must agree, or it fails.
int StackPopped(const code::Code& code, std::uintptr_t function, const std::string& what) {
    constexpr std::size_t kMaxInsns = 20000;
    std::set<std::uintptr_t> seen;
    std::vector<std::uintptr_t> todo{function};
    int popped = -1;
    while (!todo.empty() && seen.size() < kMaxInsns) {
        std::uintptr_t at = todo.back();
        todo.pop_back();
        while (seen.insert(at).second) {
            if (!code.image().text.Holds(at)) Fail(what + " at " + Hex(function) + " runs out of the code to " + Hex(at));
            const std::optional<Insn> decoded = code::Decode(at);
            if (!decoded) Fail(what + " at " + Hex(function) + " does not decode at " + Hex(at));
            const Insn& in = *decoded;
            if (code::Ret(in)) {
                const int n = in.opcode == 0xC2 ? static_cast<int>(in.imm_raw) : 0;
                if (popped >= 0 && popped != n)
                    Fail(what + " at " + Hex(function) + " returns both with ret " + std::to_string(popped) + " and ret " + std::to_string(n));
                popped = n;
                break;
            }
            // loop, loope, loopne and jecxz (E0-E3) branch as a jcc does.
            if (code::ConditionalJump(in) || (in.opcode >= 0xE0 && in.opcode <= 0xE3)) todo.push_back(in.target);
            if (code::Jump(in)) {
                at = in.target;
                continue;
            }
            // An indirect jump (a switch's table, or a tail call) ends the path here.
            if (code::IndirectJump(in)) break;
            at += in.len;
        }
    }
    if (popped < 0) Fail(what + " at " + Hex(function) + " reaches no return");
    return popped;
}

// The function must pop this many bytes of stack arguments, as the detour that stands in for it does.
void RequirePops(const code::Code& code, std::uintptr_t function, int bytes, const std::string& what) {
    if (const int n = StackPopped(code, function, what); n != bytes)
        Fail(what + " at " + Hex(function) + " pops " + std::to_string(n) + " bytes of arguments, not " + std::to_string(bytes));
}

bool Branches(const Insn& in) {
    return code::Call(in) || code::Ret(in) || code::Jump(in) || code::ConditionalJump(in) || code::IndirectCall(in) || code::IndirectJump(in);
}

// The mov r, imm32 that last set ecx and edx before the last instruction of
// `window`, a call; nothing for a register some other instruction set since.
struct FastArgs {
    std::optional<std::uint32_t> ecx, edx;
};
FastArgs ImmediateArgs(std::span<const Insn> window) {
    FastArgs out;
    bool decided[2] = {false, false};
    for (std::size_t i = window.size() - 1; i-- > 0;) {
        const Insn& in = window[i];
        if (Branches(in)) break;
        for (int k = 0; k < 2; ++k) {
            const int r = k == 0 ? code::kEcx : code::kEdx;
            if (decided[k]) continue;
            if (in.opcode == kMovR32Imm32 + r && in.has_imm) {
                (k == 0 ? out.ecx : out.edx) = static_cast<std::uint32_t>(in.imm);
                decided[k] = true;
            } else if (code::Writes(in, r)) {
                decided[k] = true;
            }
        }
        if (decided[0] && decided[1]) break;
    }
    return out;
}

bool StoresTo(const std::vector<Insn>& body, std::uintptr_t at) {
    for (const Insn& in : body)
        if (IsAt(in, at) && (StoredReg(in) >= 0 || X87Mem(in, 0xD9, 3) || X87Mem(in, 0xD9, 2) || in.opcode == kMovRm32Imm32)) return true;
    return false;
}

std::size_t IndexOf(const std::vector<Insn>& body, std::uintptr_t at) {
    for (std::size_t i = 0; i < body.size(); ++i)
        if (body[i].rva == at) return i;
    Fail("instruction " + Hex(at) + " is not in its function's body");
}

struct Builder {
    std::uintptr_t view = 0, scaleX = 0, scaleY = 0, mirror = 0, eye = 0;
};

// What one builder shows of the camera: the projection-scaled row 0 is
// fld [scaleY]; fld [scaleX]; fld [view]; fmul st(1); fstp [scaled], the
// first register copied out of [scaled] after the inverse is stored to the
// mirror, and the first register the builder stores is the eye's x.
Builder ReadBuilder(const code::Code& code, std::uintptr_t function, std::uintptr_t invertSite, std::uintptr_t scaled) {
    const std::vector<Insn> body = code.Body(function);
    Builder b;
    std::vector<const Insn*> chain;
    for (std::size_t i = 0; i < body.size() && chain.empty(); ++i) {
        if (!FstpAbs(body[i], scaled)) continue;
        for (std::size_t j = i; j-- > 0 && chain.size() < 4;)
            if (X87(body[j])) chain.push_back(&body[j]);
    }
    if (chain.size() < 4) Fail("builder " + Hex(function) + " has no x87 run before its store to the scaled view");
    const Insn& mul = *chain[0];
    if (!(mul.opcode == 0xD8 && mul.mod == 3 && mul.reg == 1 && mul.rm == 1) || !FldAbs(*chain[1]) || !FldAbs(*chain[2]) || !FldAbs(*chain[3]))
        Fail("builder " + Hex(function) + " does not scale the view's first row as fld, fld, fld, fmul st(1)");
    b.view = *Abs(*chain[1]);
    b.scaleX = *Abs(*chain[2]);
    b.scaleY = *Abs(*chain[3]);

    int loaded[8];
    std::fill(std::begin(loaded), std::end(loaded), 0);
    for (std::size_t i = IndexOf(body, invertSite) + 1; i < body.size() && !b.mirror; ++i) {
        const Insn& in = body[i];
        if (const int r = StoredReg(in); r >= 0 && loaded[r]) {
            b.mirror = *Abs(in);
            break;
        }
        const int l = LoadedReg(in);
        for (int r = 0; r < 8; ++r)
            if (r == l) loaded[r] = IsAt(in, scaled) ? 1 : 0;
            else if (code::Writes(in, r)) loaded[r] = 0;
    }
    if (!b.mirror) Fail("builder " + Hex(function) + " copies the scaled view nowhere after inverting it");

    for (const Insn& in : body)
        if (StoredReg(in) >= 0) {
            b.eye = *Abs(in);
            break;
        }
    if (!b.eye) Fail("builder " + Hex(function) + " stores no register to a global");
    return b;
}

// The address a direct call at `site` returns to.
std::uintptr_t ReturnOf(std::uintptr_t site) { return code::Next(code::Decode(site).value()); }

using InvertCall = std::tuple<std::uintptr_t, std::uintptr_t, std::uintptr_t>;  // (invert, out, in)

// Calls passing two globals in ecx and edx: (target, ecx, edx) -> call sites.
std::map<InvertCall, std::vector<std::uintptr_t>> CallsWithTwoGlobals(const code::Code& code) {
    const code::Image& image = code.image();
    std::map<InvertCall, std::vector<std::uintptr_t>> pairs;
    code.Sweep(16, [&](std::span<const Insn> w) {
        const Insn& call = w.back();
        if (!code::Call(call) || !image.text.Holds(call.target)) return;
        const FastArgs a = ImmediateArgs(w);
        if (!a.ecx || !a.edx || !image.data.Holds(*a.ecx) || !image.data.Holds(*a.edx)) return;
        pairs[{call.target, *a.ecx, *a.edx}].push_back(call.rva);
    });
    return pairs;
}

// The camera builders end by inverting the projection-scaled view they have
// just stored, into a global of its own: the one such call made from more
// than one function, each of which stores to the matrix it inverts. Sets the
// inverse, the scaled view and the invert, and gives back the two call sites.
std::vector<std::uintptr_t> FindInvert(const code::Code& code, Core& c) {
    std::map<InvertCall, std::vector<std::uintptr_t>> pairs = CallsWithTwoGlobals(code);
    std::vector<InvertCall> invertCalls;
    for (const auto& [key, sites] : pairs) {
        const auto& [target, out, in] = key;
        std::set<std::uintptr_t> functions;
        bool stores = true;
        for (const std::uintptr_t site : sites) {
            const std::uintptr_t f = code.FunctionOf(site);
            functions.insert(f);
            stores = stores && f && StoresTo(code.Body(f), in);
        }
        if (functions.size() >= 2 && functions.size() == sites.size() && stores) invertCalls.push_back(key);
    }
    if (invertCalls.size() != 1)
        Fail("expected one inverse of a stored view made by two camera builders, found " + std::to_string(invertCalls.size()));
    std::tie(c.invert, c.inverse, c.scaled) = invertCalls[0];
    std::vector<std::uintptr_t> sites = std::move(pairs[invertCalls[0]]);
    if (sites.size() != 2) Fail("expected two camera builders, found " + std::to_string(sites.size()));
    return sites;
}

// The two builders the invert is called from, told apart by their arguments,
// and the view, scales, mirror and eye they agree on.
void ReadBuilders(const code::Code& code, const std::vector<std::uintptr_t>& invertSites, Core& c) {
    Builder read[2];
    for (int i = 0; i < 2; ++i) {
        const std::uintptr_t f = code.FunctionOf(invertSites[i]);
        read[i] = ReadBuilder(code, f, invertSites[i], c.scaled);
        // Both are __fastcall: (from, to) in registers, and the scripted one's rotation on the stack.
        const int popped = StackPopped(code, f, "a camera builder");
        if (popped == 4) c.buildScripted = f;
        else if (popped == 0) c.build = f;
    }
    if (!c.build || !c.buildScripted) Fail("the two camera builders do not take two and three arguments");
    if (read[0].view != read[1].view || read[0].scaleX != read[1].scaleX || read[0].scaleY != read[1].scaleY ||
        read[0].mirror != read[1].mirror || read[0].eye != read[1].eye)
        Fail("the two camera builders disagree on the view, its scales, its mirror or the eye");
    c.view = read[0].view;
    c.scaleX = read[0].scaleX;
    c.scaleY = read[0].scaleY;
    c.mirror = read[0].mirror;
    c.eye = read[0].eye;
}

// Screen to world: the function that starts fild [ecx]; fsub [halfX];
// fmul [nearHalfX]; fdiv [halfX]; fild [ecx+4]; fsubr [halfY];
// fmul [nearHalfY]; fdiv [halfY]; fld [near], and adds the eye.
void FindScreenToWorld(const code::Code& code, Core& c) {
    std::set<std::uintptr_t> rays;
    for (const std::uintptr_t ref : code.Naming(static_cast<std::uint32_t>(c.eye))) {
        if (!FldAbs(code::Decode(ref).value())) continue;
        const std::uintptr_t f = code.FunctionOf(ref);
        const std::vector<Insn> b = code.Body(f, 12);
        if (b.size() < 9) continue;
        const auto m = [&](int i, unsigned op, int reg) { return X87Mem(b[i], op, reg) && b[i].IsAbsolute(); };
        if (!(b[0].opcode == 0xDB && b[0].HasMemory() && b[0].reg == 0 && b[0].base == code::kEcx && b[0].mod == 0)) continue;
        if (!(m(1, 0xD8, 4) && m(2, 0xD8, 1) && m(3, 0xD8, 6) && m(5, 0xD8, 5) && m(6, 0xD8, 1) && m(7, 0xD8, 6) && FldAbs(b[8])))
            continue;
        if (!(b[4].opcode == 0xDB && b[4].reg == 0 && b[4].base == code::kEcx && b[4].disp == 4)) continue;
        if (*Abs(b[1]) != *Abs(b[3]) || *Abs(b[5]) != *Abs(b[7])) continue;
        rays.insert(f);
        c.screenToWorld = f;
        c.halfX = *Abs(b[1]);
        c.nearHalfX = *Abs(b[2]);
        c.halfY = *Abs(b[5]);
        c.nearHalfY = *Abs(b[6]);
        c.nearPlane = *Abs(b[8]);
    }
    if (rays.size() != 1) Fail("expected one screen-to-world ray off the camera's eye, found " + std::to_string(rays.size()));
    RequirePops(code, c.screenToWorld, 4, "the screen-to-world ray");  // __fastcall, its depth on the stack
}

// The frame's world draw is the one function that prints the frame time.
std::uintptr_t FindWorldDraw(const code::Code& code) {
    const std::vector<std::uintptr_t> text = code.Strings("Time: %.1f");
    if (text.size() != 1) Fail("expected the string \"Time: %.1f\" once, found " + std::to_string(text.size()));
    std::set<std::uintptr_t> draws;
    for (const std::uintptr_t ref : code.Naming(static_cast<std::uint32_t>(text[0]))) {
        // The function found for the reference must reach it in its own body,
        // or the reference sits in code no known call starts.
        const std::uintptr_t f = code.FunctionOf(ref);
        bool reaches = false;
        for (const Insn& in : code.Body(f)) reaches = reaches || in.rva == ref;
        if (!reaches) Fail("the frame time is printed at " + Hex(ref) + ", outside the body of " + Hex(f) + ", the function before it");
        draws.insert(f);
    }
    if (draws.size() != 1 || code.CallsTo(*draws.begin()).empty())
        Fail("expected one called function to print the frame time, found " + std::to_string(draws.size()));
    RequirePops(code, *draws.begin(), 0, "the world draw");  // __thiscall, no arguments
    return *draws.begin();
}

// The 3D HUD saves the game's camera to globals of its own and builds one
// round the origin; a thunk (mov edx, target; mov ecx, eye; jmp build) builds
// the game's again from the saved copy. The HUD's builder is the function that
// calls build and stores to that saved eye.
std::vector<std::uintptr_t> FindHudBuilds(const code::Code& code, std::uintptr_t build) {
    const code::Image& image = code.image();
    std::set<std::uint32_t> saved;
    code.Sweep(3, [&](std::span<const Insn> w) {
        if (w.size() < 3 || w[2].opcode != 0xE9 || w[2].target != build) return;
        const FastArgs a = ImmediateArgs(w);
        if (a.ecx && a.edx && image.data.Holds(*a.ecx)) saved.insert(*a.ecx);
    });
    if (saved.size() != 1) Fail("expected one thunk building the camera from a saved eye, found " + std::to_string(saved.size()));
    std::set<std::uintptr_t> hud;
    std::vector<std::uintptr_t> returns;
    for (const std::uintptr_t site : code.CallsTo(build)) {
        const std::uintptr_t f = code.FunctionOf(site);
        if (StoresTo(code.Body(f), *saved.begin())) {
            hud.insert(f);
            returns.push_back(ReturnOf(site));
        }
    }
    if (hud.size() != 1) Fail("expected one function to save the camera and build its own, found " + std::to_string(hud.size()));
    return returns;
}

Core FindCore(const code::Code& code) {
    Core c;
    const std::vector<std::uintptr_t> invertSites = FindInvert(code, c);
    ReadBuilders(code, invertSites, c);
    FindScreenToWorld(code, c);
    c.worldDraw = FindWorldDraw(code);
    c.hudBuilds = FindHudBuilds(code, c.build);
    return c;
}

Pick FindPick(const code::Code& code, const Core& core) {
    // The per-frame pick copies the cursor's x and y to a snapshot just before
    // it casts the ray through it: mov r1, [x]; mov r2, [x+4]; mov [s+4], r2;
    // mov [s], r1; call screenToWorld.
    std::vector<Pick> found;
    for (const std::uintptr_t site : code.CallsTo(core.screenToWorld)) {
        const std::vector<Insn> w = code.Before(site, 12);
        std::uintptr_t from[8] = {};
        std::map<std::uintptr_t, std::uintptr_t> copies;  // source -> destination
        for (const Insn& in : w) {
            if (const int l = LoadedReg(in); l >= 0) {
                from[l] = *Abs(in);
                continue;
            }
            if (const int s = StoredReg(in); s >= 0 && from[s]) copies[from[s]] = *Abs(in);
            for (int r = 0; r < 8; ++r)
                if (code::Writes(in, r)) from[r] = 0;
        }
        for (const auto& [src, dst] : copies) {
            const auto y = copies.find(src + 4);
            if (y != copies.end() && y->second == dst + 4) found.push_back({code.FunctionOf(site), src, dst, ReturnOf(site)});
        }
    }
    if (found.size() != 1) Fail("expected one ray cast through a snapshot of the cursor, found " + std::to_string(found.size()));
    Pick p = found[0];
    // The object pick makes the scaled view the one it projects through
    // (mov [current], scaled) and takes a copy of the clean view (mov esi, view).
    std::set<std::uintptr_t> objects;
    for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(core.scaled))) {
        const std::uintptr_t f = code.FunctionOf(at);
        bool current = false, view = false;
        for (const Insn& in : code.Body(f)) {
            if (in.opcode == kMovRm32Imm32 && in.IsAbsolute() && in.has_imm && static_cast<std::uint32_t>(in.imm) == core.scaled) current = true;
            if (in.opcode == kMovR32Imm32 + code::kEsi && in.has_imm && static_cast<std::uint32_t>(in.imm) == core.view) view = true;
        }
        if (current && view) objects.insert(f);
    }
    if (objects.size() != 1) Fail("expected one object pick that projects through the scaled view, found " + std::to_string(objects.size()));
    p.objectPick = *objects.begin();
    RequirePops(code, p.objectPick, 0, "the object pick");  // __cdecl
    return p;
}

// The globals a function keeps a call's result in (mov [abs], eax after a
// call) from the instruction at `from` on.
void KeptResults(const std::vector<Insn>& body, std::size_t from, std::set<std::uintptr_t>& kept) {
    bool called = false;
    for (std::size_t i = from; i < body.size(); ++i) {
        const Insn& in = body[i];
        if (code::Call(in) || code::IndirectCall(in)) called = true;
        else if (called && StoredReg(in) == code::kEax) kept.insert(*Abs(in));
        else if (code::Writes(in, code::kEax)) called = false;
    }
}

NameBox FindNameBox(const code::Code& code, const Core& core) {
    // The box's texture is loaded from this file, and the loader keeps both
    // what it read and the texture made from it in globals of their own. The
    // box's setup is the one function that casts rays and reads every one of
    // them: the hand's other screen draws read the texture but not the file's
    // image.
    const std::vector<std::uintptr_t> text = code.Strings("data/textures/gatheringtext.raw");
    if (text.size() != 1) Fail("expected the name box's texture \"data/textures/gatheringtext.raw\" once, found " + std::to_string(text.size()));
    std::set<std::uintptr_t> loaders;
    std::set<std::uintptr_t> kept;
    for (const std::uintptr_t ref : code.Naming(static_cast<std::uint32_t>(text[0]))) {
        if (code::Decode(ref).value().opcode != kPushImm32) continue;
        const std::uintptr_t f = code.FunctionOf(ref);
        loaders.insert(f);
        const std::vector<Insn> body = code.Body(f);
        KeptResults(body, IndexOf(body, ref), kept);
    }
    if (loaders.size() != 1) Fail("expected one function to load the name box's texture, found " + std::to_string(loaders.size()));
    if (kept.size() != 2) Fail("expected the name box's texture loader to keep two results, found " + std::to_string(kept.size()));
    std::map<std::uintptr_t, std::vector<std::uintptr_t>> casters;  // function -> the returns of its rays
    for (const std::uintptr_t site : code.CallsTo(core.screenToWorld)) casters[code.FunctionOf(site)].push_back(ReturnOf(site));
    std::vector<NameBox> found;
    for (const auto& [f, returns] : casters) {
        std::set<std::uintptr_t> read;
        for (const Insn& in : code.Body(f))
            if (const auto a = Abs(in); a && kept.count(*a) && !StoresTo({in}, *a)) read.insert(*a);
        if (read == kept) found.push_back({f, returns});
    }
    if (found.size() != 1) Fail("expected one function to cast rays and read the name box's texture, found " + std::to_string(found.size()));
    return found[0];
}

CastBack FindCastBack(const code::Code& code, const Core& core) {
    // World to screen is the one called function that starts by loading the
    // scaled view's first number.
    std::set<std::uintptr_t> projects;
    for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(core.scaled)))
        if (FldAbs(code::Decode(at).value()) && !code.CallsTo(at).empty()) projects.insert(at);
    if (projects.size() != 1) Fail("expected one function to start by loading the scaled view, found " + std::to_string(projects.size()));
    CastBack c;
    c.project = *projects.begin();
    RequirePops(code, c.project, 8, "world to screen");  // __fastcall, y and the depth on the stack
    std::map<std::uintptr_t, std::uintptr_t> lastRay;  // function -> its last ray
    for (const std::uintptr_t site : code.CallsTo(core.screenToWorld)) {
        std::uintptr_t& last = lastRay[code.FunctionOf(site)];
        last = std::max(last, site);
    }
    for (const std::uintptr_t site : code.CallsTo(c.project)) {
        const auto ray = lastRay.find(code.FunctionOf(site));
        if (ray != lastRay.end() && site < ray->second) c.returns.push_back(ReturnOf(site));
    }
    if (c.returns.empty()) Fail("no function projects a point to the screen and then casts a ray");
    // The marker is the one that goes on, after its ray, to call another
    // function that projects: the label's draw, which can also follow the hand.
    std::set<std::uintptr_t> projecting, markers;
    for (const std::uintptr_t site : code.CallsTo(c.project)) projecting.insert(code.FunctionOf(site));
    std::set<std::uintptr_t> functions;
    for (const std::uintptr_t back : c.returns) functions.insert(code.FunctionOf(back));
    for (const std::uintptr_t f : functions) {
        std::uintptr_t ray = 0;
        for (const Insn& in : code.Body(f)) {
            if (!code::Call(in)) continue;
            if (in.target == core.screenToWorld) ray = code::Next(in);
            else if (ray && projecting.count(in.target)) {
                markers.insert(code::Next(in));
                c.label = in.target;
                c.markerRayReturn = ray;
                c.labelReturn = code::Next(in);
            }
        }
    }
    if (markers.size() != 1) Fail("expected one marker to draw a label after casting its pixel back, found " + std::to_string(markers.size()));
    RequirePops(code, c.label, 0, "the label's draw");  // __cdecl
    return c;
}

GestureGlow FindGestureGlow(const code::Code& code, const Core& core) {
    // A gesture's draw draws its ring through the 3D HUD's camera and then, as
    // its next call, has the glow's place on the screen cast into the world.
    constexpr int kToNextCall = 16;
    std::set<std::uintptr_t> rings;
    for (const std::uintptr_t back : core.hudBuilds)
        for (const std::uintptr_t site : code.CallsTo(code.FunctionOf(back))) rings.insert(code.FunctionOf(site));
    std::map<std::uintptr_t, std::vector<std::uintptr_t>> casters;  // function -> the returns of its rays
    for (const std::uintptr_t site : code.CallsTo(core.screenToWorld)) casters[code.FunctionOf(site)].push_back(ReturnOf(site));
    std::map<std::uintptr_t, std::vector<std::uintptr_t>> found;
    for (const std::uintptr_t ring : rings)
        for (const std::uintptr_t site : code.CallsTo(ring)) {
            std::uintptr_t at = ReturnOf(site);
            for (int i = 0; i < kToNextCall; ++i) {
                const std::optional<Insn> in = code::Decode(at);
                if (!in) break;
                if (code::Call(*in)) {
                    if (const auto caster = casters.find(in->target); caster != casters.end()) found.insert(*caster);
                    break;
                }
                if (Branches(*in)) break;
                at += in->len;
            }
        }
    if (found.size() != 1) Fail("expected one function to cast the glow's place after a gesture's ring is drawn, found " + std::to_string(found.size()));
    return {found.begin()->first, found.begin()->second};
}

Sea FindSea(const code::Code& code, const Core& core) {
    // The sea is drawn from rays cast through a grid of screen points, as
    // pretransformed vertices with diffuse, specular and one texture.
    constexpr std::uint32_t kSeaVertexFormat = 0x1C4;  // D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1
    std::set<std::uintptr_t> seas;
    for (const std::uintptr_t site : code.CallsTo(core.screenToWorld)) {
        const std::uintptr_t f = code.FunctionOf(site);
        for (const Insn& in : code.Body(f))
            if (in.opcode == kPushImm32 && static_cast<std::uint32_t>(in.imm) == kSeaVertexFormat) seas.insert(f);
    }
    if (seas.size() != 1) Fail("expected one function to cast rays and draw pretransformed vertices, found " + std::to_string(seas.size()));
    RequirePops(code, *seas.begin(), 0, "the sea's draw");  // __thiscall, no arguments
    return {*seas.begin()};
}

// The land's height lookup starts by checking both map coordinates (the words
// at +2 and +6 of esi, the 16.16 positions' whole cells) against the map's
// size in cells.
bool IsLandHeight(const std::vector<Insn>& start) {
    constexpr std::uint32_t kMapCells = 512;
    int mapChecks = 0;
    bool x = false, z = false;
    for (const Insn& in : start) {
        const bool cmpReg = in.opcode == 0x81 && in.mod == 3 && in.reg == 7 && in.has_imm && static_cast<std::uint32_t>(in.imm) == kMapCells;  // cmp r32, imm32
        const bool cmpEax = in.opcode == 0x3D && static_cast<std::uint32_t>(in.imm) == kMapCells;  // cmp eax, imm32
        if (cmpReg || cmpEax) ++mapChecks;
        if (in.opcode == 0x8B && in.HasMemory() && in.base == code::kEsi && in.index < 0 && in.disp == 2) x = true;
        if (in.opcode == 0x8B && in.HasMemory() && in.base == code::kEsi && in.index < 0 && in.disp == 6) z = true;
    }
    return mapChecks >= 2 && x && z;
}

// A camera volume test starts at the list's head (mov ecx, [head]) and widens
// the first volume's radius (+0x18) by the camera's, round its centre (+0xC).
// The camera's radius, or 0 when `start` is not one.
std::uintptr_t VolumeTestRadius(const std::vector<Insn>& start) {
    const bool head = !start.empty() && start[0].opcode == 0x8B && start[0].reg == code::kEcx && start[0].IsAbsolute();
    bool centre = false;
    std::uintptr_t loaded = 0, radius = 0;
    for (const Insn& in : start) {
        if (X87Mem(in, 0xD9, 0) && in.base == code::kEcx && in.disp == 0xC) centre = true;
        if (FldAbs(in)) loaded = *Abs(in);
        if (X87Mem(in, 0xD8, 0) && in.base == code::kEcx && in.disp == 0x18 && loaded) radius = loaded;
    }
    return head && centre ? radius : 0;
}

Land FindLand(const code::Code& code) {
    Land l;
    std::set<std::uintptr_t> heights, volumes;
    for (const std::uintptr_t f : code.CallTargets()) {
        const std::vector<Insn> start = code.Body(f, 14);
        if (IsLandHeight(start)) heights.insert(f);
        if (const std::uintptr_t radius = VolumeTestRadius(start)) {
            volumes.insert(f);
            l.cameraRadius = radius;
        }
    }
    if (heights.size() != 1) Fail("expected one land height lookup on the 512-cell map, found " + std::to_string(heights.size()));
    if (volumes.size() != 1) Fail("expected one camera volume test, found " + std::to_string(volumes.size()));
    l.height = *heights.begin();
    l.inVolume = *volumes.begin();
    RequirePops(code, l.height, 0, "the land's height");     // __fastcall, its one argument in ecx
    RequirePops(code, l.inVolume, 0, "the camera volume test");  // __cdecl
    return l;
}

// The active panel a screen's "is it up" function compares its own (+4 of
// esi) with: the last call before the compare is a getter, mov eax, [panel];
// ret. Nothing when `isUp` is not such a function.
std::optional<std::uintptr_t> ComparedPanel(const code::Code& code, std::uintptr_t isUp) {
    std::uintptr_t getter = 0, compared = 0;
    for (const Insn& u : code.Body(isUp, 8)) {
        if (code::Call(u)) getter = u.target;
        if (getter && (u.opcode == 0x2B || u.opcode == 0x3B) && u.reg == code::kEax && u.HasMemory() && u.base == code::kEsi && u.index < 0 &&
            u.disp == 4) {
            compared = getter;
            break;
        }
    }
    if (!compared) return std::nullopt;
    const std::vector<Insn> get = code.Body(code.Through(compared), 2);
    if (get.size() == 2 && LoadedReg(get[0]) == code::kEax && code::Ret(get[1])) return *Abs(get[0]);
    return std::nullopt;
}

Menu FindMenu(const code::Code& code) {
    // The main menu is one of the frontend's screens: a screen asks whether it
    // is the one up by calling a function that compares its own panel with the
    // active one.
    const std::vector<std::uintptr_t> vtables = code.Vtables(".?AVMainMenu@@");
    if (vtables.size() != 1) Fail("expected one MainMenu vtable, found " + std::to_string(vtables.size()));
    std::set<std::uintptr_t> panels;
    for (const std::uintptr_t entry : code.Entries(vtables[0]))
        for (const Insn& in : code.Body(code.Through(entry), 8))
            if (code::Call(in))
                if (const auto panel = ComparedPanel(code, in.target)) panels.insert(*panel);
    if (panels.size() != 1) Fail("expected the main menu's screen to compare its panel with one active panel, found " + std::to_string(panels.size()));
    return {*panels.begin()};
}

using ModeRead = std::tuple<std::uintptr_t, std::int32_t, std::int32_t, std::int32_t>;  // (game, camera, modeIndex, modes)

// The last complete read of the camera's mode in `w`:
//   mov ecx,[game]; call GetCamera (mov eax,[ecx+camera]; ret)
//   mov r,[eax+modeIndex] ... mov r2,[eax+r*4+modes]
std::optional<ModeRead> LastModeRead(const code::Code& code, const std::vector<Insn>& w) {
    std::optional<ModeRead> read;
    for (std::size_t i = 0; i + 1 < w.size(); ++i) {
        if (LoadedReg(w[i]) != code::kEcx || !code::Call(w[i + 1])) continue;
        const std::vector<Insn> get = code.Body(w[i + 1].target, 2);
        if (get.size() != 2 || get[0].opcode != 0x8B || get[0].reg != code::kEax || !get[0].HasMemory() || get[0].base != code::kEcx ||
            get[0].index >= 0 || !code::Ret(get[1]))
            continue;
        int indexReg = -1;
        std::int32_t modeIndex = 0;
        for (std::size_t j = i + 2; j < w.size(); ++j) {
            const Insn& in = w[j];
            if (code::Call(in)) break;
            if (in.opcode == 0x8B && in.HasMemory() && in.base == code::kEax && in.index < 0) {
                indexReg = in.reg;
                modeIndex = static_cast<std::int32_t>(in.disp);
            } else if (indexReg >= 0 && in.opcode == 0x8B && in.HasMemory() && in.base == code::kEax && in.index == indexReg && in.scale == 4) {
                read = ModeRead(*Abs(w[i]), static_cast<std::int32_t>(get[0].disp), modeIndex, static_cast<std::int32_t>(in.disp));
                break;
            }
        }
    }
    return read;
}

ScriptCamera FindScriptCamera(const code::Code& code) {
    // A script that drives the camera checks the camera's current mode is the
    // script's with a dynamic_cast to CameraModeScript, after reading the mode
    // (LastModeRead) and pushing the class's type descriptor. Every such site
    // must agree.
    ScriptCamera c;
    // Only the class's own vtables: no class derives from it (its base class
    // descriptor is in its own hierarchy alone on 1.42).
    c.scriptVtables = code.Vtables(".?AVCameraModeScript@@");
    if (c.scriptVtables.empty()) Fail("no CameraModeScript vtable");
    const std::vector<std::uintptr_t> types = code.TypeDescriptors(".?AVCameraModeScript@@");
    if (types.size() != 1) Fail("expected one CameraModeScript type descriptor, found " + std::to_string(types.size()));
    std::set<ModeRead> reads;
    int sites = 0;
    for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(types[0]))) {
        if (code::Decode(at).value().opcode != kPushImm32) continue;
        ++sites;
        if (const auto read = LastModeRead(code, code.Before(at, 30))) reads.insert(*read);
    }
    if (reads.size() != 1)
        Fail("expected the " + std::to_string(sites) + " casts to the script's camera mode to read the camera's mode one way, found " +
             std::to_string(reads.size()));
    std::tie(c.game, c.camera, c.modeIndex, c.modes) = *reads.begin();
    return c;
}

Multiplayer FindMultiplayer(const code::Code& code) {
    // The game asks its session with mov eax,[game]; mov ecx,[eax+session];
    // call [IsSinglePlayer]. Every site that reads the session off the game
    // pointer must agree.
    Multiplayer m;
    m.isSinglePlayer = code.ImportSlot("LHMultiplayerR.dll", "?IsSinglePlayer@LHSession@@QAEHXZ");
    if (!m.isSinglePlayer) Fail("LHMultiplayerR.dll's LHSession::IsSinglePlayer is not imported");
    std::set<std::pair<std::uintptr_t, std::int32_t>> reads;
    for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(m.isSinglePlayer))) {
        const Insn call = code::Decode(at).value();
        if (!(code::IndirectCall(call) && IsAt(call, m.isSinglePlayer))) continue;
        const std::vector<Insn> w = code.Before(at, 2);
        if (w.size() != 2) continue;
        const Insn& loadGame = w[0];
        const Insn& loadSession = w[1];
        const int gameReg = LoadedReg(loadGame);
        if (gameReg < 0 || loadSession.opcode != 0x8B || loadSession.reg != code::kEcx || !loadSession.HasMemory() ||
            loadSession.base != gameReg || loadSession.index >= 0)
            continue;
        reads.emplace(*Abs(loadGame), static_cast<std::int32_t>(loadSession.disp));
    }
    if (reads.size() != 1) Fail("expected the game to read its session one way before IsSinglePlayer, found " + std::to_string(reads.size()));
    std::tie(m.game, m.session) = *reads.begin();
    // runblack.exe has LHSession's RTTI and a vtable of its own, which one of
    // its own functions writes into the object it builds (1.42: 0x0092B3E8).
    m.sessionVtables = code.Vtables(".?AVLHSession@@");
    if (m.sessionVtables.empty()) Fail("no LHSession vtable in the game's exe, so its own session cannot be told from freed memory");
    return m;
}

// The direct calls of a function, in order.
std::vector<Insn> DirectCalls(const std::vector<Insn>& body) {
    std::vector<Insn> calls;
    for (const Insn& in : body)
        if (code::Call(in)) calls.push_back(in);
    return calls;
}

// fild dword [abs].
bool FildAbs(const Insn& in) { return X87Mem(in, 0xDB, 0) && in.IsAbsolute(); }

// The mode switch is the one function that names the box it shows when the
// screen's depth is wrong, and it works on the screen object's own fields.
void FindSetMode(const code::Code& code, Display& d) {
    const std::vector<std::uintptr_t> text = code.Strings("Screen Depth Problem");
    if (text.size() != 1) Fail("expected the string \"Screen Depth Problem\" once, found " + std::to_string(text.size()));
    std::set<std::uintptr_t> modes;
    for (const std::uintptr_t ref : code.Naming(static_cast<std::uint32_t>(text[0]))) modes.insert(code.FunctionOf(ref));
    if (modes.size() != 1) Fail("expected one mode switch, found " + std::to_string(modes.size()));
    d.setMode = *modes.begin();
    RequirePops(code, d.setMode, 12, "the mode switch");
    std::set<std::int64_t> written, read;
    for (const Insn& in : code.Body(d.setMode)) {
        if (!in.HasMemory() || in.base != code::kEsi || in.index >= 0) continue;
        if (in.opcode == 0x89 || in.opcode == 0x88) written.insert(in.disp);
        if (in.opcode == 0x8B) read.insert(in.disp);
    }
    if (!written.count(Display::kWidth) || !written.count(Display::kHeight) || !written.count(Display::kDepth) || !read.count(Display::kDirectDraw) ||
        !read.count(Display::kWindowed))
        Fail("the mode switch does not keep the screen's size, depth, DirectDraw and window where they are expected");
}

// The mode switch ends by presenting twice, and the flip is the other function that presents.
void FindFlip(const code::Code& code, Display& d) {
    std::set<std::uintptr_t> presents, flips;
    const std::vector<Insn> calls = DirectCalls(code.Body(d.setMode));
    constexpr std::uintptr_t kClose = 16;
    for (std::size_t i = 1; i < calls.size(); ++i)
        if (calls[i].target == calls[i - 1].target && calls[i].rva - calls[i - 1].rva < kClose) presents.insert(calls[i].target);
    if (presents.size() != 1) Fail("expected the mode switch to present twice, found " + std::to_string(presents.size()) + " functions it calls twice running");
    for (const std::uintptr_t site : code.CallsTo(*presents.begin()))
        if (const std::uintptr_t f = code.FunctionOf(site); f != d.setMode) flips.insert(f);
    if (flips.size() != 1) Fail("expected one flip, found " + std::to_string(flips.size()));
    d.flip = *flips.begin();
    RequirePops(code, d.flip, 4, "the flip");
    std::set<std::uintptr_t> screens;
    for (const std::uintptr_t site : code.CallsTo(d.flip)) {
        std::vector<Insn> w = code.Before(site, 8);
        w.push_back(code::Decode(site).value());
        if (const FastArgs a = ImmediateArgs(w); a.ecx && code.image().data.Holds(*a.ecx)) screens.insert(*a.ecx);
    }
    if (screens.size() != 1) Fail("expected the flips to name one screen, found " + std::to_string(screens.size()));
    d.screen = *screens.begin();
}

// The switch between a window and the full screen: a call, setMode, then
// push lock; call; push 1; call remakeSprites; push lock; call; call placeScreen.
void FindToggle(const code::Code& code, Display& d) {
    constexpr int kBefore = 24, kAfter = 24;
    int toggles = 0;
    for (const std::uintptr_t site : code.CallsTo(d.setMode)) {
        const std::vector<Insn> before = DirectCalls(code.Before(site, kBefore));
        std::vector<std::uintptr_t> after, locks;
        std::uintptr_t at = ReturnOf(site);
        for (int i = 0; i < kAfter && after.size() < 2; ++i) {
            const std::optional<Insn> in = code::Decode(at);
            if (!in || code::Ret(*in)) break;
            if (code::Call(*in)) after.push_back(in->target);
            if (in->opcode == kPushImm32 && code.image().data.Holds(static_cast<std::uint32_t>(in->imm))) locks.push_back(static_cast<std::uint32_t>(in->imm));
            at += in->len;
        }
        if (before.empty() || after.size() != 2 || locks.size() != 2 || locks[0] != locks[1]) continue;
        ++toggles;
        d.dropSprites = before.back().target;
        d.remakeSprites = after[0];
        d.placeScreen = after[1];
        d.spriteLock = locks[0];
    }
    if (toggles != 1) Fail("expected one switch between a window and the full screen, found " + std::to_string(toggles));
    RequirePops(code, d.dropSprites, 0, "the sprites' drop");
    RequirePops(code, d.remakeSprites, 0, "the sprites' remaking");
    RequirePops(code, d.placeScreen, 0, "the screen's placing");
}

// The projection's size is set by the one function that stores the screen's
// half width, and the one function that calls is the FOV's. The bars of a
// cinematic are (height - width * 9/16): fild [height]; fild [width];
// fmul [9/16]; fsubp, the sizes the ones it stores.
void FindProjection(const code::Code& code, const Core& core, Display& d) {
    std::set<std::uintptr_t> sizes;
    for (const std::uintptr_t ref : code.Naming(static_cast<std::uint32_t>(core.halfX)))
        if (StoresTo({code::Decode(ref).value()}, core.halfX)) sizes.insert(code.FunctionOf(ref));
    if (sizes.size() != 1) Fail("expected one function to set the screen's half width, found " + std::to_string(sizes.size()));
    d.setSize = *sizes.begin();
    const std::vector<Insn> body = code.Body(d.setSize);
    const std::vector<Insn> calls = DirectCalls(body);
    if (calls.size() != 1) Fail("expected the screen's size to set the FOV alone, found " + std::to_string(calls.size()) + " calls");
    d.setFov = calls[0].target;
    RequirePops(code, d.setSize, 0, "the projection's size");
    RequirePops(code, d.setFov, 4, "the FOV");

    constexpr std::uint32_t kNineSixteenths = 0x3F100000;  // 0.5625f
    std::set<std::uintptr_t> constants;
    code.Sweep(4, [&](std::span<const Insn> w) {
        if (w.size() < 4 || !FildAbs(w[0]) || !FildAbs(w[1]) || !(X87Mem(w[2], 0xD8, 1) && w[2].IsAbsolute())) return;
        if (!(w[3].opcode == 0xDE && w[3].mod == 3 && w[3].reg == 5 && w[3].rm == 1)) return;
        if (!StoresTo(body, *Abs(w[0])) || !StoresTo(body, *Abs(w[1]))) return;
        const std::uintptr_t k = *Abs(w[2]);
        if (!code.image().rdata.Holds(k) || code::U32(k) != kNineSixteenths) return;
        constants.insert(k);
        d.barOperands.push_back(code::Next(w[2]) - sizeof(std::uint32_t));
    });
    if (constants.size() != 1) Fail("expected a cinematic's bars to be sized by one constant, found " + std::to_string(constants.size()));
    d.barConstant = *constants.begin();
}

// The sea's draw pushes its vertices just before their format. They are made
// by the function that stores a register to that pointer, and freed by the one
// that stores a zero.
void FindSeaStrip(const code::Code& code, const Sea& sea, Display& d) {
    constexpr std::uint32_t kSeaVertexFormat = 0x1C4;
    std::set<std::uintptr_t> vertices, makes, frees;
    for (const Insn& in : code.Body(sea.draw)) {
        if (in.opcode != kPushImm32 || static_cast<std::uint32_t>(in.imm) != kSeaVertexFormat) continue;
        const std::vector<Insn> w = code.Before(in.rva, 6);
        const int pushed = w.empty() || w.back().opcode < 0x50 || w.back().opcode > 0x57 ? -1 : static_cast<int>(w.back().opcode) - 0x50;
        for (std::size_t i = w.size(); pushed >= 0 && i-- > 0;)
            if (LoadedReg(w[i]) == pushed) {
                vertices.insert(*Abs(w[i]));
                break;
            }
    }
    if (vertices.size() != 1) Fail("expected the sea to draw one strip of vertices, found " + std::to_string(vertices.size()));
    for (const std::uintptr_t ref : code.Naming(static_cast<std::uint32_t>(*vertices.begin()))) {
        const Insn in = code::Decode(ref).value();
        if (StoredReg(in) >= 0) makes.insert(code.FunctionOf(ref));
        if (in.opcode == kMovRm32Imm32 && IsAt(in, *vertices.begin()) && in.imm == 0) frees.insert(code.FunctionOf(ref));
    }
    if (makes.size() != 1 || frees.size() != 1)
        Fail("expected one function to make the sea's strip and one to free it, found " + std::to_string(makes.size()) + " and " + std::to_string(frees.size()));
    d.seaMake = *makes.begin();
    d.seaFree = *frees.begin();
    RequirePops(code, d.seaMake, 0, "the sea strip's making");
    RequirePops(code, d.seaFree, 0, "the sea strip's freeing");
    // Its one call hands it the screen's height: mov cx, [height].
    const std::vector<std::uintptr_t> calls = code.CallsTo(d.seaMake);
    const std::vector<Insn> w = calls.size() == 1 ? code.Before(calls[0], 1) : std::vector<Insn>{};
    if (w.empty() || w.back().opcode != 0x8B || w.back().reg != code::kEcx || !IsAt(w.back(), d.screen + Display::kHeight))
        Fail("the sea's strip is not made for the screen's height");
}

// fdivr [800]; fstp [reg + x], in a function that reads the screen's width.
void FindDrag(const code::Code& code, Display& d) {
    constexpr std::uint32_t kEightHundred = 0x44480000;  // 800.0f
    int drags = 0;
    code.Sweep(2, [&](std::span<const Insn> w) {
        if (w.size() < 2 || !(X87Mem(w[0], 0xD8, 7) && w[0].IsAbsolute()) || !X87Mem(w[1], 0xD9, 3) || w[1].base < 0 || w[1].base == code::kEsp) return;
        const std::uintptr_t k = *Abs(w[0]);
        if (!code.image().rdata.Holds(k) || code::U32(k) != kEightHundred) return;
        bool width = false;
        for (const Insn& in : code.Before(w[0].rva, 8)) width = width || IsAt(in, d.screen + Display::kWidth);
        if (!width) return;
        ++drags;
        d.dragConstant = k;
        d.dragOperand = code::Next(w[0]) - sizeof(std::uint32_t);
    });
    if (drags != 1) Fail("expected the camera's drag to be sized by the screen's width once, found " + std::to_string(drags));
}

// The log line for a device with hardware transforms, and the 1 stored after it.
void FindHardwareTnl(const code::Code& code, Display& d) {
    const std::vector<std::uintptr_t> text = code.Strings("Support Hardware T'n'L.\n");
    if (text.size() != 1) Fail("expected the hardware transforms' log line once, found " + std::to_string(text.size()));
    std::set<std::uintptr_t> flags;
    for (const std::uintptr_t ref : code.Naming(static_cast<std::uint32_t>(text[0]))) {
        std::uintptr_t at = ref;
        for (int i = 0; i < 4; ++i) {
            const std::optional<Insn> in = code::Decode(at);
            if (!in) break;
            if (in->opcode == kMovRm32Imm32 && in->IsAbsolute() && in->imm == 1) flags.insert(*Abs(*in));
            at += in->len;
        }
    }
    if (flags.size() != 1) Fail("expected one flag for hardware transforms, found " + std::to_string(flags.size()));
    d.hardwareTnl = *flags.begin();
}

// The text's rectangle is worked out by a function that calls a bar's height
// (a function that starts with the bars' sum) and pops a pointer, and whose
// caller, updating the text, goes on to load the text from its object.
void FindText(const code::Code& code, Display& d) {
    std::set<std::uintptr_t> rects, returns;
    for (const std::uintptr_t operand : d.barOperands) {
        const std::uintptr_t f = code.FunctionOf(operand);
        if (const std::optional<Insn> first = code::Decode(f); !first || !FildAbs(*first)) continue;
        for (const std::uintptr_t site : code.CallsTo(f)) {
            const std::uintptr_t caller = code.FunctionOf(site);
            for (const Insn& in : code.Body(caller))
                if (in.opcode == 0xC2 && in.imm_raw == 4) rects.insert(caller);
        }
    }
    for (const std::uintptr_t rect : rects)
        for (const std::uintptr_t site : code.CallsTo(rect)) {
            const std::optional<Insn> next = code::Decode(ReturnOf(site));
            if (!next || next->opcode != 0x8B || !next->HasMemory() || next->base != code::kEsi || next->index >= 0 || next->disp != Display::kText) continue;
            returns.insert(ReturnOf(site));
            d.textRect = rect;
        }
    if (returns.size() != 1) Fail("expected one update of a cinematic's text, found " + std::to_string(returns.size()));
    d.textRectReturn = *returns.begin();
    RequirePops(code, d.textRect, 4, "the text's rectangle");
    // The text's making: fst [esi + height] and fstp [esi + full height], off the screen's height.
    std::set<std::uintptr_t> makes;
    for (const std::uintptr_t ref : code.Naming(static_cast<std::uint32_t>(d.screen + Display::kHeight))) {
        const std::uintptr_t f = code.FunctionOf(ref);
        bool height = false, full = false;
        for (const Insn& in : code.Body(f)) {
            height = height || (X87Mem(in, 0xD9, 2) && in.base == code::kEsi && in.disp == Display::kTextHeight);
            full = full || (X87Mem(in, 0xD9, 3) && in.base == code::kEsi && in.disp == Display::kTextFullHeight);
        }
        if (height && full) makes.insert(f);
    }
    if (makes.size() != 1) Fail("expected one function to size a cinematic's text, found " + std::to_string(makes.size()));
}

// Both read the screen's size. A picture is drawn as pretransformed vertices
// by a member taking seven arguments; a gesture's place starts fild [which];
// mov eax, [size].
void FindPlaces(const code::Code& code, Display& d) {
    constexpr std::uint32_t kPictureVertexFormat = 0x1C4;
    constexpr int kPictureArgs = 7 * 4;
    const std::uintptr_t size = d.screen + Display::kWidth;
    std::set<std::uintptr_t> readers, pictures, rects;
    for (const std::uintptr_t ref : code.Naming(static_cast<std::uint32_t>(size))) readers.insert(code.FunctionOf(ref));
    for (const std::uintptr_t f : readers) {
        const std::vector<Insn> body = code.Body(f);
        bool draws = false, seven = false;
        for (const Insn& in : body) {
            draws = draws || (in.opcode == kPushImm32 && static_cast<std::uint32_t>(in.imm) == kPictureVertexFormat);
            seven = seven || (in.opcode == 0xC2 && static_cast<int>(in.imm_raw) == kPictureArgs);
        }
        if (draws && seven) pictures.insert(f);
        if (body.size() > 1 && X87Mem(body[0], 0xDB, 0) && body[0].base == code::kEsp && body[0].disp == 4 && LoadedReg(body[1]) == code::kEax &&
            IsAt(body[1], size))
            rects.insert(f);
    }
    if (pictures.size() != 1) Fail("expected one picture draw, found " + std::to_string(pictures.size()));
    if (rects.size() != 1) Fail("expected one function to place a gesture, found " + std::to_string(rects.size()));
    d.picture = *pictures.begin();
    d.gestureRect = *rects.begin();
    RequirePops(code, d.picture, kPictureArgs, "the picture draw");
    RequirePops(code, d.gestureRect, 0, "a gesture's place");
}

Display FindDisplay(const code::Code& code, const Core& core, const Part<Sea>& sea) {
    if (!sea.value) Fail("the sea's draw was not found: " + sea.why);
    Display d;
    FindSetMode(code, d);
    FindFlip(code, d);
    FindToggle(code, d);
    FindProjection(code, core, d);
    FindSeaStrip(code, *sea.value, d);
    FindDrag(code, d);
    FindHardwareTnl(code, d);
    FindText(code, d);
    FindPlaces(code, d);
    return d;
}

template <class T, class F>
Part<T> Try(F&& find) {
    Part<T> p;
    try {
        p.value = find();
    } catch (const std::exception& e) {
        p.why = e.what();
    }
    return p;
}

Found g_found;

}  // namespace

Found Discover(const code::Code& code) {
    Found f;
    f.core = FindCore(code);
    f.pick = Try<Pick>([&] { return FindPick(code, f.core); });
    f.nameBox = Try<NameBox>([&] { return FindNameBox(code, f.core); });
    f.castBack = Try<CastBack>([&] { return FindCastBack(code, f.core); });
    f.gestureGlow = Try<GestureGlow>([&] { return FindGestureGlow(code, f.core); });
    f.sea = Try<Sea>([&] { return FindSea(code, f.core); });
    f.land = Try<Land>([&] { return FindLand(code); });
    f.menu = Try<Menu>([&] { return FindMenu(code); });
    f.scriptCamera = Try<ScriptCamera>([&] { return FindScriptCamera(code); });
    f.multiplayer = Try<Multiplayer>([&] { return FindMultiplayer(code); });
    f.display = Try<Display>([&] { return FindDisplay(code, f.core, f.sea); });
    return f;
}

const Found& Get() { return g_found; }
void Install(Found found) { g_found = std::move(found); }

}  // namespace uht::lionhead::found
