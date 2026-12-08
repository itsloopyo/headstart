// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <cstdio>
#include <exception>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>
#include <utility>

#include <cameraunlock/memory/x86_decode.h>


namespace uht::asobo::found {
namespace {

using cameraunlock::memory::pe::Image;
using cameraunlock::memory::pe::Rtti;
using cameraunlock::memory::Insn;

constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRsp = 4;
constexpr std::uint8_t kLea = 0x8D, kMovLoad = 0x8B, kMovStore = 0x89, kAddLoad = 0x03, kAddStore = 0x01, kGroup1 = 0x81,
                       kImulImm = 0x69, kCall = 0xE8, kJmp = 0xE9, kTwoByte = 0x0F;
constexpr std::uint8_t kMovssLoad = 0x10, kMovssStore = 0x11, kMovups = 0x10, kMovupsStore = 0x11, kMovd = 0x6E, kCvtdq2ps = 0x5B,
                       kDivss = 0x5E;
constexpr std::uint8_t kF3 = 0xF3;
// How far the shapes are looked for: the renderer's loop from its array to
// its multiply and add, and the setup's argument loads before a call.
constexpr std::size_t kLoopSpan = 4, kArgsSpan = 6;

std::string Hex(std::uint32_t v) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%X", v);
    return text;
}

// The instructions of the function at `fn`, read straight through its unwind
// entry's extent, or nothing when `fn` is no function's start or a byte in it
// does not decode.
std::vector<Insn> Body(const Image& image, std::uint32_t fn) {
    const auto [begin, end] = image.FunctionAt(fn);
    if (begin != fn) return {};
    std::vector<Insn> out;
    for (std::uint32_t at = begin; at < end;) {
        Insn in;
        if (!cameraunlock::memory::DecodeX64(image.At(at), end - at, at, in)) return {};
        out.push_back(in);
        at += in.len;
    }
    return out;
}

// The first `count` instructions at `at`, for code with no unwind entry of
// its own (a leaf that only jumps on).
std::vector<Insn> Leading(const Image& image, std::uint32_t at, std::size_t count) {
    std::vector<Insn> out;
    const cameraunlock::memory::pe::Section& t = image.Text();
    while (out.size() < count && t.Contains(at)) {
        Insn in;
        if (!cameraunlock::memory::DecodeX64(image.At(at), t.rva + t.size - at, at, in)) break;
        out.push_back(in);
        at += in.len;
    }
    return out;
}

bool IsCall(const Insn& in) { return in.opcode == kCall && in.relative; }
bool Wide(const Insn& in) { return in.rex_w && !in.vex; }
bool Is0F(const Insn& in, std::uint8_t op) { return in.opcode == kTwoByte && in.map == 1 && in.opcode2 == op && !in.vex; }
// lea r64, [base + disp]
bool LeaFrom(const Insn& in, int base) { return in.opcode == kLea && Wide(in) && in.IsMem(base); }
// mov r64, [base + disp]
bool LoadFrom(const Insn& in, int base) { return in.opcode == kMovLoad && Wide(in) && in.IsMem(base); }
// mov dst, src between 64-bit registers, either encoding.
bool MovReg(const Insn& in, int dst, int src) {
    if (!Wide(in) || !in.has_modrm || in.mod != 3) return false;
    return (in.opcode == kMovLoad && in.reg == dst && in.rm == src) || (in.opcode == kMovStore && in.rm == dst && in.reg == src);
}
// Whether `in` writes the general register `r`: mov, lea, pop, movzx, movsx,
// cmov, imul, xchg, the arithmetic and logic ops, shifts, inc, dec, not and
// neg with it as the destination. Taken wide: what this guards (a register
// still holding what it was set to) only fails to be found when in doubt.
bool Writes(const Insn& in, int r) {
    if (in.vex) return false;
    const bool regDest = in.has_modrm && in.reg == r;
    const bool rmDest = in.has_modrm && in.mod == 3 && in.rm == r;
    if (in.map == 1) {
        const std::uint8_t op = in.opcode2;
        return regDest && (op == 0xB6 || op == 0xB7 || op == 0xBE || op == 0xBF || op == 0xAF || (op >= 0x40 && op <= 0x4F));
    }
    if (in.map != 0) return false;
    switch (in.opcode) {
        case 0x03: case 0x0B: case 0x13: case 0x1B: case 0x23: case 0x2B: case 0x33:
        case 0x63: case 0x69: case 0x6B: case kMovLoad: case kLea:
            return regDest;
        case 0x01: case 0x09: case 0x11: case 0x19: case 0x21: case 0x29: case 0x31:
        case 0xC1: case 0xD1: case 0xD3: case kMovStore: case 0xC7:
            return rmDest;
        case 0x81: case 0x83:
            return rmDest && in.reg != 7;
        case 0x87:
            return regDest || rmDest;
        case 0xF7:
            return rmDest && (in.reg == 2 || in.reg == 3);
        case 0xFF:
            return rmDest && (in.reg == 0 || in.reg == 1);
        default:
            break;
    }
    if (in.opcode >= 0x58 && in.opcode <= 0x5F) return (in.opcode - 0x58 + (in.rex_b ? 8 : 0)) == r;
    return in.opcode >= 0xB8 && in.opcode <= 0xBF && (in.opcode - 0xB8 + (in.rex_b ? 8 : 0)) == r;
}
// movss xmm, [base + disp]
bool MovssLoad(const Insn& in) { return Is0F(in, kMovssLoad) && in.rep == kF3 && in.HasMemory() && in.index == Insn::kNone; }

// The camera's view matrix is worked out by a three-instruction stub,
// `lea rdx, [rcx + view]; add rcx, world; jmp inverse`, with the view matrix
// straight after the world one.
bool IsViewStub(const Image& image, std::uint32_t at, View& v) {
    const std::vector<Insn> s = Leading(image, at, 3);
    if (s.size() != 3) return false;
    if (!(s[0].opcode == kLea && Wide(s[0]) && s[0].reg == kRdx && s[0].IsMem(kRcx))) return false;
    if (!(s[1].opcode == kGroup1 && Wide(s[1]) && s[1].mod == 3 && s[1].reg == 0 && s[1].rm == kRcx && s[1].has_imm)) return false;
    if (!(s[2].opcode == kJmp && s[2].relative)) return false;
    if (s[0].disp != s[1].imm + 0x40) return false;
    v.viewFromWorld = at;
    v.camera.view = static_cast<std::uint32_t>(s[0].disp);
    v.camera.world = static_cast<std::uint32_t>(s[1].imm);
    v.inverse = s[2].target;
    return true;
}

// The renderer's frame walks its viewports, `lea rA, [this + array];
// imul rI, rN, stride; add rI, rA`: the array's place in the renderer and
// one viewport's size.
bool ViewportArray(const std::vector<Insn>& body, std::size_t& at, std::uint32_t& array, std::uint32_t& stride) {
    for (std::size_t i = 0; i + 2 < body.size(); ++i) {
        const Insn& lea = body[i];
        if (!(lea.opcode == kLea && Wide(lea) && lea.HasMemory() && lea.index == Insn::kNone && lea.base != Insn::kRip && lea.disp > 0))
            continue;
        for (std::size_t j = i + 1; j < body.size() && j <= i + kLoopSpan; ++j) {
            const Insn& mul = body[j];
            if (!(mul.opcode == kImulImm && Wide(mul) && mul.mod == 3 && mul.imm > 0)) continue;
            if (j + 1 >= body.size()) break;
            const Insn& add = body[j + 1];
            const bool sums = Wide(add) && add.mod == 3 &&
                              ((add.opcode == kAddLoad && add.reg == mul.reg && add.rm == lea.reg) ||
                               (add.opcode == kAddStore && add.rm == mul.reg && add.reg == lea.reg));
            if (!sums) continue;
            at = j + 2;
            array = static_cast<std::uint32_t>(lea.disp);
            stride = static_cast<std::uint32_t>(mul.imm);
            return true;
        }
    }
    return false;
}

// The direct call targets of `body` from instruction `from` on, each once.
std::vector<std::uint32_t> Callees(const std::vector<Insn>& body, std::size_t from) {
    std::vector<std::uint32_t> out;
    std::set<std::uint32_t> seen;
    for (std::size_t i = from; i < body.size(); ++i)
        if (IsCall(body[i]) && seen.insert(body[i].target).second) out.push_back(body[i].target);
    return out;
}

// The renderer's frame (a slot of the D3DRenderer_Z vtable) walks its
// viewports and hands each to the draw setup, which is the one function it
// calls that calls the view-from-world stub.
void FindRendererAndSetup(const Image& image, const Rtti& rtti, View& v) {
    const std::vector<Rtti::Vtable> vtables = rtti.Vtables(".?AVD3DRenderer_Z@@");
    if (vtables.empty()) throw std::runtime_error("the game has no D3DRenderer_Z class");
    v.renderer = vtables.front().rva;
    std::set<std::pair<std::uint32_t, std::uint32_t>> setups;
    std::set<std::uint32_t> looked;
    for (unsigned slot = 0;; ++slot) {
        const std::optional<std::uint32_t> fn = rtti.Slot(v.renderer, slot);
        if (!fn) break;
        if (!looked.insert(*fn).second) continue;
        const std::vector<Insn> body = Body(image, *fn);
        std::size_t after = 0;
        std::uint32_t array = 0, stride = 0;
        if (!ViewportArray(body, after, array, stride)) continue;
        for (const std::uint32_t callee : Callees(body, after)) {
            const std::vector<Insn> inner = Body(image, callee);
            for (const Insn& in : inner) {
                View found = v;
                if (!IsCall(in) || !IsViewStub(image, in.target, found)) continue;
                found.setup = callee;
                found.viewports = array;
                found.viewportSize = stride;
                if (setups.insert({callee, in.target}).second) v = found;
            }
        }
    }
    if (setups.size() != 1)
        throw std::runtime_error("the renderer's frame hands its viewports to " + std::to_string(setups.size()) +
                                 " calls of a view-from-world stub in the functions it calls, where one draw setup was expected");
}

// What the draw setup reads, each by the shape of the instructions that read it.
void ReadSetup(const Image& image, View& v) {
    const std::vector<Insn> body = Body(image, v.setup);
    if (body.empty()) throw std::runtime_error("the viewport's draw setup " + Hex(v.setup) + " did not decode");

    // The stub's call, after `mov rC, [rN + cameraInNode]; mov rdx, rN; mov rcx, rC`.
    std::size_t call = body.size();
    for (std::size_t i = 0; i < body.size(); ++i)
        if (IsCall(body[i]) && body[i].target == v.viewFromWorld) {
            if (call != body.size()) throw std::runtime_error("the draw setup calls the view-from-world stub more than once");
            call = i;
        }
    if (call == body.size() || call < 3) throw std::runtime_error("the draw setup does not call the view-from-world stub");
    const Insn& toRcx = body[call - 1];
    const Insn& toRdx = body[call - 2];
    const Insn& load = body[call - 3];
    int cameraReg = -1;
    if (Wide(toRcx) && toRcx.mod == 3 && toRcx.opcode == kMovLoad && toRcx.reg == kRcx) cameraReg = toRcx.rm;
    if (Wide(toRcx) && toRcx.mod == 3 && toRcx.opcode == kMovStore && toRcx.rm == kRcx) cameraReg = toRcx.reg;
    if (cameraReg < 0) throw std::runtime_error("the camera handed to the view-from-world stub is not moved into rcx just before the call");
    if (!(load.opcode == kMovLoad && Wide(load) && load.reg == cameraReg && load.HasMemory() && load.index == Insn::kNone))
        throw std::runtime_error("the camera handed to the view-from-world stub is not read from its node just before");
    const int nodeReg = load.base;
    if (!MovReg(toRdx, kRdx, nodeReg)) throw std::runtime_error("the view-from-world stub is not handed the camera's node in rdx");
    v.cameraInNode = static_cast<std::uint32_t>(load.disp);

    // The context: the first `lea r, [rcx + context]` while rcx is still the
    // viewport, the register the eye is stored through.
    // The eye: `mov rax, [rN + nodeMatrix]; movups xmm, [rax + 0x30]; movups [context register + eye], xmm`,
    // with the context register not set again between the lea and the store.
    int contextReg = -1;
    std::size_t contextAt = 0;
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (LeaFrom(body[i], kRcx)) {
            contextReg = body[i].reg;
            contextAt = i;
            v.context = static_cast<std::uint32_t>(body[i].disp);
            break;
        }
        if (Writes(body[i], kRcx) || IsCall(body[i])) break;
    }
    if (contextReg < 0) throw std::runtime_error("the draw setup takes no address in its viewport before it changes rcx");
    int eyes = 0;
    for (std::size_t i = 2; i < body.size(); ++i) {
        const Insn& store = body[i];
        const Insn& row = body[i - 1];
        const Insn& matrix = body[i - 2];
        if (!(Is0F(store, kMovupsStore) && store.rep == 0 && !store.opsize16 && store.IsMem(contextReg))) continue;
        if (!(Is0F(row, kMovups) && row.rep == 0 && !row.opsize16 && row.reg == store.reg && row.IsMem(matrix.reg) && row.disp == 0x30)) continue;
        if (!LoadFrom(matrix, nodeReg) || i < contextAt) continue;
        bool kept = true;
        for (std::size_t j = contextAt + 1; j < i && kept; ++j) kept = !Writes(body[j], contextReg);
        if (!kept) continue;
        v.nodeMatrix = static_cast<std::uint32_t>(matrix.disp);
        v.contextEye = static_cast<std::uint32_t>(store.disp);
        ++eyes;
    }
    if (eyes != 1) throw std::runtime_error("the draw setup copies its node's eye into the context " + std::to_string(eyes) + " times, where once was expected");

