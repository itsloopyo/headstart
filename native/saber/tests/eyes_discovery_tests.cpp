// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Finding what draws the world, and what its anti-aliasing keeps, on a small x64 image built here.

#include "combine/eyes_discovery.h"

#include "test_support.h"

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace uht::saber;
using saber_test::Check;

namespace {

constexpr unsigned kSize = 0x6000, kStrings = 0x3000, kBlock = 0x4100, kOtherBlock = 0x4800, kSettings = 0x4900, kFunctions = 0x5000, kUnwind = 0x3f00;
constexpr unsigned kQuality = 0x4910, kTable = 0x4a00, kNames = 0x3100, kType = 0x4c00, kLocator = 0x3400, kVtable = 0x3440;
constexpr std::uint64_t kBase = 0x140000000;

struct Faults {
    bool noAdapt = false;      // the scene does not name the second shader
    bool secondScene = false;  // two functions draw with both
    bool noSwap = false;       // the two pictures never trade places
    bool otherBlock = false;   // what is called with the block does not count frames in it
    bool twoRemakes = false;   // two functions have everything made anew and leave the window
    bool twoWindows = false;   // the window's smallest size is set in two places
    bool otherPost = false;    // how much is done to the picture is asked of something else
    bool noWindow = false;     // nothing falls back on the window's smallest size
    bool noVignette = false;   // the picture is put together without one
    bool otherNames = false;   // the quality settings have no motion blur
    bool twoAskers = false;    // more than the HUD asks for its camera
    unsigned shift = 0;        // members of the renderer that much further on
};

struct Fixture {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(kSize);
    std::vector<std::pair<unsigned, unsigned>> functions;
    unsigned at = 0x1000, blur = kStrings, adapt = kStrings + 0x40, scene = 0, remake = 0, apply = 0, hudCamera = 0;

    template <class T>
    void Put(unsigned where, T v) { std::memcpy(bytes.data() + where, &v, sizeof v); }
    void Emit(std::initializer_list<int> code) {
        for (const int b : code) bytes[at++] = static_cast<std::uint8_t>(b);
    }
    void Dword(unsigned v) { Put(at, v), at += 4; }
    void To(unsigned target, unsigned after = 0) { Dword(target - (at + 4 + after)); }
    void Lea(int modrm, unsigned target) { Emit({0x48, 0x8d, modrm}), To(target); }  // lea r64, [rip + target]
    void Call(unsigned target) { Emit({0xe8}), To(target); }
    unsigned Begin() { return at = (at + 15) & ~15u; }
    void End(unsigned begin) { Emit({0xc3}), functions.emplace_back(begin, at); }

    // What moves the block on by a frame, or something else that is given it.
    unsigned Step(bool counts) {
        const unsigned begin = Begin();
        for (const unsigned field : {0x20cu, 0x210u, 0x214u, 0x21cu}) Emit({0x8b, 0x81}), Dword(counts ? field : 0x40);  // mov eax, [rcx + field]
        End(begin);
        return begin;
    }

    void Setting(int row, const char* name, unsigned getter) {
        const unsigned text = kNames + row * 0x40, in = kTable + row * 32;
        std::strcpy(reinterpret_cast<char*>(bytes.data() + text), name);
        Put<std::uint64_t>(in, kBase + text), Put<std::uint64_t>(in + 8, kBase + getter), Put<std::uint64_t>(in + 16, kBase + getter);
    }
    // A leaf, which has no unwind entry.
    unsigned Getter(unsigned member, bool wide) {
        const unsigned begin = Begin();
        if (wide) Emit({0x8b, 0x81});
        else Emit({0x0f, 0xb6, 0x81});
        Dword(member), Emit({0xc3});
        return begin;
    }

