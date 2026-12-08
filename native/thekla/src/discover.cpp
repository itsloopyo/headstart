// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

#include "code.h"

namespace uht::thekla::found {
namespace {

namespace code = ::uht::exported::code;
using code::Insn;

constexpr int kRcx = 1, kRdx = 2, kRsp = 4, kR9 = 9;
// The HUD stores a sprite draw's fifth argument here, the first one past the
// four registers.
constexpr std::int64_t kFirstStackArgument = 0x20;
// How many calls after a texture's lookup its draw may be.
constexpr std::size_t kCallsToDraw = 3;
// The unproject reads the scale, two axes, the corner and the origin, 13 floats.
constexpr std::size_t kBasisFloats = 13;

std::string Hex(std::uintptr_t v) {
    char b[32];
    std::snprintf(b, sizeof(b), "0x%llX", static_cast<unsigned long long>(v));
    return b;
}

[[noreturn]] void Fail(const std::string& what) { throw std::runtime_error(what); }

struct At {
    std::uintptr_t at = 0;
    Insn in;
};

// The instructions of [part.begin, part.end), each handed to `f`, stepping
// over a switch's table of 32-bit offsets from the image base placed after a
// return or an unconditional jump (as native/kex-dark/src/discover.cpp Walk).
// Throws on code that does not decode. `f` returns false to stop.
template <class F>
void Walk(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::Range& part, F f) {
    for (std::uintptr_t a = part.begin; a < part.end;) {
        const Insn in = code::Decode(mem, a);
        if (in.error || in.len == 0) Fail("the code at " + Hex(a) + " does not decode");
        if (!f(a, in)) return;
        a += in.len;
        if (!(in.ret || (in.jump && !in.conditional))) continue;
        std::uintptr_t t = a;
        for (std::uint8_t pad = 0; t < part.end && mem.Get(t, pad) && (pad == 0x90 || pad == 0xCC);) ++t;
        const auto offsetAt = [&](std::uintptr_t at) {
            std::uint32_t offset = 0;
            return at + 4 <= part.end && mem.Get(at, offset) && map.base + offset >= part.begin && map.base + offset < part.end;
        };
        if (!offsetAt(t)) continue;
        while (offsetAt(t)) t += 4;
        a = t;
    }
}

// The instructions of every part of the function starting at `function`, in
// order, at most `limit` of them.
std::vector<At> Body(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function, std::size_t limit = 6000) {
    std::vector<At> out;
    for (const cameraunlock::memory::Range& part : codeMap.Parts(function)) {
        if (out.size() >= limit) break;
        Walk(mem, map, part, [&](std::uintptr_t a, const Insn& in) {
            out.push_back({a, in});
            return out.size() < limit;
        });
    }
    return out;
}

// A leaf function, which the unwind table does not cover: from `start` to its
// first return, at most `limit` instructions.
std::vector<At> Leaf(const cameraunlock::memory::Memory& mem, std::uintptr_t start, std::size_t limit) {
    std::vector<At> out;
    for (std::uintptr_t a = start; out.size() < limit;) {
        const Insn in = code::Decode(mem, a);
        if (in.error || in.len == 0) return {};
        out.push_back({a, in});
        if (in.ret) break;
        a += in.len;
    }
    return out;
}

struct Use {
    std::uintptr_t at = 0;
    std::uintptr_t function = 0;  // 0 in code no unwind entry covers
};

// The instructions in the module's code whose RIP-relative operand names
// `target` (as native/kex-dark/src/discover.cpp Uses).
std::vector<Use> Uses(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t target) {
    std::vector<Use> out;
    std::vector<std::uintptr_t> walked;
    for (const cameraunlock::memory::Range& r : map.code) {
        std::vector<std::uint8_t> bytes(r.end - r.begin);
        if (!mem.Read(r.begin, bytes.data(), bytes.size())) Fail("the code at " + Hex(r.begin) + " does not read");
        for (std::size_t i = 0; i + 4 <= bytes.size(); ++i) {
            std::int32_t rel;
            std::memcpy(&rel, bytes.data() + i, 4);
            const std::uintptr_t pos = r.begin + i;
            bool candidate = false;
            for (const int tail : {0, 1, 2, 4}) candidate = candidate || pos + 4 + tail + rel == target;
            if (!candidate) continue;
            const cameraunlock::memory::Range part = codeMap.PartAt(pos);
            if (part.begin == part.end) {
                for (std::uintptr_t back = 2; back <= 7 && back <= i; ++back) {
                    const Insn in = code::Decode(mem, pos - back);
                    if (!in.error && in.ripRelative && in.ripTarget == target && pos - back + in.len >= pos + 4) {
                        out.push_back({pos - back, 0});
                        break;
                    }
                }
                continue;
            }
            if (std::find(walked.begin(), walked.end(), part.begin) != walked.end()) continue;
            walked.push_back(part.begin);
            const std::uintptr_t function = codeMap.RootOf(pos);
            Walk(mem, map, part, [&](std::uintptr_t a, const Insn& in) {
                if (in.ripRelative && in.ripTarget == target) out.push_back({a, function});
                return true;
            });
        }
    }
    return out;
}

std::uintptr_t OneString(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const char* text) {
    const auto at = code::Strings(mem, map, text);
    if (at.size() != 1) Fail(std::string("\"") + text + "\" is in the image " + std::to_string(at.size()) + " times, not once");
    return at[0];
}

std::size_t IndexOf(const std::vector<At>& body, std::uintptr_t at) {
    for (std::size_t i = 0; i < body.size(); ++i)
        if (body[i].at == at) return i;
    Fail("the instruction at " + Hex(at) + " is not in the function read for it");
}

bool DirectCall(const Insn& in) { return in.call && in.branchTarget; }

// The instructions between the call at `k` and the direct call before it:
// the call's own argument setup.
std::vector<const Insn*> SetupOf(const std::vector<At>& body, std::size_t k) {
    std::vector<const Insn*> out;
    for (std::size_t j = k; j-- > 0;) {
        if (DirectCall(body[j].in)) break;
        out.push_back(&body[j].in);
    }
    return out;
}

bool Legacy(const Insn& in, int map, std::uint8_t opcode) { return !in.vex && in.map == map && in.opcode == opcode; }
// mov r64, [rip + x]
bool LoadsGlobalQ(const Insn& in) { return Legacy(in, 0, 0x8B) && in.rexW && in.ripRelative; }
bool Through(const Insn& in, int reg) { return in.Memory() && !in.ripRelative && in.base == reg && in.index < 0; }
// The SSE scalar and packed forms these readers know, by their prefix (pp) and opcode.
bool Sse(const Insn& in, std::uint8_t opcode, int pp) { return !in.vex && in.map == 1 && in.opcode == opcode && in.pp == pp; }
constexpr int kNone = 0, k66 = 1, kF3 = 2, kF2 = 3;
bool MovssLoad(const Insn& in) { return Sse(in, 0x10, kF3) && in.Memory(); }
// mov r32, imm32 into register `reg`
bool MovImm32(const Insn& in, int reg) { return !in.vex && in.map == 0 && (in.opcode & 0xF8) == 0xB8 && in.opreg == reg && !in.rexW && in.hasImm; }
// mov dword [rsp + disp], imm32
bool StoresStackImm(const Insn& in, std::int64_t disp) { return Legacy(in, 0, 0xC7) && Through(in, kRsp) && in.disp == disp && in.hasImm; }
// lea rcx, [base + disp] through a register
bool LeaRcx(const Insn& in) { return Legacy(in, 0, 0x8D) && in.reg == kRcx && in.Memory() && !in.ripRelative && in.index < 0; }

// The HUD's draw of one named texture: the code looks the texture up by name
// (the first call after naming it), then hands it to the sprite draw, the
// first call after that which passes arguments on the stack (a colour is
// packed by a call in between).
struct NamedDraw {
    std::uintptr_t function = 0, use = 0, lookup = 0, draw = 0, ret = 0;
};

std::vector<NamedDraw> NamedDraws(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, const char* name) {
    std::vector<NamedDraw> out;
    for (const Use& u : Uses(mem, map, codeMap, OneString(mem, map, name))) {
        if (!u.function) continue;
        const auto body = Body(mem, map, codeMap, u.function);
        NamedDraw d;
        d.function = u.function;
        d.use = u.at;
        std::size_t calls = 0;
        for (std::size_t k = IndexOf(body, u.at) + 1; k < body.size(); ++k) {
            const Insn& in = body[k].in;
            if (!DirectCall(in)) continue;
            if (!d.lookup) {
                d.lookup = in.branchTarget;
                continue;
            }
            const auto setup = SetupOf(body, k);
            const bool stackArgs = std::any_of(setup.begin(), setup.end(), [](const Insn* s) {
                return s->Memory() && Through(*s, kRsp) && s->disp == kFirstStackArgument &&
                       (Legacy(*s, 0, 0x89) || Legacy(*s, 0, 0xC7) || Sse(*s, 0x11, kF3));
            });
            if (in.branchTarget == d.lookup || ++calls > kCallsToDraw) break;
            if (stackArgs) {
                d.draw = in.branchTarget;
                d.ret = body[k].at + in.len;
                out.push_back(d);
                break;
            }
        }
    }
    return out;
}

// The function that draws the HUD's reticle and 2D cursor: the one function
// that looks up "UI_Objects_reticle" and "UI_Objects_cursor" and draws each
// with the same sprite draw.
struct HudDraws {
    NamedDraw reticle, cursor;
};

HudDraws FindHudDraws(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    const auto reticles = NamedDraws(mem, map, codeMap, "UI_Objects_reticle");
    const auto cursors = NamedDraws(mem, map, codeMap, "UI_Objects_cursor");
    if (reticles.size() != 1 || cursors.size() != 1)
        Fail("the game draws \"UI_Objects_reticle\" in " + std::to_string(reticles.size()) + " places and \"UI_Objects_cursor\" in " +
             std::to_string(cursors.size()) + ", not one each");
    const NamedDraw& r = reticles[0];
    const NamedDraw& c = cursors[0];
    if (r.function != c.function || r.draw != c.draw || r.lookup != c.lookup)
        Fail("the reticle and the cursor are drawn by different functions or calls (" + Hex(r.function) + ", " + Hex(c.function) + ")");
    return {r, c};
}

// The unproject: of the HUD function's calls, the one that loads the render
// camera from a global and reads the 13 floats of its basis through it.
std::pair<std::uintptr_t, std::uintptr_t> FindUnproject(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap,
                                                        std::uintptr_t hud) {
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> found;
    for (const std::uintptr_t f : code::DirectCalls(mem, codeMap, hud)) {
        const auto body = Body(mem, map, codeMap, f, 80);
        int reg = -1;
        std::uintptr_t global = 0;
        std::size_t floats = 0;
        for (const At& a : body) {
            if (reg < 0 && LoadsGlobalQ(a.in)) {
                reg = a.in.reg;
                global = a.in.ripTarget;
            } else if (reg >= 0 && Through(a.in, reg) && (MovssLoad(a.in) || Sse(a.in, 0x58, kF3) || Sse(a.in, 0x5C, kF3))) {
                ++floats;
            }
            if (a.in.ret) break;
        }
        if (floats == kBasisFloats) found.push_back({f, global});
    }
    if (found.size() != 1)
        Fail("the HUD function at " + Hex(hud) + " calls " + std::to_string(found.size()) +
             " functions that read a basis of 13 floats through a global, not the unproject's one");
    return found[0];
}

// The basis as the unproject reads it through the render camera: the scale
// first, then two axes of three floats (each scaled by the scale and 2 and
// multiplied by one of the UV's halves), the corner the axes are added to and
// the origin taken off the result. Which axis is u and which v is followed
// from the register each half of the UV is loaded into.
Basis ReadBasis(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t unproject) {
    constexpr int kUvU = -1, kUvV = -2, kUnknown = -3;
    std::array<std::int64_t, 32> tag;
    tag.fill(kUnknown);
    int reg = -1;
    Basis b;
    bool haveScale = false;
    std::vector<std::int64_t> loads, adds, subs, uFields, vFields;
    for (const At& a : Body(mem, map, codeMap, unproject, 80)) {
        const Insn& in = a.in;
        if (reg < 0 && LoadsGlobalQ(in)) {
            reg = in.reg;
            continue;
        }
        if (in.ret) break;
        if (reg < 0) continue;
        const bool regOperand = in.modrm && in.mod == 3;
        if (MovssLoad(in)) {
            if (Through(in, reg)) {
                if (!haveScale) {
                    b.scale = static_cast<std::int32_t>(in.disp);
                    haveScale = true;
                } else {
                    loads.push_back(in.disp);
                }
                tag[in.reg] = in.disp;
            } else if (Through(in, kRdx) && (in.disp == 0 || in.disp == 4)) {
                tag[in.reg] = in.disp == 0 ? kUvU : kUvV;
            } else {
                tag[in.reg] = kUnknown;
            }
        } else if (Sse(in, 0x58, kF3) && Through(in, reg)) {
            adds.push_back(in.disp);
        } else if (Sse(in, 0x5C, kF3) && Through(in, reg)) {
            subs.push_back(in.disp);
        } else if (Sse(in, 0x59, kF3) && regOperand && tag[in.reg] >= 0 && (tag[in.rm] == kUvU || tag[in.rm] == kUvV)) {
            (tag[in.rm] == kUvU ? uFields : vFields).push_back(tag[in.reg]);
        } else if (Sse(in, 0x28, kNone) && regOperand) {
            tag[in.reg] = tag[in.rm];
        }
    }
    const auto lowest = [](std::vector<std::int64_t> v) -> std::int32_t {
        if (v.size() != 3) return -1;
        std::sort(v.begin(), v.end());
        return v[1] == v[0] + 4 && v[2] == v[0] + 8 ? static_cast<std::int32_t>(v[0]) : -1;
    };
    b.corner = lowest(adds);
    b.origin = lowest(subs);
    b.axisU = lowest(uFields);
    b.axisV = lowest(vFields);
    if (!haveScale || loads.size() != 6 || b.corner < 0 || b.origin < 0 || b.axisU < 0 || b.axisV < 0)
        Fail("the unproject at " + Hex(unproject) + " does not read a scale, two axes, a corner and an origin through the render camera");
    return b;
}

// The main loop runs the simulation, the camera setup and then the refresh of
// the render camera, loaded from its global into rcx, back to back: call;
// call; mov rcx, [rip + render camera]; call. Every place that does so with
// the unproject's render camera must name the same three.
void FindMainLoop(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, Core& c) {
    std::vector<std::array<std::uintptr_t, 3>> found;
    for (const cameraunlock::memory::Range& r : map.code) {
        std::vector<std::uint8_t> bytes(r.end - r.begin);
        if (!mem.Read(r.begin, bytes.data(), bytes.size())) Fail("the code at " + Hex(r.begin) + " does not read");
        for (std::size_t i = 0; i + 22 <= bytes.size(); ++i) {
            if (bytes[i] != 0xE8 || bytes[i + 5] != 0xE8 || bytes[i + 10] != 0x48 || bytes[i + 11] != 0x8B || bytes[i + 12] != 0x0D ||
                bytes[i + 17] != 0xE8)
                continue;
            const auto rel = [&](std::size_t at) {
                std::int32_t v;
                std::memcpy(&v, bytes.data() + at, 4);
                return v;
            };
            const std::uintptr_t a = r.begin + i;
            if (a + 17 + rel(i + 13) != c.renderCamera) continue;
            const Insn mov = code::Decode(mem, a + 10);
            if (mov.error || !mov.ripRelative || mov.ripTarget != c.renderCamera || mov.reg != kRcx) continue;
            const std::array<std::uintptr_t, 3> calls{a + 5 + rel(i + 1), a + 10 + rel(i + 6), a + 22 + rel(i + 18)};
            if (std::find(found.begin(), found.end(), calls) == found.end()) found.push_back(calls);
        }
    }
    if (found.size() != 1)
        Fail(std::to_string(found.size()) + " ways of running two calls and then the refresh of the render camera at " +
             Hex(c.renderCamera) + " are found, not one");
    c.simulate = found[0][0];
    c.setup = found[0][1];
    c.refresh = found[0][2];
    if (!code::Calls(mem, codeMap, c.refresh, c.unproject))
        Fail("the render camera's refresh at " + Hex(c.refresh) + " does not call the unproject at " + Hex(c.unproject));
}

// The camera setup opens by copying the camera out: its eye (a movsd of the
// first two floats and a mov of the third) and its orientation (a movups),
// each from a global to the frame's camera state.
void FindCamera(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, Core& c) {
    std::vector<std::uintptr_t> eyeLoads, eyeStores, rotLoads, rotStores, thirdLoads, thirdStores;
    for (const At& a : Body(mem, map, codeMap, c.setup, 60)) {
        const Insn& in = a.in;
        if (in.call || in.ret) break;
        if (!in.ripRelative) continue;
        if (Sse(in, 0x10, kF2)) eyeLoads.push_back(in.ripTarget);
        else if (Sse(in, 0x11, kF2)) eyeStores.push_back(in.ripTarget);
        else if (Sse(in, 0x10, kNone)) rotLoads.push_back(in.ripTarget);
        else if (Sse(in, 0x11, kNone)) rotStores.push_back(in.ripTarget);
        else if (Legacy(in, 0, 0x8B) && !in.rexW) thirdLoads.push_back(in.ripTarget);
        else if (Legacy(in, 0, 0x89) && !in.rexW) thirdStores.push_back(in.ripTarget);
    }
    if (eyeLoads.size() != 1 || eyeStores.size() != 1 || rotLoads.size() != 1 || rotStores.size() != 1 || thirdLoads.size() != 1 ||
        thirdStores.size() != 1 || thirdLoads[0] != eyeLoads[0] + 8 || thirdStores[0] != eyeStores[0] + 8)
        Fail("the camera setup at " + Hex(c.setup) + " does not open by copying one eye and one orientation from globals");
    c.eye = eyeLoads[0];
    c.orientation = rotLoads[0];
}

// The FOV setting is registered by name: lea r8, [rip + setting]; lea rdx,
// [rip + "user_fov_vertical"]; then the register call.
std::vector<std::uintptr_t> FovSettings(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    std::vector<std::uintptr_t> settings;
    for (const Use& u : Uses(mem, map, codeMap, OneString(mem, map, "user_fov_vertical"))) {
        const Insn named = code::Decode(mem, u.at);
        if (!Legacy(named, 0, 0x8D) || named.reg != kRdx || !u.function) continue;
        const auto body = Body(mem, map, codeMap, u.function);
        const std::size_t k = IndexOf(body, u.at);
        for (std::size_t j = k; j-- > 0 && j + 3 >= k;)
            if (Legacy(body[j].in, 0, 0x8D) && body[j].in.reg == 8 && body[j].in.ripRelative) {
                if (std::find(settings.begin(), settings.end(), body[j].in.ripTarget) == settings.end()) settings.push_back(body[j].in.ripTarget);
                break;
            }
    }
    return settings;
}

// The getter the game asks for the setting is a leaf: movss xmm0,
// [altActive]; xorps xmm1, xmm1; comiss xmm0, xmm1; jbe L; movss xmm0,
// [altSetting]; ret; L: movss xmm0, [setting]; ret. Each as (altActive,
// altSetting).
std::vector<std::pair<std::uintptr_t, std::uintptr_t>> FovGetters(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap,
                                                                  std::uintptr_t setting) {
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> getters;
    for (const Use& u : Uses(mem, map, codeMap, setting)) {
        // In a leaf, which the unwind table does not cover, the use is read
        // back from its displacement and may start inside the movss's
        // prefix and opcode bytes: the movss is up to two bytes before.
        std::uintptr_t at = 0;
        for (std::uintptr_t back = 0; back <= 2 && !at; ++back) {
            const Insn load = code::Decode(mem, u.at - back);
            if (!load.error && MovssLoad(load) && load.ripRelative && load.ripTarget == setting && load.reg == 0 &&
                code::Decode(mem, u.at - back + load.len).ret)
                at = u.at - back;
        }
        if (!at) continue;
        for (std::uintptr_t start = at - 1; start + 48 > at; --start) {
            const auto seq = Leaf(mem, start, 8);
            if (seq.size() != 6 || seq[5].at + seq[5].in.len != at) continue;
            const Insn& alt = seq[0].in;
            const bool shape = MovssLoad(alt) && alt.ripRelative && alt.reg == 0 && Sse(seq[1].in, 0x57, kNone) &&
                               Sse(seq[2].in, 0x2F, kNone) && seq[3].in.conditional && seq[3].in.branchTarget == at &&
                               MovssLoad(seq[4].in) && seq[4].in.ripRelative && seq[4].in.reg == 0 && seq[5].in.ret;
            if (shape) {
                const std::pair<std::uintptr_t, std::uintptr_t> g{alt.ripTarget, seq[4].in.ripTarget};
                if (std::find(getters.begin(), getters.end(), g) == getters.end()) getters.push_back(g);
                break;
            }
        }
    }
    return getters;
}

// The projection's FOV is the refresh's one call to a function that
// compares the live FOV with 0, may load another FOV from a global in its
// place, and converts the result to radians (cvtss2sd, mulsd, cvtsd2ss).
std::vector<std::uintptr_t> FovProjections(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t refresh) {
    std::vector<std::uintptr_t> projections;
    for (const std::uintptr_t callee : code::DirectCalls(mem, codeMap, refresh)) {
        const auto body = Body(mem, map, codeMap, callee, 60);
        bool compares = false, replaces = false, widens = false, scales = false, narrows = false;
        for (const At& a : body) {
            const Insn& in = a.in;
            if (Sse(in, 0x2F, kNone)) compares = true;
            else if (compares && MovssLoad(in) && in.ripRelative && in.reg == 0) replaces = true;
            else if (Sse(in, 0x5A, kF3)) widens = true;
            else if (widens && Sse(in, 0x59, kF2) && in.ripRelative) scales = true;
            else if (scales && Sse(in, 0x5A, kF2)) narrows = true;
            if (in.ret) break;
        }
        if (compares && replaces && widens && scales && narrows) projections.push_back(callee);
    }
    return projections;
}

Part<Fov> FindFov(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, const Core& c) {
    Part<Fov> out;
    const std::vector<std::uintptr_t> settings = FovSettings(mem, map, codeMap);
    if (settings.size() != 1) {
        out.why = "\"user_fov_vertical\" is registered with " + std::to_string(settings.size()) + " globals, not one";
        return out;
    }
    Fov f;
    f.setting = settings[0];
    const auto getters = FovGetters(mem, map, codeMap, f.setting);
    if (getters.size() != 1) {
        out.why = std::to_string(getters.size()) + " getters answer the FOV setting or an alternate one, not one";
        return out;
    }
    f.altActive = getters[0].first;
    f.altSetting = getters[0].second;
    const std::vector<std::uintptr_t> projections = FovProjections(mem, map, codeMap, c.refresh);
    if (projections.size() != 1) {
        out.why = "the refresh at " + Hex(c.refresh) + " calls " + std::to_string(projections.size()) +
                  " functions that answer an FOV in radians, not one";
        return out;
    }
    f.projection = projections[0];
    out.value = f;
    return out;
}

// The circle round the cursor: of the HUD function's calls before it looks
// up the cursor's texture, the nearest that is handed a centre on the stack
// in rcx and its segment count as an immediate in r9d, to a function whose
// first instruction tests that count. The detour hands on only those four
// arguments, so a call of any other shape is not taken.
Part<Hud> FindHud(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, const HudDraws& d) {
    Part<Hud> out;
    Hud h;
    h.drawSprite = d.reticle.draw;
    h.reticleReturn = d.reticle.ret;
    h.cursorReturn = d.cursor.ret;
    const auto body = Body(mem, map, codeMap, d.cursor.function);
    for (std::size_t k = IndexOf(body, d.cursor.use); k-- > 0;) {
        if (!DirectCall(body[k].in)) continue;
        const auto setup = SetupOf(body, k);
        const auto has = [&](auto pred) { return std::any_of(setup.begin(), setup.end(), pred); };
        if (!has([](const Insn* s) { return MovImm32(*s, kR9); }) || !has([](const Insn* s) { return LeaRcx(*s); })) continue;
        const Insn first = code::Decode(mem, body[k].in.branchTarget);
        if (!first.error && Legacy(first, 0, 0x85) && first.mod == 3 && first.reg == kR9 && first.rm == kR9 && !first.rexW) {
            h.drawCircle = body[k].in.branchTarget;
            h.circleReturn = body[k].at + body[k].in.len;
            break;
        }
    }
    if (!h.drawCircle) {
        out.why = "the HUD function at " + Hex(d.cursor.function) + " draws no circle before the cursor";
        return out;
    }
    out.value = h;
    return out;
}

// Of the functions that call the unproject, the first function each calls
// after it.
std::vector<std::uintptr_t> RayHelpers(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, const Core& c) {
    std::vector<std::uintptr_t> helpers;
    for (const code::CallSite& s : code::CallSites(mem, map, codeMap, c.unproject)) {
        if (s.jump || !s.function) continue;
        const auto body = Body(mem, map, codeMap, s.function);
        for (std::size_t k = IndexOf(body, s.at) + 1; k < body.size(); ++k)
            if (DirectCall(body[k].in)) {
                if (std::find(helpers.begin(), helpers.end(), body[k].in.branchTarget) == helpers.end()) helpers.push_back(body[k].in.branchTarget);
                break;
            }
    }
    return helpers;
}

// Whether an instruction may write general register `reg`: it names it in
// its opcode's low bits, or as ModRM.reg of an opcode that writes its reg
// operand, or as a register ModRM.rm of one that writes its rm operand. xmm
// registers share the numbering, so SSE forms count only where they write a
// general register. Errs towards yes.
bool MayWriteGpr(const Insn& in, int reg) {
    if (in.opreg == reg) return true;
    if (!in.modrm) return false;
    if (in.vex) return in.reg == reg || (in.mod == 3 && in.rm == reg);
    if (in.map != 0) {
        const std::uint8_t o = in.opcode;
        const bool regDest = (o >= 0x40 && o <= 0x4F) || o == 0xB6 || o == 0xB7 || o == 0xBE || o == 0xBF || o == 0x2C || o == 0x2D || o == 0x50 ||
                             o == 0xAF || o == 0xC5 || o == 0xD7 || o == 0xBC || o == 0xBD || o == 0xB8;
        const bool rmDest = (o >= 0x90 && o <= 0x9F) || (o == 0x7E && in.pp == k66) || o == 0xA4 || o == 0xA5 || o == 0xAC || o == 0xAD ||
                            o == 0xAB || o == 0xB3 || o == 0xBB || o == 0xBA || o == 0xC0 || o == 0xC1 || o == 0xB0 || o == 0xB1;
        if (in.map > 1 || o == 0x38 || o == 0x3A) return in.reg == reg || (in.mod == 3 && in.rm == reg);
        return (regDest && in.reg == reg) || (rmDest && in.mod == 3 && in.rm == reg);
    }
    static constexpr std::array<std::uint8_t, 15> kGroups = {0x80, 0x81, 0x83, 0xC0, 0xC1, 0xC6, 0xC7, 0xD0, 0xD1, 0xD3, 0xF6, 0xF7, 0xFE, 0xFF, 0x8F};
    static constexpr std::array<std::uint8_t, 10> kStoresReg = {0x00, 0x01, 0x08, 0x09, 0x20, 0x21, 0x28, 0x29, 0x30, 0x31};
    const auto in_ = [&](const auto& set) { return std::find(set.begin(), set.end(), in.opcode) != set.end(); };
    const bool rmWritten = in_(kGroups) || in_(kStoresReg) || in.opcode == 0x88 || in.opcode == 0x89 || in.opcode == 0x86 || in.opcode == 0x87;
    if (in.mod == 3 && in.rm == reg && rmWritten) return true;
    const bool regRead = in_(kGroups) || in_(kStoresReg) || in.opcode == 0x88 || in.opcode == 0x89 || in.opcode == 0x38 || in.opcode == 0x39 ||
                         in.opcode == 0x3A || in.opcode == 0x3B || in.opcode == 0x84 || in.opcode == 0x85;
    return in.reg == reg && !regRead;
}

// How much of the record in rcx the hit record's init writes: the end of its
// furthest store through rcx, in a leaf that never writes rcx. Nothing when
// the init is not that shape or its record would not fit the backend's buffer.
std::optional<std::uint32_t> InitRecordBytes(const cameraunlock::memory::Memory& mem, std::uintptr_t init) {
    const auto leaf = Leaf(mem, init, 80);
    if (leaf.empty() || !leaf.back().in.ret) return std::nullopt;
    std::int64_t end = 0;
    for (const At& a : leaf) {
        const Insn& in = a.in;
        if (in.call || in.jump || in.vex || (in.map == 0 && (in.opcode & 0xFE) == 0xAA)) return std::nullopt;
        if (MayWriteGpr(in, kRcx)) return std::nullopt;
        if (!Through(in, kRcx)) continue;
        int width = 0;
        if (Legacy(in, 0, 0x88) || Legacy(in, 0, 0xC6)) width = 1;
        else if (Legacy(in, 0, 0x89) || Legacy(in, 0, 0xC7)) width = in.rexW ? 8 : 4;
        else if (Sse(in, 0x11, kF3)) width = 4;
        else if (Sse(in, 0x11, kF2) || Sse(in, 0xD6, k66)) width = 8;
        else if (Sse(in, 0x11, kNone) || Sse(in, 0x11, k66) || Sse(in, 0x29, kNone) || Sse(in, 0x29, k66) || Sse(in, 0x7F, k66) || Sse(in, 0x7F, kF3)) width = 16;
        else if (Sse(in, 0x10, kNone) || Sse(in, 0x10, kF3) || Sse(in, 0x10, kF2) || Sse(in, 0x28, kNone) || Legacy(in, 0, 0x8B) ||
                 Legacy(in, 0, 0x8A) || Legacy(in, 0, 0x38) || Legacy(in, 0, 0x39) || Legacy(in, 0, 0x3B) || (Legacy(in, 0, 0x80) && in.reg == 7) ||
                 (Legacy(in, 0, 0x83) && in.reg == 7))
            continue;
        else
            return std::nullopt;
        if (in.disp < 0) return std::nullopt;
        end = std::max(end, in.disp + width);
    }
    if (end <= 0 || end > kHitBufferBytes) return std::nullopt;
    return static_cast<std::uint32_t>(end);
}

// The ray helper's calls and masks, when the function at `x` is shaped as it:
// it gathers with a mask (mov r9d, imm), resets a hit record and casts with
// every layer included (or r9d, -1, or an immediate) and an exclusion mask on
// the stack, in its first three calls, and frees with its last.
std::optional<Ray> ReadRayHelper(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t x) {
    if (!codeMap.Parts(x).size()) return std::nullopt;
    const auto body = Body(mem, map, codeMap, x);
    std::vector<std::size_t> calls;
    for (std::size_t k = 0; k < body.size(); ++k)
        if (DirectCall(body[k].in)) calls.push_back(k);
    if (calls.size() < 4) return std::nullopt;
    Ray r;
    const auto gs = SetupOf(body, calls[0]), is = SetupOf(body, calls[1]), cs = SetupOf(body, calls[2]);
    const auto mask = std::find_if(gs.begin(), gs.end(), [](const Insn* s) { return MovImm32(*s, kR9); });
    const auto exclude = std::find_if(cs.begin(), cs.end(), [](const Insn* s) { return StoresStackImm(*s, kFirstStackArgument); });
    const auto include = std::find_if(cs.begin(), cs.end(), [](const Insn* s) {
        return MovImm32(*s, kR9) || (Legacy(*s, 0, 0x83) && s->mod == 3 && s->reg == 1 && s->rm == kR9 && s->imm == 0xFF);
    });
    const auto hit = std::find_if(is.begin(), is.end(), [](const Insn* s) { return LeaRcx(*s); });
    if (mask == gs.end() || exclude == cs.end() || include == cs.end() || hit == is.end()) return std::nullopt;
    r.gather = body[calls[0]].in.branchTarget;
    r.init = body[calls[1]].in.branchTarget;
    r.cast = body[calls[2]].in.branchTarget;
    r.free = body[calls.back()].in.branchTarget;
    r.gatherMask = static_cast<std::uint32_t>((*mask)->imm);
    r.exclude = static_cast<std::uint32_t>((*exclude)->imm);
    r.include = MovImm32(**include, kR9) ? static_cast<std::uint32_t>((*include)->imm) : 0xFFFFFFFFu;
    // The globals the gather is handed: the first global the helper loads, copied into rcx for the gather.
    int globalsReg = -1;
    for (std::size_t k = 0; k < calls[0]; ++k)
        if (LoadsGlobalQ(body[k].in)) {
            r.globals = body[k].in.ripTarget;
            globalsReg = body[k].in.reg;
            break;
        }
    const bool handed = std::any_of(gs.begin(), gs.end(), [&](const Insn* s) {
        return !s->vex && s->map == 0 && s->rexW && s->mod == 3 &&
               ((s->opcode == 0x8B && s->reg == kRcx && s->rm == globalsReg) || (s->opcode == 0x89 && s->rm == kRcx && s->reg == globalsReg));
    });
    if (!r.globals || !handed) return std::nullopt;
    const std::optional<std::uint32_t> recordBytes = InitRecordBytes(mem, r.init);
    if (!recordBytes) return std::nullopt;
    r.hitRecordBytes = *recordBytes;
    // The gathered array: the stack block whose address is the gather's fifth
    // argument, the qwords of it the helper zeroes before the gather, and the
    // one of them whose address the free is handed.
    std::optional<std::int64_t> array;
    for (std::size_t k = calls[0]; k-- > 0 && !array;) {
        const Insn& in = body[k].in;
        if (!(Legacy(in, 0, 0x89) && in.rexW && Through(in, kRsp) && in.disp == kFirstStackArgument)) continue;
        for (std::size_t j = k; j-- > 0;)
            if (Legacy(body[j].in, 0, 0x8D) && body[j].in.rexW && body[j].in.reg == in.reg && Through(body[j].in, kRsp)) {
                array = body[j].in.disp;
                break;
            } else if (!body[j].in.Memory() && body[j].in.modrm && body[j].in.mod == 3 && body[j].in.reg == in.reg) {
                break;
            }
    }
    if (!array) return std::nullopt;
    int zero = -1;
    std::vector<std::int64_t> zeroed;
    for (std::size_t k = 0; k < calls[0]; ++k) {
        const Insn& in = body[k].in;
        if ((Legacy(in, 0, 0x33) || Legacy(in, 0, 0x31)) && in.mod == 3 && in.reg == in.rm) zero = in.reg;
        else if (Legacy(in, 0, 0x89) && in.rexW && in.reg == zero && Through(in, kRsp) && in.disp >= *array) zeroed.push_back(in.disp - *array);
        else if (zero >= 0 && MayWriteGpr(in, zero)) zero = -1;
    }
    // The array is the qwords zeroed one after another from its start.
    std::sort(zeroed.begin(), zeroed.end());
    std::int64_t run = 0;
    for (const std::int64_t z : zeroed)
        if (z == run) run += 8;
    if (run == 0 || run > kGatheredBufferBytes) return std::nullopt;
    r.gatheredBytes = static_cast<std::uint32_t>(run);
    const auto fs = SetupOf(body, calls.back());
    const auto data = std::find_if(fs.begin(), fs.end(), [](const Insn* s) { return LeaRcx(*s) && s->base == kRsp; });
    if (data == fs.end() || (*data)->disp < *array || (*data)->disp + 8 > *array + r.gatheredBytes) return std::nullopt;
    r.gatheredData = static_cast<std::uint32_t>((*data)->disp - *array);
    // The hit flag: the first byte compared through the hit record's base after the cast.
    const int base = (*hit)->base;
    const std::int64_t record = (*hit)->disp;
    for (std::size_t k = calls[2] + 1; k < body.size() && !r.hitFlag; ++k) {
        const Insn& in = body[k].in;
        if ((Legacy(in, 0, 0x38) || (Legacy(in, 0, 0x80) && in.reg == 7)) && Through(in, base) && in.disp > record &&
            in.disp < record + r.hitRecordBytes)
            r.hitFlag = static_cast<std::int32_t>(in.disp - record);
    }
    if (!r.hitFlag) return std::nullopt;
    return r;
}

// The HUD's own cast with the helper's calls: the hit record its init is
// handed, then the first float it reads from it after the cast, before the
// free that ends it. Its offset in the record, or nothing.
std::optional<std::int64_t> HudHitDistance(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t hud, const Ray& r) {
    const auto body = Body(mem, map, codeMap, hud);
    int base = -1;
    std::int64_t record = 0;
    bool cast = false;
    std::optional<std::int64_t> distance;
    for (std::size_t k = 0; k < body.size(); ++k) {
        const Insn& in = body[k].in;
        if (!cast && DirectCall(in) && in.branchTarget == r.init) {
            const auto s = SetupOf(body, k);
            const auto hit = std::find_if(s.begin(), s.end(), [](const Insn* i) { return LeaRcx(*i); });
            base = hit != s.end() ? (*hit)->base : -1;
            record = hit != s.end() ? (*hit)->disp : 0;
        } else if (!cast && DirectCall(in) && in.branchTarget == r.cast && base >= 0) {
            cast = true;
        } else if (cast && DirectCall(in)) {
            if (in.branchTarget != r.free) distance.reset();
            break;
        } else if (cast && !distance && MovssLoad(in) && Through(in, base) && in.disp >= record && in.disp + 4 <= record + r.hitRecordBytes) {
            distance = in.disp - record;
        }
    }
    return distance;
}

// The engine's ray helper: of the functions called straight after a call to
// the unproject, the one shaped as the helper (ReadRayHelper). The HUD
// function casts the same way for its world cursor, and frees the gathered
// array with the helper's last call; from it comes where the hit keeps its
// distance.
Part<Ray> FindRay(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, const Core& c, std::uintptr_t hud) {
    Part<Ray> out;
    std::vector<std::pair<std::uintptr_t, Ray>> found;
    for (const std::uintptr_t x : RayHelpers(mem, map, codeMap, c))
        if (const std::optional<Ray> r = ReadRayHelper(mem, map, codeMap, x)) found.push_back({x, *r});
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " functions called after the unproject gather, reset a hit and cast with masks, not one";
        return out;
    }
    Ray r = found[0].second;
    const std::optional<std::int64_t> distance = HudHitDistance(mem, map, codeMap, hud, r);
    if (!distance) {
        out.why = "the HUD function at " + Hex(hud) + " reads no distance from a hit between casting and freeing with the ray helper's calls";
        return out;
    }
    r.hitDistance = static_cast<std::int32_t>(*distance);
    out.value = r;
    return out;
}

// mov byte [rip + x], value
bool SetsByte(const Insn& in, std::uint64_t value) { return Legacy(in, 0, 0xC6) && in.reg == 0 && in.ripRelative && in.hasImm && in.imm == value; }

// Ansel's session callbacks: of the function pointers the code that reads
// setConfiguration's import stores into the configuration, the one stored
// lowest that sets a byte global to 1 and is followed, 8 bytes on, by one that
// does nothing but clear the same byte. Ansel's configuration lists the
// session's start and stop callbacks before the capture's, which pair the
// same way.
Part<PhotoMode> FindPhotoMode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    Part<PhotoMode> out;
    const auto inCode = [&](std::uintptr_t a) {
        return std::any_of(map.code.begin(), map.code.end(), [&](const cameraunlock::memory::Range& r) { return a >= r.begin && a < r.end; });
    };
    std::vector<std::uintptr_t> sessions;
    for (const std::uintptr_t slot : code::ImportSlots(mem, map, "setConfiguration")) {
        for (const Use& u : Uses(mem, map, codeMap, slot)) {
            if (!u.function) continue;
            // Each callback by where it is stored in the configuration (the
            // store's base register and offset): lea reg, [rip + fn], then the
            // next store of reg before reg is loaded again. A slot stored
            // twice leaves the function's layout unknown, so it gives none.
            const auto body = Body(mem, map, codeMap, u.function);
            std::map<std::pair<int, std::int64_t>, std::uintptr_t> callbacks;
            bool twice = false;
            for (std::size_t k = 0; k < body.size(); ++k) {
                const Insn& lea = body[k].in;
                if (!Legacy(lea, 0, 0x8D) || !lea.ripRelative || !inCode(lea.ripTarget)) continue;
                for (std::size_t j = k + 1; j < body.size() && j < k + 4; ++j) {
                    const Insn& st = body[j].in;
                    if (Legacy(st, 0, 0x8D) && st.reg == lea.reg) break;
                    if (Legacy(st, 0, 0x89) && st.rexW && st.reg == lea.reg && st.Memory() && !st.ripRelative && st.index < 0) {
                        twice |= !callbacks.emplace(std::make_pair(st.base, st.disp), lea.ripTarget).second;
                        break;
                    }
                }
            }
            if (twice) continue;
            for (auto it = callbacks.begin(); it != callbacks.end(); ++it) {
                const auto next = callbacks.find({it->first.first, it->first.second + 8});
                if (next == callbacks.end()) continue;
                const auto stop = Leaf(mem, next->second, 2);
                if (stop.size() != 2 || !SetsByte(stop[0].in, 0) || !stop[1].in.ret) continue;
                const std::uintptr_t flag = stop[0].in.ripTarget;
                const auto start = Leaf(mem, it->second, 200);
                if (std::any_of(start.begin(), start.end(), [&](const At& a) { return SetsByte(a.in, 1) && a.in.ripTarget == flag; })) {
                    sessions.push_back(flag);
                    break;
                }
            }
        }
    }
    std::sort(sessions.begin(), sessions.end());
    sessions.erase(std::unique(sessions.begin(), sessions.end()), sessions.end());
    if (sessions.size() != 1) {
        out.why = std::to_string(sessions.size()) + " session flags set and cleared by the callbacks handed to Ansel's setConfiguration, not one";
        return out;
    }
    out.value = PhotoMode{sessions[0]};
    return out;
}