    // The FOV: the float read from the camera wherever the camera is read from
    // a node again after the call (the setup reaches it through another node
    // pointer), the same field each time. It goes to the projection with the
    // aspect, width over height, the way a projection takes the FOV high.
    std::set<std::uint32_t> fovs;
    int cameraBase = -1;
    for (std::size_t i = call + 1; i + 1 < body.size(); ++i) {
        const Insn& again = body[i];
        const Insn& read = body[i + 1];
        if (again.opcode == kMovLoad && Wide(again) && again.HasMemory() && again.index == Insn::kNone &&
            static_cast<std::uint32_t>(again.disp) == v.cameraInNode && MovssLoad(read) && read.base == again.reg) {
            fovs.insert(static_cast<std::uint32_t>(read.disp));
            if (cameraBase < 0) cameraBase = again.reg;
        }
    }
    if (fovs.size() != 1)
        throw std::runtime_error("the draw setup reads " + std::to_string(fovs.size()) +
                                 " different floats first from its camera after working its view out, where the FOV alone was expected");
    v.camera.fov = *fovs.begin();

    // The projection's call: near in xmm2, far stored to [rsp + 0x20] from a read of the camera.
    int projections = 0;
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (!IsCall(body[i]) || i < kArgsSpan) continue;
        std::optional<std::uint32_t> nearPlane, farPlane;
        for (std::size_t j = i - kArgsSpan; j < i; ++j) {
            const Insn& in = body[j];
            if (MovssLoad(in) && in.base == cameraBase && in.reg == 2) nearPlane = static_cast<std::uint32_t>(in.disp);
            if (Is0F(in, kMovssStore) && in.rep == kF3 && in.IsMem(kRsp) && in.disp == 0x20 && j > 0) {
                const Insn& src = body[j - 1];
                if (MovssLoad(src) && src.base == cameraBase && src.reg == in.reg) farPlane = static_cast<std::uint32_t>(src.disp);
            }
        }
        if (nearPlane && farPlane) {
            v.camera.nearPlane = *nearPlane;
            v.camera.farPlane = *farPlane;
            ++projections;
        }
    }
    if (projections != 1)
        throw std::runtime_error("the draw setup hands its camera's near and far planes to " + std::to_string(projections) +
                                 " calls, where the projection's one was expected");

    // The aspect: two ints read off one base, the width and the height, each
    // turned to a float, and the first divided by the second.
    int aspects = 0;
    for (std::size_t i = 4; i < body.size(); ++i) {
        const Insn& div = body[i];
        if (!(Is0F(div, kDivss) && div.rep == kF3 && div.mod == 3)) continue;
        const Insn& w = body[i - 4];
        const Insn& wc = body[i - 3];
        const Insn& h = body[i - 2];
        const Insn& hc = body[i - 1];
        const auto movd = [](const Insn& in, int xmm) { return Is0F(in, kMovd) && in.opsize16 && !in.rex_w && in.reg == xmm && in.HasMemory(); };
        const auto cvt = [](const Insn& in, int xmm) { return Is0F(in, kCvtdq2ps) && in.rep == 0 && !in.opsize16 && in.mod == 3 && in.reg == xmm && in.rm == xmm; };
        if (!(movd(w, div.reg) && cvt(wc, div.reg) && movd(h, div.rm) && cvt(hc, div.rm) && w.base == h.base)) continue;
        v.width = static_cast<std::uint32_t>(w.disp);
        v.height = static_cast<std::uint32_t>(h.disp);
        ++aspects;
    }
    if (aspects != 1) throw std::runtime_error("the draw setup works an aspect out of two ints " + std::to_string(aspects) + " times, where once was expected");
}

