// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The id Tech 4/6/7 backend against a synthetic image: the bad FOVs function
// in the code shape of the architecture the tests are built for, and views
// with the renderView_t layouts of Doom 3, Doom 3 BFG and Indiana Jones and
// the Great Circle.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <limits>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "idtech_canvas.h"
#include "idtech_cvar.h"
#include "idtech_discovery.h"
#include "idtech_kept_views.h"
#include "idtech_model_fov.h"
#include "idtech_profile.h"
#include "idtech_swf_flat.h"
#include "idtech_view_fit.h"
#include "idtech_world.h"
#include "../../common/tests/profile_dirs.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))

using namespace uht;
using namespace uht::idtech;

namespace {

// One module (code, writable data, constant data) and a heap after it.
class Arena final : public cameraunlock::memory::Memory, public cameraunlock::memory::CodeMap {
public:
#if defined(_WIN64)
    static constexpr std::uintptr_t kBase = 0x140000000ull;
#else
    static constexpr std::uintptr_t kBase = 0x00400000u;
#endif
    static constexpr std::size_t kCode = 0x4000, kData = 0x4000, kConst = 0x4000, kHeap = 0x40000;

    Arena() : bytes_(kCode + kData + kConst + kHeap, 0) {
        // Code is int3 filled, as a linker pads between functions.
        std::memset(bytes_.data(), 0xCC, kCode);
        map.base = kBase;
        map.end = kBase + kCode + kData + kConst;
        map.code.push_back({kBase, kBase + kCode});
        map.writable.push_back({kBase + kCode, kBase + kCode + kData});
        map.readonly.push_back({kBase + kCode + kData, kBase + kCode + kData + kConst});
        code_ = kBase + 0x100;
        data_ = kBase + kCode + 0x100;
        const_ = kBase + kCode + kData + 0x10;
        heap_ = kBase + kCode + kData + kConst;
    }

    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr < kBase || addr + size > kBase + bytes_.size()) return false;
        std::memcpy(out, bytes_.data() + (addr - kBase), size);
        return true;
    }

    cameraunlock::memory::Range PartAt(std::uintptr_t at) const override {
        for (const cameraunlock::memory::Range& f : functions_)
            if (at >= f.begin && at < f.end) return f;
        return {};
    }
    std::uintptr_t RootOf(std::uintptr_t at) const override {
        const cameraunlock::memory::Range part = PartAt(at);
        const auto chained = chained_.find(part.begin);
        return chained == chained_.end() ? part.begin : chained->second;
    }
    std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t root) const override {
        std::vector<cameraunlock::memory::Range> out;
        for (const cameraunlock::memory::Range& f : functions_)
            if (f.begin == root || (chained_.count(f.begin) && chained_.at(f.begin) == root)) out.push_back(f);
        return out;
    }

    void Put(std::uintptr_t at, const void* src, std::size_t n) { std::memcpy(bytes_.data() + (at - kBase), src, n); }
    template <class T>
    void PutV(std::uintptr_t at, T v) { Put(at, &v, sizeof(v)); }

    // A NUL-led, NUL-ended string in constant data.
    std::uintptr_t Str(const std::string& s) {
        const_ += 1;
        const std::uintptr_t at = const_;
        Put(at, s.c_str(), s.size() + 1);
        const_ = (at + s.size() + 1 + 8) & ~std::uintptr_t{7};
        return at;
    }
    // Words in constant data, where MSVC puts vtables.
    std::uintptr_t Const(const std::vector<std::uint32_t>& words) {
        const std::uintptr_t at = (const_ + 3) & ~std::uintptr_t{3};
        Put(at, words.data(), words.size() * 4);
        const_ = at + words.size() * 4 + 8;
        return at;
    }
    std::uintptr_t Data(std::size_t n) {
        const std::uintptr_t at = data_;
        data_ = (data_ + n + 15) & ~std::uintptr_t{15};
        return at;
    }
    std::uintptr_t Heap(std::size_t n) {
        const std::uintptr_t at = heap_;
        heap_ = (heap_ + n + 15) & ~std::uintptr_t{15};
        return at;
    }
    // Where the next function goes, so its body can be built for that address.
    std::uintptr_t NextFunction() const { return code_; }
    std::uintptr_t Function(const std::vector<std::uint8_t>& body) {
        const std::uintptr_t at = code_;
        Put(at, body.data(), body.size());
        functions_.push_back({at, at + body.size()});
        code_ = (at + body.size() + 0x20) & ~std::uintptr_t{15};
        return at;
    }

    // A function whose unwind entries split it at `split` bytes in, the
    // second part chained to the first, as MSVC splits a long function.
    std::uintptr_t SplitFunction(const std::vector<std::uint8_t>& body, std::size_t split) {
        const std::uintptr_t at = Function(body);
        functions_.back().end = at + split;
        functions_.push_back({at + split, at + body.size()});
        chained_[at + split] = at;
        return at;
    }

    cameraunlock::memory::ModuleMap map;

private:
    std::vector<std::uint8_t> bytes_;
    std::vector<cameraunlock::memory::Range> functions_;
    std::map<std::uintptr_t, std::uintptr_t> chained_;
    std::uintptr_t code_, data_, const_, heap_;
};

void Imm32(std::vector<std::uint8_t>& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(v >> (i * 8)));
}

constexpr char kTech4[] = "idRenderWorld::RenderScene: bad FOVs: %f, %f";
[[maybe_unused]] constexpr char kLater[] = "idRenderWorldLocal::Render: bad FOVs: %f, %f";
[[maybe_unused]] constexpr char kInvertText[] = "idRenderView: Projection Matrix Invert failed!\n";

#if defined(_WIN64)

// A function that loads each of `texts` with lea rdx, [rip + text] and calls nothing.
std::uintptr_t Naming(Arena& a, std::vector<std::uintptr_t> texts) {
    const std::uintptr_t at = a.NextFunction();
    std::vector<std::uint8_t> b{0x48, 0x83, 0xEC, 0x28};  // sub rsp, 28h
    for (std::uintptr_t text : texts) {
        const std::uintptr_t lea = at + b.size();
        b.insert(b.end(), {0x48, 0x8D, 0x15});  // lea rdx, [rip + text]
        Imm32(b, static_cast<std::uint32_t>(text - (lea + 7)));
    }
    b.insert(b.end(), {0x48, 0x83, 0xC4, 0x28});  // add rsp, 28h
    b.push_back(0xC3);                            // ret
    return a.Function(b);
}

std::uintptr_t Naming(Arena& a, std::uintptr_t text) { return Naming(a, std::vector<std::uintptr_t>{text}); }

#else

// A __thiscall function that runs `body`, then pushes `text`, with `pops`
// bytes popped on each of its two returns, behind a conditional branch.
std::uintptr_t Naming(Arena& a, std::uintptr_t text, std::uint16_t pops, std::uint16_t otherPops, const std::vector<std::uint8_t>& body = {}) {
    std::vector<std::uint8_t> b{0x55,          // push ebp
                                0x8B, 0xEC};   // mov ebp, esp
    b.insert(b.end(), body.begin(), body.end());
    b.insert(b.end(), {0x85, 0xC9});           // test ecx, ecx
    b.insert(b.end(), {0x74, 0x09});           // jz +9 (to the second return)
    b.push_back(0x68);                             // push text
    Imm32(b, static_cast<std::uint32_t>(text));
    b.push_back(0x5D);                                                                                   // pop ebp
    b.insert(b.end(), {0xC2, static_cast<std::uint8_t>(pops), static_cast<std::uint8_t>(pops >> 8)});            // ret pops
    b.push_back(0x5D);                                                                                   // pop ebp
    b.insert(b.end(), {0xC2, static_cast<std::uint8_t>(otherPops), static_cast<std::uint8_t>(otherPops >> 8)});  // ret otherPops
    return a.Function(b);
}

// UpdateLightDef's test of whether a light keeps its shape, in its x87 form:
// fld [ebp + axis]; fcomp [edi + axis + 4]
// for the axis, then mov r8, [ebp + x]; cmp r8, [edi + x + 4] for noShadows,
// the same x87 pair for the origin, then the bytes parallel and pointLight.
// An origin of -1 leaves the origin's compare out.
std::vector<std::uint8_t> LightCompares(std::uint8_t noShadows, std::uint8_t parallel, std::uint8_t pointLight, std::uint8_t axis = 0,
                                        int origin = 0x24) {
    std::vector<std::uint8_t> b;
    const auto x87 = [&b](std::uint8_t at) {
        b.insert(b.end(), {0xD9, 0x45, at});                                     // fld dword [ebp + at]
        b.insert(b.end(), {0xD8, 0x5F, static_cast<std::uint8_t>(at + 4)});      // fcomp dword [edi + at + 4]
    };
    x87(axis);
    std::uint8_t reg = 0;
    for (const std::uint8_t at : {noShadows, parallel, pointLight}) {
        b.insert(b.end(), {0x8A, static_cast<std::uint8_t>(0x45 | reg << 3), at});                                 // mov r8, [ebp + at]
        b.insert(b.end(), {0x3A, static_cast<std::uint8_t>(0x47 | reg << 3), static_cast<std::uint8_t>(at + 4)});  // cmp r8, [edi + at + 4]
        if (reg == 0 && origin >= 0) x87(static_cast<std::uint8_t>(origin));
        ++reg;
    }
    return b;
}

// UpdateLightDef's shape test in its call form: edi holds the
// render world (read here at +0x78 beside a kept-side +0x7c, which must not
// count) until the light is loaded into it, and each field's two addresses
// are handed to idMat3 and idVec3 Compare, the axis's as the light pointer
// itself. `reload` false leaves the light's load out.
std::vector<std::uint8_t> BfgLightCompares(bool reload) {
    std::vector<std::uint8_t> b{0x8B, 0xF9};      // mov edi, ecx
    b.insert(b.end(), {0x8B, 0x47, 0x78});        // mov eax, [edi + 0x78]
    b.insert(b.end(), {0x3B, 0x46, 0x7C});        // cmp eax, [esi + 0x7c]
    if (reload) b.insert(b.end(), {0x8B, 0x7D, 0x0C});  // mov edi, [ebp + 0xc]
    const auto call = [&b] { b.insert(b.end(), {0xE8, 0, 0, 0, 0}); };
    b.insert(b.end(), {0x8D, 0x4E, 0x04});        // lea ecx, [esi + 4]
    b.insert(b.end(), {0x51});                    // push ecx
    b.insert(b.end(), {0x8B, 0xCF});              // mov ecx, edi
    call();
    b.insert(b.end(), {0x8D, 0x96, 0x8C, 0, 0, 0});  // lea edx, [esi + 0x8c]
    b.insert(b.end(), {0x52});                       // push edx
    b.insert(b.end(), {0x8D, 0x8F, 0x88, 0, 0, 0});  // lea ecx, [edi + 0x88]
    call();
    b.insert(b.end(), {0x8A, 0x57, 0x39});        // mov dl, [edi + 0x39]
    b.insert(b.end(), {0x3A, 0x56, 0x3D});        // cmp dl, [esi + 0x3d]
    b.insert(b.end(), {0x8D, 0x46, 0x28});        // lea eax, [esi + 0x28]
    b.insert(b.end(), {0x50});                    // push eax
    b.insert(b.end(), {0x8D, 0x4F, 0x24});        // lea ecx, [edi + 0x24]
    call();
    b.insert(b.end(), {0x8A, 0x4F, 0x3C});        // mov cl, [edi + 0x3c]
    b.insert(b.end(), {0x3A, 0x4E, 0x40});        // cmp cl, [esi + 0x40]
    b.insert(b.end(), {0x8A, 0x57, 0x3B});        // mov dl, [edi + 0x3b]
    b.insert(b.end(), {0x3A, 0x56, 0x3F});        // cmp dl, [esi + 0x3f]
    return b;
}

// Where the renderer drops a light from a view: push the "NULL lightShader"
// error, then
// mov eax, [edi + x]; test eax, eax; jz; cmp eax, [ecx + v] for
// suppressLightInViewID and the same at x + 4 for allowLightInViewID, the
// second compared at `v2` (v unless given).
void LightDrop(Arena& a, std::uintptr_t error, std::uint8_t x, std::uint8_t v = 0, int v2 = -1) {
    std::vector<std::uint8_t> b{0x68};  // push error
    Imm32(b, static_cast<std::uint32_t>(error));
    for (const std::uint8_t at : {x, static_cast<std::uint8_t>(x + 4)}) {
        const std::uint8_t view = at == x || v2 < 0 ? v : static_cast<std::uint8_t>(v2);
        b.insert(b.end(), {0x8B, 0x47, at});    // mov eax, [edi + at]
        b.insert(b.end(), {0x85, 0xC0});        // test eax, eax
        b.insert(b.end(), {0x74, 0x03});        // jz +3
        b.insert(b.end(), {0x3B, 0x41, view});  // cmp eax, [ecx + view]
    }
    b.push_back(0xC3);  // ret
    a.Function(b);
}

// The opening of Trace past its frame: the trace from [ebp + 8] in edx and
// end from [ebp + 0x10] in esi, then trace.fraction = 1 and trace.point =
// end, with the x87 or with integer moves.
std::vector<std::uint8_t> TraceOpening(bool x87) {
    std::vector<std::uint8_t> b{0x8B, 0x55, 0x08,   // mov edx, [ebp + 8]
                                0x8B, 0x75, 0x10};  // mov esi, [ebp + 0x10]
    if (x87)
        b.insert(b.end(), {0xD9, 0xE8,               // fld1
                           0xD9, 0x1A,               // fstp dword [edx]
                           0xD9, 0x06,               // fld dword [esi]
                           0xD9, 0x5A, 0x04,         // fstp dword [edx + 4]
                           0xD9, 0x46, 0x04,         // fld dword [esi + 4]
                           0xD9, 0x5A, 0x08,         // fstp dword [edx + 8]
                           0xD9, 0x46, 0x08,         // fld dword [esi + 8]
                           0xD9, 0x5A, 0x0C});       // fstp dword [edx + 0xc]
    else
        b.insert(b.end(), {0xC7, 0x02, 0x00, 0x00, 0x80, 0x3F,  // mov dword [edx], 0x3f800000
                           0x8B, 0x06,                          // mov eax, [esi]
                           0x89, 0x42, 0x04,                    // mov [edx + 4], eax
                           0x8B, 0x4E, 0x04,                    // mov ecx, [esi + 4]
                           0x89, 0x4A, 0x08,                    // mov [edx + 8], ecx
                           0x8B, 0x46, 0x08,                    // mov eax, [esi + 8]
                           0x89, 0x42, 0x0C});                  // mov [edx + 0xc], eax
    return b;
}

// Where Trace hands trace.point on (lea ecx, [edx + 4]) and then stores the
// normal at `normal` through the trace, two floats with the x87 and the third
// with a mov.
std::vector<std::uint8_t> TraceNormal(std::uint8_t normal) {
    return {0x8D, 0x4A, 0x04,                                    // lea ecx, [edx + 4]
            0xD9, 0x06,                                          // fld dword [esi]
            0xD9, 0x5A, normal,                                  // fstp dword [edx + normal]
            0xD9, 0x46, 0x04,                                    // fld dword [esi + 4]
            0xD9, 0x5A, static_cast<std::uint8_t>(normal + 4),   // fstp dword [edx + normal + 4]
            0x8B, 0x46, 0x08,                                    // mov eax, [esi + 8]
            0x89, 0x42, static_cast<std::uint8_t>(normal + 8)};  // mov [edx + normal + 8], eax
}

