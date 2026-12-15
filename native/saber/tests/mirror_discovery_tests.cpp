// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Finding the mirror renderer's addresses, on a small x64 image built here: a
// code section of hand-assembled functions with the relationships the resolver
// relies on, an exception directory, strings, import slots and a device slot.

#include "combine/mirror/mirror_discovery.h"

#include "test_support.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

using namespace uht::saber::combine::mirror;
using saber_test::Check;

namespace {

constexpr std::uintptr_t kBase = 0x140000000;
constexpr std::uint32_t kImageSize = 0xB000;
constexpr std::uintptr_t kNormalize = 0x7FF812340010;
constexpr std::uintptr_t kInverse = 0x7FF812340020;
constexpr std::uintptr_t kTransform = 0x7FF812340030;
constexpr CameraFields kFields = {0x108, 0x10C, 0x110, 0x114};

constexpr std::uint32_t kNormalizeSlot = 0x6100;
constexpr std::uint32_t kInverseSlot = 0x6108;
constexpr std::uint32_t kTransformSlot = 0x6110;
constexpr std::uint32_t kBlurString = 0x6201;
constexpr std::uint32_t kDeviceSlot = 0x8000;
constexpr std::uint32_t kOtherSlot = 0x8008;
constexpr std::uint32_t kUnwind = 0x6800;

// What to break in the image.
struct Faults {
    std::uint32_t code_shift = 0;
    bool no_blur_string = false;
    bool second_blur_string = false;
    bool second_blur_reference = false;
    bool device_slots_disagree = false;
    bool no_tonemap_target = false;
    bool effect_target_first = false;
    bool no_window_pass = false;
    bool second_window_pass = false;
    bool windows_never_distort = false;
    bool windows_after_tonemap = false;
    bool glow_without_query = false;
    bool glow_other_format = false;
    bool second_glow = false;
    bool builder_not_normalizing = false;
    bool test_only_with_other_planes = false;
    bool second_bounds = false;
    bool bounds_skips_far = false;
    bool bounds_second_caller = false;
    bool second_terrain_test = false;
    bool no_terrain_test = false;
    bool normalize_not_imported = false;
    bool wrong_image_size = false;
};

struct Fixture {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(kImageSize);
    std::uint32_t at = 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> functions;

    // Function entries, each given its extent in the exception directory.
    std::uint32_t S, P, T, B, W, X, Y, Z, D;
    // The mesh pass, the glow update and its record's, the query's begin, and
    // another caller of the query.
    std::uint32_t M, G, R, Q, V;
    std::uint32_t tonemap_return = 0;
    std::uint32_t window_return = 0;
    std::uint32_t terrain_return = 0;

    template <class T>
    void Put(std::uint32_t where, T v) { std::memcpy(bytes.data() + where, &v, sizeof v); }