// The instructions from `fn` straight through to its first ret, jump or int3
// padding. Not by its unwind entry: the GUI's small functions either have none
// (a leaf) or are split into several chunks laid end to end, the loop over a
// window's children in a chunk of its own.
std::vector<Insn> Code(const Image& image, std::uint32_t fn) {
    constexpr std::size_t kMostInsns = 256;
    std::vector<Insn> out;
    for (const Insn& in : Leading(image, fn, kMostInsns)) {
        if (in.opcode == 0xCC) break;
        out.push_back(in);
        if (in.opcode == 0xC3 || (in.opcode == kJmp && in.relative) || (in.opcode == 0xFF && in.has_modrm && in.reg == 4)) break;
    }
    return out;
}

// movss xmm`x`, [rcx + disp] and its store, movss [rcx + disp], xmm`x`.
bool MovssFromRcx(const Insn& in, int x) { return MovssLoad(in) && in.reg == x && in.IsMem(kRcx); }
bool MovssToRcx(const Insn& in, int x) { return Is0F(in, kMovssStore) && in.rep == kF3 && in.reg == x && in.IsMem(kRcx); }

// A getter of one float field, `movss xmm0, [rcx + field]; ret`: the field.
std::optional<std::uint32_t> FloatGetter(const Image& image, std::uint32_t fn) {
    const std::vector<Insn> g = Leading(image, fn, 2);
    if (g.size() != 2 || !MovssFromRcx(g[0], 0) || g[1].opcode != 0xC3) return std::nullopt;
    return static_cast<std::uint32_t>(g[0].disp);
}