std::vector<std::uint8_t> Cat(std::vector<std::uint8_t> a, const std::vector<std::uint8_t>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// A caller of `target`, so discovery sees it as an entry.
void Caller(Arena& a, std::uintptr_t target) {
    const std::uintptr_t at = a.NextFunction();
    std::vector<std::uint8_t> b{0xE8};  // call target
    Imm32(b, static_cast<std::uint32_t>(target - (at + 5)));
    b.push_back(0xC3);                  // ret
    a.Function(b);
}

#endif

void TestDiscovery() {
    {
        Arena a;
        a.Str("nothing to see here");
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(!r.found);
        CHECK(r.why.find("not an id Tech renderer") != std::string::npos);
    }
#if defined(_WIN64)
    {
        Arena a;
        const std::uintptr_t fn = Naming(a, a.Str(kLater));
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(r.found);
        if (r.found) {
            CHECK_EQ(r.found->render, fn);
            CHECK(r.found->generation == Generation::Later);
            CHECK_EQ(r.found->anchor, std::string(kLater));
        }
    }
    {
        Arena a;
        const std::uintptr_t fn = Naming(a, a.Str(kTech4));
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(r.found && r.found->render == fn && r.found->generation == Generation::Tech4);
    }
    {
        // Two functions naming the check: refused, not guessed.
        Arena a;
        const std::uintptr_t text = a.Str(kLater);
        Naming(a, text);
        Naming(a, text);
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(!r.found);
        CHECK(r.why.find("2 functions") != std::string::npos);
    }
    {
        // Indiana Jones and the Great Circle: the check inlined into several
        // functions, and Render the one of them that also names the failed
        // inverse of its projection matrix.
        Arena a;
        const std::uintptr_t text = a.Str(kLater);
        const std::uintptr_t invert = a.Str(kInvertText);
        Naming(a, text);
        const std::uintptr_t render = Naming(a, {text, invert});
        Naming(a, text);
        Naming(a, invert);
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(r.found);
        if (r.found) {
            CHECK_EQ(r.found->render, render);
            CHECK(r.found->narrowed.find("3 functions") != std::string::npos);
        }
    }
    {
        // Two of them naming both: refused, not guessed.
        Arena a;
        const std::uintptr_t text = a.Str(kLater);
        const std::uintptr_t invert = a.Str(kInvertText);
        Naming(a, {text, invert});
        Naming(a, {text, invert});
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(!r.found);
        CHECK(r.why.find("2 of them") != std::string::npos);
    }
    {
        // One function naming the check needs no second string.
        Arena a;
        const std::uintptr_t fn = Naming(a, a.Str(kLater));
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(r.found && r.found->render == fn && r.found->narrowed.empty());
    }
    {
        // id Tech 6's Flash HUD: idSWF::RenderSprite, the one function naming
        // its null sprite message.
        Arena a;
        Naming(a, a.Str(kLater));
        const std::uintptr_t sprite = Naming(a, a.Str("%s: RenderSprite: spriteInstance == NULL"));
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(r.found && r.found->renderSprite == sprite);
    }
    {
        // Two naming it: refused, with the reason.
        Arena a;
        Naming(a, a.Str(kLater));
        const std::uintptr_t text = a.Str("%s: RenderSprite: spriteInstance == NULL");
        Naming(a, text);
        Naming(a, text);
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(r.found && !r.found->renderSprite && r.found->renderSpriteWhy.find("2 functions") != std::string::npos);
    }
#else
    {
        Arena a;
        const std::uintptr_t fn = Naming(a, a.Str(kTech4), 4, 4);
        Caller(a, fn);
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(r.found);
        if (r.found) {
            CHECK_EQ(r.found->render, fn);
            CHECK(r.found->generation == Generation::Tech4);
            CHECK_EQ(r.found->stackBytes, 4u);
        }
    }
    {
        // An entry known only from a vtable in constant data.
        Arena a;
        const std::uintptr_t fn = Naming(a, a.Str(kTech4), 8, 8);
        const std::uintptr_t vtable = a.Data(8);
        a.PutV<std::uint32_t>(vtable, static_cast<std::uint32_t>(fn));
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(r.found && r.found->render == fn && r.found->stackBytes == 8u);
    }
    {
        // Returns that disagree on what they pop: refused.
        Arena a;
        const std::uintptr_t fn = Naming(a, a.Str(kTech4), 4, 8);
        Caller(a, fn);
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(!r.found);
        CHECK(r.why.find("do not agree") != std::string::npos);
    }
    {
        // No entry names the function: nothing to hook.
        Arena a;
        Naming(a, a.Str(kTech4), 4, 4);
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(!r.found);
    }
    {
        // The render world's vtable: UpdateLightDef named by its string, Trace
        // two slots past the function naming GuiTrace.
        Arena a;
        const auto u32 = [](std::uintptr_t v) { return static_cast<std::uint32_t>(v); };
        const std::uintptr_t render = Naming(a, a.Str(kTech4), 4, 4);
        const std::uintptr_t light = Naming(a, a.Str("idRenderWorld::UpdateLightDef: index = %i"), 8, 8, LightCompares(0x38, 0x3b, 0x3a));
        LightDrop(a, a.Str("R_AddLightSurfaces: NULL lightShader"), 0x34);
        const std::uintptr_t gui = Naming(a, a.Str("idRenderWorld::GuiTrace: handle %i is NULL\n"), 12, 12);
        const std::uintptr_t model = Naming(a, a.Str("model"), 20, 20);
        const std::uintptr_t trace = Naming(a, a.Str("trace"), 24, 24, Cat(TraceOpening(false), TraceNormal(0x10)));
        const std::uintptr_t other = Naming(a, a.Str("other"), 4, 4);
        a.Const({0, u32(other), u32(light), u32(render), u32(gui), u32(model), u32(trace), u32(other), 0});
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(r.found);
        if (r.found) {
            CHECK_EQ(r.found->viewIdAt, 0);
            CHECK_EQ(r.found->traceNormal, 0x10);
            CHECK_EQ(r.found->traceBytes, 0x1C);
            CHECK_EQ(r.found->render, render);
            CHECK_EQ(r.found->updateLightDef, light);
            CHECK_EQ(r.found->light.axis, 0);
            CHECK_EQ(r.found->light.origin, 0x24);
            CHECK_EQ(r.found->light.allowInView, 0x34);
            CHECK_EQ(r.found->light.pointLight, 0x3a);
            CHECK_EQ(r.found->trace, trace);
            CHECK_EQ(r.found->traceStackBytes, 24u);
            CHECK_EQ(r.found->worldVtable, std::uintptr_t{0});
        }
    }
    {
        // BFG's renderLight_t, forceShadows first, puts pointLight at +0x3b,
        // and BFG names the light drop R_AddSingleLight; its shape test is
        // read in both its own code's shape and Doom 3's. Compares that are
        // not three, or not noShadows, parallel, then pointLight just before
        // it, no origin compared after noShadows, view ids not straight after
        // the origin or none read, leave UpdateLightDef untaken with the reason.
        struct Case {
            std::vector<std::uint8_t> body;
            int drop;  // the suppressLightInViewID read, or -1 for no drop
            std::int32_t flag;
            const char* why;
        };
        std::vector<std::uint8_t> two = LightCompares(0x38, 0x3b, 0x3a);
        two.resize(two.size() - 6);
        for (const Case& c : {Case{LightCompares(0x39, 0x3c, 0x3b), 0x34, 0x3b, ""}, Case{BfgLightCompares(true), 0x34, 0x3b, ""},
                              Case{BfgLightCompares(false), 0x34, 0, "a field at +0x78 first"}, Case{two, 0x34, 0, "compares 2 bytes"},
                              Case{LightCompares(0x38, 0x3b, 0x39), 0x34, 0, "not noShadows, then parallel"},
                              Case{LightCompares(0x3c, 0x3b, 0x3a), 0x34, 0, "not noShadows, then parallel"},
                              Case{LightCompares(0x38, 0x3b, 0x3a, 0, -1), 0x34, 0, "not the axis and the origin"},
                              Case{LightCompares(0x38, 0x3b, 0x3a, 0, 0x28), 0x34, 0, "not the axis and the origin"},
                              Case{LightCompares(0x38, 0x3b, 0x3a), 0x38, 0, "not straight after its origin"},
                              Case{LightCompares(0x38, 0x3b, 0x3a), -1, 0, "0 allowLightInViewID offsets"}}) {
            Arena a;
            const auto u32 = [](std::uintptr_t v) { return static_cast<std::uint32_t>(v); };
            const std::uintptr_t render = Naming(a, a.Str(kTech4), 4, 4);
            const std::uintptr_t light = Naming(a, a.Str("idRenderWorld::UpdateLightDef: index = %i"), 8, 8, c.body);
            if (c.drop >= 0) LightDrop(a, a.Str("R_AddSingleLight: NULL lightShader"), static_cast<std::uint8_t>(c.drop));
            a.Const({0, u32(light), u32(render), 0});
            const DiscoveryResult r = Discover(a, a.map, a);
            CHECK(r.found);
            if (!r.found) continue;
            CHECK_EQ(r.found->updateLightDef, c.flag ? light : std::uintptr_t{0});
            CHECK_EQ(r.found->light.pointLight, c.flag);
            if (c.flag) {
                CHECK_EQ(r.found->light.axis, 0);
                CHECK_EQ(r.found->light.origin, 0x24);
                CHECK_EQ(r.found->light.allowInView, 0x34);
            }
            CHECK(r.found->updateLightDefWhy.find(c.why) != std::string::npos);
        }
    }
    {
        // An UpdateLightDef that pops what (handle, light) does not, and no
        // GuiTrace: neither is taken, and each says why.
        Arena a;
        const auto u32 = [](std::uintptr_t v) { return static_cast<std::uint32_t>(v); };
        const std::uintptr_t render = Naming(a, a.Str(kTech4), 4, 4);
        const std::uintptr_t light = Naming(a, a.Str("idRenderWorld::UpdateLightDef: index = %i"), 4, 4);
        a.Const({0, u32(light), u32(render), 0});
        const DiscoveryResult r = Discover(a, a.map, a);
        CHECK(r.found);
        if (r.found) {
            CHECK_EQ(r.found->updateLightDef, std::uintptr_t{0});
            CHECK(r.found->updateLightDefWhy.find("does not pop") != std::string::npos);
            CHECK_EQ(r.found->trace, std::uintptr_t{0});
            CHECK(r.found->traceWhy.find("GuiTrace") != std::string::npos);
        }
    }
    {
        // The render function in no vtable and no GuiTrace message, the
        // variant Discover also accepts, which BRINK's build uses. The render
        // world's slots are idRenderWorldLocal's by its RTTI, and Trace is the
        // one that opens with trace.fraction = 1 and trace.point = end. The
        // body below is in the shape Discover matches, behind a branch and
        // with its arguments read past a frame and a push.
        const auto brink = [](bool pointFromEnd, bool twice) {
            Arena a;
            const auto u32 = [](std::uintptr_t v) { return static_cast<std::uint32_t>(v); };
            const std::uintptr_t render = Naming(a, a.Str(kTech4), 4, 4);
            Caller(a, render);
            const std::uintptr_t typeName = a.Str(std::string(8, '\x01') + ".?AVidRenderWorldLocal@@") + 8;
            const std::uintptr_t locator = a.Const({0, 0, 0, u32(typeName - 8), 0});
            const std::uint8_t from = pointFromEnd ? 0x20 : 0x1C;
            const std::vector<std::uint8_t> body{
                0x83, 0xEC, 0x10,        // sub esp, 0x10
                0x85, 0xC9,              // test ecx, ecx
                0x75, 0x08,              // jne to the push
                0x32, 0xC0,              // xor al, al
                0x83, 0xC4, 0x10,        // add esp, 0x10
                0xC2, 0x14, 0x00,        // ret 0x14
                0x56,                    // push esi
                0x8B, 0x54, 0x24, 0x18,  // mov edx, [esp + 0x18] (the trace)
                0x8B, 0x74, 0x24, from,  // mov esi, [esp + 0x20] (end), or 0x1c (start)
                0xD9, 0xE8,              // fld1
                0xD9, 0x1A,              // fstp dword [edx]
                0xD9, 0x06,              // fld dword [esi]
                0xD9, 0x5A, 0x04,        // fstp dword [edx + 4]
                0xD9, 0x46, 0x04,        // fld dword [esi + 4]
                0xD9, 0x5A, 0x08,        // fstp dword [edx + 8]
                0xD9, 0x46, 0x08,        // fld dword [esi + 8]
                0xD9, 0x5A, 0x0C,        // fstp dword [edx + 0xc]
                0x8D, 0x42, 0x04,        // lea eax, [edx + 4] (trace.point handed on)
                0xD9, 0x06,              // fld dword [esi]
                0xD9, 0x5A, 0x10,        // fstp dword [edx + 0x10]
                0xD9, 0x46, 0x04,        // fld dword [esi + 4]
                0xD9, 0x5A, 0x14,        // fstp dword [edx + 0x14]
                0xD9, 0x46, 0x08,        // fld dword [esi + 8]
                0xD9, 0x5A, 0x18,        // fstp dword [edx + 0x18]
                0xC7, 0x42, 0x3C, 0, 0, 0, 0,  // mov dword [edx + 0x3c], 0
                0x5E,                    // pop esi
                0x83, 0xC4, 0x10,        // add esp, 0x10
                0xC2, 0x14, 0x00,        // ret 0x14
            };
            const std::uintptr_t trace = a.Function(body);
            const std::uintptr_t other = Naming(a, a.Str("other"), 20, 20);
            const std::uintptr_t table =
                a.Const({u32(locator), u32(other), u32(trace), u32(other), twice ? u32(a.Function(body)) : 0, 0}) + 4;
            const DiscoveryResult r = Discover(a, a.map, a);
            CHECK(r.found);
            if (r.found) CHECK_EQ(r.found->worldVtable, table);
            if (r.found && r.found->trace == trace) CHECK(r.found->traceNormal == 0x10 && r.found->traceBytes == 0x40);
            return r.found ? std::make_pair(r.found->trace == trace, r.found->traceStackBytes == 20u ? std::string{} : r.found->traceWhy)
                           : std::make_pair(false, std::string("not found"));
        };
        const auto [found, why] = brink(true, false);
        CHECK(found && why.empty());
        // A point copied from the start is not Trace's.
        const auto [notFound, notWhy] = brink(false, false);
        CHECK(!notFound && notWhy.find("0 slots of the render world's vtable open as Trace does") != std::string::npos);
        // Two slots that open as Trace does: refused, not guessed.
        const auto [twoFound, twoWhy] = brink(true, true);
        CHECK(!twoFound && twoWhy.find("2 slots of the render world's vtable open as Trace does") != std::string::npos);
    }
    {
        // viewID: the word both view id tests compare, refused when they
        // disagree, two drops disagree, or it lies outside a renderView_t
        // (0x80 is -0x80 as a disp8).
        const auto viewId = [](std::uint8_t v, int v2, int otherV) {
            Arena a;
            const std::uintptr_t render = Naming(a, a.Str(kTech4), 4, 4);
            Caller(a, render);
            LightDrop(a, a.Str("R_AddLightSurfaces: NULL lightShader"), 0x34, v, v2);
            if (otherV >= 0) LightDrop(a, a.Str("R_AddSingleLight: NULL lightShader"), 0x34, static_cast<std::uint8_t>(otherV));
            const DiscoveryResult r = Discover(a, a.map, a);
            CHECK(r.found);
            return r.found ? std::make_pair(r.found->viewIdAt, r.found->viewIdWhy) : std::make_pair(-1, std::string("not found"));
        };
        CHECK_EQ(viewId(0x8, -1, -1).first, 0x8);
        CHECK(viewId(0, 4, -1).second.find("0 viewID offsets") != std::string::npos);
        CHECK(viewId(0, -1, 8).second.find("2 viewID offsets") != std::string::npos);
        CHECK(viewId(0x80, -1, -1).second.find("outside a renderView_t") != std::string::npos);
    }
    {
        // Trace's record from both openings, refused for normals that
        // disagree, none stored, a record written past what is handed to it,
        // or a point copied from start.
        const auto trace = [](std::vector<std::uint8_t> body) {
            Arena a;
            const auto u32 = [](std::uintptr_t v) { return static_cast<std::uint32_t>(v); };
            const std::uintptr_t render = Naming(a, a.Str(kTech4), 4, 4);
            const std::uintptr_t gui = Naming(a, a.Str("idRenderWorld::GuiTrace: handle %i is NULL\n"), 12, 12);
            const std::uintptr_t model = Naming(a, a.Str("model"), 20, 20);
            const std::uintptr_t fn = Naming(a, a.Str("trace"), 24, 24, body);
            a.Const({0, u32(render), u32(gui), u32(model), u32(fn), 0});
            const DiscoveryResult r = Discover(a, a.map, a);
            CHECK(r.found);
            if (!r.found) return std::string("not found");
            if (r.found->trace == fn) return "+" + std::to_string(r.found->traceNormal) + " " + std::to_string(r.found->traceBytes);
            return r.found->traceWhy;
        };
        CHECK_EQ(trace(Cat(TraceOpening(true), TraceNormal(0x10))), std::string("+16 28"));
        CHECK_EQ(trace(Cat(TraceOpening(false), TraceNormal(0x18))), std::string("+24 36"));
        CHECK(trace(Cat(Cat(TraceOpening(true), TraceNormal(0x10)), TraceNormal(0x20))).find("2 different normals") != std::string::npos);
        CHECK(trace(TraceOpening(true)).find("0 different normals") != std::string::npos);
        // lea ecx, [edx + 4]; mov dword [edx + 0x100], 0
        const std::vector<std::uint8_t> beyond{0x8D, 0x4A, 0x04, 0xC7, 0x82, 0x00, 0x01, 0, 0, 0, 0, 0, 0};
        CHECK(trace(Cat(Cat(TraceOpening(true), TraceNormal(0x10)), beyond)).find("more than the 0x100") != std::string::npos);
        std::vector<std::uint8_t> fromStart = Cat(TraceOpening(true), TraceNormal(0x10));
        fromStart[5] = 0x0C;  // the point copied from start, [ebp + 0xc]
        CHECK(trace(fromStart).find("does not open") != std::string::npos);
    }
    {
        // BFG's RenderSprite: its state, the third argument, pushed for a
        // function whose two fadds of it give tx; refused when the fadds are
        // not side by side or RenderSprite keeps no frame.
        const auto sprite = [](std::uint8_t tx, std::uint8_t ty, bool frame) {
            Arena a;
            const std::uintptr_t render = Naming(a, a.Str(kTech4), 4, 4);
            Caller(a, render);
            const std::uintptr_t multiply = a.Function({0x55, 0x8B, 0xEC,                  // push ebp; mov ebp, esp
                                                        0x8B, 0x55, 0x0C,                  // mov edx, [ebp + 0xc]
                                                        0xD9, 0x01, 0xD8, 0x42, tx,        // fld dword [ecx]; fadd dword [edx + tx]
                                                        0xD9, 0x41, 0x04, 0xD8, 0x42, ty,  // fld dword [ecx + 4]; fadd dword [edx + ty]
                                                        0x5D, 0xC2, 0x08, 0x00});          // pop ebp; ret 8
            // Naming puts the body 3 bytes in, past push ebp; mov ebp, esp.
            const std::uintptr_t at = a.NextFunction();
            std::vector<std::uint8_t> body{0x8B, 0x7D, 0x10,  // mov edi, [ebp + 0x10]
                                           0x57,              // push edi
                                           0x50,              // push eax
                                           0xE8};             // call multiply
            Imm32(body, static_cast<std::uint32_t>(multiply - (at + 3 + body.size() + 4)));
            const std::uintptr_t fn = Naming(a, a.Str("%s: RenderSprite: spriteInstance == NULL"), 20, 20, body);
            if (!frame) a.PutV<std::uint8_t>(fn + 2, 0xE8);  // mov ebp, eax in place of mov ebp, esp
            Caller(a, fn);
            const DiscoveryResult r = Discover(a, a.map, a);
            CHECK(r.found);
            if (!r.found) return std::string("not found");
            if (r.found->renderSprite == fn) return "+" + std::to_string(r.found->spriteTx);
            return r.found->renderSpriteWhy;
        };
        CHECK_EQ(sprite(0x10, 0x14, true), std::string("+16"));
        CHECK(sprite(0x10, 0x18, true).find("0 functions adding") != std::string::npos);
        CHECK(sprite(0x10, 0x14, false).find("keeps no ebp frame") != std::string::npos);
    }
    {
        Arena a;
        std::vector<std::uintptr_t> entries{0x1000, 0x2000, 0x3000};
        CHECK_EQ(EntryBefore(entries, 0x2500, 0x1000), std::uintptr_t{0x2000});
        CHECK_EQ(EntryBefore(entries, 0x2000, 0x1000), std::uintptr_t{0x2000});
        CHECK_EQ(EntryBefore(entries, 0x0800, 0x1000), std::uintptr_t{0});
        CHECK_EQ(EntryBefore(entries, 0x3800, 0x400), std::uintptr_t{0});
    }
#endif
}

// A view turned `yawDeg` about world up, as id rows: forward, left, up.
void PutAxis(Arena& a, std::uintptr_t at, double yawDeg) {
    const double r = yawDeg * 3.14159265358979323846 / 180.0;
    const float m[9] = {static_cast<float>(std::cos(r)), static_cast<float>(std::sin(r)), 0,
                        static_cast<float>(-std::sin(r)), static_cast<float>(std::cos(r)), 0,
                        0, 0, 1};
    a.Put(at, m, sizeof m);
}

void PutVec(Arena& a, std::uintptr_t at, float x, float y, float z) {
    const float v[3] = {x, y, z};
    a.Put(at, v, sizeof v);
}

// Doom 3: viewID, x, y, width, height, fov_x, fov_y, vieworg, viewaxis.
std::uintptr_t Doom3View(Arena& a, float x, double yaw) {
    const std::uintptr_t v = a.Heap(kFitBytes);
    a.PutV<std::int32_t>(v, 1);
    a.PutV<std::int32_t>(v + 0x0C, 640);
    a.PutV<std::int32_t>(v + 0x10, 480);
    a.PutV<float>(v + 0x14, 90.0f);
    a.PutV<float>(v + 0x18, 73.7398f);
    PutVec(a, v + 0x1C, x, 200.0f, 64.0f);
    PutAxis(a, v + 0x28, yaw);
    return v;
}

// Doom 3 BFG: viewID, fov_x, fov_y, vieworg, vieworg_weapon, viewaxis.
std::uintptr_t BfgView(Arena& a, bool weaponEye) {
    const std::uintptr_t v = a.Heap(kFitBytes);
    a.PutV<std::int32_t>(v, 1);
    a.PutV<float>(v + 0x04, 106.26f);
    a.PutV<float>(v + 0x08, 73.74f);
    PutVec(a, v + 0x0C, 100.0f, 200.0f, 64.0f);
    if (weaponEye) PutVec(a, v + 0x18, 100.0f, 200.0f, 64.0f);
    PutAxis(a, v + 0x24, 30.0);
    return v;
}

// Indiana Jones and the Great Circle: fov_x +0x64, fov_y +0x68, near and far
// clip +0x84 and +0x88, vieworg +0xA8 in metres, viewaxis +0xB4.
std::uintptr_t IndyView(Arena& a) {
    const std::uintptr_t v = a.Heap(kFitBytes);
    a.PutV<float>(v + 0x64, 90.0f);
    a.PutV<float>(v + 0x68, 58.7155f);
    // Other angles the game keeps between the pair and the clip planes, all
    // 90 in the main menu (2026-11-03).
    for (std::uintptr_t o = 0x6C; o <= 0x80; o += 4) a.PutV<float>(v + o, 90.0f);
    a.PutV<float>(v + 0x84, 0.06f);
    a.PutV<float>(v + 0x88, 8192.0f);
    PutVec(a, v + 0xA8, 12.5f, -3.0f, 1.7f);
    PutAxis(a, v + 0xB4, -45.0);
    return v;
}

// BRINK's renderView_t (brink.exe 0x2eec0 copies it): x, y, width and height
// as fractions +0x8, the angles +0x18, an orthographic size +0x20 that is zero
// in a perspective view, vieworg +0x28, viewaxis +0x34.
void PutBrinkView(Arena& a, std::uintptr_t v, float x, double yaw) {
    a.PutV<float>(v + 0x10, 1.0f);
    a.PutV<float>(v + 0x14, 1.0f);
    a.PutV<float>(v + 0x18, 90.0f);
    a.PutV<float>(v + 0x1C, 73.7398f);
    PutVec(a, v + 0x28, x, 0.0f, 0.0f);
    PutAxis(a, v + 0x34, yaw);
}

// What BRINK's RenderScene is handed: two views, the second the one drawn.
constexpr std::uintptr_t kBrinkDrawn = 0xdc;

// The single layout at `view`, or none; a second is a failed check.
std::optional<ViewLayout> Fit(const cameraunlock::memory::Memory& mem, std::uintptr_t view) {
    const std::vector<ViewLayout> all = FitAll(mem, view);
    CHECK(all.size() <= 1);
    if (all.empty()) return std::nullopt;
    return all.front();
}

void TestFit() {
    Arena a;
    {
        const std::optional<ViewLayout> l = Fit(a, Doom3View(a, 100.0f, 30.0));
        CHECK(l);
        if (l) {
            CHECK_EQ(l->fovX, 0x14);
            CHECK(l->origins == std::vector<std::int32_t>{0x1C});
            CHECK_EQ(l->axis, 0x28);
        }
    }
    {
        const std::optional<ViewLayout> l = Fit(a, BfgView(a, true));
        CHECK(l);
        if (l) {
            CHECK_EQ(l->fovX, 0x04);
            CHECK((l->origins == std::vector<std::int32_t>{0x0C, 0x18}));
            CHECK_EQ(l->axis, 0x24);
        }
    }
    {
        // The game never sets the weapon eye, so in Doom 3 BFG it stays zero
        // and the eye is the vec3 before it.
        const std::optional<ViewLayout> l = Fit(a, BfgView(a, false));
        CHECK(l);
        if (l) {
            CHECK_EQ(l->fovX, 0x04);
            CHECK(l->origins == std::vector<std::int32_t>{0x0C});
            CHECK_EQ(l->axis, 0x24);
        }
    }
    {
        const std::optional<ViewLayout> l = Fit(a, IndyView(a));
        CHECK(l);
        if (l) {
            CHECK_EQ(l->fovX, 0x64);
            CHECK(l->origins == std::vector<std::int32_t>{0xA8});
            CHECK_EQ(l->axis, 0xB4);
        }
    }
    {
        // A mirrored basis (left flipped to right) is not a view axis.
        const std::uintptr_t v = Doom3View(a, 100.0f, 0.0);
        PutVec(a, v + 0x28 + 12, 0.0f, -1.0f, 0.0f);
        CHECK(!Fit(a, v));
    }
    {
        // A view at the world origin has not been placed yet.
        const std::uintptr_t v = Doom3View(a, 0.0f, 0.0);
        PutVec(a, v + 0x1C, 0.0f, 0.0f, 0.0f);
        CHECK(!Fit(a, v));
    }
    {
        // No angle pair before the eye.
        const std::uintptr_t v = Doom3View(a, 100.0f, 0.0);
        a.PutV<float>(v + 0x14, 0.0f);
        CHECK(!Fit(a, v));
    }
    CHECK(!Fit(a, a.Heap(kFitBytes)));
    {
        // BRINK: the view drawn sits 0xdc into the object.
        const std::uintptr_t o = a.Heap(kFitBytes);
        PutBrinkView(a, o + kBrinkDrawn, 120.0f, 30.0);
        const std::optional<ViewLayout> l = Fit(a, o);
        CHECK(l);
        if (l) {
            CHECK_EQ(l->fovX, 0xdc + 0x18);
            CHECK(l->origins == std::vector<std::int32_t>{0xdc + 0x28});
            CHECK_EQ(l->axis, 0xdc + 0x34);
        }
    }
    {
        // BRINK's menus draw from the origin; the angles are not straight
        // before the zero eye, so it is not taken for BFG's weapon eye.
        const std::uintptr_t o = a.Heap(kFitBytes);
        PutBrinkView(a, o, 0.0f, 0.0);
        a.PutV<float>(o + 0x1C, 46.8f);
        CHECK(!Fit(a, o));
    }
    {
        // Two views in one argument: both found, in order.
        const std::uintptr_t o = a.Heap(kFitBytes);
        PutBrinkView(a, o, 50.0f, 0.0);
        PutBrinkView(a, o + kBrinkDrawn, 120.0f, 30.0);
        const std::vector<ViewLayout> all = FitAll(a, o);
        CHECK_EQ(all.size(), std::size_t{2});
        if (all.size() == 2) {
            CHECK_EQ(all[0].axis, 0x34);
            CHECK_EQ(all[1].axis, 0xdc + 0x34);
        }
    }
    {
        // An eye whose three coordinates are one value, with that value at
        // every word before it, has a copy at every word in reach: the most
        // copies a layout holds, which the render hook has room to save.
        const std::uintptr_t v = a.Heap(kFitBytes);
        a.PutV<float>(v + 0x18, 90.0f);
        a.PutV<float>(v + 0x1C, 73.7398f);
        for (std::uintptr_t at = 0x20; at < 0x4C; at += 4) a.PutV<float>(v + at, 5.0f);
        PutAxis(a, v + 0x4C, 0.0);
        const std::optional<ViewLayout> l = Fit(a, v);
        CHECK(l);
        if (l) {
            CHECK_EQ(l->origins.size(), kMaxOrigins);
            CHECK_EQ(l->origins.front(), 0x20);
            CHECK_EQ(l->origins.back(), 0x40);
        }
    }
}

// The fitter's marks, written into the arena.
ViewFitter::SwapWord Writer(Arena& a) {
    return [&a](std::uintptr_t at, std::uint32_t expected, std::uint32_t desired) {
        std::uint32_t held = 0;
        if (!a.Read(at, &held, sizeof held) || held != expected) return false;
        a.PutV(at, desired);
        return true;
    };
}

// One render call: its pointers offered as it starts and again once it has
// returned, with nothing changed between.
bool Call(ViewFitter& f, const Arena& a, const std::vector<std::uintptr_t>& pointers) {
    f.Offer(a, pointers);
    f.Returned(a, pointers);
    return f.Decided();
}

void TestFitter() {
    Arena a;
    // The render world, which holds something view shaped that never moves,
    // in ecx; the real view in the first stack argument.
    const std::uintptr_t world = Doom3View(a, 5.0f, 10.0);
    {
        ViewFitter f({"ecx", "stack 1"}, Writer(a));
        bool decided = false;
        for (int i = 0; i < ViewFitter::kStreak - 1; ++i) decided = Call(f, a, {world, Doom3View(a, 100.0f + i, 30.0)});
        CHECK(!decided);
        decided = Call(f, a, {world, Doom3View(a, 200.0f, 30.0)});
        CHECK(decided);
        CHECK_EQ(f.Chosen(), 1);
        CHECK_EQ(f.ChosenName(), std::string("stack 1"));
        CHECK_EQ(f.Layout().axis, 0x28);
    }
    {
        // The only argument that fits is the view, moving or not (a player
        // standing still).
        ViewFitter f({"rcx"}, Writer(a));
        for (int i = 0; i < ViewFitter::kStreak; ++i) Call(f, a, {world});
        CHECK(f.Decided());
    }
    {
        // Two that fit and neither moves: no telling which, so no choice.
        ViewFitter f({"rcx", "rdx"}, Writer(a));
        const std::uintptr_t still = Doom3View(a, 100.0f, 0.0);
        for (int i = 0; i < 3 * ViewFitter::kStreak; ++i) Call(f, a, {world, still});
        CHECK(!f.Decided());
    }
    {
        // BRINK: RenderScene copies the drawn view from its argument + 0xdc
        // into this + 0x1dc, and draws from the copy. The argument also holds
        // a view of its own at +0, which stays put.
        const std::uintptr_t self = a.Heap(kFitBytes);
        const std::uintptr_t arg = a.Heap(kFitBytes);
        PutBrinkView(a, arg, 50.0f, 0.0);
        PutBrinkView(a, self + 0x1dc, 10.0f, 0.0);
        ViewFitter f({"ecx", "stack 1"}, Writer(a));
        for (int i = 0; i < 2 * ViewFitter::kStreak && !f.Decided(); ++i) {
            PutBrinkView(a, arg + kBrinkDrawn, 100.0f + i, 30.0 + i);
            f.Offer(a, std::vector<std::uintptr_t>{self, arg});
            std::uint8_t view[0x58];
            a.Read(arg + kBrinkDrawn, view, sizeof view);
            a.Put(self + 0x1dc, view, sizeof view);
            f.Returned(a, std::vector<std::uintptr_t>{self, arg});
        }
        CHECK(f.Decided());
        CHECK_EQ(f.ChosenName(), std::string("stack 1"));
        CHECK_EQ(f.Layout().axis, static_cast<std::int32_t>(kBrinkDrawn + 0x34));
    }
    {
        // BRINK's spectator camera standing still while the argument's own
        // view at +0 moves: the copy and its source hold the same pose, and a
        // mark on one shows which fills which. The mark is put back.
        const std::uintptr_t self = a.Heap(kFitBytes);
        const std::uintptr_t arg = a.Heap(kFitBytes);
        PutBrinkView(a, arg + kBrinkDrawn, 100.0f, 30.0);
        ViewFitter f({"ecx", "stack 1"}, Writer(a));
        const auto call = [&] {
            f.Offer(a, std::vector<std::uintptr_t>{self, arg});
            std::uint8_t view[0x58];
            a.Read(arg + kBrinkDrawn, view, sizeof view);
            a.Put(self + 0x1dc, view, sizeof view);
            f.Returned(a, std::vector<std::uintptr_t>{self, arg});
        };
        for (int i = 0; i < 3 * ViewFitter::kStreak && !f.Decided(); ++i) {
            PutBrinkView(a, arg, 50.0f + i, 0.0 + i);
            call();
        }
        CHECK(f.Decided());
        CHECK_EQ(f.ChosenName(), std::string("stack 1"));
        CHECK_EQ(f.Layout().axis, static_cast<std::int32_t>(kBrinkDrawn + 0x34));
        float x = 0.0f;
        a.Read(arg + kBrinkDrawn + 0x28, &x, sizeof x);
        CHECK_EQ(x, 100.0f);
    }
    {
        // BRINK's intro (2026-11-03): the argument's view at +0 moves with
        // the drawn one, eye for eye, so either could fill the copy; each view
        // also keeps a second eye and axis at +0x58 and +0x64. A mark on one
        // shows which the copy is filled from.
        const std::uintptr_t self = a.Heap(kFitBytes);
        const std::uintptr_t arg = a.Heap(kFitBytes);
        ViewFitter f({"ecx", "stack 1"}, Writer(a));
        const auto put = [&](std::uintptr_t v, float x, double yaw) {
            PutBrinkView(a, v, x, yaw);
            PutVec(a, v + 0x58, x, 0.0f, 0.0f);
            PutAxis(a, v + 0x64, yaw);
        };
        const auto call = [&] {
            f.Offer(a, std::vector<std::uintptr_t>{self, arg});
            std::uint8_t view[0x88];
            a.Read(arg + kBrinkDrawn, view, sizeof view);
            a.Put(self + 0x1dc, view, sizeof view);
            f.Returned(a, std::vector<std::uintptr_t>{self, arg});
        };
        for (int i = 0; i < 3 * ViewFitter::kStreak && !f.Decided(); ++i) {
            put(arg, 100.0f + i, 10.0 + i);
            put(arg + kBrinkDrawn, 100.0f + i, 10.0 + i);
            call();
        }
        CHECK(f.Decided());
        CHECK_EQ(f.ChosenName(), std::string("stack 1"));
        CHECK_EQ(f.Layout().axis, static_cast<std::int32_t>(kBrinkDrawn + 0x34));
        CHECK(f.Layout().origins == std::vector<std::int32_t>{static_cast<std::int32_t>(kBrinkDrawn + 0x28)});
    }
    {
        // A copy filled from another view once the camera changes: the view
        // that fills it now is the one taken.
        const std::uintptr_t self = a.Heap(kFitBytes);
        const std::uintptr_t arg = a.Heap(kFitBytes);
        ViewFitter f({"ecx", "stack 1"}, Writer(a));
        for (int i = 0; i < 3 * ViewFitter::kStreak; ++i) {
            PutBrinkView(a, arg, 50.0f + i, 0.0 + i);
            PutBrinkView(a, arg + kBrinkDrawn, 100.0f + i, 30.0 + i);
            f.Offer(a, std::vector<std::uintptr_t>{self, arg});
            std::uint8_t view[0x58];
            a.Read(i < 2 ? arg + kBrinkDrawn : arg, view, sizeof view);
            a.Put(self + 0x1dc, view, sizeof view);
            f.Returned(a, std::vector<std::uintptr_t>{self, arg});
        }
        CHECK(f.Decided());
        CHECK_EQ(f.Layout().axis, 0x34);
    }
    {
        // The same pose further into another argument that is not filled
        // from it: once marks show that, the moving view is taken.
        const std::uintptr_t fixed = Doom3View(a, 5.0f, 10.0);
        ViewFitter f({"rcx", "rdx"}, Writer(a));
        for (int i = 0; i < 4 * ViewFitter::kStreak && !f.Decided(); ++i) {
            const std::uintptr_t view = Doom3View(a, 100.0f + i, 30.0);
            std::uint8_t bytes[0x58];
            a.Read(fixed, bytes, sizeof bytes);
            const std::uintptr_t carrier = a.Heap(kFitBytes);
            a.Put(carrier, bytes, sizeof bytes);
            a.Read(view, bytes, sizeof bytes);
            a.Put(carrier + 0x100, bytes, sizeof bytes);
            Call(f, a, {view, carrier});
        }
        CHECK(f.Decided());
        CHECK_EQ(f.ChosenName(), std::string("rcx"));
    }
    {
        // Indiana Jones: rcx holds the view and rdx a struct carrying a copy
        // of it further in, and r8 points 0x10 before rdx, into the same
        // copy (2026-11-03); the same moving view in all three is rcx's.
        ViewFitter f({"rcx", "rdx", "r8"}, Writer(a));
        for (int i = 0; i < 4 * ViewFitter::kStreak && !f.Decided(); ++i) {
            const std::uintptr_t view = IndyView(a);
            PutVec(a, view + 0xA8, 12.5f + i, -3.0f, 1.7f);
            const std::uintptr_t carrier = a.Heap(kFitBytes);
            std::uint8_t bytes[0xD8];
            a.Read(view, bytes, sizeof bytes);
            a.Put(carrier + 0x30, bytes, sizeof bytes);
            Call(f, a, {view, carrier + 0x10, carrier});
        }
        CHECK(f.Decided());
        CHECK_EQ(f.ChosenName(), std::string("rcx"));
        CHECK_EQ(f.Layout().axis, 0xB4);
    }
    {
        // Two that move apart: no telling which, so no choice.
        ViewFitter f({"rcx", "rdx"}, Writer(a));
        for (int i = 0; i < 2 * ViewFitter::kStreak; ++i) Call(f, a, {Doom3View(a, 100.0f + i, 0.0), Doom3View(a, 300.0f - i, 0.0)});
        CHECK(!f.Decided());
    }
    {
        // A call that does not fit restarts the streak.
        ViewFitter f({"rcx"}, Writer(a));
        for (int i = 0; i < ViewFitter::kStreak - 1; ++i) Call(f, a, {Doom3View(a, 100.0f + i, 0.0)});
        Call(f, a, {a.Heap(kFitBytes)});
        for (int i = 0; i < ViewFitter::kStreak - 1; ++i) Call(f, a, {Doom3View(a, 100.0f + i, 0.0)});
        CHECK(!f.Decided());
        Call(f, a, {Doom3View(a, 300.0f, 0.0)});
        CHECK(f.Decided());
    }
}

// A profile that must parse; a throw is a failed check, not a crashed run.
std::optional<uht::idtech::profile::Profile> Parsed(const std::string& text) {
    try {
        return uht::idtech::profile::Parse(text, "test.toml");
    } catch (const std::exception& e) {
        std::printf("unexpected: %s\n", e.what());
        return std::nullopt;
    }
}

// A profile that must be refused for `why`, not for something else.
bool Refused(const std::string& text, const std::string& why) {
    try {
        uht::idtech::profile::Parse(text, "test.toml");
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(why) != std::string::npos) return true;
        std::printf("refused for another reason: %s\n", e.what());
    }
    return false;
}

