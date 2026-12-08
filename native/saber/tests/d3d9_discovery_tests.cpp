// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// MudRunner's half of combine discovery, in a small synthetic image that
// imports d3dx9: the camera look-at call, the perspective setter that builds
// the projection through D3DXMatrixPerspectiveFovLH, and the bone palette build
// the truck's layout is read from. The values are the test's own.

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
using uht::saber::combine::DiscoverTruck;

namespace {

struct Faults {
    unsigned shift = 0;  // code and data moved this far
    unsigned inverse = 0x80;
    unsigned projection = 0x40;
    unsigned fov = 0x108;  // aspect, near and far follow it a dword apart
    bool projection_on_stack = false;   // the only setter builds into a local
    bool clips_swapped = false;         // the near clip is stored from xmm2, the aspect from xmm3
    unsigned bones = 0x68, stride = 0xe0, world = 0x50;
    unsigned palette_size = 0x50, inverse_binds = 0x58, palette = 0x80;
    bool second_palette_build = false;  // another build reads the bones at another stride
    bool no_palette_size = false;       // nothing compares the mesh's palette size
    bool no_model_rtti = false;
};

constexpr unsigned rax = 0, rcx = 1, rbx = 3, rdi = 7, r12 = 12, r15 = 15;
constexpr unsigned kText = 0x1000, kRdata = 0xc000, kData = 0x10000, kPdata = 0x12000;

struct Image {
    std::vector<std::uint8_t> bytes;
    std::map<std::string, unsigned> labels;
    std::vector<std::pair<unsigned, std::string>> rips;  // disp32 at, target label
    std::vector<unsigned> ends;                          // the end of each of those instructions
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
    // call qword ptr [rip + slot]
    void CallSlot(const std::string& slot) {
        Emit({0xff, 0x15});
        rips.emplace_back(at, slot);
        at += 4;
        ends.push_back(at);
    }
    // op reg, [base + disp32] with a REX.W: mov (8b), add (03), lea (8d)
    void Mem(unsigned op, unsigned reg, unsigned base, unsigned disp) {
        Emit({0x48u | (reg >= 8 ? 4u : 0u) | (base >= 8 ? 1u : 0u), op, 0x80u | ((reg & 7) << 3) | (base & 7)});
        if ((base & 7) == 4) Emit({0x24});
        Dword(disp);
    }
    // mov dword [base + disp32], -1
    void Stale(unsigned base, unsigned disp) {
        if (base >= 8) Emit({0x41});
        Emit({0xc7, 0x80u | (base & 7)});
        if ((base & 7) == 4) Emit({0x24});
        Dword(disp);
        Dword(0xffffffffu);
    }
    // movss [base + disp32], xmm
    void StoreFloat(unsigned base, unsigned disp, unsigned xmm) {
        Emit({0xf3, 0x0f, 0x11, 0x80u | (xmm << 3) | base});
        Dword(disp);
    }