bool IsJcc(const Insn& in, std::uint8_t shortOp) {
    return in.relative && (in.opcode == shortOp || (in.opcode == kTwoByte && in.map == 1 && in.opcode2 == shortOp + 0x10));
}
bool TestsSelf(const Insn& in, int r) { return in.opcode == 0x85 && Wide(in) && in.mod == 3 && in.reg == r && in.rm == r; }

// One window property's field and setter, read from its class's slots: one
// calls a float getter, the field; one calls a function that stores xmm1 to
// that field, the setter.
struct Accessor {
    std::uint32_t field = 0, setter = 0;
};
Accessor WindowProperty(const Image& image, const Rtti& rtti, const char* name) {
    const std::vector<Rtti::Vtable> vtables = rtti.Vtables(name);
    if (vtables.empty()) throw std::runtime_error(std::string("the game has no ") + name + " class");
    std::set<std::uint32_t> fields, callees;
    for (unsigned slot = 0;; ++slot) {
        const std::optional<std::uint32_t> fn = rtti.Slot(vtables.front().rva, slot);
        if (!fn) break;
        for (const Insn& in : Code(image, *fn)) {
            if (!(IsCall(in) || (in.opcode == kJmp && in.relative))) continue;
            if (const std::optional<std::uint32_t> field = FloatGetter(image, in.target)) fields.insert(*field);
            else callees.insert(in.target);
        }
    }
    if (fields.size() != 1)
        throw std::runtime_error(std::string(name) + " reads " + std::to_string(fields.size()) + " float fields of a window through a getter, where one was expected");
    Accessor a;
    a.field = *fields.begin();
    std::set<std::uint32_t> setters;
    for (const std::uint32_t callee : callees)
        for (const Insn& in : Code(image, callee))
            if (MovssToRcx(in, 1) && static_cast<std::uint32_t>(in.disp) == a.field) setters.insert(callee);
    if (setters.size() != 1)
        throw std::runtime_error(std::string(name) + " calls " + std::to_string(setters.size()) + " functions that store its window's " +
                                 Hex(a.field) + ", where its one setter was expected");
    a.setter = *setters.begin();
    return a;
}