void TestProfile() {
    {
        const auto d = Parsed("schema = 1\n[game]\nname = \"Doom 3\"\nengine = \"idtech\"\nexe = \"Doom3.exe\"\n");
        CHECK(d);
        if (d) {
            CHECK(d->playerViewGate);
            CHECK(test::Near(d->unitsPerMetre, 39.3701));
            CHECK_EQ(d->exes.size(), std::size_t{1});
        }
    }
    {
        const auto d = Parsed("schema = 1\n[game]\nengine = \"idtech\"\n[gates]\nplayer_view = false\n[view]\nunits_per_metre = 1\n");
        CHECK(d);
        if (d) {
            CHECK(!d->playerViewGate);
            CHECK(test::Near(d->unitsPerMetre, 1.0));
        }
    }
    {
        const auto d = Parsed("schema = 1\n[collision]\nradius_cm = 10\n");
        CHECK(d && test::Near(d->collision.radiusCm, 10.0));
    }
    // The point light flag is read from UpdateLightDef's code, never named.
    CHECK(Refused("schema = 1\n[light]\npoint_light_flag = 0x3b\n", "no key 'light'"));
    {
        const auto d = Parsed("schema = 1\n[gates]\nmenu_eyes = [[-50.0, 0, 0, 1, 0, 0], [56, 240, -272.2, 0, 1, 0]]\n[reticle]\nsprites = [\"a\", \"b\"]\n");
        CHECK(d);
        if (d) {
            CHECK(d->menuEyes.size() == 2 && d->menuEyes[0].eye[0] == -50.0 && d->menuEyes[1].eye[2] == -272.2 &&
                  d->menuEyes[1].forward[1] == 1.0);
            CHECK_EQ(d->reticleSprites.size(), std::size_t{2});
        }
    }
    {
        const auto d = Parsed("schema = 1\n[reticle]\nplaced_in_world = true\naim_point = \"<idPlayer>.focusTracker.focusTrace.tr.endpos\"\n");
        CHECK(d && d->reticleInWorld && d->reticleSprites.empty());
        CHECK(d && d->reticleAimPoint && d->reticleAimPoint->object && d->reticleAimPoint->object->root == "idPlayer" &&
              d->reticleAimPoint->object->fields.size() == 4);
        const auto none = Parsed("schema = 1\n[reticle]\nsprites = [\"a\"]\n");
        CHECK(none && !none->reticleInWorld);
    }
    CHECK(Refused("schema = 1\n[reticle]\nplaced_in_world = true\nsprites = [\"a\"]\n", "give one or the other"));
    CHECK(Parsed("schema = 1\n[reticle]\nsprites = [\"a.swf:b\"]\n"));
    for (const char* bad : {"", ":b", "a.swf:"})
        CHECK(Refused(std::string{"schema = 1\n[reticle]\nsprites = [\""} + bad + "\"]\n", "with both"));
    {
        const auto d = Parsed("schema = 1\n[reticle]\nelement = \"idLogicUISystemController_CrosshairRelic.spriteParent\"\n"
                              "element_update = \"crosshairUpdateIndex\"\n[markers]\nelement = \"idLogicUIInworldMarkerElement\"\n");
        CHECK(d);
        if (d) {
            CHECK(d->reticleElementClass == "idLogicUISystemController_CrosshairRelic" && d->reticleElementField == "spriteParent");
            CHECK(d->reticleElementUpdate == "crosshairUpdateIndex");
            CHECK(d->markerElement == "idLogicUIInworldMarkerElement");
        }
    }
    CHECK(Refused("schema = 1\n[reticle]\nelement = \"A.b\"\n", "give element_update"));
    CHECK(Refused("schema = 1\n[reticle]\nelement = \"Ab\"\nelement_update = \"c\"\n", "Class.field"));
    CHECK(Refused("schema = 1\n[reticle]\nelement = \"A.b.c\"\nelement_update = \"c\"\n", "Class.field"));
    CHECK(Refused("schema = 1\n[reticle]\nelement_update = \"c\"\n", "only a logic UI crosshair"));
    CHECK(Refused("schema = 1\n[reticle]\nsprites = [\"a\"]\nelement = \"A.b\"\nelement_update = \"c\"\n", "give one or the other"));
    CHECK(Refused("schema = 1\n[markers]\nelement = \"\"\n", "[markers] element"));
    {
        const auto d = Parsed("schema = 1\n[markers]\nhud = \"idHUD_POI\"\n");
        CHECK(d && d->markerHud == "idHUD_POI" && d->markerElement.empty());
    }
    CHECK(Refused("schema = 1\n[markers]\nhud = \"\"\n", "[markers] hud"));
    CHECK(Refused("schema = 1\n[markers]\nhud = \"A\"\nelement = \"B\"\n", "one of the two"));
    CHECK(Refused("schema = 1\n[markers]\n", "one of the two"));
    CHECK(Refused("schema = 1\n[reticle]\nplaced_in_world = true\ndistance_m = 50\n", "distance_m has no meaning"));
    CHECK(Refused("schema = 1\n[reticle]\nplaced_in_world = true\nguis = [\"guis/cursor.gui\"]\n", "give one or the other"));
    CHECK(Refused("schema = 1\n[reticle]\nguis = [\"\"]\n", "path the game loads it by"));
    CHECK(Refused("schema = 1\n[reticle]\nplaced_in_world = true\n", "give the aim_point"));
    CHECK(Refused("schema = 1\n[reticle]\naim_point = \"<idPlayer>.focusTracker\"\n", "only a crosshair placed_in_world, drawn as sprites or on an idUi canvas"));
    {
        const auto d = Parsed("schema = 1\n[reticle]\ncanvas = \"idUIWidget_Hud_Screen_Reticle\"\naim_point = \"<idPlayer>.focusTracker.focusTrace.end\"\n");
        CHECK(d && d->reticleCanvas == "idUIWidget_Hud_Screen_Reticle" && d->reticleAimPoint && d->reticleSprites.empty());
    }
    CHECK(Refused("schema = 1\n[reticle]\ncanvas = \"\"\n", "name the idUIWidget class"));
    CHECK(Refused("schema = 1\n[reticle]\ncanvas = \"A\"\nsprites = [\"a\"]\n", "give one or the other"));
    CHECK(Refused("schema = 1\n[reticle]\ncanvas = \"A\"\nelement = \"A.b\"\nelement_update = \"c\"\n", "give one or the other"));
    {
        const auto d = Parsed("schema = 1\n[reticle]\nsprites = [\"mc_reticle_cont\"]\naim_point = \"<idPlayer>.playerVolatileUnsaved.focusTracker.focusTrace.tr.endpos\"\n");
        CHECK(d && !d->reticleInWorld && d->reticleSprites.size() == 1 && d->reticleAimPoint && d->reticleAimPoint->object &&
              d->reticleAimPoint->object->fields.size() == 5);
    }
    CHECK(Refused("schema = 1\n[reticle]\nplaced_in_world = true\naim_point = \"cvar.g_fov\"\n", "<Class>.field path"));
    {
        const auto d = Parsed("schema = 1\n[reticle]\nguis = [\"guis/cursor.gui\"]\n");
        CHECK(d && d->reticleGuis.size() == 1 && d->reticleGuis[0] == "guis/cursor.gui" && !d->reticleInWorld);
    }
    {
        const auto d = Parsed("schema = 1\n[reticle]\nwindows = [\"crosshairParent\"]\n");
        CHECK(d && d->reticleWindows == std::vector<std::string>{"crosshairParent"} && d->reticleGuis.empty() && !d->reticleInWorld);
    }
    CHECK(Refused("schema = 1\n[reticle]\nwindows = [\"\"]\n", "its windowDef gives it"));
    CHECK(Refused("schema = 1\n[reticle]\nwindows = [\"a\"]\nguis = [\"guis/cursor.gui\"]\n", "give one or the other"));
    CHECK(Refused("schema = 1\n[reticle]\nwindows = [\"a\"]\nplaced_in_world = true\naim_point = \"<idPlayer>.x\"\n", "give one or the other"));
    CHECK(Refused("schema = 1\n[gates]\nmenu_eyes = [[1, 0, 0]]\n", "six numbers"));
    CHECK(Refused("schema = 1\n[gates]\nmenu_eyes = [1, 0, 0, 1, 0, 0]\n", "six numbers"));
    CHECK(Refused("schema = 1\n[gates]\nmenu_eyes = [[1, 0, 0, 2, 0, 0]]\n", "unit vector"));
    {
        const auto d = Parsed("schema = 1\n[lacks]\nlight = \"no torch\"\nhead = \"no head\"\n");
        CHECK(d && d->lacksLight == std::optional<std::string>("no torch") && d->lacksHead == std::optional<std::string>("no head"));
        const auto none = Parsed("schema = 1\n");
        CHECK(none && !none->lacksLight && !none->lacksHead);
    }
    CHECK(Refused("schema = 1\n[lacks]\nlight = \"\"\n", "say what the game lacks"));
    CHECK(Refused("schema = 1\n[lacks]\nsights = \"x\"\n", "sights"));
    // Game state is read by path only by a gate: a console variable, or a
    // field of a live object by class.
    {
        const auto d = Parsed("schema = 1\n[[gate]]\nkind = \"unless_equals\"\npath = \"cvar.si_playMode\"\nvalue = 0\nreason = \"r\"\n");
        CHECK(d);
        if (d) {
            CHECK(d->gates.size() == 1 && d->gates[0].path.cvar == "si_playMode" && d->gates[0].value == 0.0 && d->gates[0].reason == "r");
            CHECK(d->gates[0].kind == uht::profile::BasicGate<uht::idtech::profile::Path>::Kind::UnlessEquals);
        }
    }
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"game.paused\"\n", "reads console variables"));
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"cvar.\"\n", "reads console variables"));
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"cvar.a.b\"\n", "reads console variables"));
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"view_near\"\npath = \"cvar.x\"\n", "reads a point"));
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"class\"\npath = \"<idPlayer>.x\"\nforbid = [\"idMenu\"]\n", "no class gate"));
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"view_near\"\npath = \"<idPlayer>.eye\"\nmax_deg = 20\n", "max_deg has no meaning"));
    // Written out at its default too.
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"view_near\"\npath = \"<idPlayer>.eye\"\nmax_deg = 35\n", "max_deg has no meaning"));
    {
        const auto d = Parsed("schema = 1\n[[gate]]\nkind = \"view_near\"\npath = \"<idPlayer>.eye\"\nmax_cm = 90\nreason = \"r\"\n");
        CHECK(d && d->gates.size() == 1 && d->gates[0].path.object && d->gates[0].maxCm == 90);
    }
    {
        const auto d = Parsed("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"<idGameTimeManagerLocal>.paused\"\nreason = \"r\"\n");
        CHECK(d && d->gates.size() == 1 && d->gates[0].path.object && d->gates[0].path.cvar.empty());
        if (d && d->gates.size() == 1 && d->gates[0].path.object) {
            CHECK(d->gates[0].path.object->classRoot && d->gates[0].path.object->root == "idGameTimeManagerLocal");
            CHECK(d->gates[0].path.object->fields.size() == 1 && d->gates[0].path.object->fields[0] == "paused");
        }
        // An object gate may compare a fraction.
        CHECK(Parsed("schema = 1\n[[gate]]\nkind = \"while_above\"\nvalue = 0.5\npath = \"<idPlayer>.x\"\nunreadable = \"pass\"\n"));
        CHECK(Refused("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"<idPlayer>.x\"\nunreadable = \"pass_if_missing\"\n", "no meaning for an object path"));
    }
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"<idPlayer>\"\n", "names no field"));
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"<idPlayer>.a\"\nunless = [\"cvar.b\"]\n", "read the same kind"));
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"cvar.b\"\nunless = [\"<idPlayer>.a\"]\n", "read the same kind"));
    CHECK(Refused("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"cvar.x\"\nunreadable = \"pass_if_missing\"\n", "means nothing for a cvar"));
    CHECK(Refused("schema = 1\n[[follow]]\ncomponent = \"cvar.flashlight\"\n", "turns no light named by path"));
    CHECK(Refused("schema = 1\n[ads]\naiming = \"cvar.zoomed\"\n", "a <Class>.field path"));
    CHECK(Refused("schema = 1\n[ads]\naiming = [\"<idPlayer>.zoomed\", \"cvar.zoomed\"]\n", "a <Class>.field path"));
    {
        const auto a = Parsed("schema = 1\n[ads]\naiming = [\"<idPlayer>.zoom.zoomedIn\", \"<idWeapon>.aimed\"]\n");
        CHECK(a && a->ads && a->ads->aiming.size() == 2);
        if (a && a->ads && a->ads->aiming.size() == 2) {
            CHECK(a->ads->aiming[0].object && a->ads->aiming[0].object->root == "idPlayer");
            CHECK(a->ads->aiming[0].object->fields == std::vector<std::string>({"zoom", "zoomedIn"}));
            CHECK(a->ads->aiming[1].object && a->ads->aiming[1].object->root == "idWeapon");
        }
    }
    CHECK(Refused("schema = 1\n[zoom]\nbase = \"cvar.ui_fov\"\n", "takes the zoom reference"));
    CHECK(Refused("schema = 1\n[view]\nunits_per_meter = 1\n", "units_per_meter"));
    CHECK(Refused("schema = 1\n[view]\nunits_per_metre = 0\n", "must be above 0"));
    CHECK(Refused("schema = 1\n[game]\nengine = \"idtech5\"\n", "engine is idtech5"));

    int shipped = 0;
    for (const auto& entry : ShippedProfiles(UHT_PROFILES_DIR)) {
        std::ifstream in(entry.path(), std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        const auto p = uht::idtech::profile::Parse(text.str(), entry.path().string());
        CHECK(!p.name.empty() && !p.exes.empty());
        ++shipped;
    }
    CHECK(shipped > 0);
}