    void Emit(std::initializer_list<std::uint8_t> code) {
        for (std::uint8_t b : code) bytes[at++] = b;
    }
    void Rel32(std::uint32_t target, std::uint32_t end) {
        Put<std::int32_t>(at, static_cast<std::int32_t>(target) - static_cast<std::int32_t>(end));
        at += 4;
    }
    void Call(std::uint32_t target) {
        Emit({0xE8});  // call rel32
        Rel32(target, at + 4);
    }
    void CallImport(std::uint32_t slot) {
        Emit({0xFF, 0x15});  // call [rip + rel32]
        Rel32(slot, at + 4);
    }
    void LeaPlanes(std::uint8_t disp) {
        Emit({0x48, 0x8D, 0x8D, disp, 0x00, 0x00, 0x00});  // lea rcx, [rbp + disp32]
    }
    void ReadField(std::uint32_t disp) {
        Emit({0xF3, 0x0F, 0x10, 0x81});  // movss xmm0, [rcx + disp32]
        Put(at, disp);
        at += 4;
    }
    void DrawPass(std::uint8_t pass) {
        Emit({0xBA, pass, 0x00, 0x00, 0x00});                    // mov edx, pass
        Emit({0x48, 0x8D, 0x8F, 0x98, 0x02, 0x00, 0x00});        // lea rcx, [rdi + 0x298]
        Emit({0xC6, 0x44, 0x24, 0x28, 0x7F});                    // mov byte ptr [rsp + 0x28], 0x7f
        Emit({0xC6, 0x44, 0x24, 0x20, 0x82});                    // mov byte ptr [rsp + 0x20], 0x82
        Emit({0x4D, 0x8B, 0xC6});                                // mov r8, r14
        Call(M);
    }
    void SetFormat(std::uint8_t format) {
        Emit({0xBA, format, 0x01, 0x00, 0x00, 0xFF, 0x90, 0xC8, 0x02, 0x00, 0x00});  // SetFVF(0x100 | format)
    }
    void SetRenderTarget(std::uint32_t slot, bool target_zero) {
        Emit({0x48, 0x8B, 0x0D});  // mov rcx, [rip + rel32]
        Rel32(slot, at + 4);
        Emit({0x48, 0x8B, 0x01});  // mov rax, [rcx]
        Emit({0x4C, 0x8B, 0x45, 0xF0});  // mov r8, [rbp - 0x10]
        if (target_zero) {
            Emit({0x33, 0xD2});  // xor edx, edx
        } else {
            Emit({0x8B, 0xD7});  // mov edx, edi
        }
        Emit({0xFF, 0x90, 0x28, 0x01, 0x00, 0x00});  // call [rax + 0x128]
    }
    void Function(std::uint32_t begin, std::uint32_t size) { functions.push_back({begin, begin + size}); }