// Whether the setter takes the window and the value alone, as it is called:
// it opens by keeping the old value, `movss xmm2, [rcx + field]`, and ends by
// jumping to the window's own handler for the change, `jmp [rax + n]`
// (SetPosX at +0xBA8170 in Steam buildid 4336652 reads nothing else).
void CheckPositionSetter(const Image& image, const Accessor& a, const char* name) {
    const std::vector<Insn> code = Code(image, a.setter);
    const bool opens = code.size() >= 3 && MovssFromRcx(code.front(), 2) && static_cast<std::uint32_t>(code.front().disp) == a.field;
    const Insn& last = code.back();
    if (!opens || !(last.opcode == 0xFF && last.reg == 4 && last.HasMemory() && last.base == kRax))
        throw std::runtime_error(std::string(name) + "'s setter " + Hex(a.setter) +
                                 " is not shaped as one that takes the window and the value alone, so it is not called");
}

// The one place `pattern` occurs in the code, or throws naming `what`.
std::uint32_t Once(const Image& image, const char* pattern, const char* what) {
    const cameraunlock::memory::pe::Section& t = image.Text();
    const std::vector<std::uint32_t> at = cameraunlock::memory::pe::FindAll(image, t.rva, t.size, cameraunlock::memory::pe::Pattern(pattern));
    if (at.size() != 1) throw std::runtime_error(std::string(what) + " is found " + std::to_string(at.size()) + " times in the game's code, where once was expected");
    return at.front();
}

std::uint32_t Byte(const Image& image, std::uint32_t at) { return *image.At(at); }

}  // namespace