    // What puts the picture together out of what the settings have it.
    unsigned Compose(const Faults& f) {
        Setting(0, f.otherNames ? "VideoQuality.Other" : "VideoQuality.MotionBlurQuality", Getter(0x94, true));
        Setting(1, "VideoQuality.UseDOF", Getter(0xe4, false));
        Setting(2, "VideoQuality.UseFilmGrain", Getter(0xfa, false));
        const unsigned post = Getter(0x120, true);
        const unsigned begin = Begin();
        Emit({0x4c, 0x8b, 0x15}), To(kQuality);                    // mov r10, [quality]
        Emit({0x41, 0x80, 0xba}), Dword(0xfa), Emit({0x00});       // cmp byte [r10 + 0xfa], 0
        Emit({0xf3, 0x0f, 0x10, 0x87}), Dword(0xb8c + f.shift);    // movss xmm0, [rdi + vignette]
        Emit({0x0f, 0x57, 0xc9, 0x0f, 0x2e, 0xc1, 0x74, 0x03});    // xorps xmm1, xmm1; ucomiss xmm0, xmm1; je
        Emit({0x83, 0xc8, f.noVignette ? 4 : 1});                  // or eax, 1
        Emit({0x48, 0x8b, 0x0d}), To(f.otherPost ? kSettings : kQuality), Call(post);  // mov rcx, [quality]
        Emit({0x83, 0xf8, 0x02});                                  // cmp eax, 2
        End(begin);
        return begin;
    }

    void Hud(const Faults& f) {
        hudCamera = Begin();
        End(hudCamera);
        const unsigned renew = Begin();
        Call(hudCamera);
        End(renew);
        if (f.twoAskers) {
            const unsigned other = Begin();
            Call(hudCamera);
            End(other);
        }
        std::strcpy(reinterpret_cast<char*>(bytes.data() + kType + 16), ".?AVui3D_CAMERA_MR@@");
        Put<unsigned>(kLocator, 1), Put(kLocator + 12, kType), Put(kLocator + 20, kLocator);
        Put<std::uint64_t>(kVtable - 8, kBase + kLocator), Put<std::uint64_t>(kVtable, kBase + hudCamera), Put<std::uint64_t>(kVtable + 8, kBase + renew);
    }

    unsigned Scene(const Faults& f, unsigned step, unsigned draw, unsigned compose) {
        const unsigned made = 0x9e8 + f.shift, kept = 0x9f0 + f.shift, depth = 0xa00 + f.shift;
        const unsigned begin = Begin();
        Lea(0x05, blur);
        if (!f.noAdapt) Lea(0x05, adapt);
        Lea(0x0d, kBlock), Call(step);
        Emit({0xc6, 0x05}), To(kBlock, 1), Emit({1});  // mov byte [block], 1
        Emit({0x48, 0x8b, 0x87}), Dword(depth);        // mov rax, [rdi + depth]
        Emit({0x48, 0x8b, 0x40, 0x18});                // mov rax, [rax + 0x18]
        Emit({0x48, 0x89, 0x44, 0x24, 0x40});          // mov [rsp + 0x40], rax
        Emit({0x48, 0x8b, 0x87}), Dword(made);         // mov rax, [rdi + made]
        Emit({0x4c, 0x8b, 0x40, 0x18});                // mov r8, [rax + 0x18]
        Emit({0x48, 0x8b, 0x87}), Dword(kept);         // mov rax, [rdi + kept]
        Emit({0x4c, 0x8b, 0x48, 0x18});                // mov r9, [rax + 0x18]
        Lea(0x0d, kBlock), Call(draw);
        Emit({0x48, 0x89, 0x87}), Dword(made);  // mov [rdi + made], rax
        if (!f.noSwap) Emit({0x48, 0x89, 0x8f}), Dword(kept);  // mov [rdi + kept], rcx
        Emit({0x48, 0x8b, 0x05}), To(kQuality);     // mov rax, [quality]
        Emit({0x39, 0xb0}), Dword(0x94);             // cmp [rax + 0x94], esi
        Call(compose);
        // Another switch and another block, as the scene has many.
        Emit({0xc6, 0x05}), To(kOtherBlock, 1), Emit({1});
        Lea(0x0d, kOtherBlock), Call(draw);
        End(begin);
        return begin;
    }

    // What has the pictures made anew, after putting the window to the settings' size where there is a `window`.
    unsigned Remake(unsigned window) {
        const unsigned begin = Begin();
        if (window) Call(window);
        Emit({0x33, 0xc9, 0xff, 0x15}), To(kOtherBlock + 0x10);                                      // xor ecx, ecx; call [let go]
        Emit({0x45, 0x33, 0xc0, 0x33, 0xd2, 0x48, 0x8b, 0x0d}), To(kOtherBlock + 0x18);              // xor r8d, r8d; xor edx, edx; mov rcx, [renderer]
        Emit({0xff, 0x15}), To(kOtherBlock + 0x20);                                                  // call [make]
        End(begin);
        return begin;
    }