    // As the drive camera's update: the camera kept in rbx across the look-at
    // call, both caches marked stale after it.
    void LookAtSite() {
        Begin("drive_camera");
        Emit({0x53});                    // push rbx
        Emit({0x48, 0x83, 0xec, 0x20});  // sub rsp, 0x20
        Emit({0x48, 0x8b, 0xd9});        // mov rbx, rcx
        Emit({0x48, 0x8b, 0xcb});        // mov rcx, rbx
        CallSlot("look_at");
        Stale(rbx, f.inverse);
        Stale(rbx, f.inverse + 0x40);
        Emit({0x48, 0x83, 0xc4, 0x20});  // add rsp, 0x20
        Emit({0x5b});                    // pop rbx
        Emit({0xc3});                    // ret
        End("drive_camera");
    }
    // A perspective setter: (camera, fov, aspect, near, far) stored, the
    // projection built from them, the view-projection marked stale.
    void PerspectiveSetter() {
        Begin("set_perspective");
        Emit({0x53});                    // push rbx
        Emit({0x48, 0x83, 0xec, 0x30});  // sub rsp, 0x30
        Emit({0x48, 0x8b, 0xd9});        // mov rbx, rcx
        StoreFloat(rcx, f.fov, 1);
        StoreFloat(rcx, f.fov + 4, f.clips_swapped ? 3 : 2);
        StoreFloat(rcx, f.fov + 8, f.clips_swapped ? 2 : 3);
        Emit({0xf3, 0x0f, 0x10, 0x4c, 0x24, 0x60});  // movss xmm1, [rsp+0x60]
        StoreFloat(rcx, f.fov + 0xc, 1);
        if (f.projection_on_stack) {
            Emit({0x48, 0x8d, 0x4c, 0x24, 0x20});  // lea rcx, [rsp+0x20]
        } else {
            Emit({0x48, 0x81, 0xc1});              // add rcx, imm32
            Dword(f.projection);
        }
        CallSlot("perspective");
        Stale(rbx, f.inverse + 0x40);
        Emit({0x48, 0x83, 0xc4, 0x30});  // add rsp, 0x30
        Emit({0x5b});                    // pop rbx
        Emit({0xc3});                    // ret
        End("set_perspective");
    }
    // As the skinned draw: for each palette slot, the slot's inverse bind times
    // its bone's world matrix. rbx the mesh container, r15 the model.
    void PaletteBuild(const std::string& name, unsigned stride) {
        Begin(name);
        Emit({0x53});                    // push rbx
        Emit({0x48, 0x83, 0xec, 0x60});  // sub rsp, 0x60
        Emit({0x48, 0x8b, 0xd9});        // mov rbx, rcx
        Emit({0x4c, 0x8b, 0xfa});        // mov r15, rdx
        if (!f.no_palette_size) {
            Emit({0x83, 0xbb});          // cmp dword [rbx + disp32], 0
            Dword(f.palette_size);
            Emit({0x00});
        }
        Emit({0x0f, 0x84});              // je end
        const unsigned je = at;
        Dword(0);
        Emit({0x33, 0xf6});              // xor esi, esi
        const unsigned loop = at;
        Mem(0x8b, rax, rbx, f.palette);  // mov rax, [rbx + palette]
        Emit({0x8b, 0xfe});              // mov edi, esi
        Emit({0x44, 0x0f, 0xb7, 0x24, 0x78});  // movzx r12d, word [rax + rdi*2]
        Emit({0x45, 0x69, 0xe4});        // imul r12d, r12d, imm32
        Dword(stride);
        Mem(0x03, r12, r15, f.bones);    // add r12, [r15 + bones]
        Mem(0x8d, 8, r12, f.world);      // lea r8, [r12 + world]
        Emit({0x48, 0xc1, 0xe7, 0x06});  // shl rdi, 6
        Mem(0x03, rdi, rbx, f.inverse_binds);  // add rdi, [rbx + inverse binds]
        Emit({0x48, 0x8b, 0xd7});        // mov rdx, rdi
        Emit({0x48, 0x8d, 0x4c, 0x24, 0x20});  // lea rcx, [rsp+0x20]
        CallSlot("multiply");
        Emit({0xff, 0xc6});              // inc esi
        Emit({0x3b, 0xb3});              // cmp esi, [rbx + disp32]
        Dword(f.palette_size);
        Emit({0x72});                    // jb loop
        Emit({static_cast<unsigned>(static_cast<std::uint8_t>(loop - (at + 1)))});
        Put<std::int32_t>(je, static_cast<std::int32_t>(at - (je + 4)));
        Emit({0x48, 0x83, 0xc4, 0x60});  // add rsp, 0x60
        Emit({0x5b});                    // pop rbx
        Emit({0xc3});                    // ret
        End(name);
    }

    void Import(unsigned descriptor, const std::vector<std::string>& names) {
        // One descriptor for d3dx9_43.dll: lookup table, name, slots.
        const unsigned lookup = descriptor + 0x40, slots = descriptor + 0x80, strings = descriptor + 0xc0;
        Put<unsigned>(descriptor, lookup);
        Put<unsigned>(descriptor + 12, strings);
        Put<unsigned>(descriptor + 16, slots);
        std::memcpy(bytes.data() + strings, "d3dx9_43.dll", 13);
        unsigned name = strings + 0x10;
        for (unsigned k = 0; k < names.size(); ++k) {
            Put<std::uint64_t>(lookup + 8 * k, name);
            Put<std::uint64_t>(slots + 8 * k, name);
            labels[names[k]] = slots + 8 * k;
            std::memcpy(bytes.data() + name + 2, names[k].c_str(), names[k].size() + 1);
            name += 2 + static_cast<unsigned>(names[k].size()) + 1;
        }
        Put<unsigned>(0x100 + 24 + 120, descriptor);
        Put<unsigned>(0x100 + 24 + 124, 40);
    }