Skeleton DiscoverSkeleton(const Image& image, std::uint32_t inverse) {
    Skeleton s;
    // The bone lookup by slot: it calls the skeleton getter twice, the second
    // time on the same object, then jumps on to the bone accessor with the slot.
    const std::uint32_t lookup = Once(image,
                                      "E8 ?? ?? ?? ?? 48 85 C0 74 ?? 48 8B CB E8 ?? ?? ?? ?? 8B D7 48 8B C8 ?? ?? ?? ?? ?? ?? ?? ?? ?? 5F E9",
                                      "the bone lookup by slot");
    const std::uint32_t getter = cameraunlock::memory::pe::Rel32(image, lookup + 1);
    if (cameraunlock::memory::pe::Rel32(image, lookup + 14) != getter)
        throw std::runtime_error("the bone lookup at " + Hex(lookup) + " calls two different functions where it asks for the skeleton twice");
    const std::uint32_t accessor = cameraunlock::memory::pe::Rel32(image, lookup + 34);

    // The skeleton getter, read for its fields: it tests a bit of the node's
    // flags, reads the node's LOD and its data, checks the LOD's kind is the
    // skinned one and its handle count is not 0, then follows the first handle
    // to an object whose serial matches the handle's and returns the object's
    // skeleton.
    const cameraunlock::memory::pe::Pattern getterShape(
        "8B 81 ?? ?? ?? ?? ?? 0F BA E0 ?? ?? ?? 48 8B 91 ?? ?? ?? ?? ?? ?? ?? ?? ?? 48 8B 81 ?? ?? ?? ?? ?? ?? ?? ?? ?? 66 83 BA ?? ?? ?? ?? ?? ?? ?? "
        "83 78 ?? 00 ?? ?? 48 8B 50 ?? ?? ?? ?? ?? ?? ?? ?? ?? 8B 42 ?? 39 41 ?? ?? ?? 48 8B 41 ?? C3");
    if (!image.Text().Contains(getter, getterShape.Size()) || !getterShape.At(image.At(getter)))
        throw std::runtime_error("the skeleton getter " + Hex(getter) + " is not shaped as the one this backend reads");
    s.nodeFlags = image.U32(getter + 2);
    s.lodBit = Byte(image, getter + 10);
    s.lod = image.U32(getter + 16);
    s.lodData = image.U32(getter + 28);
    s.lodKind = image.U32(getter + 40);
    s.lodKindSkinned = Byte(image, getter + 44);
    s.handleCount = Byte(image, getter + 49);
    s.handles = Byte(image, getter + 56);
    s.handleSerial = Byte(image, getter + 67);
    s.objectSerial = Byte(image, getter + 70);
    s.objectSkeleton = Byte(image, getter + 76);
    // The kind and the disp8s are signed, and the flags are a dword:
    // values this reader would take differently from the game are refused.
    if (s.lodBit >= 32 || s.lodKindSkinned >= 0x80 || s.handleCount >= 0x80 || s.handles >= 0x80 || s.handleSerial >= 0x80 || s.objectSerial >= 0x80 ||
        s.objectSkeleton >= 0x80)
        throw std::runtime_error("the skeleton getter " + Hex(getter) + " reads a field this backend would read differently");

    // The accessor: a slot checked against the bone count, then the bone read
    // out of the array of bone pointers.
    const cameraunlock::memory::pe::Pattern accessorShape("85 D2 78 ?? 3B 51 ?? 7D ?? 48 8B 41 ?? 48 63 D2 48 8B 04 D0 C3");
    if (!image.Text().Contains(accessor, accessorShape.Size()) || !accessorShape.At(image.At(accessor)))
        throw std::runtime_error("the bone accessor " + Hex(accessor) + " is not shaped as the one this backend reads");
    s.boneCount = Byte(image, accessor + 6);
    s.bones = Byte(image, accessor + 12);
    if (s.boneCount >= 0x80 || s.bones >= 0x80)
        throw std::runtime_error("the bone accessor " + Hex(accessor) + " reads a field this backend would read differently");

    // A bone's world place: the bone's model matrix loaded, its z, y and x read
    // off it, then the node's world matrix loaded; the place is the model
    // matrix's fourth row.
    const std::uint32_t place = Once(image, "48 8B 88 ?? ?? ?? ?? ?? ?? ?? ?? F3 0F 10 41 ?? F3 0F 10 51 ?? F3 0F 10 59 ?? 48 8B 8E ?? ?? ?? ??",
                                     "the bone's world place");
    if (Byte(image, place + 25) != 0x30 || Byte(image, place + 20) != 0x34 || Byte(image, place + 15) != 0x38)
        throw std::runtime_error("the bone's world place at " + Hex(place) + " does not read its place from the fourth row of the bone's model matrix");
    s.boneModel = image.U32(place + 3);
    s.nodeWorld = image.U32(place + 29);

    // A bone's name: `lea rdx, [rsi + key]; lea rcx, [rdi + 0x300]; call`, the
    // key handed to the game's name table.
    s.boneKey = image.U32(Once(image, "48 8D 96 ?? ?? ?? ?? 48 8D 8F 00 03 00 00 E8", "the bone's name") + 3);

    // A bone's parent: the bone functions that take a point into the parent's
    // space open `mov rbx, [rcx + parent]`, then work the parent's inverse
    // model matrix out again when a flag says it is stale, by calling the
    // matrix inverse the view's setup calls on the parent's model matrix.
    const cameraunlock::memory::pe::Section& text = image.Text();
    std::vector<std::uint32_t> parents;
    for (const std::uint32_t at : cameraunlock::memory::pe::FindAll(image, text.rva, text.size,
                                                 cameraunlock::memory::pe::Pattern("48 F7 83 ?? ?? ?? ?? ?? ?? ?? ?? 74 ?? 48 8B 93 ?? ?? ?? ?? 48 8B 8B ?? ?? ?? ?? E8"))) {
        if (image.U32(at + 23) != s.boneModel || image.U32(at + 16) != s.boneModel + 8 || cameraunlock::memory::pe::Rel32(image, at + 28) != inverse) continue;
        static const cameraunlock::memory::pe::Pattern loadParent("48 8B 99 ?? ?? ?? ??");
        for (std::uint32_t back = 7; back <= 0x24; ++back)
            if (loadParent.At(image.At(at - back))) {
                parents.push_back(image.U32(at - back + 3));
                break;
            }
    }
    if (parents.empty()) throw std::runtime_error("no bone function reads a parent bone before working its inverse model matrix out");
    for (const std::uint32_t p : parents)
        if (p != parents.front())
            throw std::runtime_error("the bone functions that work a parent's inverse model matrix out read the parent at " + Hex(parents.front()) + " and at " + Hex(p));
    s.boneParent = parents.front();
    return s;
}