    void Settings(const Faults& f) {
        const unsigned window = Begin();
        Emit({0x48, 0x8b, 0x0d}), To(kSettings);                   // mov rcx, [settings]
        Emit({0x83, 0x79, 0x3c, 0x00});                            // cmp dword [rcx + 0x3c], 0
        Emit({0x48, 0x8b, 0x05}), To(kSettings);                   // mov rax, [settings]
        Emit({0xc7, 0x40, 0x18}), Dword(f.noWindow ? 1024 : 1280);  // mov dword [rax + 0x18], 1280
        Emit({0xc7, 0x40, 0x1c}), Dword(720);                      // mov dword [rax + 0x1c], 720
        if (f.twoWindows) Emit({0xc7, 0x40, 0x28}), Dword(1280), Emit({0xc7, 0x40, 0x2c}), Dword(720);
        End(window);
        const unsigned resize = Remake(window);
        remake = Remake(0);
        if (f.twoRemakes) Remake(0);
        apply = Begin();
        Call(resize), Call(remake);
        End(apply);
    }

    explicit Fixture(const Faults& f) {
        Put<std::uint16_t>(0, 0x5a4d), Put<unsigned>(0x3c, 0x80), Put<unsigned>(0x80, 0x4550), Put<std::uint16_t>(0x84, 0x8664);
        Put<std::uint16_t>(0x86, 4), Put<std::uint16_t>(0x94, 240), Put<std::uint16_t>(0x98, 0x20b), Put<unsigned>(0x98 + 56, kSize);
        const struct {
            const char* name;
            unsigned begin, size, flags;
        } sections[] = {{".text", 0x1000, 0x2000, 0x60000020}, {".rdata", 0x3000, 0x1000, 0x40000040}, {".data", 0x4000, 0x1000, 0xc0000040},
                        {".pdata", kFunctions, 0x1000, 0x40000040}};
        unsigned header = 0x98 + 240;
        for (const auto& s : sections) {
            std::memcpy(bytes.data() + header, s.name, std::strlen(s.name));
            Put(header + 8, s.size), Put(header + 12, s.begin), Put(header + 36, s.flags), header += 40;
        }
        std::strcpy(reinterpret_cast<char*>(bytes.data() + blur), "PrintGUIBlur");
        std::strcpy(reinterpret_cast<char*>(bytes.data() + adapt), "LuminanceDownsample4XAndAdapt");
        bytes[kUnwind] = 1;
        const unsigned step = Step(!f.otherBlock), draw = Step(false);
        // The list of all shaders, which names each twice.
        const unsigned list = Begin();
        for (int i = 0; i < 2; ++i) Lea(0x05, blur), Lea(0x05, adapt);
        End(list);
        const unsigned compose = Compose(f);
        scene = Scene(f, step, draw, compose);
        if (f.secondScene) Scene(f, step, draw, compose);
        Hud(f);
        Settings(f);
        unsigned record = kFunctions;
        for (const auto& [begin, end] : functions) Put(record, begin), Put(record + 4, end), Put(record + 8, kUnwind), record += 12;
        Put<unsigned>(0x98 + 136, kFunctions), Put<unsigned>(0x98 + 140, record - kFunctions);
    }
    x64::ImageView View() const { return {bytes.data(), bytes.size(), kBase}; }
};

void Finds(unsigned shift) {
    const Fixture f({.shift = shift});
    combine::EyesCode code;
    std::string reason;
    if (!Check(combine::FindEyesCode(f.View(), code, reason), "the scene is found")) return void(std::printf("  %s\n", reason.c_str()));
    Check(code.scene == f.scene, "it is the one that draws with both shaders, and not the list of all");
    Check(code.history == kBlock, "what anti-aliasing goes on from is found");
    Check(code.kept == 0x9f0 + shift && code.keptDepth == 0xa00 + shift, "so are the picture and the depth that it keeps");
    Check(code.noHistory.empty(), "and nothing is said to be missing");
}

void Rejects(const Faults& faults, const char* why, const char* what) {
    const Fixture f(faults);
    combine::EyesCode code;
    std::string reason;
    Check(!combine::FindEyesCode(f.View(), code, reason) && reason == why, what);
}

// 3D goes on without the two pictures, so the scene is still found.
void NoHistory(const Faults& faults, const char* what) {
    const Fixture f(faults);
    combine::EyesCode code;
    std::string reason;
    Check(combine::FindEyesCode(f.View(), code, reason) && code.scene == f.scene && !code.history && !code.noHistory.empty(), what);
}

void FindsSize() {
    const Fixture f({});
    combine::SizeCode code;
    std::string reason;
    if (!Check(combine::FindSizeCode(f.View(), code, reason), "what makes the pictures anew is found")) return void(std::printf("  %s\n", reason.c_str()));
    Check(code.remake == f.remake && code.apply == f.apply, "it is the one that leaves the window, and what calls it is found");
    Check(code.settings == kSettings && code.mode == 0x3c && code.width == 0x18, "so are the settings it goes by");
}

void NoSize(const Faults& faults, const char* what) {
    const Fixture f(faults);
    combine::SizeCode code;
    std::string reason;
    Check(!combine::FindSizeCode(f.View(), code, reason) && !reason.empty(), what);
}

bool Effects(const Fixture& f, combine::EffectsCode& code) {
    combine::EyesCode eyes;
    std::string reason;
    if (!combine::FindEyesCode(f.View(), eyes, reason)) return false;
    const bool found = combine::FindEffectsCode(f.View(), eyes, code, reason);
    Check(found == reason.empty(), "what is not found is told why");
    return found;
}

void FindsEffects(unsigned shift) {
    const Fixture f({.shift = shift});
    combine::EffectsCode code;
    if (!Check(Effects(f, code), "the effects of a lens are found")) return;
    Check(code.quality == kQuality && code.motionBlur == 0x94, "motion blur is found by its name in the game's settings");
    Check(code.depthOfField == 0xe4 && code.filmGrain == 0xfa && code.post == 0x120, "so are depth of field, film grain and flares");
    Check(code.vignette == 0xb8c + shift, "and how strong the vignette is");
}

void NoEffects(const Faults& faults, const char* what) {
    const Fixture f(faults);
    combine::EffectsCode code;
    Check(!Effects(f, code), what);
}

void HudCamera() {
    std::string reason;
    const Fixture f({});
    Check(combine::FindHudCamera(f.View(), reason) == f.hudCamera && f.hudCamera, "what gives the HUD its camera is found");
    const Fixture two({.twoAskers = true});
    Check(!combine::FindHudCamera(two.View(), reason) && !reason.empty(), "one that others ask too is left alone");
}

}  // namespace