// What the [[gate]]s on cvars hold the pose for: the unless, unless_any and unreadable keys.
void TestCVarGates() {
    std::map<std::string, std::optional<std::int32_t>> v;
    const auto read = [&v](const std::string& name) -> std::optional<std::int32_t> {
        const auto it = v.find(name);
        return it == v.end() ? std::nullopt : it->second;
    };
    const auto held = [&](const std::vector<uht::profile::BasicGate<uht::idtech::profile::Path>>& g) { return cvar::HeldBy(g, read); };

    const auto gates = [](const std::string& body) { return uht::idtech::profile::Parse("schema = 1\n" + body, "t").gates; };
    const auto gate = [&](const char* kind, const char* path, const std::string& rest = "") {
        return gates(std::string("[[gate]]\nkind = \"") + kind + "\"\npath = \"" + path + "\"\nreason = \"r\"\n" + rest);
    };
    v = {{"a", 1}, {"b", 0}, {"c", std::nullopt}};
    CHECK(held(gate("while_true", "cvar.a")) == "r (a 1)");
    CHECK(held(gate("while_true", "cvar.b")).empty());
    CHECK(held(gate("while_false", "cvar.b")) == "r (b 0)");
    CHECK(held(gate("while_equals", "cvar.a", "value = 1\n")) == "r (a 1)");
    CHECK(held(gate("unless_equals", "cvar.a", "value = 1\n")).empty());
    CHECK(held(gate("while_above", "cvar.a", "value = 0\n")) == "r (a 1)");
    CHECK(held(gate("while_below", "cvar.a", "value = 1\n")).empty());
    // unless stands aside only while every path reads non-zero; one that does
    // not read counts as zero. unless_any stands aside while any one does.
    CHECK(held(gate("while_true", "cvar.a", "unless = [\"cvar.a\"]\n")).empty());
    CHECK(held(gate("while_true", "cvar.a", "unless = [\"cvar.a\", \"cvar.c\"]\n")) == "r (a 1)");
    CHECK(held(gate("while_true", "cvar.a", "unless_any = [\"cvar.b\", \"cvar.a\"]\n")).empty());
    CHECK(held(gate("while_true", "cvar.a", "unless_any = [\"cvar.b\", \"cvar.c\"]\n")) == "r (a 1)");
    // A cvar that does not read holds the pose off unless the gate passes it.
    CHECK(held(gate("while_true", "cvar.c")) == "r (cvar c does not read)");
    CHECK(held(gate("while_true", "cvar.c", "unreadable = \"pass\"\n")).empty());
    // The first gate that holds is the one named.
    CHECK(held(gates("[[gate]]\nkind = \"while_false\"\npath = \"cvar.a\"\nreason = \"one\"\n"
                     "[[gate]]\nkind = \"while_true\"\npath = \"cvar.a\"\nreason = \"two\"\n")) == "two (a 1)");
    // A cvar reads as a whole number, so a fraction is refused at load.
    bool refused = false;
    try {
        gate("while_equals", "cvar.a", "value = 0.5\n");
    } catch (const std::exception&) {
        refused = true;
    }
    CHECK(refused);
}

#if !defined(_WIN64)
// An sdUIWindow laid out as DiscoverSdUi reads one: its RTTI, GetName (slot 5),
// ApplyLayout (slot 16) testing its layout flag and setting the rect through
// a property's Set, and the sum of the ancestors' rects (slot 51). Each
// function is written out by hand as the instructions discovery reads, with
// nops of this test's own between them; every offset is this test's own. Each field breaks
// one part.
struct SdUiShape {
    bool getName = true, origin = true, keepsProperty = true, twoSets = false;
    std::uint8_t valueAt = 8;
    std::uint8_t setPops = 4;
};
struct SdUiImage {
    std::uintptr_t vtable, applyLayout, set;
};
SdUiImage PutSdUi(Arena& a, const SdUiShape& s) {
    const std::uintptr_t typeName = a.Str(std::string(8, '\x01') + ".?AVsdUIWindow@@") + 8;
    const std::uintptr_t locator = a.Const({0, 0, 0, static_cast<std::uint32_t>(typeName - 8), 0});
    // The property's Set: the property kept in ebp, and the value in it loaded
    // into edi. The return is read for what it pops.
    const std::uintptr_t set = a.Function({
        0x90,                                                             // nop
        0x8B, static_cast<std::uint8_t>(s.keepsProperty ? 0xE9 : 0xEC),  // mov ebp, ecx (or mov ebp, esp)
        0x8D, 0x7D, s.valueAt,                                            // lea edi, [ebp + valueAt]
        0x90,                                                             // nop
        0xC2, s.setPops, 0x00,                                            // ret pops
    });
    const auto layout = [&] {
        const std::uintptr_t at = a.NextFunction();
        std::vector<std::uint8_t> b{0x8B, 0xF1,                          // mov esi, ecx
                                    0x8A, 0x86, 0xB4, 0x01, 0x00, 0x00,  // mov al, [esi + 0x1b4]
                                    0xA8, 0x04,                          // test al, 4
                                    0x90};                               // nop
        for (int i = 0; i < (s.twoSets ? 2 : 1); ++i) {
            b.insert(b.end(), {0x8D, 0x8E, 0xD0, 0x00, 0x00, 0x00});  // lea ecx, [esi + 0xd0]
            b.push_back(0xE8);                                        // call Set
            Imm32(b, static_cast<std::uint32_t>(set - (at + b.size() + 4)));
        }
        b.push_back(0xC3);  // ret
        return a.Function(b);
    }();
    const std::uintptr_t name = a.Function({
        static_cast<std::uint8_t>(s.getName ? 0x8B : 0x8D), 0x41, 0x10,  // mov eax, [ecx + 0x10] (or lea eax, [ecx + 0x10])
        0x90,                                                             // nop
        0x83, 0xC0, 0x04,                                                 // add eax, 4
        0xC3,                                                             // ret
    });
    const std::uintptr_t origin = a.Function({
        0x8B, 0x41, 0x58,                                                 // mov eax, [ecx + 0x58]
        0x90,                                                             // nop
        0x8B, static_cast<std::uint8_t>(s.origin ? 0x70 : 0x78), 0x14,   // mov esi, [eax + 0x14] (or into edi)
        0xD8, 0x86, 0xD8, 0x00, 0x00, 0x00,                               // fadd dword [esi + 0xd8]
        0xC3,                                                             // ret
    });
    const std::uintptr_t other = a.Function({0xC3});
    std::vector<std::uint32_t> table{static_cast<std::uint32_t>(locator)};
    for (std::size_t i = 0; i < 52; ++i)
        table.push_back(static_cast<std::uint32_t>(i == 5 ? name : i == 16 ? layout : i == 51 ? origin : other));
    return {a.Const(table) + 4, layout, set};
}

std::string SdUiWhy(const SdUiShape& s) {
    Arena a;
    PutSdUi(a, s);
    const SdUiResult r = DiscoverSdUi(a, a.map);
    return r.found ? "found" : r.why;
}

void TestSdUi() {
    {
        Arena a;
        const SdUiImage img = PutSdUi(a, {});
        const SdUiResult r = DiscoverSdUi(a, a.map);
        if (!r.found) std::printf("not found: %s\n", r.why.c_str());
        CHECK(r.found);
        if (r.found) {
            CHECK_EQ(r.found->vtable, img.vtable);
            CHECK_EQ(r.found->applyLayout, img.applyLayout);
            CHECK_EQ(r.found->setVec4, img.set);
            CHECK_EQ(r.found->nameAt, 0x10);
            CHECK_EQ(r.found->nameChars, 4);
            CHECK_EQ(r.found->parentNode, 0x58);
            CHECK_EQ(r.found->nodeWindow, 0x14);
            CHECK_EQ(r.found->rectProperty, 0xd0);
            CHECK_EQ(r.found->rectValue, 0xd8);
            CHECK_EQ(r.found->dirtyAt, 0x1b4);
            CHECK_EQ(r.found->dirtyMask, 4);
        }
    }
    const auto refused = [](const SdUiShape& s, const char* why) {
        const std::string got = SdUiWhy(s);
        if (got.find(why) == std::string::npos) std::printf("expected \"%s\", got \"%s\"\n", why, got.c_str());
        return got.find(why) != std::string::npos;
    };
    CHECK(refused({.getName = false}, "is not GetName"));
    CHECK(refused({.origin = false}, "does not add up its ancestors' rects"));
    CHECK(refused({.twoSets = true}, "more than once"));
    CHECK(refused({.valueAt = 4}, "does not write the value at +8"));
    // lea edi, [ebp + 8] in a frame of its own is its first argument, not the property's value.
    CHECK(refused({.keepsProperty = false}, "does not write the value at +8"));
    CHECK(refused({.setPops = 8}, "does not pop"));
    {
        Arena a;
        const SdUiResult r = DiscoverSdUi(a, a.map);
        CHECK(!r.found && r.why.find("RTTI type names sdUIWindow") != std::string::npos);
    }
}

