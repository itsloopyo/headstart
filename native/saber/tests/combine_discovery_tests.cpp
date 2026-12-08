// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The camera setter shapes combine::DiscoverCamera looks for, in a small
// synthetic image: a look-at setter, a perspective setter beside an
// orthographic one and a FOV-only setter, and functions that look like them
// but are not. The values are the test's own.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

#include "combine/discovery.h"
#include "test_support.h"

using saber_test::Check;
using uht::saber::combine::Discovery;
using uht::saber::combine::DiscoverCamera;

namespace {

constexpr unsigned rcx = 1, rbx = 3, rdi = 7, r12 = 12;

struct Faults {
    unsigned shift = 0;               // code and data moved this far
    unsigned inverse = 0x80;          // the camera's cached inverse view
    unsigned fov = 0x108;             // the perspective setter's FOV field
    unsigned projection = 0x40;       // where in the camera the setters build the projection, below 0x80
    bool second_look_at = false;      // another function writes a kept camera through the builder
    bool no_fov_setter = false;       // nothing writes the FOV field alone
    bool builder_inside = false;      // the setter calls into the middle of a function
    unsigned camera = rdi;            // where the look-at setter keeps the camera across the call
    bool rex_lookalike = false;       // the byte before the look-at setter's first mark is 0x40, ending a restore
};

struct Image {
    std::vector<std::uint8_t> bytes;
    std::map<std::string, unsigned> labels;
    std::vector<std::pair<unsigned, std::string>> calls;  // rel32 at, target label
    std::vector<std::pair<unsigned, unsigned>> functions;
    unsigned at;
    Faults f;

    template <class T>
    void Put(unsigned where, T v) { std::memcpy(bytes.data() + where, &v, sizeof v); }
    void Emit(std::initializer_list<unsigned> code) {
        for (unsigned b : code) bytes.at(at++) = static_cast<std::uint8_t>(b);
    }
    void Dword(unsigned v) { Put(at, v); at += 4; }
    void Begin(const std::string& name) { at = (at + 15) & ~15u; labels[name] = at; }
    void End(const std::string& name) { functions.emplace_back(labels.at(name), at); }
    void Call(const std::string& target) {
        Emit({0xe8});  // call rel32
        calls.emplace_back(at, target);
        at += 4;
    }
    // mov dword [reg + disp32], -1
    void Stale(unsigned reg, unsigned disp) {
        if (reg >= 8) Emit({0x41});         // REX.B
        Emit({0xc7, 0x80u | (reg & 7)});    // mov dword [reg + disp32], imm32
        if ((reg & 7) == 4) Emit({0x24});   // SIB for rsp and r12
        Dword(disp);
        Dword(0xffffffffu);
    }
    // movss [reg + disp32], xmm
    void StoreFloat(unsigned reg, unsigned disp, unsigned xmm) {
        Emit({0xf3, 0x0f, 0x11, 0x80u | (xmm << 3) | reg});  // movss [reg + disp32], xmm
        Dword(disp);
    }