// cmp dword [rip + x], imm
bool ComparesGlobal(const Insn& in) { return (Legacy(in, 0, 0x83) || Legacy(in, 0, 0x81)) && in.reg == 7 && in.ripRelative && in.hasImm && !in.rexW; }

// The camera's mode: the engine registers its tuning by name into one block
// (the call handed the name also gets the field, at an offset into the block
// the caller passes in rcx from a global). The code that reads the
// flythrough's free look cone tests the camera's mode against the
// flythrough's first.
Part<CameraMode> FindCameraMode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    Part<CameraMode> out;
    const auto names = Uses(mem, map, codeMap, OneString(mem, map, "flythrough_camera_free_look_cone_angle_degrees"));
    if (names.size() != 1 || !names[0].function) {
        out.why = "the flythrough's free look cone is named " + std::to_string(names.size()) + " times in code, not once";
        return out;
    }
    const auto body = Body(mem, map, codeMap, names[0].function);
    std::optional<std::int64_t> field;
    for (std::size_t k = IndexOf(body, names[0].at); k-- > 0 && !DirectCall(body[k].in);) {
        const Insn& in = body[k].in;
        if (Legacy(in, 0, 0x8D) && in.reg == 8 && in.Memory() && !in.ripRelative && in.index < 0) {
            field = in.disp;
            break;
        }
    }
    if (!field) {
        out.why = "the registration of the flythrough's free look cone hands no field in r8";
        return out;
    }
    // The pointer is the image's own, against the base its headers name.
    const std::uintptr_t headerBase = code::HeaderBase(mem, map.base);
    std::vector<std::uintptr_t> blocks;
    for (const code::CallSite& c : code::CallSites(mem, map, codeMap, names[0].function)) {
        std::uintptr_t block = 0;
        if (c.hasPrevious && LoadsGlobalQ(c.previous) && c.previous.reg == kRcx && mem.Get(c.previous.ripTarget, block) && block)
            blocks.push_back(block - headerBase + map.base);
    }
    std::sort(blocks.begin(), blocks.end());
    blocks.erase(std::unique(blocks.begin(), blocks.end()), blocks.end());
    if (blocks.size() != 1) {
        out.why = std::to_string(blocks.size()) + " tuning blocks handed to the registration of the flythrough's free look, not one";
        return out;
    }
    std::vector<std::pair<std::uintptr_t, std::int32_t>> modes;
    for (const Use& u : Uses(mem, map, codeMap, blocks[0] + static_cast<std::uintptr_t>(*field))) {
        if (!u.function) continue;
        const auto reader = Body(mem, map, codeMap, u.function);
        std::optional<std::size_t> nearest;
        for (std::size_t k = 0; k < reader.size() && reader[k].at != u.at; ++k)
            if (ComparesGlobal(reader[k].in)) nearest = k;
        if (!nearest) continue;
        // Only a test that skips the read when the mode differs names the
        // flythrough's mode: cmp, then the first branch a jne past the read.
        const auto branch = std::find_if(reader.begin() + static_cast<std::ptrdiff_t>(*nearest) + 1, reader.end(),
                                         [](const At& a) { return a.in.conditional; });
        if (branch == reader.end() || branch - reader.begin() >= static_cast<std::ptrdiff_t>(IndexOf(reader, u.at)) ||
            branch->in.branchTarget <= u.at ||
            !(Legacy(branch->in, 0, 0x75) || Legacy(branch->in, 1, 0x85)))
            continue;
        modes.push_back({reader[*nearest].in.ripTarget, static_cast<std::int32_t>(reader[*nearest].in.imm)});
    }
    std::sort(modes.begin(), modes.end());
    modes.erase(std::unique(modes.begin(), modes.end()), modes.end());
    if (modes.size() != 1) {
        out.why = std::to_string(modes.size()) + " camera mode tests before reading the flythrough's free look cone, not one";
        return out;
    }
    out.value = CameraMode{modes[0].first, modes[0].second};
    return out;
}