// A static idCVar as brink gamex86.dll's constructor lays it out, registered
// with a cvar system that keeps the live value in a variable of its own.
void TestCVar() {
    Arena a;
    const std::uintptr_t name = a.Str("si_playMode");
    a.Str("si_playModeX");
    const std::uintptr_t internal = a.Heap(0x40), internalName = a.Heap(0x20);
    a.Put(internalName, "si_playmode", 12);
    a.PutV<std::uint32_t>(internal + cvar::kName, static_cast<std::uint32_t>(internalName));
    a.PutV<std::int32_t>(internal + cvar::kInteger, 2);
    const std::uintptr_t object = a.Data(0x40);
    a.PutV<std::uint32_t>(object + cvar::kName, static_cast<std::uint32_t>(name));
    a.PutV<std::uint32_t>(object + cvar::kFlags, 0x80482 | cvar::kStatic);
    a.PutV<std::int32_t>(object + cvar::kInteger, 0);
    a.PutV<std::uint32_t>(object + cvar::kInternal, static_cast<std::uint32_t>(internal));
    // Something else that points at the name, with no CVAR_STATIC: not a cvar.
    const std::uintptr_t table = a.Data(0x40);
    a.PutV<std::uint32_t>(table + cvar::kName, static_cast<std::uint32_t>(name));

    const std::optional<cvar::Found> f = cvar::Find(a, a.map, "si_playMode");
    CHECK(f && f->object == object && f->name == name);
    if (f) {
        CHECK(cvar::Integer(a, *f) == 2);
        a.PutV<std::int32_t>(internal + cvar::kInteger, 0);
        CHECK(cvar::Integer(a, *f) == 0);
        // The module's data no longer holds the cvar (unloaded, another module there).
        a.PutV<std::uint32_t>(object + cvar::kName, 0);
        CHECK(!cvar::Integer(a, *f) && !cvar::Holds(a, *f));
        a.PutV<std::uint32_t>(object + cvar::kName, static_cast<std::uint32_t>(name));
    }
    CHECK(!cvar::Find(a, a.map, "si_onlineMode"));
    CHECK(!cvar::Find(a, a.map, "si_play"));
    // id Tech names cvars without regard to case.
    const std::optional<cvar::Found> lower = cvar::Find(a, a.map, "si_playmode");
    CHECK(lower && lower->object == object);

    // Not registered yet: internalVar is the object itself.
    a.PutV<std::uint32_t>(object + cvar::kInternal, static_cast<std::uint32_t>(object));
    const std::optional<cvar::Found> own = cvar::Find(a, a.map, "si_playMode");
    // It is found, and still holds its name, but reads nothing: its value is
    // the constructor's 0, not the cvar's.
    CHECK(own && cvar::Holds(a, *own) && !cvar::Integer(a, *own));

    // An internalVar that names another cvar is not this one's.
    a.PutV<std::uint32_t>(object + cvar::kInternal, static_cast<std::uint32_t>(internal));
    a.Put(internalName, "si_rules", 9);
    CHECK(!cvar::Find(a, a.map, "si_playMode"));
    a.Put(internalName, "si_playMode", 12);

    // Two objects naming one cvar is refused, not guessed at.
    const std::uintptr_t twin = a.Data(0x40);
    for (std::uintptr_t o = 0; o < 0x30; o += 4) a.PutV<std::uint32_t>(twin + o, a.Or0<std::uint32_t>(object + o));
    bool threw = false;
    try {
        cvar::Find(a, a.map, "si_playMode");
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}
#endif

// Where the clean aim lands in a drawn view the head has turned, and which
// way the crosshair moves for it. id axes: rows forward, left, up.
void TestAim() {
    const double kDeg = 3.14159265358979323846 / 180.0;
    world::FrameView v;
    v.cleanEye = v.drawnEye = {0, 0, 0};
    v.cleanAxis = v.drawnAxis = idt::Mat3{{1, 0, 0, 0, 1, 0, 0, 0, 1}};
    v.fovX = v.fovY = 90.0f;
    const idt::Vec3 ahead{100, 0, 0};
    float x = 0, y = 0;

    // The head turned 30 degrees left: what was straight ahead is to the right.
    const float c = static_cast<float>(std::cos(30 * kDeg)), s = static_cast<float>(std::sin(30 * kDeg));
    v.drawnAxis = idt::Mat3{{c, s, 0, -s, c, 0, 0, 0, 1}};
    CHECK(world::AimOnScreen(v, ahead, x, y));
    CHECK(std::fabs(x - std::tan(30 * kDeg)) < 1e-4 && std::fabs(y) < 1e-4);

    // The head pitched 20 degrees up: what was straight ahead is below.
    const float cp = static_cast<float>(std::cos(20 * kDeg)), sp = static_cast<float>(std::sin(20 * kDeg));
    v.drawnAxis = idt::Mat3{{cp, 0, sp, 0, 1, 0, -sp, 0, cp}};
    CHECK(world::AimOnScreen(v, ahead, x, y));
    CHECK(std::fabs(x) < 1e-4 && std::fabs(y + std::tan(20 * kDeg)) < 1e-4);

    // Behind the eye, or level with it, it is not shown.
    CHECK(!world::AimOnScreen(v, idt::Vec3{-100, 0, 0}, x, y));
    CHECK(!world::AimOnScreen(v, idt::Vec3{0.01f, 100, 0}, x, y));
    // Off the side of a narrow view it lands past the edge, not at the centre.
    v.drawnAxis = idt::Mat3{{c, s, 0, -s, c, 0, 0, 0, 1}};
    v.fovX = 40.0f;
    CHECK(world::AimOnScreen(v, ahead, x, y));
    CHECK(std::fabs(x - std::tan(30 * kDeg) / std::tan(20 * kDeg)) < 1e-4 && x > 1.0f);

    // Right and down on a 1280 by 720 screen whose y runs down.
    float dx = 0, dy = 0;
    world::CursorShift(0.5f, -0.5f, 1280, 720, dx, dy);
    CHECK(dx == 320.0f && dy == 180.0f);

    // The gui an id Tech 6 Flash screen is drawn into: its viewport, or with
    // useVirtualSize its virtual size over the model's scale, as idSWF::Render
    // reads it.
    float w = 0, h = 0;
    const std::int32_t viewport[4] = {0, 0, 2560, 1440};
    CHECK(world::SwfGuiSize(false, 0, 0, 0, 0, viewport, w, h) && w == 2560.0f && h == 1440.0f);
    CHECK(world::SwfGuiSize(true, 1280, 720, 0.5f, 0.5f, viewport, w, h) && w == 2560.0f && h == 1440.0f);
    CHECK(!world::SwfGuiSize(true, 1280, 720, 0, 0, viewport, w, h));
    // Wolfenstein II's HUD gui as read in the game: y flipped in both.
    CHECK(world::SwfGuiSize(true, 2, -2, 0.0015625f, -2.0f / 720, viewport, w, h) && std::fabs(w - 1280) < 1e-2f && std::fabs(h - 720) < 1e-2f);
    CHECK(!world::SwfGuiSize(true, 2, 2, 0.0015625f, -2.0f / 720, viewport, w, h));
    const std::int32_t empty[4] = {10, 10, 10, 10};
    CHECK(!world::SwfGuiSize(false, 0, 0, 1, 1, empty, w, h));
    // An aim 0.25 right and 0.1 up moves a sprite in that gui by its own units.
    world::CursorShift(0.25f, 0.1f, 2560, 1440, dx, dy);
    CHECK(dx == 320.0f && std::fabs(dy + 72.0f) < 1e-4f);
}

// An id basis (rows forward, left, up) for a yaw left and a pitch up, in degrees.
struct Basis {
    double f[3], l[3], u[3];
};
Basis BasisOf(double yawDeg, double pitchDeg) {
    const double kDeg = 3.14159265358979323846 / 180.0;
    const double cy = std::cos(yawDeg * kDeg), sy = std::sin(yawDeg * kDeg), cp = std::cos(pitchDeg * kDeg), sp = std::sin(pitchDeg * kDeg);
    return {{cp * cy, cp * sy, sp}, {-sy, cy, 0}, {-sp * cy, -sp * sy, cp}};
}
idt::Mat3 AxisOf(const Basis& b) {
    idt::Mat3 m;
    for (int i = 0; i < 3; ++i) {
        m.m[i] = static_cast<float>(b.f[i]);
        m.m[3 + i] = static_cast<float>(b.l[i]);
        m.m[6 + i] = static_cast<float>(b.u[i]);
    }
    return m;
}

// The Great Circle's logic UI crosshair (y down, resting at the canvas's
// centre) and The Dark Ages' idUi canvas crosshair (y up, the root's centre)
// at 16:9, 21:9 and 32:9, and with a 16:9 picture between bars on 32:9: each
// lands within 0.5 px of a pinhole of the clean aim wherever its HUD, the
// picture and the screen are one shape, and holds everywhere else, since how
// either HUD is laid over another shape was never read in the game.
void TestCentredHudAtEveryShape() {
    namespace rendering = ::cameraunlock::rendering;
    struct Screen {
        const char* name;
        rendering::DrawnPicture drawn;
    };
    const Screen screens[] = {{"1920x1080", rendering::FullPicture(1920, 1080)},
                              {"3440x1440", rendering::FullPicture(3440, 1440)},
                              {"5120x1440", rendering::FullPicture(5120, 1440)},
                              {"5120x1440 with a 16:9 picture", {5120, 1440, {1280, 0, 2560, 1440}}}};
    const std::pair<double, double> turns[] = {{20, 0}, {-20, 0}, {0, 10}, {0, -10}, {20, 10}, {-20, -10}, {20, -10}, {-20, 10}};
    const double kRadToDeg = 180.0 / 3.14159265358979323846;
    const double cleanYaw = 30, cleanPitch = 5;
    const Basis clean = BasisOf(cleanYaw, cleanPitch);
    const idt::Vec3 target{static_cast<float>(clean.f[0] * 1e5), static_cast<float>(clean.f[1] * 1e5), static_cast<float>(clean.f[2] * 1e5)};
    double worstOld = 0;
    int placedChecks = 0, heldChecks = 0;
    for (const Screen& s : screens) {
        const double sw = s.drawn.backBufferWidth, sh = s.drawn.backBufferHeight;
        const rendering::PixelRect& p = s.drawn.picture;
        const double tanV = 0.6, tanH = tanV * p.width / p.height;
        const bool barred = p.width != sw;
        world::FrameView v;
        v.cleanEye = v.drawnEye = {0, 0, 0};
        v.cleanAxis = AxisOf(clean);
        v.fovX = static_cast<float>(2 * std::atan(tanH) * kRadToDeg);
        v.fovY = static_cast<float>(2 * std::atan(tanV) * kRadToDeg);
        // The two HUDs as read at 16:9, and each at the screen's own shape.
        struct Hud {
            float w, h;
            bool yUp;
        };
        const Hud huds[] = {{3840, 2160, false},
                            {18.92f, 10.64f, true},
                            {static_cast<float>(2160 * sw / sh), 2160, false},
                            {static_cast<float>(10.64 * sw / sh), 10.64f, true}};
        for (const auto& [yaw, pitch] : turns) {
            const Basis drawn = BasisOf(cleanYaw + yaw, cleanPitch + pitch);
            v.drawnAxis = AxisOf(drawn);
            // The pinhole of the drawn view, in back-buffer pixels.
            const auto dot = [](const double* a, const idt::Vec3& b) { return a[0] * b.x + a[1] * b.y + a[2] * b.z; };
            const double z = dot(drawn.f, target);
            const double wantX = p.x + p.width * (0.5 - 0.5 * dot(drawn.l, target) / z / tanH);
            const double wantY = p.y + p.height * (0.5 - 0.5 * dot(drawn.u, target) / z / tanV);
            float aimX = 0, aimY = 0;
            CHECK(world::AimOnScreen(v, target, aimX, aimY));
            for (const Hud& hud : huds) {
                const bool oneShape = !barred && std::fabs(hud.w / hud.h / (sw / sh) - 1) < 0.01;
                float dx = 0, dy = 0;
                const std::string why = world::CentredHudShift(aimX, aimY, hud.w, hud.h, hud.yUp, world::PictureShape(v), sw, sh, dx, dy);
                // The HUD point, in a space whose y runs down from its top-left corner.
                const auto down = [&](float x, float y) {
                    return rendering::HudPoint{hud.w * 0.5 + x, hud.h * 0.5 + (hud.yUp ? -y : y)};
                };
                const auto pixelOf = [&](rendering::HudPoint at, rendering::HudScaleMode mode) {
                    return rendering::HudToBackBuffer(at, sw, sh, rendering::HudSpace{hud.w, hud.h, 0, 0, false, mode});
                };
                const auto miss = [&](rendering::PixelPoint px) { return std::hypot(px.x - wantX, px.y - wantY); };
                // The old reading: half the HUD's size a unit of the aim.
                float oldX = 0, oldY = 0;
                world::CursorShift(aimX, aimY, hud.w, hud.h, oldX, oldY);
                if (hud.yUp) oldY = -oldY;
                if (oneShape) {
                    CHECK(why.empty());
                    // One shape, every centred scaling lays the HUD alike.
                    for (const auto mode : {rendering::HudScaleMode::Stretch, rendering::HudScaleMode::FitHeight, rendering::HudScaleMode::FitWidth,
                                            rendering::HudScaleMode::ShowAll, rendering::HudScaleMode::NoBorder}) {
                        CHECK(miss(pixelOf(down(dx, dy), mode)) < 0.5);
                        // Where the old reading was already right.
                        CHECK(miss(pixelOf(down(oldX, oldY), mode)) < 0.5);
                    }
                    ++placedChecks;
                } else {
                    CHECK(!why.empty());
                    CHECK(dx == 0 && dy == 0);
                    ++heldChecks;
                    // The old reading under two ways the 16:9 HUD could be laid over
                    // a 32:9 screen: fitted to its height, or stretched over it.
                    if (yaw != 0 && hud.w / hud.h < 2) {
                        if (barred) {
                            const double m = miss(pixelOf(down(oldX, oldY), rendering::HudScaleMode::Stretch));
                            CHECK(m > 50);
                            worstOld = std::max(worstOld, m);
                        } else if (sw / sh > 3) {
                            const double m = miss(pixelOf(down(oldX, oldY), rendering::HudScaleMode::FitHeight));
                            CHECK(m > 50);
                            worstOld = std::max(worstOld, m);
                        }
                    }
                }
            }
        }
    }
    // At 16:9 all four HUDs are placed, at 21:9 and 32:9 the two of the screen's own
    // shape, with bars none.
    CHECK_EQ(placedChecks, 4 * 8 + 2 * 8 + 2 * 8);
    CHECK_EQ(heldChecks, 2 * 8 + 2 * 8 + 4 * 8);
    float dx = 0, dy = 0;
    CHECK(world::CentredHudShift(0, 0, 3840, 2160, false, 16.0 / 9, 5120, 1440, dx, dy).find("not one shape") != std::string::npos);
    CHECK(world::CentredHudShift(0, 0, 3840, 2160, false, 16.0 / 9, 0, 0, dx, dy) == "the game window's size does not read");
    std::printf("   the old reading missed by up to %.0f px at 32:9\n", worstOld);
}

// A view built beside the frame's clean one takes the pose the clean one was
// given: the same view comes out as the drawn one, and another view is turned
// and moved the same way in its own frame.
void TestCarryPose() {
    const double kDeg = 3.14159265358979323846 / 180.0;
    const auto sameAxis = [](const idt::Mat3& a, const idt::Mat3& b) {
        for (int i = 0; i < 9; ++i)
            if (std::fabs(a.m[i] - b.m[i]) > 1e-5f) return false;
        return true;
    };
    const auto sameEye = [](const idt::Vec3& a, const idt::Vec3& b) {
        return std::fabs(a.x - b.x) < 1e-4f && std::fabs(a.y - b.y) < 1e-4f && std::fabs(a.z - b.z) < 1e-4f;
    };
    const float c = static_cast<float>(std::cos(30 * kDeg)), s = static_cast<float>(std::sin(30 * kDeg));
    world::FrameView v;
    v.cleanEye = {10, 20, 30};
    v.cleanAxis = idt::Mat3{{1, 0, 0, 0, 1, 0, 0, 0, 1}};
    // Turned 30 degrees left, leaned 0.1 left.
    v.drawnAxis = idt::Mat3{{c, s, 0, -s, c, 0, 0, 0, 1}};
    v.drawnEye = {10, 20.1f, 30};

    idt::Vec3 eye = v.cleanEye;
    idt::Mat3 axis = v.cleanAxis;
    world::CarryPose(v, eye, axis);
    CHECK(sameAxis(axis, v.drawnAxis) && sameEye(eye, v.drawnEye));

    // A view facing +y (its left is -x) turns 30 degrees to its own left and
    // leans 0.1 along its own left.
    idt::Vec3 eye2{0, 0, 0};
    idt::Mat3 axis2{{0, 1, 0, -1, 0, 0, 0, 0, 1}};
    world::CarryPose(v, eye2, axis2);
    CHECK(sameAxis(axis2, idt::Mat3{{-s, c, 0, -c, -s, 0, 0, 0, 1}}));
    CHECK(sameEye(eye2, idt::Vec3{-0.1f, 0, 0}));

    // No pose, no change.
    v.drawnAxis = v.cleanAxis;
    v.drawnEye = v.cleanEye;
    idt::Vec3 eye3{1, 2, 3};
    idt::Mat3 axis3{{0, 1, 0, -1, 0, 0, 0, 0, 1}};
    world::CarryPose(v, eye3, axis3);
    CHECK(sameAxis(axis3, idt::Mat3{{0, 1, 0, -1, 0, 0, 0, 0, 1}}) && sameEye(eye3, idt::Vec3{1, 2, 3}));
}

// A world marker the game projects through its clean view lands, under any head
// turn and lean, where the drawn view shows its point: DOOM Eternal's
// objective marker stayed put on the screen while the world turned under it.
void TestMarkerPoint() {
    const auto axisOf = [](double yawDeg, double pitchDeg, double rollDeg) {
        const double k = 3.14159265358979323846 / 180.0;
        const double cy = std::cos(yawDeg * k), sy = std::sin(yawDeg * k), cp = std::cos(pitchDeg * k), sp = std::sin(pitchDeg * k);
        const double cr = std::cos(rollDeg * k), sr = std::sin(rollDeg * k);
        const double f[3] = {cp * cy, cp * sy, sp}, l[3] = {-sy, cy, 0}, u[3] = {-sp * cy, -sp * sy, cp};
        idt::Mat3 m;
        for (int i = 0; i < 3; ++i) {
            m.m[i] = static_cast<float>(f[i]);
            m.m[3 + i] = static_cast<float>(cr * l[i] + sr * u[i]);
            m.m[6 + i] = static_cast<float>(-sr * l[i] + cr * u[i]);
        }
        return m;
    };
    // The game's projection: through the clean view, at the frame's field of view.
    const auto throughClean = [](world::FrameView v, const idt::Vec3& p, float& x, float& y) {
        v.drawnEye = v.cleanEye;
        v.drawnAxis = v.cleanAxis;
        return world::AimOnScreen(v, p, x, y);
    };
    const float fovs[3][2] = {{89.98f, 58.72f}, {105.48f, 58.72f}, {126.87f, 58.72f}};  // 16:9, 21:9, 32:9
    const double turns[5][3] = {{20, 0, 0}, {-25, 0, 0}, {0, 12, 0}, {30, -15, 10}, {0, 0, 0}};
    for (const auto& fov : fovs)
        for (const auto& t : turns) {
            world::FrameView v;
            v.fovX = fov[0];
            v.fovY = fov[1];
            v.cleanEye = {350, -120, 14};
            v.cleanAxis = axisOf(-90, 5, 0);
            v.drawnEye = {350.2f, -119.9f, 14.1f};
            v.drawnAxis = axisOf(-90 + t[0], 5 + t[1], t[2]);
            const idt::Vec3 marker{351, -132.4f, 18};
            float wantX = 0, wantY = 0, x = 0, y = 0, stuckX = 0, stuckY = 0;
            CHECK(world::AimOnScreen(v, marker, wantX, wantY));
            CHECK(throughClean(v, world::AsCleanViewSees(v, marker), x, y));
            CHECK(std::fabs(x - wantX) < 1e-3f && std::fabs(y - wantY) < 1e-3f);
            CHECK(throughClean(v, marker, stuckX, stuckY));
            if (t[0] != 0) CHECK(std::fabs(stuckX - wantX) > 0.1f);
        }
    // The view is read back from the matrix the game projects with, at each
    // shape.
    for (const auto& fov : fovs) {
        const idt::Vec3 eye{350, -120, 14};
        const idt::Mat3 axis = axisOf(-70, 8, 0);
        const float tanX = std::tan(fov[0] * 3.14159265f / 360), tanY = std::tan(fov[1] * 3.14159265f / 360);
        float m[16] = {};
        const float scale[4] = {-1 / tanX, 1 / tanY, 0, 1};  // across, up, unread, depth
        const int from[4] = {1, 2, 0, 0};
        for (int r = 0; r < 4; ++r) {
            const float* a = axis.Row(from[r]);
            for (int k = 0; k < 3; ++k) m[r * 4 + k] = scale[r] * a[k];
            m[r * 4 + 3] = -scale[r] * (a[0] * eye.x + a[1] * eye.y + a[2] * eye.z);
        }
        idt::Vec3 readEye;
        idt::Mat3 readAxis;
        CHECK(world::ViewOfProjection(m, readEye, readAxis));
        CHECK(std::fabs(readEye.x - eye.x) < 1e-3f && std::fabs(readEye.y - eye.y) < 1e-3f && std::fabs(readEye.z - eye.z) < 1e-3f);
        for (int i = 0; i < 9; ++i) CHECK(std::fabs(readAxis.m[i] - axis.m[i]) < 1e-5f);
        const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // the matrix before any view is drawn
        CHECK(!world::ViewOfProjection(identity, readEye, readAxis));
    }
    // Ahead of the clean view and behind the drawn one, the game is handed a
    // point behind it, which it keeps at the edge of the screen.
    world::FrameView v;
    v.fovX = 90;
    v.fovY = 59;
    v.cleanAxis = axisOf(0, 0, 0);
    v.drawnAxis = axisOf(120, 0, 0);
    CHECK(world::AsCleanViewSees(v, {10, 0, 0}).x < 0);
    // With no pose the point is the game's own.
    v.drawnAxis = v.cleanAxis;
    const idt::Vec3 same = world::AsCleanViewSees(v, {10, 3, -2});
    CHECK(std::fabs(same.x - 10) < 1e-5f && std::fabs(same.y - 3) < 1e-5f && std::fabs(same.z + 2) < 1e-5f);
}

void TestNearModels() {
    // A crosshair 6 units ahead of the clean eye, a 6 unit lean to the left
    // (+Y), the shot landing 600 units ahead.
    const idt::Vec3 eye{100, 0, 50};
    const float forward[3] = {1, 0, 0};
    const idt::Vec3 lean{0, 6, 0};
    const idt::Vec3 at{106, 0, 50};
    const idt::Vec3 s = world::NearModelShift(at, eye, forward, lean, 600);
    // From the drawn eye through the moved crosshair, the line reaches the
    // shot's end 600 ahead of the clean eye.
    const idt::Vec3 drawn{eye.x + lean.x, eye.y + lean.y, eye.z + lean.z};
    const idt::Vec3 moved{at.x + s.x, at.y + s.y, at.z + s.z};
    const float t = (700 - drawn.x) / (moved.x - drawn.x);
    CHECK(std::fabs(drawn.y + t * (moved.y - drawn.y)) < 1e-3f && std::fabs(drawn.z + t * (moved.z - drawn.z) - 50) < 1e-3f);
    CHECK(std::fabs(s.y - 6 * (1 - 6.0f / 600)) < 1e-4f && s.x == 0 && s.z == 0);
    // Off the axis too: it stays on the clean eye's line through it at that depth.
    const idt::Vec3 corner{106, -3, 52};
    const idt::Vec3 c = world::NearModelShift(corner, eye, forward, lean, 600);
    const idt::Vec3 cm{corner.x + c.x, corner.y + c.y, corner.z + c.z};
    const float tc = (700 - drawn.x) / (cm.x - drawn.x);
    CHECK(std::fabs(drawn.y + tc * (cm.y - drawn.y) - (-3 * 100)) < 0.05f &&
          std::fabs(drawn.z + tc * (cm.z - drawn.z) - (50 + 2 * 100)) < 0.05f);
    // At or behind the eye, or with the shot at no distance, the whole lean.
    const idt::Vec3 behind = world::NearModelShift({90, 0, 50}, eye, forward, lean, 600);
    CHECK(behind.y == 6);
    const idt::Vec3 endless = world::NearModelShift(at, eye, forward, lean, std::numeric_limits<float>::infinity());
    CHECK(endless.y == 6);
    // Past the shot's end, nothing.
    CHECK(world::NearModelShift({800, 0, 50}, eye, forward, lean, 600).y == 0);
}

void TestKeptViews() {
    using kept_views::Keep;
    using kept_views::KeptClean;
    using kept_views::KeptOf;
    const idt::Vec3 clean{10, 20, 30}, written{11, 22, 33};
    idt::Mat3 turned;
    turned.m[0] = 0, turned.m[1] = 1, turned.m[3] = -1, turned.m[4] = 0;
    const idt::Mat3 level;
    constexpr std::uintptr_t kFirst = 0x10000;
    idt::Vec3 eye;
    idt::Mat3 axis;
    // Nothing kept for a view: it holds no tracked view.
    CHECK(!KeptOf(kFirst));
    CHECK(!KeptClean(kFirst, written, turned, eye, axis));

    // A view that still holds what was written gives its clean view back.
    Keep(kFirst, written, turned, clean, level, 250.0f);
    CHECK(KeptClean(kFirst, written, turned, eye, axis));
    CHECK(eye.x == 10 && eye.y == 20 && eye.z == 30 && std::memcmp(&axis, &level, sizeof axis) == 0);
    CHECK(KeptOf(kFirst) && KeptOf(kFirst)->aimDepth == 250.0f && KeptOf(kFirst)->writtenEye.y == 22);
    // One the game refilled, eye or axis, is clean as it stands; what was
    // kept is still there to be read.
    CHECK(!KeptClean(kFirst, clean, turned, eye, axis));
    CHECK(!KeptClean(kFirst, written, level, eye, axis));
    CHECK(KeptOf(kFirst).has_value());
    // Another view at the same pose is not this one.
    CHECK(!KeptClean(kFirst + 8, written, turned, eye, axis));

    // Kept again, a view takes the place it had: what was written before no
    // longer counts.
    const idt::Vec3 writtenNext{12, 24, 36};
    Keep(kFirst, writtenNext, turned, written, level, std::numeric_limits<float>::infinity());
    CHECK(!KeptClean(kFirst, written, turned, eye, axis));
    CHECK(KeptClean(kFirst, writtenNext, turned, eye, axis) && eye.x == 11);

    // Sixteen views are kept; the seventeenth takes the oldest's place.
    for (std::uintptr_t i = 1; i < 16; ++i) Keep(kFirst + i * 0x100, written, turned, clean, level, 1.0f);
    CHECK(KeptOf(kFirst).has_value() && KeptOf(kFirst + 15 * 0x100).has_value());
    Keep(kFirst + 16 * 0x100, written, turned, clean, level, 1.0f);
    CHECK(!KeptOf(kFirst));
    CHECK(KeptOf(kFirst + 0x100).has_value() && KeptOf(kFirst + 16 * 0x100).has_value());
}

void TestBitfields() {
    idt::ClassInfo parms;
    parms.name = "idRenderModelParms";
    parms.fields.push_back({"float", "", "modelDepthHack", 0x84, 4});
    for (int i = 0; i < 15; ++i) parms.fields.push_back({"bool", "", "b" + std::to_string(i), 0, -1});
    for (const char* n : {"viewOriented", "mvpIsIdentity", "mvpIsOrthographic", "mvpIsSunFlare", "mvpIsWorldGui", "mvpIsAutoMap", "firstPerson"})
        parms.fields.push_back({"bool", "", n, 0, -1});
    parms.fields.push_back({"int", "", "traceGroup", 0, -8});
    parms.fields.push_back({"bool", "", "late", 0, -1});
    parms.fields.push_back({"float", "", "radiosityScale", 0x94, 4});
    parms.fields.push_back({"bool", "", "after", 0, -1});
    const auto viewOriented = BitfieldBool(parms, "viewOriented");
    CHECK(viewOriented && viewOriented->byte == 0x89 && viewOriented->mask == 0x80);
    const auto identity = BitfieldBool(parms, "mvpIsIdentity");
    CHECK(identity && identity->byte == 0x8a && identity->mask == 0x01);
    const auto gui = BitfieldBool(parms, "mvpIsWorldGui");
    CHECK(gui && gui->byte == 0x8a && gui->mask == 0x08);
    const auto firstPerson = BitfieldBool(parms, "firstPerson");
    CHECK(firstPerson && firstPerson->byte == 0x8a && firstPerson->mask == 0x20);
    // After a wider bitfield the packing is not known; a sized field is no bitfield.
    CHECK(!BitfieldBool(parms, "late"));
    CHECK(!BitfieldBool(parms, "modelDepthHack"));
    CHECK(!BitfieldBool(parms, "missing"));
    // A new run starts after the next sized field.
    const auto after = BitfieldBool(parms, "after");
    CHECK(after && after->byte == 0x98 && after->mask == 0x01);
    // A run before any sized field starts where the tables do not say.
    idt::ClassInfo leading;
    leading.fields.push_back({"bool", "", "first", 0, -1});
    leading.fields.push_back({"float", "", "f", 0x10, 4});
    CHECK(!BitfieldBool(leading, "first"));
}

#if defined(_WIN64)
// The model matrix builder's shape, what FindModelMatrixBuilder knows it by,
// written out by hand, with the renderer's entity
// holding its idRenderModelParms at +0x30 and its placement at +0xb24.
// With `projection` false it never loads projectionMatrix; with a
// `secondPlacement` it also points rdx at a second placement both ways; with
// `rexB` its first read is from [r10 + 0xba], not rdx.
std::uintptr_t ModelMatrixBuilderLike(Arena& a, std::int32_t viewMatrix, std::int32_t projection, bool loadsProjection = true,
                                      std::int32_t secondPlacement = 0, bool rexB = false) {
    std::vector<std::uint8_t> b{0x90};                        // nop
    if (rexB) b.push_back(0x41);                              // REX.B prefix of the movzx below
    b.insert(b.end(), {0x0F, 0xB6, 0x82});                    // movzx eax, byte ptr [rdx + 0xba]
    Imm32(b, 0xba);
    b.insert(b.end(), {0x80, 0xBA});                          // cmp byte ptr [rdx + 0xb9], 0x80
    Imm32(b, 0xb9);
    b.push_back(0x80);
    b.insert(b.end(), {0x49, 0x8D, 0x96});                    // lea rdx, [r14 + 0xb24]
    Imm32(b, 0xb24);
    b.insert(b.end(), {0x48, 0x8D, 0x8E});                    // lea rcx, [rsi + viewMatrix]
    Imm32(b, static_cast<std::uint32_t>(viewMatrix));
    if (loadsProjection) {
        b.insert(b.end(), {0x48, 0x8D, 0x8E});                // lea rcx, [rsi + projectionMatrix]
        Imm32(b, static_cast<std::uint32_t>(projection));
    }
    if (secondPlacement) {
        b.insert(b.end(), {0x49, 0x8D, 0x96});                // lea rdx, [r14 + second]
        Imm32(b, static_cast<std::uint32_t>(secondPlacement));
        b.insert(b.end(), {0x48, 0x81, 0xC2});                // add rdx, second
        Imm32(b, static_cast<std::uint32_t>(secondPlacement));
    }
    b.insert(b.end(), {0x49, 0x8D, 0x88});                    // lea rcx, [r8 + viewMatrix]
    Imm32(b, static_cast<std::uint32_t>(viewMatrix));
    b.insert(b.end(), {0x48, 0x81, 0xC2});                    // add rdx, 0xb24
    Imm32(b, 0xb24);
    b.insert(b.end(), {0x41, 0xF6, 0x86});                    // test byte ptr [r14 + 0xba], 8
    Imm32(b, 0xba);
    b.push_back(0x08);
    b.push_back(0xC3);                                        // ret
    return a.Function(b);
}

void TestModelMatrixBuilder() {
    const ModelMatrixShape shape{0x11f0, 0x1130, {0x8a, 0x01}, {0x8a, 0x08}, {0x89, 0x80}};
    {
        Arena a;
        // Another function that loads viewMatrix, with none of the rest.
        std::vector<std::uint8_t> other{0x49, 0x8D, 0x88};  // lea rcx, [r8 + 0x11f0]
        Imm32(other, 0x11f0);
        other.push_back(0xC3);                              // ret
        a.Function(other);
        const std::uintptr_t builder = ModelMatrixBuilderLike(a, 0x11f0, 0x1130);
        const ModelMatrixBuilder found = FindModelMatrixBuilder(a, a.map, a, shape);
        CHECK(found.entry == builder && found.parms == 0x30 && found.matrix == 0xb24);
        CHECK(found.why.empty());

        // Where the type tables put mvpIsWorldGui elsewhere, the test does not match.
        ModelMatrixShape moved = shape;
        moved.worldGui.mask = 0x10;
        CHECK(FindModelMatrixBuilder(a, a.map, a, moved).entry == 0);
        moved = shape;
        moved.viewOriented.mask = 0x40;
        const ModelMatrixBuilder topBit = FindModelMatrixBuilder(a, a.map, a, moved);
        CHECK(topBit.entry == 0 && topBit.why.find("top bit") != std::string::npos);
    }
    {
        // Two of that shape: neither is taken.
        Arena a;
        ModelMatrixBuilderLike(a, 0x11f0, 0x1130);
        ModelMatrixBuilderLike(a, 0x11f0, 0x1130);
        const ModelMatrixBuilder found = FindModelMatrixBuilder(a, a.map, a, shape);
        CHECK(found.entry == 0 && found.why.find("2 of them") != std::string::npos);
    }
    {
        // No projectionMatrix, two placements, or a first read through r10: not the builder.
        Arena a;
        ModelMatrixBuilderLike(a, 0x11f0, 0x1130, false);
        ModelMatrixBuilderLike(a, 0x11f0, 0x1130, true, 0xc00);
        ModelMatrixBuilderLike(a, 0x11f0, 0x1130, true, 0, true);
        const ModelMatrixBuilder found = FindModelMatrixBuilder(a, a.map, a, shape);
        CHECK(found.entry == 0 && found.why.find("3 functions") != std::string::npos && found.why.find("0 of them") != std::string::npos);
    }
    {
        // The type tables putting mvpIsWorldGui in another byte than mvpIsIdentity.
        Arena a;
        ModelMatrixBuilderLike(a, 0x11f0, 0x1130);
        ModelMatrixShape split = shape;
        split.worldGui.byte = 0x8b;
        const ModelMatrixBuilder found = FindModelMatrixBuilder(a, a.map, a, split);
        CHECK(found.entry == 0 && found.why.find("not in the byte") != std::string::npos);
    }
}

// A render function in the shape CopiesHandedView reads:
// rcx is the idRenderView, and the first call copies its g into r (+0xb20).
// Only the mov, the add and the call are what CopiesHandedView reads, written
// out by hand; the rest is this test's own filler. `order` 0 is that; 1 moves
// rcx before rdx takes it; 2 calls before the copy's arguments are set; 3
// returns before the call; 4 loads rcx again before the call.
std::uintptr_t HandedRenderLike(Arena& a, std::int32_t r, int order = 0) {
    const std::uintptr_t at = a.NextFunction();
    std::vector<std::uint8_t> b{0x90, 0x90};                    // nop x2
    b.insert(b.end(), {0x48, 0x8B, 0xC1});                      // mov rax, rcx
    const std::vector<std::uint8_t> mov{0x48, 0x8B, 0xD1};       // mov rdx, rcx
    std::vector<std::uint8_t> add{0x48, 0x81, 0xC1};             // add rcx, r
    Imm32(add, static_cast<std::uint32_t>(r));
    const auto call = [&b, at] {
        b.push_back(0xE8);  // call
        Imm32(b, static_cast<std::uint32_t>(Arena::kBase - (at + b.size() + 4)));
    };
    if (order == 2) call();
    if (order == 1) b.insert(b.end(), add.begin(), add.end());
    b.insert(b.end(), mov.begin(), mov.end());
    b.push_back(0x90);                                          // nop
    if (order != 1) b.insert(b.end(), add.begin(), add.end());
    if (order == 3) b.push_back(0xC3);                           // ret
    if (order == 4) b.insert(b.end(), {0x48, 0x8B, 0xC8});      // mov rcx, rax
    call();
    b.push_back(0xC3);                                           // ret
    return a.Function(b);
}

void TestHandedView() {
    Arena a;
    const std::uintptr_t handed = HandedRenderLike(a, 0xb20);
    CHECK(CopiesHandedView(a, a.map, handed, 0xb20));
    CHECK(!CopiesHandedView(a, a.map, handed, 0x8e0));
    CHECK(!CopiesHandedView(a, a.map, HandedRenderLike(a, 0xb20, 1), 0xb20));
    CHECK(!CopiesHandedView(a, a.map, HandedRenderLike(a, 0xb20, 2), 0xb20));
    CHECK(!CopiesHandedView(a, a.map, HandedRenderLike(a, 0xb20, 3), 0xb20));
    CHECK(!CopiesHandedView(a, a.map, HandedRenderLike(a, 0xb20, 4), 0xb20));
    // A function that opens with no such copy.
    CHECK(!CopiesHandedView(a, a.map, ModelMatrixBuilderLike(a, 0x11f0, 0x1130), 0xb20));
}

// The render shape FindSwfDrawSize reads: lea rcx, [rbp + ctorSlot]; call
// `ctor`; then `between`; lea rdx, [rbp + spriteSlot]; call `sprite`.
std::uintptr_t SwfRenderLike(Arena& a, std::uintptr_t ctor, std::uintptr_t sprite, std::int8_t ctorSlot, std::int8_t spriteSlot,
                             const std::vector<std::uint8_t>& between = {}) {
    const std::uintptr_t at = a.NextFunction();
    std::vector<std::uint8_t> b{0x55,               // push rbp
                                0x48, 0x8B, 0xEC};  // mov rbp, rsp
    const auto call = [&b, at](std::uintptr_t target) {
        b.push_back(0xE8);  // call target
        Imm32(b, static_cast<std::uint32_t>(target - (at + b.size() + 4)));
    };
    b.insert(b.end(), {0x48, 0x8D, 0x4D, static_cast<std::uint8_t>(ctorSlot)});  // lea rcx, [rbp + ctorSlot]
    call(ctor);
    b.insert(b.end(), between.begin(), between.end());
    b.insert(b.end(), {0x48, 0x8D, 0x55, static_cast<std::uint8_t>(spriteSlot)});  // lea rdx, [rbp + spriteSlot]
    call(sprite);
    b.push_back(0x5D);  // pop rbp
    b.push_back(0xC3);  // ret
    return a.Function(b);
}

// A draw context constructor storing `width` and `height` at +0x20 and +0x24.
std::uintptr_t DrawContextCtorLike(Arena& a, std::uint32_t width, std::uint32_t height) {
    std::vector<std::uint8_t> b{0x48, 0x89, 0x11,                 // mov [rcx], rdx
                                0x33, 0xC0};                      // xor eax, eax
    b.insert(b.end(), {0xC7, 0x41, 0x20});                       // mov dword ptr [rcx + 0x20], width
    Imm32(b, width);
    b.insert(b.end(), {0xC7, 0x41, 0x24});                       // mov dword ptr [rcx + 0x24], height
    Imm32(b, height);
    b.push_back(0xC3);                                           // ret
    return a.Function(b);
}

void TestSwfDrawSize() {
    constexpr std::uint32_t k1920 = 0x44F00000, k1080 = 0x44870000;
    {
        Arena a;
        const std::uintptr_t sprite = a.Function({0xC3});
        const std::uintptr_t ctor = DrawContextCtorLike(a, k1920, k1080);
        SwfRenderLike(a, ctor, sprite, -0x10, -0x10);
        const SwfDrawSize found = FindSwfDrawSize(a, a.map, a, sprite);
        CHECK(found.at == 0x20 && found.why.empty());
    }
    {
        // Built in one unwind part of the function and handed over in the next.
        Arena a;
        const std::uintptr_t sprite = a.Function({0xC3});
        const std::uintptr_t ctor = DrawContextCtorLike(a, k1920, k1080);
        const std::uintptr_t at = a.NextFunction();
        std::vector<std::uint8_t> b{0x48, 0x8D, 0x4D, 0xF0,  // lea rcx, [rbp - 0x10]
                                    0xE8};                   // call ctor
        Imm32(b, static_cast<std::uint32_t>(ctor - (at + b.size() + 4)));
        const std::size_t split = b.size();
        b.insert(b.end(), {0x48, 0x8D, 0x55, 0xF0});  // lea rdx, [rbp - 0x10]
        b.push_back(0xE8);                            // call sprite
        Imm32(b, static_cast<std::uint32_t>(sprite - (at + b.size() + 4)));
        b.push_back(0xC3);                            // ret
        a.SplitFunction(b, split);
        CHECK(FindSwfDrawSize(a, a.map, a, sprite).at == 0x20);
    }
    {
        // The context built is not the one handed over.
        Arena a;
        const std::uintptr_t sprite = a.Function({0xC3});
        SwfRenderLike(a, DrawContextCtorLike(a, k1920, k1080), sprite, -0x10, -0x40);
        const SwfDrawSize found = FindSwfDrawSize(a, a.map, a, sprite);
        CHECK(found.at == -1 && found.why.find("0 draw contexts") != std::string::npos);
    }
    {
        // rcx is moved off the slot before the call.
        Arena a;
        const std::uintptr_t sprite = a.Function({0xC3});
        const std::uintptr_t ctor = DrawContextCtorLike(a, k1920, k1080);
        const std::uintptr_t at = a.NextFunction();
        std::vector<std::uint8_t> b{0x48, 0x8D, 0x4D, 0xF0,  // lea rcx, [rbp - 0x10]
                                    0x48, 0x8B, 0xCF,        // mov rcx, rdi
                                    0xE8};                   // call ctor
        Imm32(b, static_cast<std::uint32_t>(ctor - (at + b.size() + 4)));
        b.insert(b.end(), {0x48, 0x8D, 0x55, 0xF0});  // lea rdx, [rbp - 0x10]
        b.push_back(0xE8);                            // call sprite
        Imm32(b, static_cast<std::uint32_t>(sprite - (at + b.size() + 4)));
        b.push_back(0xC3);                            // ret
        a.Function(b);
        CHECK(FindSwfDrawSize(a, a.map, a, sprite).at == -1);
    }
    {
        // A context that starts at another size.
        Arena a;
        const std::uintptr_t sprite = a.Function({0xC3});
        SwfRenderLike(a, DrawContextCtorLike(a, 0x44A00000, 0x44340000), sprite, -0x10, -0x10);
        const SwfDrawSize found = FindSwfDrawSize(a, a.map, a, sprite);
        CHECK(found.at == -1 && found.why.find("1 draw contexts") != std::string::npos);
    }
    {
        // An instruction between the two that leaves the slot alone, and RenderSprite's own call of itself.
        Arena a;
        const std::uintptr_t sprite = a.NextFunction();
        std::vector<std::uint8_t> self{0x48, 0x8B, 0xD6,  // mov rdx, rsi
                                       0xE8};             // call itself
        Imm32(self, static_cast<std::uint32_t>(sprite - (sprite + self.size() + 4)));
        self.push_back(0xC3);                             // ret
        a.Function(self);
        SwfRenderLike(a, DrawContextCtorLike(a, k1920, k1080), sprite, -0x10, -0x10, {0x48, 0x89, 0x45, 0x00});  // mov [rbp], rax
        CHECK(FindSwfDrawSize(a, a.map, a, sprite).at == 0x20);
    }
    {
        // Two callers whose contexts start at 1920 by 1080 in different places.
        Arena a;
        const std::uintptr_t sprite = a.Function({0xC3});
        SwfRenderLike(a, DrawContextCtorLike(a, k1920, k1080), sprite, -0x10, -0x10);
        std::vector<std::uint8_t> b{0x48, 0x89, 0x11};  // mov [rcx], rdx
        b.insert(b.end(), {0xC7, 0x41, 0x30});          // mov dword ptr [rcx + 0x30], 1920.0
        Imm32(b, k1920);
        b.insert(b.end(), {0xC7, 0x41, 0x34});          // mov dword ptr [rcx + 0x34], 1080.0
        Imm32(b, k1080);
        b.push_back(0xC3);                              // ret
        SwfRenderLike(a, a.Function(b), sprite, -0x20, -0x20);
        const SwfDrawSize found = FindSwfDrawSize(a, a.map, a, sprite);
        CHECK(found.at == -1 && found.why.find("2 places") != std::string::npos);
    }
    {
        // rdx cleared by xor, or the slot left behind by a jump, before the call.
        for (const std::vector<std::uint8_t>& between : {std::vector<std::uint8_t>{0x33, 0xD2},    // xor edx, edx
                                                         std::vector<std::uint8_t>{0xEB, 0x00}}) {  // jmp +0
            Arena a;
            const std::uintptr_t sprite = a.Function({0xC3});
            const std::uintptr_t ctor = DrawContextCtorLike(a, k1920, k1080);
            const std::uintptr_t at = a.NextFunction();
            std::vector<std::uint8_t> f{0x48, 0x8D, 0x4D, 0xF0,  // lea rcx, [rbp - 0x10]
                                        0xE8};                   // call ctor
            Imm32(f, static_cast<std::uint32_t>(ctor - (at + f.size() + 4)));
            f.insert(f.end(), {0x48, 0x8D, 0x55, 0xF0});  // lea rdx, [rbp - 0x10]
            f.insert(f.end(), between.begin(), between.end());
            f.push_back(0xE8);                            // call sprite
            Imm32(f, static_cast<std::uint32_t>(sprite - (at + f.size() + 4)));
            f.push_back(0xC3);                            // ret
            a.Function(f);
            CHECK(FindSwfDrawSize(a, a.map, a, sprite).at == -1);
        }
    }
    float w = 0, h = 0;
    CHECK(world::DrawContextSize(1920, 1080, w, h) && w == 1920.0f && h == 1080.0f);
    CHECK(!world::DrawContextSize(0, 1080, w, h));
    CHECK(!world::DrawContextSize(1920, -1080, w, h));
    CHECK(!world::DrawContextSize(std::nanf(""), 1080, w, h));
}

// The sprite hook's binding against Wolfenstein II's and DOOM Eternal's type
// tables, at the offsets those games' tables give (Wolfenstein II: the type
// tables of NewColossus_x64vk.exe; DOOM Eternal: 1.0.56.0).
void TestSwfLayout() {
    using uht::idt::ClassInfo;
    using uht::idt::TypeInfo;
    const std::vector<ClassInfo> common{
        {"idAtomicString", "", 8, {{"char", "*", "str", 0, 8}}},
        {"idDeduplicatedString", "", 8, {{"char", "*", "str", 0, 8}}},
        {"swfMatrix_t", "", 0x18,
         {{"float", "", "xx", 0, 4}, {"float", "", "yy", 4, 4}, {"float", "", "xy", 8, 4}, {"float", "", "yx", 0xc, 4},
          {"float", "", "tx", 0x10, 4}, {"float", "", "ty", 0x14, 4}}},
    };
    std::vector<ClassInfo> wolf = common;
    wolf.insert(wolf.end(), {
        {"idSWF", "", 0x2e68, {{"idAtomicString", "", "filename", 0x170, 8}}},
        {"idSWFSpriteInstance", "", 0x160, {{"idDeduplicatedString", "", "name", 0x10, 8}}},
        {"swfRenderState_t", "", 0x68, {{"swfMatrix_t", "", "matrix", 0, 24}}},
        {"idScreenRect", "", 0x10, {{"int", "", "x1", 0, 4}, {"int", "", "y1", 4, 4}, {"int", "", "x2", 8, 4}, {"int", "", "y2", 0xc, 4}}},
        {"idRenderModelParms", "", 0x90, {{"idVec3", "", "scale", 0x3c, 12}}},
        {"idRenderModel", "", 0x418, {{"idRenderModelParms", "", "g", 0xf8, 0x90}, {"idScreenRect", "", "viewport", 0x408, 16}}},
        {"idRenderModelGui", "idRenderModel", 0x4478,
         {{"idStaticList < short , 8192 , false , TAG_IDLIST >", "", "reservedGuiSurfaces", 0x438, 16416},
          {"bool", "", "useVirtualSize", 0, -1},
          {"float", "", "virtualWidthScale", 0x445c, 4},
          {"float", "", "virtualHeightScale", 0x4460, 4}}},
    });
    {
        bool drawContext = true;
        std::string why;
        const world::hud::SwfLayout l = world::hud::SwfLayoutOf(TypeInfo::Of(wolf), drawContext, why);
        CHECK(why.empty() && !drawContext && !l.flat);
        CHECK(l.swfResource == -1 && l.swfName == 0x170 && l.spriteName == 0x10);
        CHECK(l.stateSize == 0x68 && l.stateTx == 0x10 && l.stateTy == 0x14);
        CHECK(l.guiViewport == 0x408 && l.guiUseVirtual.byte == 0x4458 && l.guiUseVirtual.mask == 1);
        CHECK(l.guiVirtualWidth == 0x445c && l.guiVirtualHeight == 0x4460 && l.guiScale == 0xf8 + 0x3c && l.drawSize == -1);
    }
    std::vector<ClassInfo> eternal = common;
    eternal.insert(eternal.end(), {
        {"idResource", "", 0x40, {{"idAtomicString", "", "name", 8, 8}}},
        {"idSWFResource", "idResource", 0x80, {}},
        {"idSWF", "", 0x21f8, {{"idSWFResource", "*", "resourceSWF", 8, 8}, {"idSWFSpriteInstance", "*", "mainspriteInstance", 0x18, 8}}},
        {"idSWFSpriteInstance", "", 0x130,
         {{"idSWFSpriteInstance::treeRootData", "*", "rootData", 0x10, 8},
          {"idAtomicString", "", "name", 0x18, 8},
          {"idList < swfDisplayEntry_t , TAG_SWF , false >", "", "displayList", 0x70, 0x18}}},
        {"idSWFSpriteInstance::treeRootData", "", 0xc8,
         {{"idList < idSWFSpriteInstance::swfFlatTransformEntry_t , TAG_SWF , false >", "", "flatTransformList", 0x80, 0x18}}},
        {"idSWFSpriteInstance::swfFlatTransformEntry_t", "", 0x40, {{"swfMatrix_t", "", "local", 4, 24}, {"swfMatrix_t", "", "global", 0x1c, 24}}},
        {"swfDisplayEntry_t", "", 0x40,
         {{"int", "", "flatIndex", 8, 4}, {"idSWFSpriteInstance", "*", "spriteInstance", 0x30, 8}, {"idSWFTextInstance", "*", "textInstance", 0x38, 8}}},
        {"swfRenderState_t", "", 0x58, {{"swfMatrix_t", "", "matrix", 0, 24}}},
        {"idRenderModelGui", "", 0xffffffff, {}},
        {"idList < swfDisplayEntry_t , TAG_SWF , false >", "", 0x18,
         {{"swfDisplayEntry_t", "*", "list", 0, 8}, {"int", "", "num", 8, 4}, {"int", "", "size", 0xc, 4}}},
    });
    {
        bool drawContext = false;
        std::string why;
        const world::hud::SwfLayout l = world::hud::SwfLayoutOf(TypeInfo::Of(eternal), drawContext, why);
        CHECK(why.empty() && drawContext && l.flat);
        CHECK(l.swfResource == 8 && l.swfName == 8 && l.spriteName == 0x18 && l.stateSize == 0x58);
        const swf::FlatLayout& f = l.flatLayout;
        CHECK(f.mainSprite == 0x18 && f.rootData == 0x10 && f.flatList == 0x80 && f.flatSize == 0x40 && f.flatTx == 0x2c && f.flatTy == 0x30);
        CHECK(f.displayList == 0x70 && f.entrySize == 0x40 && f.entryFlat == 8 && f.entrySprite == 0x30);
        CHECK(f.listData == 0 && f.listNum == 8);
    }
    {
        // No idList record to read the storage and count from: refused.
        std::vector<ClassInfo> broken = eternal;
        broken.pop_back();
        bool drawContext = false;
        std::string why;
        world::hud::SwfLayoutOf(TypeInfo::Of(broken), drawContext, why);
        CHECK(why.find("0 idList records") != std::string::npos);
    }
    {
        // A tree with no way to the flat list is refused, not drawn unmoved.
        std::vector<ClassInfo> broken = eternal;
        for (ClassInfo& c : broken)
            if (c.name == "idSWF") c.fields.pop_back();
        bool drawContext = false;
        std::string why;
        world::hud::SwfLayoutOf(TypeInfo::Of(broken), drawContext, why);
        CHECK(why.find("mainspriteInstance") != std::string::npos);
    }
    {
        std::vector<ClassInfo> broken = eternal;
        for (ClassInfo& c : broken)
            if (c.name == "idSWFSpriteInstance::swfFlatTransformEntry_t") c.fields.pop_back();
        bool drawContext = false;
        std::string why;
        world::hud::SwfLayoutOf(TypeInfo::Of(broken), drawContext, why);
        CHECK(why.find("global") != std::string::npos);
    }
}

// Flat transforms in the FlatLayout the swf finders take.
void TestSwfFlat() {
    {
        int asked = 0;
        const auto file = [&asked] { ++asked; return std::string{"swf/hud/a.swf"}; };
        CHECK(swf::EntryNames("reticle", "reticle", file));
        CHECK(!swf::EntryNames("reticle", "hitFlash", file));
        CHECK(!swf::EntryNames("swf/hud/a.swf:hudElement", "reticle", file));
        CHECK_EQ(asked, 0);
        CHECK(swf::EntryNames("swf/hud/a.swf:hudElement", "hudElement", file));
        CHECK(!swf::EntryNames("swf/hud/b.swf:hudElement", "hudElement", file));
    }
    using namespace uht::idtech::swf;
    const FlatLayout l{0x18, 0x10, 0x80, 0x40, 0x2c, 0x30, 0x70, 0x40, 0x8, 0x30, 0, 8};
    struct Tree {
        std::uintptr_t swf, flat;
    };
    // An SWF whose main sprite's tree holds `count` flat entries.
    const auto planted = [&l](Arena& a, std::int32_t count) {
        const std::uintptr_t swf = a.Heap(0x40), main = a.Heap(0x100), root = a.Heap(0xc8), flat = a.Heap(0x40 * 8);
        a.PutV(swf + l.mainSprite, main);
        a.PutV(main + l.rootData, root);
        a.PutV(root + l.flatList, flat);
        a.PutV(root + l.flatList + 8, count);
        return Tree{swf, flat};
    };
    // A sprite whose display entries name these flat indices and child sprites.
    const auto sprite = [&l](Arena& a, std::vector<std::pair<std::int32_t, std::uintptr_t>> entries) {
        const std::uintptr_t s = a.Heap(0x100), list = a.Heap(0x40 * entries.size() + 0x40);
        a.PutV(s + l.displayList, list);
        a.PutV(s + l.displayList + 8, static_cast<std::int32_t>(entries.size()));
        for (std::size_t i = 0; i < entries.size(); ++i) {
            a.PutV(list + i * 0x40 + l.entryFlat, entries[i].first);
            a.PutV(list + i * 0x40 + l.entrySprite, entries[i].second);
        }
        return s;
    };
    {
        Arena a;
        const Tree t = planted(a, 8);
        const std::uintptr_t child = sprite(a, {{5, 0}});
        const std::uintptr_t top = sprite(a, {{1, 0}, {2, child}});
        std::vector<std::uintptr_t> out;
        FlatList from;
        std::string why;
        CHECK(FlatEntriesUnder(a, l, t.swf, top, out, from, why) && why.empty());
        CHECK((out == std::vector<std::uintptr_t>{t.flat + 0x40, t.flat + 0x80, t.flat + 0x140}));
        CHECK(from.list == t.flat && a.Ptr(from.at) == t.flat);
        // An entry named twice is moved once.
        const std::uintptr_t twice = sprite(a, {{6, 0}, {1, 0}, {6, 0}});
        CHECK(FlatEntriesUnder(a, l, t.swf, twice, out, from, why));
        CHECK((out == std::vector<std::uintptr_t>{t.flat + 0x40, t.flat + 0x180}));
        // A sprite with nothing in it moves nothing.
        CHECK(FlatEntriesUnder(a, l, t.swf, sprite(a, {}), out, from, why) && out.empty());
    }
    {
        // An index past the list is reading something else.
        Arena a;
        const Tree t = planted(a, 4);
        std::vector<std::uintptr_t> out;
        FlatList from;
        std::string why;
        CHECK(!FlatEntriesUnder(a, l, t.swf, sprite(a, {{0, 0}, {4, 0}}), out, from, why) && why.find("flat transform 4 of 4") != std::string::npos);
        CHECK(!FlatEntriesUnder(a, l, t.swf, sprite(a, {{-1, 0}}), out, from, why));
    }
    {
        // No tree under the main sprite.
        Arena a;
        const std::uintptr_t swf = a.Heap(0x40), main = a.Heap(0x100);
        a.PutV(swf + l.mainSprite, main);
        std::vector<std::uintptr_t> out;
        FlatList from;
        std::string why;
        CHECK(!FlatEntriesUnder(a, l, swf, sprite(a, {{0, 0}}), out, from, why) && why.find("no flat transform list") != std::string::npos);
    }
    {
        // A sprite that holds itself stops at the cap instead of running on.
        Arena a;
        const Tree t = planted(a, 8);
        const std::uintptr_t s = sprite(a, {{3, 0}});
        a.PutV(a.Ptr(s + l.displayList) + l.entrySprite, s);
        std::vector<std::uintptr_t> out;
        FlatList from;
        std::string why;
        CHECK(!FlatEntriesUnder(a, l, t.swf, s, out, from, why) && why.find("nests deeper") != std::string::npos);
    }
    {
        alignas(16) std::uint8_t flat[0x40 * 3] = {};
        alignas(16) std::uint8_t moved[0x40 * 3] = {};
        const auto in = [](std::uint8_t* list, std::size_t entry, std::int32_t offset) { return reinterpret_cast<float*>(list + entry * 0x40 + offset); };
        *in(flat, 0, l.flatTx) = 640.0f;
        *in(flat, 0, l.flatTy) = 360.0f;
        *in(flat, 2, l.flatTx) = 10.0f;
        *in(flat, 2, l.flatTy) = 20.0f;
        const auto base = reinterpret_cast<std::uintptr_t>(flat);
        const FlatList from{0, base};
        const std::uintptr_t entries[] = {base, base + 0x80};
        float was[4] = {};
        ShiftFlat(entries, 2, l, 100.0f, -50.0f, was);
        CHECK(*in(flat, 0, l.flatTx) == 740.0f && *in(flat, 0, l.flatTy) == 310.0f && *in(flat, 2, l.flatTx) == 110.0f && *in(flat, 2, l.flatTy) == -30.0f);
        CHECK(*in(flat, 1, l.flatTx) == 0.0f);
        // Moved along with the list during the draw: put back where they are now.
        std::memcpy(moved, flat, sizeof flat);
        const FlatNow now{reinterpret_cast<std::uintptr_t>(moved), 3};
        // What the game writes meanwhile stays.
        *in(moved, 2, l.flatTy) = 7.0f;
        CHECK(FlatStillHolds(entries, 2, l, from, now));
        RestoreFlat(entries, 2, l, from, now, 100.0f, -50.0f, was);
        CHECK(*in(moved, 0, l.flatTx) == 640.0f && *in(moved, 0, l.flatTy) == 360.0f && *in(moved, 2, l.flatTx) == 10.0f && *in(moved, 2, l.flatTy) == 7.0f);
        // In place.
        std::memcpy(flat, moved, sizeof flat);
        ShiftFlat(entries, 2, l, 100.0f, -50.0f, was);
        CHECK(*in(flat, 0, l.flatTx) == 740.0f && *in(flat, 2, l.flatTy) == -43.0f);
        RestoreFlat(entries, 2, l, from, {base, 3}, 100.0f, -50.0f, was);
        CHECK(*in(flat, 0, l.flatTx) == 640.0f && *in(flat, 0, l.flatTy) == 360.0f && *in(flat, 2, l.flatTx) == 10.0f && *in(flat, 2, l.flatTy) == 7.0f);
        // A list that is gone, or too short for the last entry, holds nothing to put back.
        CHECK(!FlatStillHolds(entries, 2, l, from, {0, 3}));
        CHECK(!FlatStillHolds(entries, 2, l, from, {base, 2}));
        CHECK(FlatStillHolds(entries, 1, l, from, {base, 1}));
    }
}

// MSVC RTTI for `name` with a vtable of `slots`: the type descriptor in
// writable data, the locator and the vtable in constant data.
std::uintptr_t PlantRtti(Arena& a, const std::string& name, const std::vector<std::uintptr_t>& slots) {
    const std::string decorated = ".?AV" + name + "@@";
    const std::uintptr_t td = a.Data(0x10 + decorated.size() + 2);
    a.Put(td + 0x10, decorated.c_str(), decorated.size() + 1);
    const std::uintptr_t col = a.Const(std::vector<std::uint32_t>(6));
    a.PutV<std::uint32_t>(col, 1);
    a.PutV<std::uint32_t>(col + 4, 0);
    a.PutV<std::uint32_t>(col + 0x0C, static_cast<std::uint32_t>(td - Arena::kBase));
    a.PutV<std::uint32_t>(col + 0x14, static_cast<std::uint32_t>(col - Arena::kBase));
    std::uintptr_t table = a.Const(std::vector<std::uint32_t>((slots.size() + 2) * 2 + 1));
    table = (table + 7) & ~std::uintptr_t{7};
    a.PutV<std::uint64_t>(table, col);
    for (std::size_t i = 0; i < slots.size(); ++i) a.PutV<std::uint64_t>(table + 8 + i * 8, slots[i]);
    return table + 8;
}

void Rel32(std::vector<std::uint8_t>& b, std::uintptr_t fnAt, std::uint8_t op, std::uintptr_t target) {
    const std::uintptr_t insn = fnAt + b.size();
    b.push_back(op);
    Imm32(b, static_cast<std::uint32_t>(target - (insn + 5)));
}

// A logic UI in the shape FindLogicUiCrosshair and FindLogicUiMarkers match:
// the crosshair controller's update writes crosshairUpdateIndex (+0x200), the
// sprite element's draw reads its sprite (+0x300) and visible byte (+0x208),
// and its layout slot tail-jumps to the sprite's position setter with rcx
// loaded from the sprite. Each function holds the one or two instructions the
// finders read; the offsets are this test's own.
struct PlantedLogicUi {
    std::uintptr_t update = 0, draw = 0, setter = 0, project = 0;
};
PlantedLogicUi PlantLogicUi(Arena& a, bool secondWriter = false) {
    PlantedLogicUi out;
    const std::uintptr_t stub = a.Function({0xC2, 0x00, 0x00});  // ret 0
    std::vector<std::uint8_t> update{0x90,                          // nop
                                     0x89, 0x81, 0x00, 0x02, 0, 0,  // mov [rcx + 0x200], eax
                                     0xC3};                         // ret
    out.update = a.Function(update);
    // Another slot writing the field through r9, which is not rcx.
    const std::uintptr_t r9Writer = a.Function({0x41, 0x89, 0x81, 0x00, 0x02, 0, 0,  // mov [r9 + 0x200], eax
                                                0xC3});                              // ret
    std::vector<std::uintptr_t> controllerSlots{stub, stub, r9Writer, out.update};
    if (secondWriter) controllerSlots.push_back(a.Function(update));
    PlantRtti(a, "idLogicUISystemController_CrosshairRelic", controllerSlots);

    out.setter = a.Function({0xC3});  // ret
    out.draw = a.Function({0x48, 0x8B, 0x81, 0x00, 0x03, 0, 0,  // mov rax, [rcx + 0x300]
                           0x0F, 0xB6, 0x91, 0x08, 0x02, 0, 0,  // movzx edx, byte ptr [rcx + 0x208]
                           0xC3});                              // ret
    // Reads the sprite but not the visible byte: not the draw.
    const std::uintptr_t other = a.Function({0x48, 0x8B, 0x89, 0x00, 0x03, 0, 0,  // mov rcx, [rcx + 0x300]
                                             0x48, 0x85, 0xC9,                    // test rcx, rcx
                                             0xC3});                              // ret
    std::vector<std::uint8_t> layout{0x48, 0x8B, 0x8B, 0x00, 0x03, 0, 0,  // mov rcx, [rbx + 0x300]
                                     0x48, 0x8B, 0x74, 0x24, 0x40,        // mov rsi, [rsp + 0x40]
                                     0x48, 0x83, 0xC4, 0x28,              // add rsp, 0x28
                                     0x5B};                               // pop rbx
    const std::uintptr_t layoutAt = a.NextFunction();
    Rel32(layout, layoutAt, 0xE9, out.setter);  // jmp setter
    a.Function(layout);
    // rcx is the sprite but the code before the jmp is no epilogue, so this is
    // not the setter.
    const std::uintptr_t elsewhere = a.Function({0xC3});  // ret
    std::vector<std::uint8_t> notSetter{0x48, 0x8B, 0x8F, 0x00, 0x03, 0, 0,  // mov rcx, [rdi + 0x300]
                                        0x33, 0xD2};                         // xor edx, edx
    const std::uintptr_t notSetterAt = a.NextFunction();
    Rel32(notSetter, notSetterAt, 0xE9, elsewhere);  // jmp elsewhere
    a.Function(notSetter);
    PlantRtti(a, "idLogicUISWFSpriteElement", {stub, other, out.draw, notSetterAt, layoutAt});

    // The marker's draw.
    out.project = a.Function({0xB0, 0x01,   // mov al, 1
                              0xC3});       // ret
    std::vector<std::uint8_t> markerDraw{0x48, 0x8B, 0x92, 0x00, 0x04, 0, 0};  // mov rdx, [rdx + 0x400]
    const std::uintptr_t markerAt = a.NextFunction();
    Rel32(markerDraw, markerAt, 0xE8, out.project);  // call project
    markerDraw.push_back(0xC3);                      // ret
    a.Function(markerDraw);
    PlantRtti(a, "idLogicUIInworldMarkerElement", {stub, markerAt});
    return out;
}

void TestLogicUi() {
    const LogicUiShape shape{"idLogicUISystemController_CrosshairRelic", "idLogicUISWFSpriteElement", 0x100, 0x200, 0x300, 0x208};
    {
        Arena a;
        const PlantedLogicUi planted = PlantLogicUi(a);
        const LogicUiCrosshair found = FindLogicUiCrosshair(a, a.map, shape);
        CHECK(found.why.empty());
        CHECK(found.update == planted.update && found.draw == planted.draw && found.setPosition == planted.setter);
        CHECK(found.controllerVtable != 0);
        const LogicUiMarkers markers = FindLogicUiMarkers(a, a.map, "idLogicUIInworldMarkerElement");
        CHECK(markers.why.empty() && markers.project == planted.project && markers.viewAt == 0x400);

        // Field offsets the code does not use find nothing.
        LogicUiShape moved = shape;
        moved.updateWrites = 0x204;
        const LogicUiCrosshair none = FindLogicUiCrosshair(a, a.map, moved);
        CHECK(none.draw == 0 && none.why.find("0 slots") != std::string::npos);
        moved = shape;
        moved.visibleAt = 0x209;
        CHECK(FindLogicUiCrosshair(a, a.map, moved).why.find("visible byte") != std::string::npos);
        // A class with no RTTI.
        moved = shape;
        moved.controller = "idLogicUISystemController_Nothing";
        CHECK(FindLogicUiCrosshair(a, a.map, moved).why.find("no RTTI vtable") != std::string::npos);
        CHECK(FindLogicUiMarkers(a, a.map, "idLogicUINothing").why.find("no RTTI vtable") != std::string::npos);
    }
    {
        // Two slots that write the field: neither is taken.
        Arena a;
        PlantLogicUi(a, true);
        const LogicUiCrosshair found = FindLogicUiCrosshair(a, a.map, shape);
        CHECK(found.draw == 0 && found.why.find("2 slots") != std::string::npos);
    }
}
#endif

#if defined(_WIN64)
// A function that projects the point in rcx with rows 0, 1 and 3 of `matrix`
// and stores two floats through r8, in the shape FindHudProjection knows it
// by. `resultReg` is the argument the result goes through (8 r8, 9 r9),
// `rows` the matrix rows it reads.
std::uintptr_t PlantProjection(Arena& a, std::uintptr_t matrix, int resultReg = 8, const std::vector<int>& rows = {0, 1, 3}) {
    std::vector<std::uint8_t> b{0x48, 0x8B, 0xF9,                                                           // mov rdi, rcx
                                0x49, 0x8B, static_cast<std::uint8_t>(0xF0 | (resultReg - 8)),             // mov rsi, r8 or r9
                                0xF3, 0x0F, 0x10, 0x07,                                                     // movss xmm0, [rdi]
                                0xF3, 0x0F, 0x10, 0x4F, 0x04,                                               // movss xmm1, [rdi + 4]
                                0xF3, 0x0F, 0x10, 0x57, 0x08};                                              // movss xmm2, [rdi + 8]
    const std::uintptr_t at = a.NextFunction();
    for (const int row : rows)
        for (int i = 0; i < 4; ++i) {
            // mulss, or for the translation addss, xmm0, [rip + matrix float]
            b.insert(b.end(), {0xF3, 0x0F, static_cast<std::uint8_t>(i == 3 ? 0x58 : 0x59), 0x05});
            Imm32(b, static_cast<std::uint32_t>(matrix + row * 16 + i * 4 - (at + b.size() + 4)));
        }
    b.insert(b.end(), {0xF3, 0x0F, 0x11, 0x06,         // movss [rsi], xmm0
                       0xF3, 0x0F, 0x11, 0x46, 0x04,  // movss [rsi + 4], xmm0
                       0xC3});                        // ret
    return a.Function(b);
}

std::uintptr_t PlantCaller(Arena& a, const std::vector<std::uintptr_t>& targets) {
    std::vector<std::uint8_t> b;
    const std::uintptr_t at = a.NextFunction();
    for (const std::uintptr_t t : targets) Rel32(b, at, 0xE8, t);
    b.push_back(0xC3);
    return a.Function(b);
}

void TestHudProjection() {
    {
        Arena a;
        const std::uintptr_t matrix = a.Data(64);
        const std::uintptr_t project = PlantProjection(a, matrix);
        // The same matrix read by a function that hands its result out
        // another way, and one that reads another row: neither is taken.
        const std::uintptr_t pixels = PlantProjection(a, matrix, 9);
        const std::uintptr_t depth = PlantProjection(a, matrix, 8, {0, 1, 2});
        const std::uintptr_t place = PlantCaller(a, {pixels, project, project, depth});
        const std::uintptr_t draw = PlantCaller(a, {place});
        const std::uintptr_t stub = a.Function({0xC2, 0x00, 0x00});  // ret 0
        PlantRtti(a, "idHUD_POI", {stub, draw});
        PlantRtti(a, "idHUD_Dash", {stub});
        const HudProjection found = FindHudProjection(a, a.map, a, "idHUD_POI");
        CHECK(found.why.empty() && found.project == project && found.matrix == matrix);
        CHECK(FindHudProjection(a, a.map, a, "idHUD_Nothing").why.find("no RTTI vtable") != std::string::npos);
        const HudProjection none = FindHudProjection(a, a.map, a, "idHUD_Dash");
        CHECK(none.project == 0 && none.why.find("0 functions") != std::string::npos);
    }
    {
        // Two projections: which one draws the markers is not known.
        Arena a;
        const std::uintptr_t one = PlantProjection(a, a.Data(64)), two = PlantProjection(a, a.Data(64));
        PlantRtti(a, "idHUD_POI", {PlantCaller(a, {one, two})});
        const HudProjection found = FindHudProjection(a, a.map, a, "idHUD_POI");
        CHECK(found.project == 0 && found.why.find("2 functions") != std::string::npos);
    }
}

// idCommonLocal in the shape FindFrameParms knows it by, with the Game Pass
// build's getter (TheGreatCircle.exe 0xea0230) written out byte for byte, a
// getter of another member that fills nothing, and the static object holding
// the vtable in writable data.
struct PlantedCommon {
    std::uintptr_t vtable = 0, object = 0;
};
PlantedCommon PlantCommon(Arena& a, const std::vector<std::uint32_t>& members, int statics) {
    const std::uintptr_t stub = a.Function({0xC3});  // ret
    std::vector<std::uint8_t> getter{0x40, 0x53,                          // push rbx
                                           0x48, 0x83, 0xEC, 0x20,              // sub rsp, 0x20
                                           0x4C, 0x8B, 0x09,                    // mov r9, [rcx]
                                           0x48, 0x8D, 0x99, 0xB0, 0x39, 0, 0,  // lea rbx, [rcx + 0x39b0]
                                           0x44, 0x8B, 0xC2,                    // mov r8d, edx
                                           0x48, 0x8B, 0xD3,                    // mov rdx, rbx
                                           0x41, 0xFF, 0x91, 0xA0, 0, 0, 0,     // call [r9 + 0xa0]
                                           0x48, 0x8B, 0xC3,                    // mov rax, rbx
                                           0x48, 0x83, 0xC4, 0x20,              // add rsp, 0x20
                                           0x5B,                                // pop rbx
                                           0xC3};                               // ret
    const std::uintptr_t plain = a.Function({0x48, 0x8D, 0x81, 0x00, 0xD8, 0x01, 0,  // lea rax, [rcx + 0x1d800]
                                             0xC3});                               // ret
    // Fills the member through another object's vtable, not its own.
    const std::uintptr_t other = a.Function({0x4C, 0x8B, 0x0A,                    // mov r9, [rdx]
                                             0x48, 0x8D, 0x99, 0xB0, 0x39, 0, 0,  // lea rbx, [rcx + 0x39b0]
                                             0x48, 0x8B, 0xD3,                    // mov rdx, rbx
                                             0x41, 0xFF, 0x51, 0x08,              // call [r9 + 8]
                                             0x48, 0x8B, 0xC3,                    // mov rax, rbx
                                             0xC3});                              // ret
    std::vector<std::uintptr_t> slots{stub, plain, other};
    for (std::uint32_t member : members) {
        std::memcpy(getter.data() + 12, &member, 4);
        slots.push_back(a.Function(getter));
    }
    PlantedCommon out;
    out.vtable = PlantRtti(a, "idCommonLocal", slots);
    for (int i = 0; i < statics; ++i) {
        const std::uintptr_t object = a.Data(0x40);
        a.PutV<std::uint64_t>(object, out.vtable);
        if (!out.object) out.object = object;
    }
    return out;
}

void TestFrameParms() {
    {
        Arena a;
        const PlantedCommon planted = PlantCommon(a, {0x39b0}, 1);
        const FrameParms found = FindFrameParms(a, a.map);
        CHECK(found.why.empty() && found.common == planted.object && found.at == 0x39b0);
    }
    {
        Arena a;
        PlantCommon(a, {0x39b0}, 0);
        CHECK(FindFrameParms(a, a.map).why.find("0 places") != std::string::npos);
    }
    {
        Arena a;
        PlantCommon(a, {0x39b0}, 2);
        CHECK(FindFrameParms(a, a.map).why.find("2 places") != std::string::npos);
    }
    {
        Arena a;
        PlantCommon(a, {}, 1);
        CHECK(FindFrameParms(a, a.map).why.find("0 slots") != std::string::npos);
    }
    {
        Arena a;
        // Two slots that hand out the one member agree.
        const PlantedCommon planted = PlantCommon(a, {0x39b0, 0x39b0}, 1);
        const FrameParms found = FindFrameParms(a, a.map);
        CHECK(found.common == planted.object && found.at == 0x39b0);
    }
    {
        Arena a;
        PlantCommon(a, {0x39b0, 0x4000}, 1);
        CHECK(FindFrameParms(a, a.map).why.find("2 slots") != std::string::npos);
    }
    {
        Arena a;
        CHECK(FindFrameParms(a, a.map).why.find("no RTTI vtable") != std::string::npos);
    }
}
#endif

#if defined(_WIN64)
// An idUi pool's release, in the shape FindPoolRelease knows it by, written
// out by hand: `this` kept in rbx, a call, then a register
// zeroed with xor and stored into the column pointers, the last past a
// disp32. `between` goes after the xor.
std::uintptr_t PoolReleaseLike(Arena& a, std::uintptr_t call, std::uint8_t xorOp, std::uint8_t xorRegs, std::uint8_t storeRm,
                               const std::vector<std::uint8_t>& between = {}) {
    std::vector<std::uint8_t> b{0x53,               // push rbx
                                0x48, 0x8B, 0xD9};  // mov rbx, rcx
    const std::uintptr_t at = a.NextFunction();
    Rel32(b, at, 0xE8, call);                       // call call
    b.insert(b.end(), {xorOp, xorRegs});            // xor reg, reg
    b.insert(b.end(), between.begin(), between.end());
    for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x70, 0x48, 0x50, 0x60, 0x58, 0x78})
        b.insert(b.end(), {0x48, 0x89, storeRm, d});                                            // mov [base + d], reg
    b.insert(b.end(), {0x48, 0x89, static_cast<std::uint8_t>(storeRm + 0x40), 0x88, 0, 0, 0});  // mov [base + 0x88], reg
    b.push_back(0x5B);                              // pop rbx
    b.push_back(0xC3);                              // ret
    return a.Function(b);
}