    // (camera, eye, at, up): the builder writes the camera, both caches go stale.
    void LookAtSetter(const std::string& name, const std::string& builder) {
        Begin(name);
        const unsigned c = f.camera;
        Emit({0x48, 0x89, 0x5c, 0x24, 0x08});  // mov [rsp+8], rbx
        if (c >= 8) Emit({0x41});              // REX.B
        Emit({0x50u + (c & 7)});               // push <camera>
        Emit({0x48, 0x83, 0xec, 0x40});        // sub rsp, 0x40
        Emit({c >= 8 ? 0x4cu : 0x48u, 0x8b, 0xc1u | ((c & 7) << 3)});  // mov <camera>, rcx
        Emit({c >= 8 ? 0x49u : 0x48u, 0x8b, 0xc8u | (c & 7)});         // mov rcx, <camera>
        Call(builder);
        if (f.builder_inside) labels[builder] += 1;
        Emit({0x48, 0x8b, 0x5c, 0x24, 0x50});  // mov rbx, [rsp+0x50]
        if (f.rex_lookalike) Emit({0x48, 0x8b, 0x6c, 0x24, 0x40});  // mov rbp, [rsp+0x40]
        Stale(c, f.inverse);
        Stale(c, f.inverse + 0x40);
        Emit({0x48, 0x83, 0xc4, 0x40});        // add rsp, 0x40
        if (c >= 8) Emit({0x41});              // REX.B
        Emit({0x58u + (c & 7)});               // pop <camera>
        Emit({0xc3});                          // ret
        End(name);
    }
    // Stores xmm1 at `first` and, unless `alone`, xmm2 right after it, then
    // rebuilds the projection and marks the view-projection stale.
    void ProjectionSetter(const std::string& name, unsigned first, bool alone) {
        Begin(name);
        Emit({0x53});                          // push rbx
        Emit({0x48, 0x83, 0xec, 0x30});        // sub rsp, 0x30
        Emit({0x48, 0x8b, 0xd9});              // mov rbx, rcx
        StoreFloat(rcx, first, 1);
        if (!alone) StoreFloat(rcx, first + 4, 2);
        // A second store of xmm1 after a swap, still before the call, which
        // DiscoverCamera has to pass over.
        if (!alone) {
            Emit({0x0f, 0x28, 0xcb});  // movaps xmm1, xmm3
            StoreFloat(rcx, first + 0xc, 1);
        }
        if (f.projection) Emit({0x48, 0x83, 0xc1, f.projection});  // add rcx, projection
        Call("build_projection");
        Stale(rbx, f.inverse + 0x40);
        Emit({0x48, 0x83, 0xc4, 0x30});        // add rsp, 0x30
        Emit({0x5b});                          // pop rbx
        Emit({0xc3});                          // ret
        End(name);
    }

    explicit Image(Faults faults) : bytes(0x20000 + faults.shift), at(0x1000 + faults.shift), f(faults) {
        Put<std::uint16_t>(0, 0x5a4d); Put<unsigned>(0x3c, 0x100); Put<unsigned>(0x100, 0x4550);
        Put<std::uint16_t>(0x104, 0x8664); Put<std::uint16_t>(0x106, 4); Put<std::uint16_t>(0x114, 240);
        Put<std::uint16_t>(0x118, 0x20b); Put<std::uint64_t>(0x130, 0x140000000ull);
        Put<unsigned>(0x150, static_cast<unsigned>(bytes.size()));
        unsigned section = 0x208;
        const struct { const char* name; unsigned at, size, flags; } sections[] = {
            {".text", 0x1000, 0xb000, 0x60000000}, {".rdata", 0xc000, 0x4000, 0x40000000},
            {".data", 0x10000, 0x2000, 0xc0000000}, {".pdata", 0x12000, 0x2000, 0x40000000}};
        for (const auto& s : sections) {
            std::memcpy(bytes.data() + section, s.name, std::strlen(s.name));
            Put<unsigned>(section + 8, s.size); Put<unsigned>(section + 12, s.at + f.shift);
            Put<unsigned>(section + 36, s.flags); section += 40;
        }
        for (const char* leaf : {"build_view", "build_projection", "build_other"}) {
            Begin(leaf);
            Emit({0x90, 0x90});  // nop x2
            Emit({0xc3});        // ret
            End(leaf);
        }
        LookAtSetter("set_look_at", "build_view");
        if (f.second_look_at) LookAtSetter("set_other_look_at", "build_other");
        ProjectionSetter("set_orthographic", f.fov - 8, false);
        ProjectionSetter("set_perspective", f.fov, false);
        if (!f.no_fov_setter) ProjectionSetter("set_fov", f.fov, true);
        // A camera's own ctor-like writer: marks both caches with no call before them.
        Begin("reset");
        Stale(rcx, f.inverse);
        Stale(rcx, f.inverse + 0x40);
        Emit({0xc3});  // ret
        End("reset");
        for (const auto& [where, target] : calls)
            Put<std::int32_t>(where, static_cast<std::int32_t>(labels.at(target)) - static_cast<std::int32_t>(where + 4));
        const unsigned pdata = 0x12000 + f.shift, unwind = 0x13000 + f.shift;
        for (unsigned n = 0; n < functions.size(); ++n) {
            Put<unsigned>(pdata + n * 12, functions[n].first);
            Put<unsigned>(pdata + n * 12 + 4, functions[n].second);
            Put<unsigned>(pdata + n * 12 + 8, unwind + n * 4);
            bytes[unwind + n * 4] = 1;
        }
        Put<unsigned>(0x1a0, pdata);
        Put<unsigned>(0x1a4, static_cast<unsigned>(functions.size()) * 12);
    }