    explicit Fixture(const Faults& f) {
        const std::uint32_t o = f.code_shift;
        S = 0x1000 + o; P = 0x2000 + o; T = 0x2100 + o; B = 0x2200 + o; W = 0x2400 + o;
        X = 0x2500 + o; Y = 0x2600 + o; Z = 0x2700 + o; D = 0x2800 + o;
        M = 0x2A00 + o; G = 0x2A80 + o; R = 0x2B00 + o; Q = 0x2B80 + o; V = 0x2C00 + o;

        // Headers: DOS, PE, optional header, four sections.
        Put<std::uint16_t>(0, 0x5A4D);
        Put<std::uint32_t>(0x3C, 0x80);
        Put<std::uint32_t>(0x80, 0x4550);
        Put<std::uint16_t>(0x84, 0x8664);
        Put<std::uint16_t>(0x86, 4);
        Put<std::uint16_t>(0x94, 240);
        Put<std::uint16_t>(0x98, 0x20B);
        Put<std::uint32_t>(0x98 + 56, f.wrong_image_size ? kImageSize + 0x1000 : kImageSize);
        struct Section { const char* name; std::uint32_t rva, size, flags; };
        const Section sections[] = {
            {".text", 0x1000, 0x4000, 0x60000020},
            {".rdata", 0x6000, 0x1000, 0x40000040},
            {".data", 0x8000, 0x1000, 0xC0000040},
            {".pdata", 0xA000, 0x1000, 0x40000040},
        };
        std::uint32_t header = 0x188;
        for (const Section& s : sections) {
            std::memcpy(bytes.data() + header, s.name, std::strlen(s.name));
            Put(header + 8, s.size);
            Put(header + 12, s.rva);
            Put(header + 36, s.flags);
            header += 40;
        }

        // Imports and strings.
        Put<std::uint64_t>(kNormalizeSlot, f.normalize_not_imported ? 0 : kNormalize);
        Put<std::uint64_t>(kInverseSlot, kInverse);
        Put<std::uint64_t>(kTransformSlot, kTransform);
        if (!f.no_blur_string) std::memcpy(bytes.data() + kBlurString, "PrintGUIBlur", 13);
        if (f.second_blur_string) std::memcpy(bytes.data() + 0x6301, "PrintGUIBlur", 13);
        // A longer name ending the same way is a different string.
        std::memcpy(bytes.data() + 0x6401, "NoPrintGUIBlur", 15);
        bytes[kUnwind] = 0x01;

        // The scene render.
        at = S + 0x10;
        Emit({0x48, 0x8D, 0x55, 0x20});  // lea rdx, [rbp + 0x20]
        LeaPlanes(0x80);
        Call(P);
        at = S + 0x30;
        Emit({0x48, 0x8D, 0x8D, 0x40, 0x00, 0x00, 0x00});  // lea rcx, [rbp + 0x40]
        Call(Z);
        at = S + 0x40;
        if (!f.test_only_with_other_planes) {
            Emit({0x48, 0x8D, 0x55, 0x20});  // lea rdx, [rbp + 0x20]
            LeaPlanes(0x80);
            Call(T);
        }
        at = S + 0x100;
        SetRenderTarget(f.device_slots_disagree ? kOtherSlot : kDeviceSlot, false);
        at = S + 0x130;
        DrawPass(0x08);
        if (!f.windows_after_tonemap) {
            at = S + 0x160;
            DrawPass(f.no_window_pass ? 0x10 : 0x40);
            window_return = at;
        }
        at = S + 0x190;
        DrawPass(f.windows_never_distort ? 0x10 : 0x20);
        if (f.second_window_pass) {
            at = S + 0x1C0;
            DrawPass(0x40);
        }
        if (f.effect_target_first) {
            at = S + 0x1C0;
            SetRenderTarget(kDeviceSlot, true);
            bytes[at - 9] = 0xE0;  // mov r8, [rbp - 0x20]
        }
        at = S + 0x1F0;
        Call(G);
        Call(V);
        if (f.second_glow) Call(D);
        at = S + 0x200;
        SetRenderTarget(kDeviceSlot, !f.no_tonemap_target);
        tonemap_return = at;
        // The HUD's, for target 0 as well.
        at = S + 0x230;
        SetRenderTarget(kDeviceSlot, !f.no_tonemap_target);
        if (f.windows_after_tonemap) {
            at = S + 0x260;
            DrawPass(0x40);
        }
        at = S + 0x300;
        Emit({0x48, 0x8D, 0x15});  // lea rdx, [rip + rel32]
        Rel32(kBlurString, at + 4);
        if (f.second_blur_reference) {
            at = Z + 0x20;
            Emit({0x48, 0x8D, 0x15});  // lea rdx, [rip + rel32]
            Rel32(kBlurString, at + 4);
        }
        at = S + 0x340;
        SetRenderTarget(kDeviceSlot, true);
        Function(S, 0x400);

        // The plane builder, the test, the bounds function.
        at = P + 0x10;
        CallImport(f.builder_not_normalizing ? kInverseSlot : kNormalizeSlot);
        Function(P, 0x40);
        at = T;
        Emit({0x33, 0xC0});  // xor eax, eax
        Emit({0xC3});        // ret
        Function(T, 0x40);
        at = B;
        ReadField(kFields.fov);
        ReadField(kFields.aspect);
        ReadField(kFields.near_clip);
        if (!f.bounds_skips_far) ReadField(kFields.far_clip);
        CallImport(kInverseSlot);
        CallImport(kTransformSlot);
        Function(B, 0x80);

        // The terrain walker, two calls above its frustum test.
        at = W + 0x08;
        CallImport(kInverseSlot);
        CallImport(kTransformSlot);
        ReadField(kFields.fov);
        Call(B);
        Call(X);
        Function(W, 0x80);
        at = X + 0x08;
        Call(Y);
        if (f.second_terrain_test) Call(T);
        Function(X, 0x20);
        at = Y + 0x08;
        if (!f.no_terrain_test) {
            Call(T);
            terrain_return = at;
        }
        Function(Y, 0x20);

        // Elsewhere: something else that builds planes and tests them, and with
        // the faults, a second bounds function or a second caller of the first.
        at = Z + 0x08;
        Emit({0x48, 0x8D, 0x4D, 0x40});  // lea rcx, [rbp + 0x40]
        Call(P);
        Emit({0x48, 0x8D, 0x4D, 0x40});  // lea rcx, [rbp + 0x40]
        Call(T);
        if (f.bounds_second_caller) Call(B);
        Function(Z, 0x40);
        at = D;
        if (f.second_bounds) {
            ReadField(kFields.fov);
            ReadField(kFields.aspect);
            ReadField(kFields.near_clip);
            ReadField(kFields.far_clip);
            CallImport(kInverseSlot);
            CallImport(kTransformSlot);
        }
        if (f.second_glow) {
            SetFormat(0x42);
            Call(R);
        }
        Emit({0xC3});  // ret
        Function(D, 0x80);

        // The mesh pass, and the glow update: the format, then each record's
        // draw inside its query. Something else uses the query without drawing.
        at = M;
        Emit({0xC3});  // ret
        Function(M, 0x40);
        at = G;
        SetFormat(f.glow_other_format ? 0x12 : 0x42);
        Call(R);
        Function(G, 0x40);
        at = R;
        if (!f.glow_without_query) Call(Q);
        Emit({0xFF, 0x90, 0x98, 0x02, 0x00, 0x00});  // DrawPrimitiveUP
        Function(R, 0x40);
        at = Q;
        Emit({0xBA, 0x02, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x01, 0xFF, 0x50, 0x30});  // Issue(D3DISSUE_BEGIN)
        Function(Q, 0x40);
        at = V;
        SetFormat(0x42);
        Call(Q);
        Function(V, 0x40);

        std::uint32_t record = 0xA000;
        for (const auto& fn : functions) {
            Put(record, fn.first);
            Put(record + 4, fn.second);
            Put(record + 8, kUnwind);
            record += 12;
        }
        Put<std::uint32_t>(0x98 + 112 + 24, 0xA000);
        Put<std::uint32_t>(0x98 + 112 + 28, record - 0xA000);
    }