// lea rax, [rip + vtable] then a store of rax: into a stack slot `store`
// for a resize, as both pools' do, or into [rcx] for a destructor. The
// vtable is filled in by PointAtVtable once it is planted.
std::uintptr_t VtableStoreLike(Arena& a, const std::vector<std::uint8_t>& store) {
    std::vector<std::uint8_t> b{0x48, 0x8D, 0x05, 0, 0, 0, 0};  // lea rax, [rip + vtable]
    b.insert(b.end(), store.begin(), store.end());
    b.push_back(0xC3);                                          // ret
    return a.Function(b);
}
void PointAtVtable(Arena& a, std::uintptr_t fn, std::uintptr_t vtable) {
    a.PutV<std::int32_t>(fn + 3, static_cast<std::int32_t>(vtable - (fn + 7)));
}

// A slot that writes the pool's canvas id, the word at `at`, into a
// column's handles, with
// `between` after the load.
std::uintptr_t CanvasIdSlot(Arena& a, std::uint8_t at, std::vector<std::uint8_t> between = {}) {
    std::vector<std::uint8_t> b{0x0F, 0xB7, 0x43, at};                   // movzx eax, word ptr [rbx + at]
    b.insert(b.end(), between.begin(), between.end());
    b.insert(b.end(), {0x48, 0x8B, 0x8B, 0x80, 0x00, 0x00, 0x00,       // mov rcx, [rbx + 0x80]
                       0x66, 0x89, 0x44, 0x11, 0x04,                   // mov word ptr [rcx + rdx + 4], ax
                       0xC3});                                         // ret
    return a.Function(b);
}