// The player's body's update: of the functions that name its head bone
// ("Bip001 Head" as the exporter spelt it), the one that calls a getter of
// the camera's two angles: the getter hands back two globals through rcx and
// rdx (test the pointer, load the global, store it through the pointer, for
// each, then return).
std::vector<std::pair<Head, std::uintptr_t>> BodyUpdates(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    const auto storesThrough = [](const Insn& in, int reg) { return Sse(in, 0x11, kF3) && Through(in, reg) && in.disp == 0; };
    const auto tests = [](const Insn& in, int reg) { return Legacy(in, 0, 0x85) && in.mod == 3 && in.reg == reg && in.rm == reg && in.rexW; };
    std::vector<std::pair<Head, std::uintptr_t>> found;
    for (const Use& u : Uses(mem, map, codeMap, OneString(mem, map, "Bip001FBXASC032Head"))) {
        if (!u.function || std::any_of(found.begin(), found.end(), [&](const auto& f) { return f.first.update == u.function; })) continue;
        for (const std::uintptr_t callee : code::DirectCalls(mem, codeMap, u.function)) {
            const auto g = Leaf(mem, callee, 12);
            if (g.size() != 9 || !tests(g[0].in, kRcx) || !g[1].in.conditional || !MovssLoad(g[2].in) || !g[2].in.ripRelative ||
                !storesThrough(g[3].in, kRcx) || !tests(g[4].in, kRdx) || !g[5].in.conditional || !MovssLoad(g[6].in) ||
                !g[6].in.ripRelative || !storesThrough(g[7].in, kRdx) || !g[8].in.ret)
                continue;
            found.push_back({Head{u.function, g[2].in.ripTarget, g[6].in.ripTarget}, u.at});
            break;
        }
    }
    return found;
}