    explicit Image(Faults faults) : bytes(0x20000 + faults.shift), at(kText + faults.shift), f(faults) {
        Put<std::uint16_t>(0, 0x5a4d); Put<unsigned>(0x3c, 0x100); Put<unsigned>(0x100, 0x4550);
        Put<std::uint16_t>(0x104, 0x8664); Put<std::uint16_t>(0x106, 4); Put<std::uint16_t>(0x114, 240);
        Put<std::uint16_t>(0x118, 0x20b); Put<std::uint64_t>(0x130, 0x140000000ull);
        Put<unsigned>(0x150, static_cast<unsigned>(bytes.size()));
        unsigned section = 0x208;
        const struct { const char* name; unsigned at, size, flags; } sections[] = {
            {".text", kText, 0xb000, 0x60000000}, {".rdata", kRdata, 0x4000, 0x40000000},
            {".data", kData, 0x2000, 0xc0000000}, {".pdata", kPdata, 0x2000, 0x40000000}};
        for (const auto& s : sections) {
            std::memcpy(bytes.data() + section, s.name, std::strlen(s.name));
            Put<unsigned>(section + 8, s.size); Put<unsigned>(section + 12, s.at + f.shift);
            Put<unsigned>(section + 36, s.flags); section += 40;
        }
        Import(kRdata + f.shift, {"D3DXMatrixLookAtLH", "D3DXMatrixPerspectiveFovLH", "D3DXMatrixMultiply"});
        labels["look_at"] = labels.at("D3DXMatrixLookAtLH");
        labels["perspective"] = labels.at("D3DXMatrixPerspectiveFovLH");
        labels["multiply"] = labels.at("D3DXMatrixMultiply");
        unsigned names = kData + f.shift + 0x100;
        for (const char* type : {".?AVTRUCK@combine@@", ".?AVMODEL@combine@@"}) {
            if (f.no_model_rtti && std::strcmp(type, ".?AVMODEL@combine@@") == 0) continue;
            std::memcpy(bytes.data() + names, type, std::strlen(type) + 1);
            labels[type] = names - 16;
            names += 0x40;
        }
        LookAtSite();
        PerspectiveSetter();
        PaletteBuild("palette_build", f.stride);
        if (f.second_palette_build) PaletteBuild("other_palette_build", f.stride + 0x20);
        for (unsigned k = 0; k < rips.size(); ++k)
            Put<std::int32_t>(rips[k].first, static_cast<std::int32_t>(labels.at(rips[k].second)) - static_cast<std::int32_t>(ends[k]));
        const unsigned pdata = kPdata + f.shift, unwind = kPdata + f.shift + 0x1000;
        for (unsigned n = 0; n < functions.size(); ++n) {
            Put<unsigned>(pdata + n * 12, functions[n].first);
            Put<unsigned>(pdata + n * 12 + 4, functions[n].second);
            Put<unsigned>(pdata + n * 12 + 8, unwind + n * 4);
            bytes[unwind + n * 4] = 1;
        }
        Put<unsigned>(0x100 + 24 + 112 + 3 * 8, pdata);
        Put<unsigned>(0x100 + 24 + 112 + 3 * 8 + 4, static_cast<unsigned>(functions.size()) * 12);
    }