    bool Discover(MirrorAddresses& out, std::string& reason) const {
        const ImageView view{bytes.data(), bytes.size(), kBase};
        return DiscoverMirrorAddresses(view, {kNormalize, kInverse, kTransform}, kFields, out, reason);
    }
};

void Finds(std::uint32_t shift) {
    std::printf("finds every address, with the code at +0x%X\n", shift);
    Faults faults;
    faults.code_shift = shift;
    const Fixture fx(faults);
    MirrorAddresses a{};
    std::string reason;
    if (!Check(fx.Discover(a, reason), "discovery succeeds")) {
        std::printf("        %s\n", reason.c_str());
        return;
    }
    Check(a.scene_render == fx.S, "the scene render is the function naming PrintGUIBlur");
    Check(a.device_slot == kDeviceSlot, "the device slot is the one SetRenderTarget is called through");
    Check(a.tonemap_target_return == fx.tonemap_return, "the tonemap's target is the first for target 0");
    Check(a.draw_pass == fx.M, "the mesh pass is what the windows are drawn by");
    Check(a.window_pass_return == fx.window_return, "the window pass is the call that asks for pass 0x40");
    Check(a.glow_update == fx.G, "the glow update is the callee that draws each glow inside a query");
    Check(a.frustum_planes == fx.P, "the plane builder is the callee that normalises planes");
    Check(a.frustum_test == fx.T, "the test is the callee handed the same planes");
    Check(a.frustum_bounds == fx.B, "the bounds function reads all four frustum fields");
    Check(a.terrain_test_return == fx.terrain_return, "the terrain's call into the test is found");
}

void Rejects(const char* what, Faults faults, const char* expected) {
    const Fixture fx(faults);
    MirrorAddresses a{};
    a.scene_render = 0xDEAD;
    std::string reason;
    const bool found = fx.Discover(a, reason);
    Check(!found && a.scene_render == 0xDEAD, what);
    if (found) return;
    const bool named = reason.find(expected) != std::string::npos;
    Check(named, "  and says why");
    if (!named) std::printf("        got: %s\n", reason.c_str());
}

}  // namespace