// The register the prologue copies the body into (mov r64, rcx, at +A6671 in
// the Steam build), taken only while rcx still holds the body: the store's
// own load writes rcx, so rcx itself is not the body there. -1 when none.
int BodyRegister(const std::vector<At>& body) {
    int bodyReg = -1;
    for (std::size_t k = 0; k < body.size() && k < 40; ++k) {
        const Insn& in = body[k].in;
        if (Legacy(in, 0, 0x8B) && in.rexW && in.mod == 3 && in.rm == kRcx) bodyReg = in.reg;
        else if (Legacy(in, 0, 0x89) && in.rexW && in.mod == 3 && in.reg == kRcx) bodyReg = in.rm;
        else if (in.call || in.jump || in.ret || ((Legacy(in, 0, 0x8B) || Legacy(in, 0, 0x8D)) && in.reg == kRcx)) break;
        else continue;
        break;
    }
    return bodyReg;
}

// The body's update, and where in it the head's override is stored. Each
// override is a matrix written as four rows,
// `mov rA, [body + layer]; mov rcx, [rA + matrices]; movups [rcx + row], xmm`,
// then turned on, `mov rA, [body + layer]; mov rcx, [rA + on]; mov byte [rcx + i], 1`.
// The head's override is the one the update turns on first after naming the
// head bone, when it makes the layer; its matrix is i matrices in.
Part<Head> FindHead(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    Part<Head> out;
    const auto found = BodyUpdates(mem, map, codeMap);
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " functions name the head bone and read the camera's two angles, not one";
        return out;
    }
    Head h = found[0].first;
    const auto loadsQ = [](const Insn& in, int reg) { return Legacy(in, 0, 0x8B) && in.rexW && in.reg == reg && in.Memory() && !in.ripRelative && in.index < 0; };
    const auto body = Body(mem, map, codeMap, h.update);
    const int bodyReg = BodyRegister(body);
    if (bodyReg < 0 || bodyReg == kRcx) {
        out.why = "the body's update at " + Hex(h.update) + " does not copy the body out of rcx in its prologue";
        return out;
    }
    struct TurnOn {
        std::int32_t layer = 0, on = 0;
        std::int64_t index = 0;
    };
    const auto turnOnAt = [&](std::size_t k) -> std::optional<TurnOn> {
        const Insn& in = body[k].in;
        if (k < 2 || !Legacy(in, 0, 0xC6) || in.reg != 0 || !Through(in, kRcx) || !in.hasImm || in.imm != 1) return std::nullopt;
        const Insn& on = body[k - 1].in;
        const Insn& layer = body[k - 2].in;
        if (!loadsQ(on, kRcx) || !loadsQ(layer, on.base) || layer.base != bodyReg) return std::nullopt;
        return TurnOn{static_cast<std::int32_t>(layer.disp), static_cast<std::int32_t>(on.disp), in.disp};
    };
    const std::size_t named = IndexOf(body, found[0].second);
    std::optional<TurnOn> head;
    for (std::size_t k = named + 1; k < body.size() && k <= named + 16 && !head; ++k) head = turnOnAt(k);
    if (!head) {
        out.why = "the body's update at " + Hex(h.update) + " turns on no override straight after naming the head bone";
        return out;
    }
    std::vector<std::array<std::int32_t, 3>> stores;
    for (std::size_t k = 0; k < body.size(); ++k) {
        const std::optional<TurnOn> t = turnOnAt(k);
        if (!t || t->index != head->index || t->layer != head->layer || t->on != head->on) continue;
        std::vector<std::int64_t> rows;
        std::optional<std::size_t> matrices;
        for (std::size_t j = k - 2; j-- > 0 && k - j <= 16;) {
            const Insn& in = body[j].in;
            if (Sse(in, 0x11, kNone) && Through(in, kRcx)) rows.push_back(in.disp);
            else if (loadsQ(in, kRcx)) {
                matrices = j;
                break;
            } else if (in.call || in.jump || in.ret || in.opreg == kRcx || ((Legacy(in, 0, 0x8B) || Legacy(in, 0, 0x8D)) && in.reg == kRcx)) {
                break;
            }
        }
        if (!matrices) continue;
        std::optional<std::size_t> layer;
        for (std::size_t d = 1; d <= 3 && d <= *matrices && !layer; ++d)
            if (loadsQ(body[*matrices - d].in, body[*matrices].in.base)) layer = *matrices - d;
        if (!layer || body[*layer].in.base != bodyReg || body[*layer].in.disp != head->layer) continue;
        std::sort(rows.begin(), rows.end());
        constexpr std::int64_t kRowBytes = 4 * sizeof(float), kRows = 4;
        if (rows.size() != kRows) continue;
        bool consecutive = true;
        for (std::size_t i = 0; i < rows.size(); ++i) consecutive = consecutive && rows[i] == rows[0] + kRowBytes * static_cast<std::int64_t>(i);
        if (!consecutive || rows[0] != head->index * kRowBytes * kRows) continue;
        stores.push_back({head->layer, static_cast<std::int32_t>(body[*matrices].in.disp), static_cast<std::int32_t>(rows[0])});
    }
    std::sort(stores.begin(), stores.end());
    stores.erase(std::unique(stores.begin(), stores.end()), stores.end());
    if (stores.size() != 1) {
        out.why = "the body's update at " + Hex(h.update) + " writes the head's override (number " + std::to_string(head->index) + ") through " +
                  std::to_string(stores.size()) + " pairs of pointers, not one";
        return out;
    }
    h.layer = stores[0][0];
    h.matrices = stores[0][1];
    h.override = stores[0][2];
    out.value = h;
    return out;
}