    uht::saber::x64::ImageView View() const { return {bytes.data(), bytes.size(), 0x140000000ull}; }
};

void FindsCamera(const char* what, Faults faults) {
    std::printf("%s\n", what);
    const Image image(faults);
    Discovery r;
    if (!Check(DiscoverCamera(image.View(), r), "the camera is found")) {
        std::printf("  error: %s\n", r.error.c_str());
        return;
    }
    Check(r.lookAtReturns.size() == 1, "the one look-at call that writes a kept camera");
    Check(r.inverseView == faults.inverse, "the inverse view is where the look-at call marks it stale");
    Check(r.projection == faults.projection, "the projection is the perspective call's output");
    Check(r.verticalFov == 0 && r.aspect == 0 && r.nearClip == 0 && r.farClip == 0, "the frustum fields are left to the truck half");
}

void RejectsCamera(const char* what, Faults faults, const char* expected) {
    std::printf("%s\n", what);
    const Image image(faults);
    Discovery r;
    Check(!DiscoverCamera(image.View(), r), "the image is rejected");
    Check(r.lookAtReturns.empty() && r.projection == 0, "a rejection leaves nothing found");
    Check(r.error.find(expected) != std::string::npos, expected);
}

void FindsTruck(const char* what, Faults faults) {
    std::printf("%s\n", what);
    const Image image(faults);
    Discovery r;
    if (!Check(DiscoverTruck(image.View(), r), "the truck's layout is found")) {
        std::printf("  error: %s\n", r.truckError.c_str());
        return;
    }
    Check(r.verticalFov == faults.fov && r.aspect == faults.fov + 4 && r.nearClip == faults.fov + 8 && r.farClip == faults.fov + 0xc,
          "the FOV, aspect, near and far clips are where the setter stores them");
    const auto& t = r.truck;
    Check(t.modelBones == faults.bones && t.boneStride == faults.stride && t.boneWorld == faults.world,
          "the bones, their stride and the world matrix are where the palette build reads them");
    Check(t.meshPaletteSize == faults.palette_size && t.meshInverseBinds == faults.inverse_binds && t.meshPalette == faults.palette,
          "the mesh's palette size, inverse binds and palette are where the palette build reads them");
    Check(t.truckType == image.labels.at(".?AVTRUCK@combine@@") && t.modelType == image.labels.at(".?AVMODEL@combine@@"),
          "TRUCK's and MODEL's type descriptors");
}

void RejectsTruck(const char* what, Faults faults, const char* expected) {
    std::printf("%s\n", what);
    const Image image(faults);
    Discovery r;
    Check(!DiscoverTruck(image.View(), r), "the truck is refused");
    Check(r.truck.modelBones == 0 && r.truck.boneStride == 0 && r.verticalFov == 0 && r.farClip == 0, "a refusal leaves nothing found");
    Check(r.projection == faults.projection, "a refusal leaves the camera found");
    Check(r.truckError.find(expected) != std::string::npos, expected);
}

}  // namespace

int main() {
    std::printf("Saber combine d3dx9 discovery tests\n");
    saber_test::Run("combine d3dx9 discovery", [&] {
        saber_test::Run("FindsCamera", [&] { FindsCamera("MudRunner's camera", {}); });
        Faults f;
        f.shift = 0x200; f.inverse = 0xc0; f.projection = 0x80; f.fov = 0x148;
        saber_test::Run("FindsCamera", [&] { FindsCamera("moved code and fields", f); });
        f = {}; f.projection_on_stack = true;
        saber_test::Run("RejectsCamera", [&] { RejectsCamera("a projection built on the stack", f, "no single D3DXMatrixPerspectiveFovLH call"); });
        f = {}; f.projection = 0x80;
        saber_test::Run("RejectsCamera", [&] { RejectsCamera("a projection over the inverse view", f, "is not a matrix between"); });
        f = {}; f.projection = 0;
        saber_test::Run("RejectsCamera", [&] { RejectsCamera("a projection over the view", f, "is not a matrix between"); });

        saber_test::Run("FindsTruck", [&] { FindsTruck("MudRunner's truck", {}); });
        f = {}; f.shift = 0x200; f.bones = 0x70; f.stride = 0x100; f.world = 0x60; f.palette_size = 0x48; f.inverse_binds = 0x60;
        f.palette = 0x90;
        saber_test::Run("FindsTruck", [&] { FindsTruck("moved code and fields", f); });
        f = {}; f.second_palette_build = true;
        saber_test::Run("RejectsTruck", [&] { RejectsTruck("two palette builds that disagree", f, "no single bone palette build"); });
        f = {}; f.no_palette_size = true;
        saber_test::Run("RejectsTruck", [&] { RejectsTruck("no palette size compared", f, "no single bone palette build"); });
        f = {}; f.stride = 0x80;
        saber_test::Run("RejectsTruck", [&] { RejectsTruck("a bone record too small for its world matrix", f, "does not hold its world matrix"); });
        f = {}; f.clips_swapped = true;
        saber_test::Run("RejectsTruck", [&] { RejectsTruck("the arguments stored out of order", f, "no single projection setter stores"); });
        f = {}; f.no_model_rtti = true;
        saber_test::Run("RejectsTruck", [&] { RejectsTruck("no MODEL RTTI", f, "has no RTTI"); });
    });
    return saber_test::Summary("combine d3dx9 discovery");
}