int main() {
    std::printf("MudRunner head tracking - mirror address discovery tests\n");
    std::printf("=====================================================\n");
    saber_test::Run("mirror discovery", [&] {
        saber_test::Run("Finds", [&] { Finds(0); });
        saber_test::Run("Finds", [&] { Finds(0x80); });

        std::printf("rejects an image it cannot be sure of\n");
        Faults f;
        f = {}; f.no_blur_string = true;
        saber_test::Run("Rejects", [&] { Rejects("no PrintGUIBlur", f, "PrintGUIBlur"); });
        f = {}; f.second_blur_string = true;
        saber_test::Run("Rejects", [&] { Rejects("two PrintGUIBlur strings", f, "PrintGUIBlur"); });
        f = {}; f.second_blur_reference = true;
        saber_test::Run("Rejects", [&] { Rejects("PrintGUIBlur named twice", f, "exactly one instruction"); });
        f = {}; f.device_slots_disagree = true;
        saber_test::Run("Rejects", [&] { Rejects("SetRenderTarget calls through two device slots", f, "one device slot"); });
        f = {}; f.no_tonemap_target = true;
        saber_test::Run("Rejects", [&] { Rejects("no SetRenderTarget is for target 0", f, "target 0"); });
        f = {}; f.effect_target_first = true;
        saber_test::Run("Rejects", [&] { Rejects("an effect sets target 0 before the tonemap", f, "same surface"); });
        f = {}; f.no_window_pass = true;
        saber_test::Run("Rejects", [&] { Rejects("no window pass", f, "window pass"); });
        f = {}; f.second_window_pass = true;
        saber_test::Run("Rejects", [&] { Rejects("two window passes", f, "window pass"); });
        f = {}; f.windows_never_distort = true;
        saber_test::Run("Rejects", [&] { Rejects("the window pass's function draws no distortion", f, "window pass"); });
        f = {}; f.windows_after_tonemap = true;
        saber_test::Run("Rejects", [&] { Rejects("the windows are drawn after the tonemap", f, "after the tonemap"); });
        f = {}; f.glow_without_query = true;
        saber_test::Run("Rejects", [&] { Rejects("the glow is drawn outside a query", f, "glow update"); });
        f = {}; f.glow_other_format = true;
        saber_test::Run("Rejects", [&] { Rejects("the glow's vertex format is another", f, "glow update"); });
        f = {}; f.second_glow = true;
        saber_test::Run("Rejects", [&] { Rejects("two functions could be the glow update", f, "glow update"); });
        f = {}; f.builder_not_normalizing = true;
        saber_test::Run("Rejects", [&] { Rejects("no callee normalises planes", f, "plane builder"); });
        f = {}; f.test_only_with_other_planes = true;
        saber_test::Run("Rejects", [&] { Rejects("the planes reach no test", f, "frustum test"); });
        f = {}; f.second_bounds = true;
        saber_test::Run("Rejects", [&] { Rejects("two functions could be the bounds", f, "frustum fields"); });
        f = {}; f.bounds_skips_far = true;
        saber_test::Run("Rejects", [&] { Rejects("the bounds function skips a field", f, "frustum fields"); });
        f = {}; f.bounds_second_caller = true;
        saber_test::Run("Rejects", [&] { Rejects("the bounds function has two callers", f, "exactly one caller"); });
        f = {}; f.second_terrain_test = true;
        saber_test::Run("Rejects", [&] { Rejects("the terrain walker tests twice", f, "exactly once"); });
        f = {}; f.no_terrain_test = true;
        saber_test::Run("Rejects", [&] { Rejects("the terrain walker never tests", f, "exactly once"); });
        f = {}; f.normalize_not_imported = true;
        saber_test::Run("Rejects", [&] { Rejects("D3DXPlaneNormalize is not imported", f, "D3DXPlaneNormalize"); });
        f = {}; f.wrong_image_size = true;
        saber_test::Run("Rejects", [&] { Rejects("the image is not the size its header says", f, "size"); });
    });
    return saber_test::Summary("mirror discovery");
}