void TestPoolRelease() {
    const std::set<std::int32_t> kCleared{0x48, 0x50, 0x58, 0x60, 0x70, 0x78, 0x88};
    const std::vector<std::uint8_t> kIntoRbp{0x48, 0x89, 0x45, 0xA7};        // mov [rbp - 0x59], rax
    const std::vector<std::uint8_t> kIntoRsp{0x48, 0x89, 0x44, 0x24, 0x20};  // mov [rsp + 0x20], rax
    const std::vector<std::uint8_t> kIntoThis{0x48, 0x89, 0x01};             // mov [rcx], rax
    {
        Arena a;
        const std::uintptr_t stub = a.Function({0xC3});
        // mov eax, edi writes only rax.
        const std::uintptr_t release = PoolReleaseLike(a, stub,
                                                       0x33, 0xFF,  // xor edi, edi
                                                       0x7B,        // stores are mov [rbx + d], rdi
                                                       {0x8B, 0xC7});  // mov eax, edi
        // xor eax, eax before the call: the call may change rax, so its stores are not zeroes.
        std::vector<std::uint8_t> early{0x33, 0xC0,         // xor eax, eax
                                        0x53,               // push rbx
                                        0x48, 0x8B, 0xD9};  // mov rbx, rcx
        const std::uintptr_t earlyAt = a.NextFunction();
        Rel32(early, earlyAt, 0xE8, stub);                  // call stub
        for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x08, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38})
            early.insert(early.end(), {0x48, 0x89, 0x43, d});  // mov [rbx + d], rax
        early.push_back(0x5B);                              // pop rbx
        early.push_back(0xC3);                              // ret
        a.Function(early);
        // edi loaded, or set to -1, after the xor: not a zero.
        const std::uintptr_t reloaded = PoolReleaseLike(a, stub, 0x33, 0xFF, 0x7B, {0x8B, 0x7B, 0x08});  // mov edi, [rbx + 8]
        const std::uintptr_t minusOne = PoolReleaseLike(a, stub, 0x33, 0xFF, 0x7B, {0x83, 0xCF, 0xFF});  // or edi, -1
        // xor di, di clears only the low 16 bits.
        const std::uintptr_t word = PoolReleaseLike(a, stub, 0x66, 0x33, 0x7B, {0xFF});  // 66 33 FF: xor di, di
        // The zero ends at a ret: the stores after it are reached some other way.
        const std::uintptr_t afterRet = PoolReleaseLike(a, stub, 0x33, 0xFF, 0x7B, {0xC3});  // ret
        // The base moves after three stores: two sets of fewer than six.
        std::vector<std::uint8_t> moved{0x33, 0xFF};  // xor edi, edi
        for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x48, 0x50, 0x58}) moved.insert(moved.end(), {0x48, 0x89, 0x7B, d});  // mov [rbx + d], rdi
        moved.insert(moved.end(), {0x48, 0x8B, 0x5B, 0x10});  // mov rbx, [rbx + 0x10]
        for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x60, 0x68, 0x70}) moved.insert(moved.end(), {0x48, 0x89, 0x7B, d});  // mov [rbx + d], rdi
        moved.push_back(0xC3);                        // ret
        const std::uintptr_t movedAt = a.Function(moved);
        // xor r10d, r10d; mov [rcx + rdx*4 + d], r10, six times: stores through a SIB byte, as the pool's init clears its slots.
        std::vector<std::uint8_t> init{0x45, 0x33, 0xD2};  // xor r10d, r10d
        for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x08, 0x10, 0x18, 0x20, 0x28, 0x30})
            init.insert(init.end(), {0x4C, 0x89, 0x54, 0x91, d});  // mov [rcx + rdx*4 + d], r10
        init.push_back(0xC3);                              // ret
        const std::uintptr_t initAt = a.Function(init);
        const std::uintptr_t destructor = VtableStoreLike(a, kIntoThis);
        const std::uintptr_t resize = VtableStoreLike(a, kIntoRbp);
        // A zero that something writes without naming it, then six stores of
        // that register: none of these is a release.
        const auto writtenAfter = [&a](std::vector<std::uint8_t> b, std::uint8_t storeRm) {
            for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x48, 0x50, 0x58, 0x60, 0x70, 0x78})
                b.insert(b.end(), {0x48, 0x89, storeRm, d});  // mov [base + d], reg
            b.push_back(0xC3);                                // ret
            return a.Function(b);
        };
        const std::vector<std::uintptr_t> unnamed{
            writtenAfter({0x33, 0xC0,               // xor eax, eax
                          0xF0, 0x0F, 0xB1, 0x39},  // lock cmpxchg [rcx], edi
                         0x43),                     // stores are mov [rbx + d], rax
            writtenAfter({0x33, 0xD2,               // xor edx, edx
                          0x48, 0xF7, 0xF1},        // div rcx
                         0x53),                     // stores are mov [rbx + d], rdx
            writtenAfter({0x33, 0xD2,               // xor edx, edx
                          0x99},                    // cdq
                         0x53),                     // stores are mov [rbx + d], rdx
            writtenAfter({0x33, 0xDB,               // xor ebx, ebx
                          0x0F, 0xA2},              // cpuid
                         0x5E),                     // stores are mov [rsi + d], rbx
            writtenAfter({0x33, 0xDB,               // xor ebx, ebx
                          0xB7, 0x01},              // mov bh, 1
                         0x5E),                     // stores are mov [rsi + d], rbx
        };
        // Three stores, xor ebx, ebx, three more: the base was cleared, so two sets of three.
        std::vector<std::uint8_t> rebased{0x33, 0xFF};  // xor edi, edi
        for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x48, 0x50, 0x58}) rebased.insert(rebased.end(), {0x48, 0x89, 0x7B, d});  // mov [rbx + d], rdi
        rebased.insert(rebased.end(), {0x33, 0xDB});    // xor ebx, ebx
        for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x60, 0x68, 0x70}) rebased.insert(rebased.end(), {0x48, 0x89, 0x7B, d});  // mov [rbx + d], rdi
        rebased.push_back(0xC3);                        // ret
        std::vector<std::uintptr_t> slots{destructor, initAt, resize, reloaded, release, earlyAt, minusOne, word, afterRet, movedAt, a.Function(rebased)};
        slots.insert(slots.end(), unnamed.begin(), unnamed.end());
        // The canvas id, and loads of +0x10 and +0x14 whose register is written before the store.
        slots.push_back(CanvasIdSlot(a, 0x0C));
        slots.push_back(CanvasIdSlot(a, 0x10, {0x8B, 0x03}));  // mov eax, [rbx]
        slots.push_back(CanvasIdSlot(a, 0x14, {0x03, 0xC1}));  // add eax, ecx
        const std::uintptr_t vtable = PlantRtti(a, "idUiShapePerViewDataPool", slots);
        PointAtVtable(a, destructor, vtable);
        PointAtVtable(a, resize, vtable);
        const PoolRelease found = FindPoolRelease(a, a.map, vtable, "idUiShapePerViewDataPool");
        CHECK(found.why.empty() && found.fn == release && found.resize == resize);
        CHECK(found.cleared == kCleared);
        CHECK_EQ(found.canvasIdAt, 0x0C);
    }
    {
        // xor r8d, r8d; mov [r13 + d], r8: a REX-extended zero and base. Five
        // stores through rbx beside them stay under six. The resize stores
        // through rsp.
        Arena a;
        std::vector<std::uint8_t> b{0x45, 0x33, 0xC0};  // xor r8d, r8d
        for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x48, 0x50, 0x58, 0x60, 0x70, 0x78})
            b.insert(b.end(), {0x4D, 0x89, 0x45, d});  // mov [r13 + d], r8
        b.insert(b.end(), {0x4D, 0x89, 0x85, 0x88, 0, 0, 0});  // mov [r13 + 0x88], r8
        for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x08, 0x10, 0x18, 0x20, 0x28})
            b.insert(b.end(), {0x4C, 0x89, 0x43, d});  // mov [rbx + d], r8
        b.push_back(0xC3);                              // ret
        const std::uintptr_t release = a.Function(b);
        const std::uintptr_t resize = VtableStoreLike(a, kIntoRsp);
        const auto find = [&](std::vector<std::uintptr_t> ids) {
            std::vector<std::uintptr_t> slots{resize, release};
            slots.insert(slots.end(), ids.begin(), ids.end());
            const std::uintptr_t vtable = PlantRtti(a, "idUiShapePool", slots);
            PointAtVtable(a, resize, vtable);
            return FindPoolRelease(a, a.map, vtable, "idUiShapePool");
        };
        const PoolRelease found = find({CanvasIdSlot(a, 0x0C)});
        CHECK(found.why.empty() && found.fn == release && found.resize == resize);
        CHECK(found.cleared == kCleared);
        CHECK_EQ(found.canvasIdAt, 0x0C);
        // No canvas id, or two: the pool is not taken.
        const PoolRelease none = find({});
        CHECK(none.fn == 0 && none.why.find("0 fields of idUiShapePool") != std::string::npos);
        const PoolRelease two = find({CanvasIdSlot(a, 0x0C), CanvasIdSlot(a, 0x0E)});
        CHECK(two.fn == 0 && two.why.find("2 fields of idUiShapePool") != std::string::npos);
    }
    {
        // Six or more stores through each of two bases: which object is
        // cleared is open, so the slot is not taken.
        Arena a;
        std::vector<std::uint8_t> b{0x45, 0x33, 0xC0};  // xor r8d, r8d
        for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x48, 0x50, 0x58, 0x60, 0x70, 0x78})
            b.insert(b.end(), {0x4D, 0x89, 0x45, d});  // mov [r13 + d], r8
        for (std::uint8_t d : std::initializer_list<std::uint8_t>{0x08, 0x10, 0x18, 0x20, 0x28, 0x30})
            b.insert(b.end(), {0x4C, 0x89, 0x43, d});  // mov [rbx + d], r8
        b.push_back(0xC3);                              // ret
        const std::uintptr_t twoBases = a.Function(b);
        const std::uintptr_t resize = VtableStoreLike(a, kIntoRsp);
        const std::uintptr_t vtable = PlantRtti(a, "idUiShapePool", {resize, twoBases});
        PointAtVtable(a, resize, vtable);
        CHECK(FindPoolRelease(a, a.map, vtable, "idUiShapePool").why.find("0 slots") != std::string::npos);
    }
    {
        // Two releases: neither is taken.
        Arena a;
        const std::uintptr_t stub = a.Function({0xC3});
        const std::uintptr_t one = PoolReleaseLike(a, stub, 0x33, 0xFF, 0x7B);
        const std::uintptr_t two = PoolReleaseLike(a, stub,
                                                   0x31, 0xF6,  // xor esi, esi (31 encoding)
                                                   0x73);       // stores are mov [rbx + d], rsi
        const std::uintptr_t vtable = PlantRtti(a, "idUiShapePool", {stub, one, two});
        const PoolRelease found = FindPoolRelease(a, a.map, vtable, "idUiShapePool");
        CHECK(found.fn == 0 && found.why.find("2 slots of idUiShapePool") != std::string::npos);
    }
    {
        // A release and no resize: the vtable stored into [rcx] is a
        // destructor's, not a pool built on the stack.
        Arena a;
        const std::uintptr_t stub = a.Function({0xC3});
        const std::uintptr_t release = PoolReleaseLike(a, stub, 0x33, 0xFF, 0x7B);
        const std::uintptr_t destructor = VtableStoreLike(a, kIntoThis);
        const std::uintptr_t vtable = PlantRtti(a, "idUiShapePool", {destructor, release});
        PointAtVtable(a, destructor, vtable);
        const PoolRelease found = FindPoolRelease(a, a.map, vtable, "idUiShapePool");
        CHECK(found.fn == 0 && found.why.find("so a resize could not be waited out") != std::string::npos);
    }
}
#endif