    uht::saber::x64::ImageView View() const { return {bytes.data(), bytes.size(), 0x140000000ull}; }
};

void Finds(const char* what, Faults faults) {
    std::printf("%s\n", what);
    const Image image(faults);
    Discovery r;
    if (!Check(DiscoverCamera(image.View(), r), "the camera setters are found")) {
        std::printf("  error: %s\n", r.error.c_str());
        return;
    }
    Check(r.setLookAt == image.labels.at("set_look_at"), "the look-at setter is the one that calls the builder");
    Check(r.inverseView == faults.inverse, "the inverse view is where the setter marks it stale");
    Check(r.setPerspective == image.labels.at("set_perspective"), "the perspective setter, not the orthographic one");
    Check(r.verticalFov == faults.fov, "the FOV field is where the perspective setter stores xmm1");
    Check(r.projection == 0x40, "the projection is where the perspective setter's first call builds it");
    Check(r.lookAtReturns.empty(), "no d3dx9 calls are taken");
}

void Rejects(const char* what, Faults faults, const char* expected) {
    std::printf("%s\n", what);
    const Image image(faults);
    Discovery r;
    r.setLookAt = 123;
    Check(!DiscoverCamera(image.View(), r), "the image is rejected");
    Check(r.setLookAt == 0 && r.setPerspective == 0, "a rejection leaves nothing found");
    Check(r.error.find(expected) != std::string::npos, expected);
}

}  // namespace

int main() {
    std::printf("Saber combine camera discovery tests\n");
    saber_test::Run("combine discovery", [&] {
        saber_test::Run("Finds", [&] { Finds("SnowRunner's layout", {}); });
        saber_test::Run("Finds", [&] { Finds("moved code and fields", {0x200, 0x100, 0x190}); });
        Faults r;
        r.camera = r12;
        saber_test::Run("Finds", [&] { Finds("the camera kept in r12", r); });
        r = {}; r.rex_lookalike = true;
        saber_test::Run("Finds", [&] { Finds("a 0x40 ending the instruction before the first mark", r); });

        Faults f;
        f = {}; f.second_look_at = true;
        saber_test::Run("Rejects", [&] { Rejects("two look-at setters", f, "no single look-at setter"); });
        f = {}; f.no_fov_setter = true;
        saber_test::Run("Rejects", [&] { Rejects("nothing tells the perspective setter from the orthographic one", f, "no single perspective setter"); });
        f = {}; f.fov = 0xc4;
        saber_test::Run("Rejects", [&] { Rejects("an FOV field inside the matrices", f, "overlaps the camera's matrices"); });
        f = {}; f.projection = 0;
        saber_test::Run("Rejects", [&] { Rejects("a projection built over the view", f, "is not a matrix between"); });
        f = {}; f.builder_inside = true;
        saber_test::Run("Rejects", [&] { Rejects("a builder that is not a function entry", f, "not a function entry"); });
    });
    return saber_test::Summary("combine discovery");
}