Palette DiscoverPalette(const Image& image, const Skeleton& skeleton) {
    Palette p;
    // The frame's buffer: the frame counter global read and taken mod the
    // buffer count by a multiply by 0xAAAAAAAB, then times the buffers' stride
    // into the buffer array, and the buffer locked through its vtable. The
    // counter, the count, the stride and the array are read off it.
    const std::uint32_t frame = Once(image,
                                     "8B 0D ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
                                     "B8 AB AA AA AA ?? ?? ?? ?? F7 E1 ?? ?? ?? ?? ?? ?? ?? D1 EA ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 8D 04 ?? "
                                     "?? ?? 2B C8 ?? ?? ?? ?? ?? ?? 48 6B C0 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 48 8B 8C 08 ?? ?? ?? ??",
                                     "the skin matrices' frame buffer");
    p.counter = cameraunlock::memory::pe::Rel32(image, frame + 2);
    // counter - n * (counter * 0xAAAAAAAB >> 33), n the lea's 1 + scale: counter mod n.
    p.bufferCount = 1 + (1u << (Byte(image, frame + 58) >> 6));
    if ((Byte(image, frame + 58) & 0x3F) != 0x12 || (0x200000000ull + p.bufferCount - 1) / p.bufferCount != 0xAAAAAAABull)
        throw std::runtime_error("the skin matrices' frame buffer at " + Hex(frame) + " does not take the frame counter mod the buffer count it multiplies by");
    p.bufferStride = Byte(image, frame + 72);
    p.buffers = image.U32(frame + 90);
    if (p.bufferStride >= 0x80) throw std::runtime_error("the skin matrices' frame buffer at " + Hex(frame) + " is read with a stride this backend would read differently");

    // The bone slots and the lists: a call of the holder, then a loop over an
    // array of list pointers for the first that is not empty, up to a count.
    // The holder is `lea rax, [rcx + holder]; ret`. An entry's bone is read
    // from the holder's +8, which has to be the skeleton's bone slots.
    const std::uint32_t lists = Once(image,
                                     "48 8B 0B ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
                                     "4C 8D A6 ?? ?? ?? ?? 49 8B CC 48 83 39 00 75 ?? FF C7 48 83 C1 08 81 FF ?? ?? ?? ?? 72",
                                     "the skin matrices' lists");
    const std::uint32_t holder = cameraunlock::memory::pe::Rel32(image, lists + 15);
    const cameraunlock::memory::pe::Pattern holderShape("48 8D 41 ?? C3");
    if (!image.Text().Contains(holder, holderShape.Size()) || !holderShape.At(image.At(holder)) || Byte(image, holder + 3) + 8 != skeleton.bones)
        throw std::runtime_error("the skin matrices' bones read at " + Hex(holder) + " are not the skeleton's bone slots");
    p.lists = image.U32(lists + 36);
    p.listCount = image.U32(lists + 57);
    // Far more lists than a skeleton has bones is not a count read as the game keeps it.
    if (p.listCount == 0 || p.listCount > 4096)
        throw std::runtime_error("the skin matrices' lists at " + Hex(lists) + " number " + std::to_string(p.listCount));

    // An entry: its bone index read and looked up in two bone arrays, the
    // bone's model matrix loaded, then its element index read and scaled by
    // 9 << n, the element's size.
    const std::uint32_t entry = Once(image,
                                     "48 63 4E ?? 48 8B 42 08 4C 8B 2C C8 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 48 63 46 ?? 48 8D 2C C0 48 C1 E5",
                                     "the skin matrices' list entry");
    p.entryBone = Byte(image, entry + 3);
    p.entryElement = Byte(image, entry + 33);
    const std::uint32_t shift = Byte(image, entry + 41);
    if (p.entryBone >= 0x80 || p.entryElement >= 0x80 || shift > 8)
        throw std::runtime_error("the skin matrices' list entry at " + Hex(entry) + " reads a field this backend would read differently");
    p.elementSize = 9u << shift;
    if (p.elementSize != 144)
        throw std::runtime_error("the skin matrices are " + std::to_string(p.elementSize) + " bytes each, where their layout was read at 144");
    // A bone with no previous frame's matrix has its current one copied over
    // it, three rows of 16 bytes each loaded and stored, in the same fill as
    // the list entry.
    const cameraunlock::memory::pe::Pattern copy("0F 10 45 ?? 0F 11 45 ?? 0F 10 4D ?? 0F 11 4D ?? 0F 10 45 ?? 0F 11 85 ?? ?? ?? ??");
    const std::vector<std::uint32_t> copies = cameraunlock::memory::pe::FindAll(image, entry, 0x800, copy);
    if (copies.size() != 1)
        throw std::runtime_error("the skin matrices' fill after " + Hex(entry) + " copies a current matrix to the previous " + std::to_string(copies.size()) +
                                 " times, where once was expected");
    const std::uint32_t c = copies.front();
    p.current = Byte(image, c + 3);
    p.previous = Byte(image, c + 7);
    constexpr std::uint32_t kRow = 0x10, kMatrix = 3 * kRow;
    if (p.current >= 0x80 || p.previous >= 0x80 || Byte(image, c + 11) != p.current + kRow || Byte(image, c + 15) != p.previous + kRow ||
        Byte(image, c + 19) != p.current + 2 * kRow || image.U32(c + 23) != p.previous + 2 * kRow || p.current + kMatrix > p.elementSize ||
        p.previous + kMatrix > p.elementSize || (p.current < p.previous ? p.current + kMatrix > p.previous : p.previous + kMatrix > p.current))
        throw std::runtime_error("the skin matrices' copy at " + Hex(c) + " does not move three rows of one matrix to another in an element");
    // The next entry: an index tested against -1, then the entry's next read.
    const std::uint32_t next = Once(image, "83 FF FF 74 ?? 48 8B 76 ?? 48 8B AC 24", "the skin matrices' next list entry");
    p.entryNext = Byte(image, next + 8);
    if (p.entryNext >= 0x80) throw std::runtime_error("the skin matrices' next list entry at " + Hex(next) + " reads a field this backend would read differently");

    // D3D11Buffer_Z's upload of a whole buffer: the buffer's GPU resource, its
    // size and its CPU copy read off it and handed to
    // ID3D11DeviceContext::UpdateSubresource (vtable +0x180).
    const std::uint32_t upload = Once(image,
                                      "4C 8B 17 ?? ?? ?? 48 8B 53 ?? ?? ?? ?? ?? ?? ?? ?? 8B 43 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 48 8B 43 ?? ?? ?? ?? ?? ?? "
                                      "41 FF 92 80 01 00 00",
                                      "the GPU buffer's upload");
    p.gpu = Byte(image, upload + 9);
    p.cpuSize = Byte(image, upload + 19);
    p.cpu = Byte(image, upload + 35);
    if (p.gpu >= 0x80 || p.cpuSize >= 0x80 || p.cpu >= 0x80)
        throw std::runtime_error("the GPU buffer's upload at " + Hex(upload) + " reads a field this backend would read differently");
    return p;
}