// A canvas as DOOM: The Dark Ages keeps one (idtech_canvas.h): a template pool
// with a parent column among others, and a per-view pool with a matrix column
// among others, each column's data straight after the last.
void TestCanvas() {
    using namespace uht::idtech::canvas;
    Arena a;
    constexpr std::uint32_t kSlots = 12;
    constexpr std::uint64_t kTag = 0x404000eeull << 32;
    const auto handle = [](std::uint32_t i) { return kTag | i; };
    // Template: column pointers at +0x48 (ids, 4 bytes), +0x50 (parents), +0x58 (alpha, 4 bytes).
    const std::uintptr_t pool = a.Heap(0x188);
    const std::uintptr_t ids = a.Heap(kSlots * 4), parents = a.Heap(kSlots * 8), alpha = a.Heap(kSlots * 4);
    a.PutV<std::uint64_t>(pool + 0x48, ids);
    a.PutV<std::uint64_t>(pool + 0x50, parents);
    a.PutV<std::uint64_t>(pool + 0x58, alpha);
    a.PutV<std::uint64_t>(pool + 0x60, 0);
    a.PutV<std::uint64_t>(pool + 0x68, pool + 0x100);  // inside the pool: not a column
    // Root 0; 1 the reticle screen; 2 and 3 reticles under it; 4 under 2; 5 a sibling of the screen;
    // 6 names a parent of another canvas; 7 is its own parent; slots past 7 are empty.
    const std::uint64_t parentOf[] = {0, handle(0), handle(1), handle(1), handle(2), handle(0), (0x40400011ull << 32) | 1, handle(7)};
    for (std::uint32_t i = 0; i < 8; ++i) a.PutV<std::uint64_t>(parents + i * 8, parentOf[i]);
    // The ids column holds the screen handle's low dword for the reticles too, which must not confuse it.
    for (std::uint32_t i = 0; i < kSlots; ++i) a.PutV<std::uint32_t>(ids + i * 4, 1);

    // Three pools in an array, 0x188 apart, and one alone.
    constexpr std::uintptr_t kVtable = Arena::kBase + 0x1000;
    const std::uintptr_t pools = a.Heap(3 * 0x188);
    a.Heap(0x400);
    const std::uintptr_t alone = a.Heap(0x188);
    for (std::uintptr_t i = 0; i < 3; ++i) a.PutV<std::uintptr_t>(pools + i * 0x188, kVtable);
    a.PutV<std::uintptr_t>(alone, kVtable);
    CHECK(Stride(a, pools, kVtable, 0x400) == std::optional<std::size_t>(0x188));
    CHECK(Stride(a, pools + 2 * 0x188, kVtable, 0x400) == std::optional<std::size_t>(0x188));
    CHECK(!Stride(a, pools, kVtable, 0x180));
    CHECK(!Stride(a, alone, kVtable, 0x400));

    const std::vector<Column> columns = ColumnsOf(a, pool, 0x40, 0x188);
    CHECK_EQ(columns.size(), 3u);
    const std::optional<Column> parent = ParentColumn(a, columns, handle(1), {2, 3});
    CHECK(parent && parent->at == 0x50 && parent->data == parents);
    CHECK(!ParentColumn(a, columns, handle(1), {2}));
    CHECK(!ParentColumn(a, columns, handle(1), {2, 5}));
    CHECK_EQ(Capacity(columns, *parent, 8), (alpha - parents) / 8);
    CHECK_EQ(Capacity(columns, columns.back(), 4), 0u);
    // A pointer far past the column is something else, not the next column.
    const std::vector<Column> apart = {{0x48, 0x10000}, {0x50, 0x10000 + (kMostSlots + 1) * 8}};
    CHECK_EQ(Capacity(apart, apart[0], 8), 0u);
    CHECK(Subtree(a, *parent, kMostSlots + 1, handle(1)).empty());
    // 8 and 9 are each other's parent, 10 hangs off that loop: none is under the screen, and the walk ends.
    a.PutV<std::uint64_t>(parents + 8 * 8, handle(9));
    a.PutV<std::uint64_t>(parents + 9 * 8, handle(8));
    a.PutV<std::uint64_t>(parents + 10 * 8, handle(9));
    CHECK((Subtree(a, *parent, kSlots, handle(1)) == std::vector<std::uint32_t>{1, 2, 3, 4}));
    a.PutV<std::uint64_t>(parents + 8 * 8, 0);
    a.PutV<std::uint64_t>(parents + 9 * 8, 0);
    a.PutV<std::uint64_t>(parents + 10 * 8, 0);

    std::vector<std::uint32_t> under = Subtree(a, *parent, kSlots, handle(1));
    CHECK((under == std::vector<std::uint32_t>{1, 2, 3, 4}));
    CHECK((Subtree(a, *parent, kSlots, handle(2)) == std::vector<std::uint32_t>{2, 4}));
    CHECK(Subtree(a, *parent, 0, handle(1)).empty());

    // Per view: a vec3 column, then the matrices.
    const std::uintptr_t view = a.Heap(0x90);
    const std::uintptr_t vecs = a.Heap(kSlots * 12), matrices = a.Heap(kSlots * kMatrixSize);
    a.PutV<std::uint64_t>(view + 0x48, vecs);
    a.PutV<std::uint64_t>(view + 0x50, matrices);
    const auto putMatrix = [&](std::uint32_t i, float s, float tx, float ty) {
        const float m[16] = {s, 0, 0, tx, 0, s, 0, ty, 0, 0, 1, -20, 0, 0, 0, 1};
        a.Put(matrices + i * kMatrixSize, m, sizeof m);
    };
    // The root as read in the game: scale 2/3, translation (-6.306, 3.547).
    putMatrix(0, 2.0f / 3.0f, -6.306f, 3.547f);
    putMatrix(1, 0.5f, 9.459f, -5.321f);
    const std::vector<Column> viewColumns = ColumnsOf(a, view, 0x40, 0x90);
    const std::optional<Column> mats = MatrixColumn(a, viewColumns, 0, 1);
    CHECK(mats && mats->data == matrices);
    const std::optional<Placement> root = PlacementAt(a, matrices);
    CHECK(root && std::fabs(root->tx + 6.306f) < 1e-5f);
    const std::optional<Size> size = RootSize(*root);
    CHECK(size && std::fabs(size->width - 18.918f) < 1e-2f && std::fabs(size->height - 10.641f) < 1e-2f);
    // The screen sits at the root's centre: its translation scaled into the root's is the middle.
    CHECK(std::fabs(root->sx * 9.459f + root->tx) < 1e-3f && std::fabs(root->sy * -5.321f + root->ty) < 1e-3f);
    // A root not drawn centred gives no size, and a column whose root is no placement is passed over.
    CHECK(!RootSize(Placement{1, 1, 3, 3}));
    putMatrix(0, 2.0f / 3.0f, 6.306f, 3.547f);
    CHECK(!MatrixColumn(a, viewColumns, 0, 1));
    putMatrix(0, 2.0f / 3.0f, -6.306f, 3.547f);
    const float shear[16] = {1, 0.5f, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    a.Put(matrices + 2 * kMatrixSize, shear, sizeof shear);
    CHECK(!PlacementAt(a, matrices + 2 * kMatrixSize));

    // The shift is taken back out while the game has not written the value anew.
    CHECK_EQ(Base(0.1f + 0.3f, 0.1f + 0.3f, 0.1f), 0.1f);
    CHECK_EQ(Base(9.0f, 12.0f, 2.5f), 9.0f);
}

}  // namespace

// DOOM Eternal draws the gun at FOVs of its own, renderView_t's weaponFOVX and
// customFOV2X pairs: at the world's, a head turn moves the gun's aim as far
// across the picture as the world's.
void TestModelFov() {
    using uht::idt::ClassInfo;
    using uht::idt::TypeInfo;
    namespace mf = uht::idtech::model_fov;
    const std::vector<ClassInfo> eternal = {{"renderView_t", "", 0x970, {
        {"float", "", "fov_x", 0x28, 4}, {"float", "", "fov_y", 0x2c, 4},
        {"float", "", "weaponFOVX", 0x30, 4}, {"float", "", "weaponFOVY", 0x34, 4},
        {"float", "", "customFOV2X", 0x38, 4}, {"float", "", "customFOV2Y", 0x3c, 4},
        {"float", "", "nominalFOVX", 0x40, 4}, {"float", "", "nominalFOVY", 0x44, 4}}}};
    const mf::Layout l = mf::Find(TypeInfo::Of(eternal));
    CHECK(l.count == 2 && l.world == 0x28 && l.pairs[0] == 0x30 && l.pairs[1] == 0x38);

    // fov_x on, as read in play at 16:9, then the same view at 32:9.
    const float shapes[2][8] = {{89.98f, 58.72f, 73.78f, 45.79f, 71.98f, 44.46f, 89.98f, 58.72f},
                                {126.87f, 58.72f, 112.72f, 45.79f, 110.97f, 44.46f, 126.87f, 58.72f}};
    for (const auto& shape : shapes) {
        std::vector<float> view(0x970 / 4);
        std::copy(std::begin(shape), std::end(shape), view.begin() + 0x28 / 4);
        const std::vector<float> was = view;
        const auto at = reinterpret_cast<std::uintptr_t>(view.data());
        const auto shift = [&](std::int32_t fov, float yaw) {
            constexpr float kRad = 3.14159265f / 180;
            return std::tan(yaw * kRad) / std::tan(view[fov / 4] * kRad / 2);
        };
        CHECK(shift(0x30, 20) > 1.3f * shift(0x28, 20));
        const mf::Saved saved = mf::DrawAtWorlds(at, l);
        for (const std::int32_t fov : {0x30, 0x38, 0x34, 0x3c})
            CHECK(std::fabs(shift(fov, 20) - shift(fov == 0x30 || fov == 0x38 ? 0x28 : 0x2c, 20)) < 1e-6f);
        CHECK(view[0x28 / 4] == shape[0] && view[0x2c / 4] == shape[1] && view[0x40 / 4] == shape[6]);
        mf::PutBack(at, l, saved);
        CHECK(view == was);
    }

    // DOOM and Wolfenstein II name no such pair, and nothing is written.
    const std::vector<ClassInfo> doom = {{"renderView_t", "", 0x400, {{"float", "", "fov_x", 0x28, 4}, {"float", "", "fov_y", 0x2c, 4}}}};
    CHECK(mf::Find(TypeInfo::Of(doom)).count == 0);
    // A pair that is not two floats side by side is left alone.
    std::vector<ClassInfo> moved = eternal;
    moved[0].fields[3].offset = 0x50;
    const mf::Layout one = mf::Find(TypeInfo::Of(moved));
    CHECK(one.count == 1 && one.pairs[0] == 0x38);
}

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "idtech_tests.prerelease.inc"
#endif

int main() {
    // Unbuffered, so a crash still shows the checks that ran before it.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("discovery\n");
    uht::test::Run("TestDiscovery", [] { TestDiscovery(); });
    std::printf("fit\n");
    uht::test::Run("TestFit", [] { TestFit(); });
    std::printf("fitter\n");
    uht::test::Run("TestFitter", [] { TestFitter(); });
    std::printf("profile\n");
    uht::test::Run("TestProfile", [] { TestProfile(); });
    std::printf("aim\n");
    uht::test::Run("TestAim", [] { TestAim(); });
    std::printf("centred HUD at every shape\n");
    uht::test::Run("TestCentredHudAtEveryShape", [] { TestCentredHudAtEveryShape(); });
    std::printf("near models\n");
    uht::test::Run("TestNearModels", [] { TestNearModels(); });
    std::printf("marker point\n");
    uht::test::Run("TestMarkerPoint", [] { TestMarkerPoint(); });
    std::printf("kept views\n");
    uht::test::Run("TestKeptViews", [] { TestKeptViews(); });
    std::printf("model fov\n");
    uht::test::Run("TestModelFov", [] { TestModelFov(); });
    std::printf("bitfields\n");
    uht::test::Run("TestBitfields", [] { TestBitfields(); });
#if defined(_WIN64)
    std::printf("model matrix builder\n");
    uht::test::Run("TestModelMatrixBuilder", [] { TestModelMatrixBuilder(); });
    std::printf("logic ui\n");
    uht::test::Run("TestLogicUi", [] { TestLogicUi(); });
    std::printf("hud projection\n");
    uht::test::Run("TestHudProjection", [] { TestHudProjection(); });
    std::printf("frame parameters\n");
    uht::test::Run("TestFrameParms", [] { TestFrameParms(); });
    std::printf("pool release\n");
    uht::test::Run("TestPoolRelease", [] { TestPoolRelease(); });
    std::printf("handed view\n");
    uht::test::Run("TestHandedView", [] { TestHandedView(); });
    std::printf("swf draw size\n");
    uht::test::Run("TestSwfDrawSize", [] { TestSwfDrawSize(); });
    std::printf("swf layout\n");
    uht::test::Run("TestSwfLayout", [] { TestSwfLayout(); });
    std::printf("swf flat transforms\n");
    uht::test::Run("TestSwfFlat", [] { TestSwfFlat(); });
#endif
    std::printf("canvas\n");
    uht::test::Run("TestCanvas", [] { TestCanvas(); });
    std::printf("carry pose\n");
    uht::test::Run("TestCarryPose", [] { TestCarryPose(); });
    std::printf("cvar gates\n");
    uht::test::Run("TestCVarGates", [] { TestCVarGates(); });
#if !defined(_WIN64)
    std::printf("cvar\n");
    uht::test::Run("TestCVar", [] { TestCVar(); });
    std::printf("sdui\n");
    uht::test::Run("TestSdUi", [] { TestSdUi(); });
#endif
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return test::Tally();
}