Found g_found;

// A part the backend can run without: a read that fails inside it turns off
// only what it serves, with the failure as the reason.
template <class Find>
auto Optional(Find find) -> decltype(find()) {
    try {
        return find();
    } catch (const std::runtime_error& e) {
        decltype(find()) out;
        out.why = e.what();
        return out;
    }
}

}  // namespace

const Found& Get() { return g_found; }
void Install(Found found) { g_found = std::move(found); }

Found Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    Found f;
    const HudDraws draws = FindHudDraws(mem, map, codeMap);
    const auto [unproject, renderCamera] = FindUnproject(mem, map, codeMap, draws.reticle.function);
    f.core.unproject = unproject;
    f.core.renderCamera = renderCamera;
    f.basis = ReadBasis(mem, map, codeMap, unproject);
    FindMainLoop(mem, map, codeMap, f.core);
    FindCamera(mem, map, codeMap, f.core);
    f.fov = Optional([&] { return FindFov(mem, map, codeMap, f.core); });
    f.hud = Optional([&] { return FindHud(mem, map, codeMap, draws); });
    f.ray = Optional([&] { return FindRay(mem, map, codeMap, f.core, draws.reticle.function); });
    f.photo = Optional([&] { return FindPhotoMode(mem, map, codeMap); });
    f.camera = Optional([&] { return FindCameraMode(mem, map, codeMap); });
    f.head = Optional([&] { return FindHead(mem, map, codeMap); });
    return f;
}

}  // namespace uht::thekla::found