Gui DiscoverGui(const Image& image, const Rtti& rtti) {
    Gui g;
    const Accessor x = WindowProperty(image, rtti, ".?AVCPropertyWindow2DRectPosX@GUI@@");
    const Accessor y = WindowProperty(image, rtti, ".?AVCPropertyWindow2DRectPosY@GUI@@");
    const Accessor width = WindowProperty(image, rtti, ".?AVCPropertyWindow2DRectWidth@GUI@@");
    CheckPositionSetter(image, x, "CPropertyWindow2DRectPosX@GUI");
    CheckPositionSetter(image, y, "CPropertyWindow2DRectPosY@GUI");
    g.posX = x.field;
    g.setPosX = x.setter;
    g.posY = y.field;
    g.setPosY = y.setter;

    // The width setter tells each child the window's new width: it loads the
    // window's first child and tests it, then in the loop loads each child's
    // next sibling into the same register and tests that.
    const std::vector<Insn> body = Code(image, width.setter);
    for (std::size_t i = 0; i + 2 < body.size() && !g.nextSibling; ++i) {
        const Insn& first = body[i];
        if (!(first.opcode == kMovLoad && Wide(first) && first.HasMemory() && first.index == Insn::kNone && first.base != first.reg &&
              first.base != Insn::kRip && TestsSelf(body[i + 1], first.reg) && IsJcc(body[i + 2], 0x74)))
            continue;
        for (std::size_t j = i + 3; j + 2 < body.size(); ++j) {
            const Insn& next = body[j];
            if (LoadFrom(next, first.reg) && next.reg == first.reg && TestsSelf(body[j + 1], first.reg) && IsJcc(body[j + 2], 0x75)) {
                g.firstChild = static_cast<std::uint32_t>(first.disp);
                g.nextSibling = static_cast<std::uint32_t>(next.disp);
                break;
            }
        }
    }
    if (!g.nextSibling) throw std::runtime_error("the window width setter " + Hex(width.setter) + " walks no list of its window's children");

    const std::vector<Rtti::Vtable> hud = rtti.Vtables(".?AVCDialog_PLG_HUD_G@@"), reticle = rtti.Vtables(".?AVCPLGReticle_G@@");
    if (hud.empty() || hud.front().offset != 0 || reticle.empty() || reticle.front().offset != 0)
        throw std::runtime_error("the game has no CDialog_PLG_HUD_G or CPLGReticle_G class with a vtable of its own");
    g.hud = hud.front().rva;
    g.reticle = reticle.front().rva;
    return g;
}

Found Discover(const Image& image, const Rtti& rtti) {
    if (rtti.Vtables(".?AVCamera_Z@@").empty() || rtti.Vtables(".?AVViewport_Z@@").empty())
        throw std::runtime_error("the game has no Camera_Z or Viewport_Z class: it is not the Asobo engine this backend reads");
    Found f;
    FindRendererAndSetup(image, rtti, f.view);
    ReadSetup(image, f.view);
    try {
        f.gui = DiscoverGui(image, rtti);
    } catch (const std::exception& e) {
        f.guiMissing = e.what();
    }
    try {
        Skeleton s = DiscoverSkeleton(image, f.view.inverse);
        const auto node = rtti.Vtables(".?AVNode_Z@@");
        if (node.empty() || node.front().offset != 0) throw std::runtime_error("the game has no Node_Z class with a vtable of its own");
        s.nodeVtable = node.front().rva;
        f.skeleton = s;
    } catch (const std::exception& e) {
        f.skeletonMissing = e.what();
    }
    if (!f.skeleton) {
        f.paletteMissing = "the bones are not read";
    } else {
        try {
            f.palette = DiscoverPalette(image, *f.skeleton);
        } catch (const std::exception& e) {
            f.paletteMissing = e.what();
        }
    }
    return f;
}

}  // namespace uht::asobo::found