int main() {
    saber_test::Run("found", [] { Finds(0); });
    saber_test::Run("found with other members", [] { Finds(0x48); });
    saber_test::Run("refused", [] {
        Rejects({.noAdapt = true}, "0 functions look like the one that draws the world", "a build with no such function is refused");
        Rejects({.secondScene = true}, "2 functions look like the one that draws the world", "so is one with two");
    });
    saber_test::Run("without anti-aliasing", [] {
        NoHistory({.noSwap = true}, "pictures that never trade places are not anti-aliasing's");
        NoHistory({.otherBlock = true}, "nor is a block that counts no frames");
    });
    saber_test::Run("another size", [] {
        FindsSize();
        NoSize({.twoRemakes = true}, "two that could be it are refused");
        NoSize({.noWindow = true}, "so is a build where nothing sizes the window");
        NoSize({.twoWindows = true}, "and one that sizes two things");
    });
    saber_test::Run("effects", [] {
        FindsEffects(0);
        FindsEffects(0x48);
        NoEffects({.noVignette = true}, "a picture without a vignette is not the one");
        NoEffects({.otherNames = true}, "nor are settings with no motion blur");
        NoEffects({.otherPost = true}, "nor what something else than the settings answers");
    });
    saber_test::Run("the HUD's camera", HudCamera);
    return saber_test::Summary("eyes_discovery");
}
