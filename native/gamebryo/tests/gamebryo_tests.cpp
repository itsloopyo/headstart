// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Gamebryo discovery contracts against synthetic images (the fleet mod's
// fixtures), the frame conversion checked against the matrix rotation the
// fleet mod settled in game, the weapon view, the rig split, and the profiles.

// The fixtures test discovery's tools and steps directly, as
// fallout-new-vegas-headtracking tests/runtime_discovery_tests.cpp does.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>

#include <cameraunlock/ads/deferred_rig_lean.h>

#include "../../common/tests/check.h"
#include "discovery_steps.h"
#include "gamebryo_profile.h"
#include "pose.h"
#include "view_math.h"
#include "world_query.h"
#include "../../common/tests/profile_dirs.h"

using namespace uht::gamebryo;
using namespace uht::gamebryo::discovery;
using uht::test::Near;

namespace {

// A refusal for the expected reason: the runtime_error's message is `why`.
template <class F>
void RejectWith(const std::string& why, F action) {
    std::string said;
    try {
        action();
    } catch (const std::runtime_error& e) {
        said = e.what();
    }
    CHECK(said == why);
    if (said != why) std::printf("  refused with \"%s\", expected \"%s\"\n", said.c_str(), why.c_str());
}

template <class F>
void Reject(F action) {
    bool rejected = false;
    try {
        action();
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    CHECK(rejected);
}

struct Fixture {
    uint32_t base;
    std::vector<uint8_t> data = std::vector<uint8_t>(0x5000);
    explicit Fixture(uint32_t address = 0x400000) : base(address) {
        IMAGE_DOS_HEADER dos{};
        dos.e_magic = IMAGE_DOS_SIGNATURE;
        dos.e_lfanew = 0x80;
        Put(0, dos);
        IMAGE_NT_HEADERS32 nt{};
        nt.Signature = IMAGE_NT_SIGNATURE;
        nt.FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
        nt.FileHeader.NumberOfSections = 2;
        nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER32);
        nt.FileHeader.Characteristics = IMAGE_FILE_LARGE_ADDRESS_AWARE;
        nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
        nt.OptionalHeader.SizeOfImage = static_cast<DWORD>(data.size());
        nt.OptionalHeader.ImageBase = base;
        Put(0x80, nt);
        IMAGE_SECTION_HEADER section{};
        section.VirtualAddress = 0x1000;
        section.Misc.VirtualSize = 0x1000;
        section.Characteristics = IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_EXECUTE;
        Put(0x80 + sizeof(nt), section);
        section.VirtualAddress = 0x2000;
        section.Misc.VirtualSize = 0x3000;
        section.Characteristics = IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE;
        Put(0x80 + sizeof(nt) + sizeof(section), section);
        std::fill(data.begin() + 0x1000, data.begin() + 0x2000, uint8_t{0xCC});
    }
    template <class T>
    void Put(size_t at, const T& value) {
        std::memcpy(data.data() + at, &value, sizeof(value));
    }
    void Pointer(size_t at, uint32_t rva) { Put(at, base + rva); }
    void Text(size_t at, const char* text) { std::memcpy(data.data() + at, text, std::strlen(text) + 1); }
    void Code(size_t at, std::initializer_list<uint8_t> bytes) { std::copy(bytes.begin(), bytes.end(), data.begin() + at); }
    Image Open() { return Image(data.data(), data.size(), base); }
    void CommandAt(uint32_t descriptor, uint32_t function) {
        Pointer(descriptor, 0x2100);
        Put(descriptor + 8, uint32_t{0x1100});
        Pointer(descriptor + 24, function);
        Pointer(descriptor + 28, 0x1100);
        Pointer(descriptor + 32, function);
    }
    void VtableAt(uint32_t table) {
        Text(0x2208, ".?AVFixtureMenu@@");
        Pointer(0x230C, 0x2200);
        Pointer(0x2310, 0x2340);
        Put(0x2348, uint32_t{1});
        Pointer(0x234C, 0x2380);
        Pointer(0x2380, 0x23A0);
        Pointer(0x23A0, 0x2200);
        Put(0x23AC, uint32_t{UINT32_MAX});
        Pointer(table - 4, 0x2300);
        Pointer(table, 0x1000);
        Pointer(table + 4, 0x1100);
    }
};

void TestCommandsAndFields() {
    for (uint32_t base : {0x400000u, 0x51000000u, 0x90000000u}) {
        Fixture f(base);
        f.Text(0x2100, "FixtureQuery");
        f.Code(0x1000, {0x8B, 0xC1,                 // mov eax, ecx
                        0x8B, 0x80, 0x38, 0, 0, 0,  // mov eax, [eax+38h]
                        0xC3});                     // ret
        f.Code(0x1100, {0xC3});  // ret
        f.CommandAt(0x2400, 0x1000);
        auto image = f.Open();
        CHECK(Command(image, "FixtureQuery", true) == base + 0x1000);
        CHECK(FieldGetter(image, base + 0x1000, false) == 0x38);
        f.Put(0x1004, uint32_t{0xD8});
        auto moved = f.Open();
        CHECK(FieldGetter(moved, base + 0x1000, false) == 0xD8);
        f.data[0x1001] = 0xC2;
        auto wrongOwner = f.Open();
        Reject([&] { FieldGetter(wrongOwner, base + 0x1000, false); });
        f.data[0x1001] = 0xC1;
        f.data[0x1002] = 0x8A;
        auto wrongWidth = f.Open();
        Reject([&] { FieldGetter(wrongWidth, base + 0x1000, false); });
        CHECK(FieldGetter(wrongWidth, base + 0x1000, true) == 0xD8);
        f.CommandAt(0x2480, 0x1100);
        auto duplicate = f.Open();
        Reject([&] { Command(duplicate, "FixtureQuery"); });
        f.data[0x2100] = 'X';
        auto missing = f.Open();
        Reject([&] { Command(missing, "FixtureQuery"); });
    }
}

void TestVirtualOwners() {
    Fixture f;
    f.Code(0x1000, {0xB8, 0xE9, 3, 0, 0,  // mov eax, 1001
                    0xC3});               // ret
    f.Code(0x1100, {0xC3});  // ret
    f.VtableAt(0x2500);
    auto initial = f.Open();
    CHECK(ClassVtable(initial, "FixtureMenu") == f.base + 0x2500);
    CHECK(MenuId(initial, "FixtureMenu", 1000, 1100) == 1001);
    CHECK(DerivedVtables(initial, "FixtureMenu") == std::vector<uint32_t>{f.base + 0x2500});
    f.Pointer(0x2500, 0x1100);
    f.Pointer(0x2504, 0x1000);
    auto moved = f.Open();
    CHECK(MenuId(moved, "FixtureMenu", 1000, 1100) == 1001);
    f.Pointer(0x23A0, 0x2280);
    auto wrong = f.Open();
    Reject([&] { ClassVtable(wrong, "FixtureMenu"); });
    f.VtableAt(0x2600);
    auto duplicate = f.Open();
    Reject([&] { ClassVtable(duplicate, "FixtureMenu"); });
    f.Put(0x23A8, uint32_t{4});
    auto adjusted = f.Open();
    Reject([&] { DerivedVtables(adjusted, "FixtureMenu"); });
}

void TestMalformedCodeAndImages() {
    Fixture f;
    f.Code(0x1000, {0x75, 0xFF,  // jne into its own second byte
                    0xC3});      // ret
    auto overlapping = f.Open();
    Reject([&] { overlapping.Function(f.base + 0x1000); });
    f.Code(0x1FFF, {0xE8});  // call, cut off by the section's end
    auto truncated = f.Open();
    Reject([&] { truncated.Decode(f.base + 0x1FFF); });
    Reject([&] { truncated.Decode(f.base + 0x2400); });
    f.Put(0x80 + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) + offsetof(IMAGE_OPTIONAL_HEADER32, SizeOfImage), uint32_t{0x6000});
    Reject([&] { f.Open(); });
    Fixture sections;
    const auto at = 0x80 + sizeof(IMAGE_NT_HEADERS32) + sizeof(IMAGE_SECTION_HEADER) + offsetof(IMAGE_SECTION_HEADER, VirtualAddress);
    sections.Put(at, uint32_t{0x1800});
    Reject([&] { sections.Open(); });
    Fixture good;
    Bindings result;
    result.addr.playerBase = 0x1234;
    result.playerVtables = {0x5678};
    std::string diagnostic;
    CHECK(!Discover(good.data.data(), good.data.size(), good.base, {}, result, diagnostic));
    CHECK(result.addr.playerBase == 0 && result.playerVtables.empty() && !diagnostic.empty());
    CHECK(!Discover(good.data.data(), 2, good.base, {}, result, diagnostic));
}

void TestMenuModes() {
    Fixture f;
    // Only what MenuPredicates reads, so it is not a working function.
    f.Code(0x1000, {0x89, 0x4D, 0xFC,        // mov [ebp-4], ecx
                    0x8B, 0x45, 0xFC,        // mov eax, [ebp-4]
                    0x33, 0xC9,              // xor ecx, ecx
                    0x83, 0x78, 0x2C, 0x05,  // cmp dword [eax+2Ch], 5
                    0x0F, 0x95, 0xC1,        // setne cl
                    0x8A, 0xC1,              // mov al, cl
                    0xC3});                  // ret
    auto image = f.Open();
    CHECK((MenuPredicates(image.Function(f.base + 0x1000)) == std::vector<std::pair<uint32_t, uint32_t>>{{0x2C, 5}}));
    f.data[0x1005] = 0xF8;
    auto wrong = f.Open();
    CHECK(MenuPredicates(wrong.Function(f.base + 0x1000)).empty());
    f.data[0x1005] = 0xFC;
    f.data[0x100D] = 0x94;
    auto equality = f.Open();
    CHECK(MenuPredicates(equality.Function(f.base + 0x1000)).empty());
}

// The step that draws a frame: the one that picks between the ways which come to the accumulator through a function each.
void TestFrameStep() {
    constexpr uint32_t kRender = 0x1000, kWorld = 0x1100, kOther = 0x1180, kWayA = 0x1200, kWayB = 0x1280, kStep = 0x1300, kLoop = 0x1400,
                       kAsks = 0x1480, kScope = 0x14A0, kEffects = 0x1500, kEnd = 0x1580, kShown = 0x15C0, kGame = 0x1600, kRenderer = 0x3020, kMain = 0x3000, kHud = 0x3010;
    const auto make = [](bool lone) {
        Fixture f;
        const auto calls = [&f](uint32_t at, std::initializer_list<uint32_t> targets, uint8_t pops) {
            const uint32_t from = at;
            f.Code(at, {0x55, 0x8B, 0xEC, 0x51, 0x89, 0x4D, 0xFC});  // push ebp; mov ebp, esp; push ecx; mov [ebp-4], ecx
            at += 7;
            for (const uint32_t target : targets) {
                f.Code(at, {0x8B, 0x4D, 0xFC, 0xE8});  // mov ecx, [ebp-4]; call
                f.Put(at + 4, target - (at + 8));
                at += 8;
            }
            f.Code(at, {0x8B, 0xE5, 0x5D, 0xC2, pops, 0x00});  // mov esp, ebp; pop ebp; ret
            CHECK(at + 6 < from + 0x80);
        };
        f.Code(kRender, {0x55, 0x8B, 0xEC, 0x5D, 0xC3});
        calls(kWorld, {kRender, kRender}, 0);
        // Called by one of the ways alone.
        calls(kOther, {kRender, kRender}, 0);
        calls(kWayA, {kWorld, kOther, kEffects}, 0);
        calls(kEffects, {kEnd, kShown}, 0);
        // mov esi, [kRenderer]; cmp [esi+200h], of; jne; mov [esi+200h], to; pop esi; ret. The first is for a texture's frame.
        // Named, since MSVC 14.52 refuses the list in the loop itself.
        const std::array<std::array<uint32_t, 3>, 2> ends{{{kEnd, 2, 0}, {kShown, 1, 3}}};
        for (const auto& [at, of, to] : ends) {
            f.Code(at, {0x56, 0x8B, 0x35});
            f.Pointer(at + 3, kRenderer);
            f.Code(at + 7, {0x83, 0xBE, 0, 2, 0, 0, static_cast<uint8_t>(of), 0x75, 0x0A, 0xC7, 0x86, 0, 2, 0, 0, static_cast<uint8_t>(to), 0, 0, 0, 0x5E, 0xC3});
        }
        calls(kWayB, {kAsks, lone ? kRender : kWorld}, 0);
        f.Code(kAsks, {0x55, 0x8B, 0xEC, 0xE8});
        f.Put(kAsks + 4, kScope - (kAsks + 8));
        f.Code(kAsks + 8, {0x5D, 0xC3});
        f.Code(kScope, {0x8B, 0x15});  // mov edx, [kHud]; movzx eax, byte ptr [edx+1FCh]; ret
        f.Pointer(kScope + 2, kHud);
        f.Code(kScope + 6, {0x0F, 0xB6, 0x82, 0xFC, 0x01, 0x00, 0x00, 0xC3});
        calls(kStep, {kWayA, kWayB}, 12);
        f.Code(kLoop, {0x55, 0x8B, 0xEC, 0x8B, 0x0D});  // mov ecx, [kMain]; call the step
        f.Pointer(kLoop + 5, kMain);
        f.Code(kLoop + 9, {0xE8});
        f.Put(kLoop + 10, kStep - (kLoop + 14));
        f.Code(kLoop + 14, {0x5D, 0xC3});
        return f;
    };
    Fixture f = make(false);
    Bindings found;
    found.addr.renderAccumulator = f.base + kRender;
    found.addr.gameMain = f.base + kMain;
    found.addr.hudMainMenu = f.base + kHud;
    auto image = f.Open();
    DiscoverFrame(image, found);
    CHECK(found.addr.renderFrame == f.base + kStep && found.layout.hudScope == 0x1FC);
    CHECK(found.addr.endFrame == f.base + kEnd && found.addr.renderer == f.base + kRenderer && found.layout.rendererFrame == 0x200);
    // A HUD without that flag has no scope to magnify in, and is no reason to stay flat.
    Bindings bare = found;
    bare.layout.hudScope = 0;
    bare.addr.hudMainMenu = f.base + kHud + 4;
    DiscoverFrame(image, bare);
    CHECK(bare.addr.renderFrame == f.base + kStep && bare.layout.hudScope == 0);
    // The same out of an optimising compiler: the globals go through eax, a flag is compared where it lies, and the
    // state is made 0 from a register.
    const auto discovered = [&](Fixture& of) {
        Bindings b;
        b.addr.renderAccumulator = of.base + kRender;
        b.addr.gameMain = of.base + kMain;
        b.addr.hudMainMenu = of.base + kHud;
        auto opened = of.Open();
        DiscoverFrame(opened, b);
        return b;
    };
    Fixture tight = make(false);
    // mov eax, [kRenderer]; cmp dword [eax+200h], 2; jne; xor ecx, ecx; mov [eax+200h], ecx; ret
    tight.Code(kEnd, {0xA1, 0, 0, 0, 0, 0x83, 0xB8, 0, 2, 0, 0, 2, 0x75, 0x08, 0x33, 0xC9, 0x89, 0x88, 0, 2, 0, 0, 0xC3});
    tight.Pointer(kEnd + 1, kRenderer);
    // mov eax, [kHud]; cmp byte [eax+1FCh], 0; setne al; ret
    tight.Code(kScope, {0xA1, 0, 0, 0, 0, 0x80, 0xB8, 0xFC, 1, 0, 0, 0, 0x0F, 0x95, 0xC0, 0xC3});
    tight.Pointer(kScope + 1, kHud);
    Bindings recompiled = discovered(tight);
    CHECK(recompiled.addr.endFrame == tight.base + kEnd && recompiled.addr.renderer == tight.base + kRenderer);
    CHECK(recompiled.layout.rendererFrame == 0x200 && recompiled.layout.hudScope == 0x1FC);
    // A state that is written from a register holding something else is not the end of a frame.
    Fixture kept = tight;
    kept.Code(kEnd + 14, {0x8B, 0xCA});  // mov ecx, edx
    Reject([&] { discovered(kept); });
    // With no function of its own the way that draws the scope asks for the flag itself.
    Fixture inlined = tight;
    inlined.Code(kScope, {0x33, 0xC0, 0xC3});
    inlined.Code(kWayB, {0x55, 0x8B, 0xEC, 0xA1, 0, 0, 0, 0, 0x80, 0xB8, 0xFC, 1, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0x5D, 0xC3});
    inlined.Pointer(kWayB + 4, kHud);
    inlined.Put(kWayB + 16, kWorld - (kWayB + 20));
    CHECK(discovered(inlined).layout.hudScope == 0x1FC);
    // Two flags asked for leave it unsaid which is the scope's, and the frame's step is found all the same.
    inlined.Code(kScope, {0xA1, 0, 0, 0, 0, 0x8A, 0x80, 0xF0, 1, 0, 0, 0xC3});  // mov eax, [kHud]; mov al, [eax+1F0h]; ret
    inlined.Pointer(kScope + 1, kHud);
    inlined.Code(kWayB + 15, {0xE8, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0x5D, 0xC3});
    inlined.Put(kWayB + 16, kAsks - (kWayB + 20));
    inlined.Put(kWayB + 21, kWorld - (kWayB + 25));
    recompiled = discovered(inlined);
    CHECK(recompiled.layout.hudScope == 0 && recompiled.addr.renderFrame == inlined.base + kStep);
    // Fallout 3's: each way draws the lists through a function of its own, one of them ends a texture's frame itself, and the
    // HUD is tested for null before its flag is.
    Fixture apart = tight;
    apart.Code(kWayA, {0x55, 0x8B, 0xEC, 0xE8, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0x5D, 0xC3});
    apart.Put(kWayA + 4, kEnd - (kWayA + 8));
    apart.Put(kWayA + 9, kOther - (kWayA + 13));
    // mov eax, [kHud]; test eax, eax; je; cmp byte [eax+1CCh], 0; je; mov al, 1; ret; xor al, al; ret
    apart.Code(kScope, {0xA1, 0, 0, 0, 0, 0x85, 0xC0, 0x74, 0x0C, 0x80, 0xB8, 0xCC, 1, 0, 0, 0, 0x74, 0x03, 0xB0, 1, 0xC3, 0x32, 0xC0, 0xC3});
    apart.Pointer(kScope + 1, kHud);
    recompiled = discovered(apart);
    CHECK(recompiled.addr.renderFrame == apart.base + kStep && recompiled.addr.endFrame == apart.base + kEnd);
    CHECK(recompiled.layout.hudScope == 0x1CC);
    CHECK(recompiled.addr.renderWays[0] == 0);
    // Its frame in play chooses between the ways itself, with a texture and a flag, and never comes through the step.
    Fixture chosen = apart;
    chosen.Code(kWayA + 14, {0xC2, 8, 0});
    chosen.Code(kWayB + 26, {0xC2, 8, 0});
    chosen.Code(kGame, {0x55, 0x8B, 0xEC, 0x74, 0x05, 0xE8, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0x5D, 0xC3});
    chosen.Put(kGame + 6, kWayA - (kGame + 10));
    chosen.Put(kGame + 11, kWayB - (kGame + 15));
    recompiled = discovered(chosen);
    CHECK(recompiled.addr.renderFrame == chosen.base + kStep);
    CHECK((recompiled.addr.renderWays == std::array<std::uintptr_t, 2>{chosen.base + kWayA, chosen.base + kWayB}));
    // One of them alone, or a way that takes something else, is not what is hooked.
    Fixture odder = chosen;
    chosen.Code(kWayB + 26, {0xC2, 4, 0});
    Reject([&] { discovered(chosen); });
    odder.Code(kGame + 10, {0x5D, 0xC3});
    Reject([&] { discovered(odder); });
    // A function on the way that does not decode is passed over.
    Fixture odd = apart;
    odd.Code(kEffects, {0xCC});
    odd.Code(kWayA + 13, {0xE8, 0, 0, 0, 0, 0x5D, 0xC3});
    odd.Put(kWayA + 14, kEffects - (kWayA + 18));
    recompiled = discovered(odd);
    CHECK(recompiled.addr.renderFrame == odd.base + kStep && recompiled.addr.endFrame == odd.base + kEnd && recompiled.layout.hudScope == 0x1CC);
    // What is read through a register that no longer holds the HUD is not its flag.
    apart.Code(kScope + 5, {0x8B, 0xC1, 0x90, 0x90});  // mov eax, ecx
    CHECK(discovered(apart).layout.hudScope == 0);
    // A frame in play that cannot be read is not taken for one that goes through the step.
    Fixture unread = chosen;
    unread.Code(kWayB + 26, {0xC2, 8, 0});
    unread.Code(kGame + 15, {0xCC});
    Reject([&] { discovered(unread); });
    // Two steps that would both do are no answer.
    Fixture twice = make(false);
    const auto from = twice.data.begin() + kStep;
    std::copy(from, from + 0x80, twice.data.begin() + kGame);
    twice.Put(kGame + 11, kWayA - (kGame + 15));
    twice.Put(kGame + 19, kWayB - (kGame + 23));
    twice.Code(kGame + 0x80, {0x55, 0x8B, 0xEC, 0x8B, 0x0D});
    twice.Pointer(kGame + 0x85, kMain);
    twice.Code(kGame + 0x89, {0xE8});
    twice.Put(kGame + 0x8A, kGame - (kGame + 0x8E));
    twice.Code(kGame + 0x8E, {0x5D, 0xC3});
    Reject([&] { discovered(twice); });
    // Another function's answer in the renderer's register is not the renderer.
    Fixture answered = tight;
    // mov eax, [kRenderer]; mov eax, ecx; cmp dword [eax+200h], 2; jne; mov dword [eax+200h], 0; ret
    answered.Code(kEnd, {0xA1, 0, 0, 0, 0, 0x8B, 0xC1, 0x83, 0xB8, 0, 2, 0, 0, 2, 0x75, 0x0A, 0xC7, 0x80, 0, 2, 0, 0, 0, 0, 0, 0, 0xC3});
    answered.Pointer(kEnd + 1, kRenderer);
    Reject([&] { discovered(answered); });
    // Another object's.
    found.addr.gameMain = f.base + kMain + 4;
    Reject([&] { DiscoverFrame(image, found); });
    Fixture one = make(true);
    auto lone = one.Open();
    found.addr.gameMain = one.base + kMain;
    Reject([&] { DiscoverFrame(lone, found); });
}

// The loop's three calls that decide which rooms the camera sees, as New Vegas has them (`asks`: the scene comes from a
// function) and as Fallout 3 does.
void TestSeenRooms() {
    constexpr uint32_t kPlanes = 0x1000, kFrustum = 0x1040, kOccluders = 0x1080, kRooms = 0x10C0, kForget = 0x1100, kScene = 0x1140, kLoop = 0x1180,
                       kOther = 0x1240, kWorld = 0x3000, kSceneAt = 0x3010;
    struct Shape {
        bool asks = false;
        uint8_t second = 1, pops = 8;
        bool onWorld = true;
        bool twice = false;
    };
    const auto discovered = [&](const Shape& shape) {
        Fixture f;
        const auto call = [&f](uint32_t& at, uint32_t target) {
            f.Code(at, {0xE8});
            f.Put(at + 1, target - (at + 5));
            at += 5;
        };
        const auto load = [&f](uint32_t& at, uint32_t from) {
            f.Code(at, {0x8B, 0x0D});  // mov ecx, [from]
            f.Pointer(at + 2, from);
            at += 6;
        };
        f.Code(kPlanes, {0xC2, 8, 0});
        f.Code(kOccluders - 1, {0xC3});  // the end of another function, with no padding after it
        for (const auto& [from, to] : {std::pair{kFrustum, kPlanes}, std::pair{kOccluders, kFrustum}, std::pair{kRooms, kFrustum}}) {
            uint32_t at = from;
            call(at, to);
            f.Code(at, {0xC2, 4, 0});
        }
        f.Code(kForget, {0xC2, shape.pops, 0});
        f.Code(kScene, {0xC3});
        const auto loop = [&](uint32_t at) {
            f.Code(at, {0x6A, 1, 0x6A, shape.second});
            at += 4;
            load(at, shape.onWorld ? kWorld : kSceneAt);
            call(at, kForget);
            f.Code(at++, {0x56});  // push esi
            if (shape.asks) {
                call(at, kScene);
                f.Code(at, {0x8B, 0xC8});  // mov ecx, eax
                at += 2;
            } else {
                load(at, kSceneAt);
            }
            call(at, kOccluders);
            f.Code(at++, {0x56});
            load(at, kWorld);
            call(at, kRooms);
            f.Code(at, {0xC3});
        };
        loop(kLoop);
        if (shape.twice) loop(kOther);
        Bindings b;
        b.addr.calcCullingPlanes = f.base + kPlanes;
        b.addr.tesWorld = f.base + kWorld;
        auto image = f.Open();
        DiscoverSeenRooms(image, b);
        CHECK(b.addr.forgetSeen == f.base + kForget && b.addr.seeOccluders == f.base + kOccluders && b.addr.seeRooms == f.base + kRooms);
    };
    discovered(Shape{});
    discovered(Shape{.asks = true});
    Reject([&] { discovered(Shape{.second = 0}); });
    Reject([&] { discovered(Shape{.pops = 4}); });
    Reject([&] { discovered(Shape{.onWorld = false}); });
    Reject([&] { discovered(Shape{.twice = true}); });
}

void TestConstructorTypes() {
    Fixture f;
    // Only what ReadConstructor reads, so it is not a working constructor.
    f.Code(0x1000, {0x89, 0x4D, 0xFC,                                   // mov [ebp-4], ecx
                    0x8B, 0x45, 0xFC,                                   // mov eax, [ebp-4]
                    0xC7, 0x80, 0x70, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF,  // mov dword [eax+70h], 0xFFFFFFFF
                    0xC3});                                             // ret
    auto good = f.Open();
    CHECK(StoredDefault(ReadConstructor(good, f.base + 0x1000), 4, UINT32_MAX) == 0x70);
    f.Put(0x1008, uint32_t{0xA0});
    auto moved = f.Open();
    CHECK(StoredDefault(ReadConstructor(moved, f.base + 0x1000), 4, UINT32_MAX) == 0xA0);
    Reject([&] { StoredDefault(ReadConstructor(moved, f.base + 0x1000), 1, UINT32_MAX); });
    f.Put(0x1008, uint32_t{0x1000});
    auto bounds = f.Open();
    Reject([&] { ReadConstructor(bounds, f.base + 0x1000); });
}

void TestCallSitesAndStrings() {
    Fixture f;
    // call +0x0F0 from 0x1000 and from 0x1010 (to 0x10F5), and an E8 byte
    // inside a mov's immediate that resolves outside the image.
    f.Code(0x1000, {0xE8, 0xF0, 0x00, 0x00, 0x00});  // call 0x10F5
    f.Code(0x1010, {0xE8, 0xE0, 0x00, 0x00, 0x00});  // call 0x10F5
    f.Code(0x1020, {0xB8, 0xE8, 0xFF, 0xFF, 0x7F});  // mov eax, 0x7FFFFFE8
    f.Text(0x2100, "Needle");
    f.Text(0x2200, "Needles");
    auto image = f.Open();
    const auto sites = image.CallSites(f.base + 0x10F5);
    CHECK((std::vector<uint32_t>(sites.begin(), sites.end()) == std::vector<uint32_t>{f.base + 0x1000, f.base + 0x1010}));
    CHECK(image.CallSites(f.base + 0x1200).empty());
    CHECK((image.Strings("Needle") == std::vector<uint32_t>{f.base + 0x2100}));
    CHECK((image.CodeReferences(0x000000F0) == std::vector<uint32_t>{f.base + 0x1001}));
}

// A setting's value member, from the INI reader's store of
// GetPrivateProfileIntA's answer (straight off the call, or after a reload of
// the setting's pointer), and NiObjectNET's name, from the member pushed for
// "m_kName" (push [this+N], or mov r,[this+N]; push r).
void TestSettingValueAndObjectName() {
    Fixture f;
    IMAGE_DATA_DIRECTORY imports{0x2800, sizeof(IMAGE_IMPORT_DESCRIPTOR) * 2};
    f.Put(0x80 + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) + offsetof(IMAGE_OPTIONAL_HEADER32, DataDirectory) +
              IMAGE_DIRECTORY_ENTRY_IMPORT * sizeof(IMAGE_DATA_DIRECTORY),
          imports);
    IMAGE_IMPORT_DESCRIPTOR kernel{};
    kernel.OriginalFirstThunk = 0x2900;
    kernel.Name = 0x2A00;
    kernel.FirstThunk = 0x2950;
    f.Put(0x2800, kernel);
    f.Text(0x2A00, "KERNEL32.dll");
    f.Put(0x2900, uint32_t{0x2A40});
    f.Put(0x2904, uint32_t{0x2A20});
    f.Text(0x2A22, "GetPrivateProfileIntA");
    f.Text(0x2A42, "Sleep");
    const uint32_t slot = f.base + 0x2954;
    f.Code(0x1000, {0xFF, 0x15});  // call [GetPrivateProfileIntA]
    f.Put(0x1002, slot);
    f.Code(0x1006, {0x88, 0x46, 0x0C,  // mov [esi+0Ch], al
                    0xC3});            // ret
    f.Code(0x1010, {0xFF, 0x15});  // call [GetPrivateProfileIntA]
    f.Put(0x1012, slot);
    f.Code(0x1016, {0x8B, 0x55, 0x08,  // mov edx, [ebp+8]
                    0x88, 0x42, 0x0C,  // mov [edx+0Ch], al
                    0xC3});            // ret
    auto image = f.Open();
    CHECK(ImportSlot(image, "kernel32.dll", "GetPrivateProfileIntA") == slot);
    CHECK(ImportSlot(image, "KERNEL32.dll", "GetTickCount") == 0);
    CHECK(SettingValue(image) == 0x0C);
    f.Code(0x1020, {0xFF, 0x15});  // call [GetPrivateProfileIntA]
    f.Put(0x1022, slot);
    f.Code(0x1026, {0x89, 0x47, 0x08,  // mov [edi+8], eax
                    0xC3});            // ret
    auto two = f.Open();
    RejectWith("INI reader's store of GetPrivateProfileIntA's answer into a setting's value: expected one candidate, found 2",
               [&] { SettingValue(two); });
    f.Code(0x1020, {0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC});
    f.Text(0x2A22, "GetPrivateProfileIntW");
    auto none = f.Open();
    RejectWith("the game imports no GetPrivateProfileIntA", [&] { SettingValue(none); });

    f.Text(0x2B00, "m_kName");
    f.Code(0x1100, {0xFF, 0x76, 0x14,  // push [esi+14h]
                    0x68});            // push "m_kName"
    f.Put(0x1104, f.base + 0x2B00);
    f.Code(0x1108, {0xC3});           // ret
    f.Code(0x1200, {0x8B, 0x43, 0x14,  // mov eax, [ebx+14h]
                    0x50,              // push eax
                    0x68});            // push "m_kName"
    f.Put(0x1205, f.base + 0x2B00);
    f.Code(0x1209, {0xC3});           // ret
    auto named = f.Open();
    CHECK(ObjectName(named) == 0x14);
    f.data[0x1202] = 0x0C;
    auto disagree = f.Open();
    RejectWith("NiObjectNET name pushed for its m_kName viewer string: expected one candidate, found 2", [&] { ObjectName(disagree); });
}

void CallAt(Fixture& f, size_t at, size_t target) {
    f.Code(at, {0xE8});
    f.Put(at + 1, static_cast<int32_t>(target - (at + 5)));
}

// NiFrustum's fields as its viewer string loads them (New Vegas's x87 shape),
// stored as doubles to the format's arguments, near lowest.
void TestFrustumOrtho() {
    Fixture f;
    f.Text(0x2C00, "%s = (N=%g,F=%g,L=%g,R=%g,T=%g,B=%g,O=%u)");
    f.Code(0x1300, {0x8B, 0xF1,                    // mov esi, ecx
                    0xD9, 0x46, 0x0C,              // fld [esi+0Ch]  bottom
                    0x0F, 0xB6, 0x46, 0x18,        // movzx eax, byte [esi+18h]
                    0x50,                          // push eax
                    0x83, 0xEC, 0x30,              // sub esp, 30h
                    0xDD, 0x5C, 0x24, 0x28,        // fstp qword [esp+28h]
                    0xD9, 0x46, 0x08,              // fld [esi+8]  top
                    0xDD, 0x5C, 0x24, 0x20,        // fstp qword [esp+20h]
                    0xD9, 0x46, 0x04,              // fld [esi+4]  right
                    0xDD, 0x5C, 0x24, 0x18,        // fstp qword [esp+18h]
                    0xD9, 0x06,                    // fld [esi]  left
                    0xDD, 0x5C, 0x24, 0x10,        // fstp qword [esp+10h]
                    0xD9, 0x46, 0x14,              // fld [esi+14h]  far
                    0xDD, 0x5C, 0x24, 0x08,        // fstp qword [esp+8]
                    0xD9, 0x46, 0x10,              // fld [esi+10h]  near
                    0xDD, 0x1C, 0x24,              // fstp qword [esp]
                    0x68});                        // push format
    f.Put(0x1333, f.base + 0x2C00);
    f.Code(0x1337, {0x83, 0xC4, 0x34,  // add esp, 34h
                    0xC3});            // ret
    auto image = f.Open();
    CHECK(FrustumOrtho(image) == 0x18);
    f.data[0x1313] = 0x04;  // top and right swapped
    f.data[0x131A] = 0x08;
    auto swapped = f.Open();
    RejectWith("NiFrustum's fields are not left, right, top, bottom, near and far with the orthographic byte at +0x18", [&] { FrustumOrtho(swapped); });
    f.data[0x1313] = 0x08;
    f.data[0x131A] = 0x04;
    f.data[0x1308] = 0x1C;  // the orthographic byte elsewhere
    auto moved = f.Open();
    RejectWith("NiFrustum's fields are not left, right, top, bottom, near and far with the orthographic byte at +0x18", [&] { FrustumOrtho(moved); });
}

// The plane builder's first store into its object on both paths of its test
// of the frustum's orthographic byte.
void TestSidePlanes() {
    Fixture f;
    f.Code(0x1400, {0x8B, 0xF1,              // mov esi, ecx
                    0x8B, 0x7C, 0x24, 0x04,  // mov edi, [esp+4]
                    0x80, 0x7F, 0x18, 0x00,  // cmp byte [edi+18h], 0
                    0x74, 0x05,              // je 1411h
                    0x89, 0x46, 0x30,        // mov [esi+30h], eax
                    0xEB, 0x03,              // jmp 1414h
                    0x89, 0x46, 0x30,        // mov [esi+30h], eax
                    0xC3});                  // ret
    auto image = f.Open();
    CHECK(SidePlanes(image, f.base + 0x1400, 0x18) == 0x30);
    RejectWith("plane builder's first side plane on both paths of the orthographic test: expected one candidate, found 0", [&] { SidePlanes(image, f.base + 0x1400, 0x1C); });
    f.data[0x1413] = 0x24;  // the paths disagree
    auto disagree = f.Open();
    RejectWith("plane builder's first side plane on both paths of the orthographic test: expected one candidate, found 0", [&] { SidePlanes(disagree, f.base + 0x1400, 0x18); });
    f.data[0x1413] = 0x30;
    f.Code(0x140C, {0xEB, 0x03});  // the test's fall-through only jumps to the other path
    auto jumps = f.Open();
    RejectWith("plane builder's first side plane on both paths of the orthographic test: expected one candidate, found 0", [&] { SidePlanes(jumps, f.base + 0x1400, 0x18); });
}

// The size the callers of NiCamera's constructor allocate: ecx straight from
// eax (Fallout 3) or through the frame slot eax was kept in (New Vegas).
void TestCameraSize() {
    Fixture f;
    const uint32_t vtable = f.base + 0x2D00;
    f.Code(0x1500, {0x8B, 0xC1,    // mov eax, ecx
                    0xC7, 0x00});  // mov dword [eax], vtable
    f.Put(0x1504, vtable);
    f.Code(0x1508, {0xC3});
    f.Code(0x1700, {0x33, 0xC0, 0xC3});  // the allocator: xor eax, eax; ret
    f.Code(0x1600, {0x68, 0x28, 0x01, 0x00, 0x00});  // push 128h
    CallAt(f, 0x1605, 0x1700);
    f.Code(0x160A, {0x83, 0xC4, 0x04,  // add esp, 4
                    0x85, 0xC0,        // test eax, eax
                    0x74, 0x07,        // je 1618h
                    0x8B, 0xC8});      // mov ecx, eax
    CallAt(f, 0x1613, 0x1500);
    f.Code(0x1618, {0xC3});
    f.Code(0x1800, {0x55, 0x8B, 0xEC,                 // push ebp; mov ebp, esp
                    0x68, 0x28, 0x01, 0x00, 0x00});   // push 128h
    CallAt(f, 0x1808, 0x1700);
    f.Code(0x180D, {0x83, 0xC4, 0x04,        // add esp, 4
                    0x89, 0x45, 0xFC,        // mov [ebp-4], eax
                    0x83, 0x7D, 0xFC, 0x00,  // cmp dword [ebp-4], 0
                    0x74, 0x08,              // je 1821h
                    0x8B, 0x4D, 0xFC});      // mov ecx, [ebp-4]
    CallAt(f, 0x181C, 0x1500);
    f.Code(0x1821, {0x8B, 0xE5, 0x5D, 0xC3});  // mov esp, ebp; pop ebp; ret
    auto image = f.Open();
    CHECK(CameraSize(image, vtable) == 0x128);
    f.Put(0x1804, uint32_t{0x120});
    auto two = f.Open();
    RejectWith("bytes allocated for an NiCamera: expected one candidate, found 2", [&] { CameraSize(two, vtable); });
    f.Put(0x1804, uint32_t{0x128});
    f.Code(0x1611, {0x8B, 0xCE});  // mov ecx, esi: the block is not the allocator's answer
    f.Code(0x1810, {0x89, 0x5D, 0xFC});  // mov [ebp-4], ebx
    auto unallocated = f.Open();
    RejectWith("bytes allocated for an NiCamera: expected one candidate, found 0", [&] { CameraSize(unallocated, vtable); });
}

// The NiNode method that indexes its children array and reads each child's
// parent; another array of the node's, whose elements are not children,
// does not count until it too reads the parent.
void TestNodeChildren() {
    Fixture f;
    f.Pointer(0x2E00, 0x1900);
    f.Pointer(0x2E04, 0x1A00);
    f.Code(0x1900, {0x8B, 0xF1,              // mov esi, ecx
                    0x0F, 0xB7, 0x46, 0x26,  // movzx eax, word [esi+26h]
                    0x8B, 0x56, 0x20,        // mov edx, [esi+20h]
                    0x8B, 0x0C, 0x8A,        // mov ecx, [edx+ecx*4]
                    0x39, 0x71, 0x18,        // cmp [ecx+18h], esi
                    0xC3});                  // ret
    f.Code(0x1A00, {0x8B, 0xF1,              // mov esi, ecx
                    0x0F, 0xB7, 0x46, 0x14,  // movzx eax, word [esi+14h]
                    0x8B, 0x56, 0x10,        // mov edx, [esi+10h]
                    0x8B, 0x04, 0x8A,        // mov eax, [edx+ecx*4]
                    0x8B, 0x40, 0x08,        // mov eax, [eax+8]
                    0xC3});                  // ret
    auto image = f.Open();
    CHECK((NodeChildren(image, f.base + 0x2E00, 0x18) == std::pair<uint32_t, uint32_t>{0x20, 0x26}));
    RejectWith("NiNode's children array and count: expected one candidate, found 0", [&] { NodeChildren(image, f.base + 0x2E00, 0x1C); });
    f.data[0x1A0E] = 0x18;
    auto two = f.Open();
    RejectWith("NiNode's children array and count: expected one candidate, found 2", [&] { NodeChildren(two, f.base + 0x2E00, 0x18); });
}

// The data dwords holding a value, in image order whatever order they were
// written in, and none for a value no data dword holds (nor one only code holds).
void TestReferences() {
    Fixture f;
    f.Put(0x4F00, uint32_t{0x13572468});
    f.Put(0x2010, uint32_t{0x13572468});
    f.Put(0x3A04, uint32_t{0x13572468});
    f.Code(0x1100, {0xB8, 0x24, 0x68, 0xAC, 0x5E});  // mov eax, 0x5EAC6824
    auto image = f.Open();
    const auto held = image.References(0x13572468);
    CHECK((std::vector<uint32_t>(held.begin(), held.end()) ==
           std::vector<uint32_t>{f.base + 0x2010, f.base + 0x3A04, f.base + 0x4F00}));
    CHECK(image.References(0x5EAC6824).empty());
    CHECK(image.References(0x0BADF00D).empty());
}

// The fleet mod's matrix rotation, seen right in game
// (fallout-new-vegas-headtracking src/d3d9_culling.cpp ApplyRotationToMatrix,
// world-space yaw): the reference the shared-frame path must reproduce.
void ReferenceRotate(float* m, double yawDeg, double pitchDeg, double rollDeg) {
    const float yaw = static_cast<float>(yawDeg * 3.14159265358979323846 / 180.0);
    const float pitch = static_cast<float>(pitchDeg * 3.14159265358979323846 / 180.0);
    const float roll = static_cast<float>(-rollDeg * 3.14159265358979323846 / 180.0);
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float r0[3] = {m[0], m[1], m[2]};
    const float r1[3] = {m[3], m[4], m[5]};
    for (int k = 0; k < 3; ++k) {
        m[k] = cy * r0[k] + sy * r1[k];
        m[3 + k] = -sy * r0[k] + cy * r1[k];
    }
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    for (int row = 0; row < 3; ++row) {
        const float c0 = m[row * 3], c1 = m[row * 3 + 1];
        m[row * 3] = cp * c0 + sp * c1;
        m[row * 3 + 1] = -sp * c0 + cp * c1;
    }
    const float cr = std::cos(roll), sr = std::sin(roll);
    for (int row = 0; row < 3; ++row) {
        const float c1 = m[row * 3 + 1], c2 = m[row * 3 + 2];
        m[row * 3 + 1] = cr * c1 + sr * c2;
        m[row * 3 + 2] = -sr * c1 + cr * c2;
    }
}

// A level camera facing `heading` degrees (0 north, positive east) and
// pitched `pitch` degrees up: columns forward, up, right.
void Camera(double heading, double pitch, float m[9]) {
    const double h = heading * 3.14159265358979323846 / 180, p = pitch * 3.14159265358979323846 / 180;
    const double f[3] = {std::sin(h) * std::cos(p), std::cos(h) * std::cos(p), std::sin(p)};
    const double r[3] = {std::cos(h), -std::sin(h), 0};
    const double u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    for (int k = 0; k < 3; ++k) {
        m[k * 3] = static_cast<float>(f[k]);
        m[k * 3 + 1] = static_cast<float>(u[k]);
        m[k * 3 + 2] = static_cast<float>(r[k]);
    }
}

void TestSharedFrame() {
    for (double heading : {0.0, 37.0, -120.0, 179.0}) {
        for (double pitch : {0.0, 25.0, -60.0}) {
            float m[9];
            Camera(heading, pitch, m);
            const float pos[3] = {1234.5f, -876.25f, 42.0f};
            uht::Vec3 eye;
            uht::Rot rot;
            ToShared(m, pos, eye, rot);
            // Game +X is shared yaw 0, so north is -90 and a turn east (to the
            // right) raises the yaw; up is positive pitch.
            CHECK(Near(std::remainder(rot.yaw - (heading - 90.0), 360.0), 0.0, 1e-3));
            CHECK(Near(rot.pitch, pitch, 1e-3));
            CHECK(Near(eye.x, 1234.5 * kCmPerUnit, 1e-3) && Near(eye.y, 876.25 * kCmPerUnit, 1e-3));
            float back[9], backPos[3];
            FromShared(eye, rot, back, backPos);
            for (int i = 0; i < 9; ++i) CHECK(Near(back[i], m[i], 1e-5));
            for (int i = 0; i < 3; ++i) CHECK(Near(backPos[i], pos[i], 1e-3));

            for (double yaw : {-50.0, 0.0, 30.0}) {
                for (double headPitch : {-20.0, 15.0}) {
                    for (double roll : {-12.0, 0.0, 9.0}) {
                        uht::pose::HeadPose head;
                        head.yaw = static_cast<float>(yaw);
                        head.pitch = static_cast<float>(headPitch);
                        head.roll = static_cast<float>(roll);
                        float posed[9], posedPos[3];
                        FromShared(eye, uht::pose::ApplyRotation(rot, head, true), posed, posedPos);
                        float reference[9];
                        std::memcpy(reference, m, sizeof(reference));
                        ReferenceRotate(reference, yaw, headPitch, roll);
                        for (int i = 0; i < 9; ++i) CHECK(Near(posed[i], reference[i], 1e-4));
                    }
                }
            }
        }
    }
    // The fleet mod's measured hip FOV: frustum top 0.5755 at the 75 degree setting.
    CHECK(Near(SettingFovOfFrustum(0.5755f), 75.0, 0.01));
}

// The head bone turned by the camera's turn about its own origin: a head
// facing 30 degrees off the camera turns by the head's 40 degree yaw, its
// local under the neck composes back to it, and its children follow.
void TestHeadTurn() {
    float clean[9], posed[9], head[9], neck[9];
    Camera(10, 0, clean);
    Camera(50, 0, posed);
    Camera(40, -5, head);
    Camera(25, 20, neck);
    float turned[9];
    TurnInPlace(clean, posed, head, turned);
    float expected[9];
    Camera(80, -5, expected);
    for (int i = 0; i < 9; ++i) CHECK(Near(turned[i], expected[i], 1e-5));
    float still[9];
    TurnInPlace(clean, clean, head, still);
    for (int i = 0; i < 9; ++i) CHECK(Near(still[i], head[i], 1e-6));

    float local[9];
    LocalRotationUnder(neck, turned, local);
    float parent[13], localT[13], world[13];
    std::memcpy(parent, neck, sizeof(neck));
    parent[9] = 100, parent[10] = 200, parent[11] = 300, parent[12] = 2;
    std::memcpy(localT, local, sizeof(local));
    localT[9] = 1, localT[10] = 0, localT[11] = 0, localT[12] = 1;
    ComposeWorld(parent, localT, world);
    for (int i = 0; i < 9; ++i) CHECK(Near(world[i], turned[i], 1e-5));
    // The child sits two units (one local unit at scale 2) along the neck's first column.
    for (int k = 0; k < 3; ++k) CHECK(Near(world[9 + k], parent[9 + k] + 2 * neck[k * 3], 1e-4));
    CHECK(Near(world[12], 2, 1e-6));
}

// fallout-new-vegas-headtracking tests/weapon_view_tests.cpp.
float FreeLookShare(WeaponView& view, bool trueFreeLook, unsigned long long nowMs) {
    const float identity[9]{1, 0, 0, 0, 1, 0, 0, 0, 1};
    const float lean[3]{10, 0, 0};
    view.Capture(identity, identity, lean, trueFreeLook, nowMs, 1.0f, 0.5625f);
    return view.translation[0] / 10.0f;
}

void TestWeaponView() {
    WeaponView toggle;
    CHECK(Near(FreeLookShare(toggle, false, 1000), 0.0f, 1e-4));
    CHECK(Near(FreeLookShare(toggle, true, 2000), 0.0f, 1e-4));
    const float halfway = FreeLookShare(toggle, true, 2075);
    CHECK(halfway > 0.1f && halfway < 0.9f);
    CHECK(Near(FreeLookShare(toggle, true, 2150), 1.0f, 1e-4));

    const float clean[9]{-0.6f, 0, 0.8f, 0.8f, 0, 0.6f, 0, 1, 0};
    const float offset[3]{4, -2, 3};
    const float baseline[12]{0, 0, 1, 1, 0, 0, 0, 1, 0, 10, 20, 30};
    WeaponView view;
    view.Capture(clean, clean, offset, false, 0, 1.0f, 0.5625f);
    float result[12];
    std::memcpy(result, baseline, sizeof(result));
    view.Apply(result, 0.7f, 0.39375f);
    for (int i = 0; i < 12; ++i) CHECK(Near(result[i], baseline[i], 1e-4));

    for (float yaw : {-1.9f, -0.6f, 0.0f, 0.7f, 1.9f}) {
        for (float pitch : {-0.8f, 0.0f, 0.8f}) {
            for (float roll : {-0.7f, 0.0f, 0.9f}) {
                const float cy = std::cos(yaw), sy = std::sin(yaw);
                const float cp = std::cos(pitch), sp = std::sin(pitch);
                const float cr = std::cos(roll), sr = std::sin(roll);
                const float head[9]{cy * cp,  -cy * sp * cr - sy * sr, cy * sp * sr - sy * cr,
                                    sp,       cp * cr,                 -cp * sr,
                                    sy * cp,  -sy * sp * cr + cy * sr, sy * sp * sr + cy * cr};
                float tracked[9]{};
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c)
                        for (int k = 0; k < 3; ++k) tracked[r * 3 + c] += clean[r * 3 + k] * head[k * 3 + c];
                view.Capture(clean, tracked, offset, false, 0, 1.0f, 0.5625f);
                for (float lens : {0.4f, 0.6784f, 1.0f, 1.3f}) {
                    std::memcpy(result, baseline, sizeof(result));
                    view.Apply(result, lens, lens * 0.5625f);
                    // The weapon's aim projects where the world's does.
                    CHECK(Near(result[4] * head[0], head[1] * lens * result[3], 1e-4) &&
                          Near(result[5] * head[0], head[2] * lens * result[3], 1e-4));
                    for (int a = 0; a < 3; ++a)
                        for (int b = 0; b < 3; ++b) {
                            float dot = 0;
                            for (int k = 0; k < 3; ++k) dot += result[k * 3 + a] * result[k * 3 + b];
                            CHECK(Near(dot, a == b ? 1.0f : 0.0f, 1e-4));
                        }
                    // The lean stays off the weapon camera.
                    CHECK(Near(result[9], 10, 1e-4) && Near(result[10], 20, 1e-4) && Near(result[11], 30, 1e-4));
                }
            }
        }
    }
}

// An eye put aside from the camera sees the weapon move as far across its narrower lens as the world does across its own, and
// one of a headset's sees it as the world, from where the eye is.
void TestWeaponForEyes() {
    const float clean[9]{-0.6f, 0, 0.8f, 0.8f, 0, 0.6f, 0, 1, 0};
    const float baseline[12]{0, 0, 1, 1, 0, 0, 0, 1, 0, 10, 20, 30};
    const float lean[3]{};
    WeaponView view;
    view.Capture(clean, clean, lean, false, 0, 1.0f, 0.5625f);
    view.aside = 4;
    float result[12];
    std::memcpy(result, baseline, sizeof(result));
    view.Apply(result, 0.7f, 0.39375f);
    for (int i = 0; i < 9; ++i) CHECK(Near(result[i], baseline[i], 1e-4));
    for (int k = 0; k < 3; ++k) CHECK(Near(result[9 + k], baseline[9 + k] + baseline[k * 3 + 2] * 4 * 0.7f, 1e-4));
    view.Capture(clean, clean, lean, false, 0, 1.0f, 0.5625f);
    CHECK(view.aside == 0);

    // The weapon's camera where the world's clean one is: it has to come out at the eye.
    const float cleanEye[3]{100, -50, 25}, at[3]{103, -47, 30};
    const float c = std::cos(0.5f), s = std::sin(0.5f);
    const float turn[9]{c, 0, -s, 0, 1, 0, s, 0, c};
    float eye[9]{};
    for (int r = 0; r < 3; ++r)
        for (int col = 0; col < 3; ++col)
            for (int k = 0; k < 3; ++k) eye[r * 3 + col] += clean[r * 3 + k] * turn[k * 3 + col];
    view.Inside(clean, cleanEye, eye, at);
    std::memcpy(result, clean, sizeof(clean));
    std::memcpy(result + 9, cleanEye, sizeof(cleanEye));
    view.Apply(result, 1.2f, 1.1f);
    for (int i = 0; i < 9; ++i) CHECK(Near(result[i], eye[i], 1e-4));
    for (int k = 0; k < 3; ++k) CHECK(Near(result[9 + k], at[k], 1e-3));
}

void TestRigLean() {
    using V = cameraunlock::math::Vec3;
    const V forward{0, 1, 0};
    const V lean{7, 3, 2};  // across the aim (x, z) and along it (y)
    cameraunlock::ads::DeferredRigLean rig;
    // At the hip the camera carries it all and the rig nothing.
    V camera = rig.Split(lean, forward, false, false, true, 0);
    CHECK(Near(camera.x, 7) && Near(camera.y, 3) && Near(camera.z, 2));
    CHECK(Near(rig.TakeRig(true).x, 0));
    // With the sights up for long enough, the lean across the aim is the
    // rig's from the next skeleton update, and the camera makes up the rest.
    rig.Split(lean, forward, true, false, true, 1000);
    rig.TakeRig(true);
    rig.Split(lean, forward, true, false, true, 5000);
    const V onRig = rig.TakeRig(true);
    CHECK(Near(onRig.x, 7, 1e-4) && Near(onRig.y, 0, 1e-4) && Near(onRig.z, 2, 1e-4));
    camera = rig.Split(lean, forward, true, false, true, 5016);
    CHECK(Near(camera.x + onRig.x, 7, 1e-4) && Near(camera.y + onRig.y, 3, 1e-4) && Near(camera.z + onRig.z, 2, 1e-4));
    // Third person: nothing on the rig, whatever the sights.
    CHECK(Near(rig.TakeRig(false).x, 0));
    // A frame ends with nothing applied, and a stop forgets the next share.
    rig.Split(lean, forward, true, false, true, 6000);
    rig.Stop();
    CHECK(Near(rig.TakeRig(true).x, 0));

    // In either free look mode the rig takes nothing with the sights up: the
    // camera carries the whole lean and the eye moves round the weapon.
    cameraunlock::ads::DeferredRigLean free;
    free.Split(lean, forward, true, true, true, 1000);
    free.TakeRig(true);
    free.Split(lean, forward, true, true, true, 5000);
    const V freeRig = free.TakeRig(true);
    CHECK(Near(freeRig.x, 0, 1e-4) && Near(freeRig.y, 0, 1e-4) && Near(freeRig.z, 0, 1e-4));
    camera = free.Split(lean, forward, true, true, true, 5016);
    CHECK(Near(camera.x, 7, 1e-4) && Near(camera.y, 3, 1e-4) && Near(camera.z, 2, 1e-4));
}

std::string ReadText(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void TestProfiles() {
    for (const auto& entry : ShippedProfiles(UHT_PROFILES_DIR)) {
        const auto p = profile::Parse(ReadText(entry.path()), entry.path().string());
        CHECK(!p.name.empty() && !p.exes.empty());
    }
    const auto nv = profile::Parse(ReadText(std::filesystem::path(UHT_PROFILES_DIR) / "FalloutNV.toml"), "FalloutNV.toml");
    const Request request = profile::DiscoveryRequest(nv);
    CHECK(request.fovSetting == "fDefaultWorldFOV:Display");
    for (const char* menu : {"LoadingMenu", "InventoryMenu", "StatsMenu", "MapMenu", "DialogMenu", "VATSMenu", "StartMenu",
                             "CharGenMenu", "BarterMenu", "RepairServicesMenu", "ContainerMenu", "CaravanMenu", "RaceSexMenu", "MessageMenu"})
        CHECK(std::find(request.menus.begin(), request.menus.end(), menu) != request.menus.end());
    CHECK(request.menus.size() == 14);
    CHECK(nv.collision && nv.zoom.enabled);
    CHECK(nv.ads && nv.ads->aiming.size() == 1 && nv.ads->aiming[0].kind == profile::Path::Kind::Aiming);
    CHECK(nv.hotkeys.toggle == "End, Shift+Alt+Y" && nv.hotkeys.aimMode == "Insert, Shift+Alt+U");
    CHECK(nv.head && nv.head->bone == "Bip01 Head");

    const std::string base = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"gamebryo\"\n";
    const auto throws = [](const std::string& text) { return uht::test::Throws([&] { profile::Parse(text, "test"); }); };
    CHECK(!throws(base));
    CHECK(throws(base + "[[gate]]\nkind = \"class\"\npath = \"menu_mode\"\nforbid = [\"A\"]\n"));
    CHECK(throws(base + "[[gate]]\nkind = \"while_true\"\npath = \"setting.fFoo\"\n"));
    CHECK(throws(base + "[[gate]]\nkind = \"while_true\"\npath = \"menu.\"\n"));
    CHECK(throws(base + "[[gate]]\nkind = \"while_true\"\npath = \"pawn.Health\"\n"));
    CHECK(throws(base + "[[follow]]\ncomponent = \"aiming\"\n"));
    CHECK(throws(base + "[zoom]\nbase = \"menu_mode\"\n"));
    CHECK(throws(base + "[collision]\nradius_cm = 10\n"));
    CHECK(throws(base + "[head]\n"));
    CHECK(throws(base + "[head]\nbone = \"Bip01 Head\"\nneck = \"Bip01 Neck1\"\n"));
    CHECK(!profile::Parse(base, "t").head);
    CHECK(throws("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"creation\"\n"));
    const auto ads = profile::Parse(base + "[ads]\naiming = \"aiming\"\n[collision]\nenabled = false\n", "t");
    CHECK(ads.ads && ads.ads->aiming.size() == 1 && ads.ads->aiming[0].kind == profile::Path::Kind::Aiming && !ads.collision);
    const auto menus = profile::Parse(
        base + "[[gate]]\nkind = \"while_false\"\npath = \"in_world\"\nunless_any = [\"menu.A\", \"menu.B\"]\n"
               "[[gate]]\nkind = \"while_true\"\npath = \"menu.A\"\n",
        "t");
    CHECK((profile::DiscoveryRequest(menus).menus == std::vector<std::string>{"A", "B"}));
    CHECK(profile::DiscoveryRequest(menus).fovSetting.empty());

    CHECK(nv.stereo.off.empty() && nv.vr.staysIn.size() == 1 && nv.vr.staysIn[0].name == "DialogMenu");
    const auto three = profile::Parse(ReadText(std::filesystem::path(UHT_PROFILES_DIR) / "Fallout3.toml"), "Fallout3.toml");
    CHECK(three.stereo.off.empty() && three.vr.staysIn.size() == 1 && three.vr.staysIn[0].name == "DialogMenu");
    const auto deep = profile::Parse(base + "[stereo]\nscreen_m = 2.5\noff = \"flat\"\n[vr]\nstays_in = [\"menu.A\"]\n", "t");
    CHECK(deep.stereo.screenM == 2.5 && deep.stereo.off == "flat");
    CHECK((profile::DiscoveryRequest(deep).menus == std::vector<std::string>{"A"}));
    CHECK(throws(base + "[stereo]\nscreen_m = 0\n"));
    CHECK(throws(base + "[stereo]\noff = \" \"\n"));
    CHECK(throws(base + "[vr]\nstays_in = [\"menu_mode\"]\n"));
}

}  // namespace

// The shapes a recompiled build gives the receiver tracking: the receiver
// copied to esi and used after an early exit's epilogue, a receiver loaded
// several instructions before its call, and the SSE float tile setter's ABI.
void TestRecompiledShapes() {
    Fixture f;
    f.Code(0x1000, {0x55,              // push ebp
                    0x8B, 0xEC,        // mov ebp, esp
                    0x56,              // push esi
                    0x8B, 0xF1,        // mov esi, ecx
                    0x85, 0xC9,        // test ecx, ecx
                    0x74, 0x04,        // je +4
                    0x5E,              // pop esi
                    0xC2, 0x04, 0x00,  // ret 4
                    0x8B, 0x4E, 0x18,  // mov ecx, [esi+0x18]
                    0x5E,              // pop esi
                    0xC2, 0x04, 0x00});  // ret 4
    f.Code(0x1100, {0x8B, 0x0D, 0x00, 0x21, 0x40, 0x00,  // mov ecx, [0x402100]
                    0x50,                                // push eax
                    0xF3, 0x0F, 0x10, 0x45, 0x08,        // movss xmm0, [ebp+8]
                    0xE8, 0xEF, 0x00, 0x00, 0x00,        // call 0x1200
                    0xC3});                              // ret
    f.Code(0x1200, {0xC3});  // ret
    f.Code(0x1300, {0x55,                          // push ebp
                    0x8B, 0xEC,                    // mov ebp, esp
                    0xFF, 0x75, 0x08,              // push [ebp+8]
                    0xF3, 0x0F, 0x10, 0x45, 0x0C,  // movss xmm0, [ebp+12]
                    0x80, 0x7D, 0x10, 0x00,        // cmp byte [ebp+16], 0
                    0x5D,                          // pop ebp
                    0xC2, 0x0C, 0x00});            // ret 12
    auto image = f.Open();
    const auto& early = image.Function(f.base + 0x1000);
    const ThisTrack self = TrackThis(early);
    const size_t load = IndexOf(early, f.base + 0x100E);
    CHECK(self.Based(load, early[load]));
    CHECK(!self.Reg(0, 6) && self.Reg(0, 1));

    const auto& call = image.Function(f.base + 0x1100);
    const size_t site = IndexOf(call, f.base + 0x110C);
    const Instruction* receiver = EcxSource(call, site);
    CHECK(receiver && receiver->Absolute() == f.base + 0x2100);
    CHECK(ReturnsPopping(image, f.base + 0x1200, 0) && !ReturnsPopping(image, f.base + 0x1200, 4));
    CHECK(FloatTileSetter(image, f.base + 0x1300));

    // mov ecx, eax after the load: the receiver is that.
    f.Code(0x1107, {0x8B, 0xC8,          // mov ecx, eax
                    0x90, 0x90, 0x90});  // nop x3
    auto moved = f.Open();
    const auto& reloaded = moved.Function(f.base + 0x1100);
    const Instruction* from = EcxSource(reloaded, IndexOf(reloaded, f.base + 0x110C));
    CHECK(from && from->Op() == 0x8B && from->decoded.modrm_mod == 3);
    f.Code(0x1311, {0x08});  // ret 8: not the setter's ABI
    auto wrong = f.Open();
    CHECK(!FloatTileSetter(wrong, f.base + 0x1300));

    // What each instruction writes, as the receiver tracking sees it.
    const std::vector<std::pair<std::vector<uint8_t>, uint8_t>> writes{
        {{0x23, 0xC8}, 0x02},                    // and ecx,eax
        {{0x83, 0xF9, 0x05}, 0x00},              // cmp ecx,5
        {{0x05, 0x10, 0x00, 0x00, 0x00}, 0x01},  // add eax,0x10
        {{0x8A, 0xEC}, 0x02},                    // mov ch,ah
        {{0x0F, 0x95, 0xC7}, 0x08},              // setne bh
        {{0xF7, 0xE1}, 0x05},                    // mul ecx
        {{0xF7, 0xC1, 0x01, 0x00, 0x00, 0x00}, 0x00},  // test ecx,1
        {{0x87, 0xCA}, 0x06},                    // xchg edx,ecx
        {{0xF3, 0xA5}, 0xC2},                    // rep movsd
        {{0x0F, 0x10, 0x41, 0x08}, 0x00},        // movups xmm0,[ecx+8]
        {{0xD9, 0x41, 0x08}, 0x00},              // fld dword [ecx+8]
        {{0x0F, 0xB6, 0xC1}, 0x01},              // movzx eax,cl
        {{0xF7, 0xD9}, 0x02},                    // neg ecx
        {{0x1B, 0xC9}, 0x02},                    // sbb ecx,ecx
        {{0xFF, 0x50, 0x08}, 0x07},              // call [eax+8]
        {{0xFF, 0xD2}, 0x07},                    // call edx
    };
    for (const auto& [bytes, mask] : writes) {
        Fixture one;
        std::copy(bytes.begin(), bytes.end(), one.data.begin() + 0x1000);
        one.data[0x1000 + bytes.size()] = 0xC3;
        auto decoded = one.Open();
        CHECK(WrittenRegisters(decoded.Function(one.base + 0x1000).front()) == mask);
    }

    // The receiver is the and, not the load.
    f.Code(0x1400, {0x8B, 0x0D, 0x00, 0x21, 0x40, 0x00,  // mov ecx, [G]
                    0x23, 0xC8,                          // and ecx, eax
                    0xE8, 0xF3, 0xFD, 0xFF, 0xFF,        // call 0x1200
                    0xC3});                              // ret
    // The load is on another path than the call.
    f.Code(0x1500, {0x8B, 0x0D, 0x00, 0x21, 0x40, 0x00,  // mov ecx, [G]
                    0xEB, 0x00,                          // jmp +0
                    0xE8, 0xF3, 0xFC, 0xFF, 0xFF,        // call 0x1200
                    0xC3});                              // ret
    auto paths = f.Open();
    const auto& anded = paths.Function(f.base + 0x1400);
    const Instruction* masked = EcxSource(anded, IndexOf(anded, f.base + 0x1408));
    CHECK(masked && masked->Op() == 0x23);
    const auto& jumped = paths.Function(f.base + 0x1500);
    CHECK(EcxSource(jumped, IndexOf(jumped, f.base + 0x1508)) == nullptr);
    // A call through a pointer between the load and the call leaves ecx whatever its callee did.
    f.Code(0x1600, {0x8B, 0x0D, 0x00, 0x21, 0x40, 0x00,  // mov ecx, [G]
                    0xFF, 0x50, 0x08,                    // call [eax+8]
                    0xE8, 0xF2, 0xFB, 0xFF, 0xFF,        // call 0x1200
                    0xC3});                              // ret
    auto indirect = f.Open();
    const auto& through = indirect.Function(f.base + 0x1600);
    CHECK(EcxSource(through, IndexOf(through, f.base + 0x1609)) == nullptr);
}

// The aim pick is the one function that reads both auto-aim settings, from
// their values (Fallout 3) or through their getter (New Vegas); one that reads
// only one of them is not it, and two that read both are refused.
void AimPickSettings(Fixture& f) {
    f.Text(0x2100, "fAutoAimMaxDistance");
    f.Text(0x2140, "fAutoAimScreenPercentage");
    f.Pointer(0x2400, 0x2600);
    f.Pointer(0x2408, 0x2100);
    f.Pointer(0x2410, 0x2600);
    f.Pointer(0x2418, 0x2140);
}

void TestAimPick() {
    Fixture g;
    AimPickSettings(g);
    g.Code(0x1100, {0xB9});  // mov ecx, distance setting
    g.Put(0x1101, g.base + 0x2400);
    g.Code(0x1105, {0xB9});  // mov ecx, screen setting
    g.Put(0x1106, g.base + 0x2410);
    g.Code(0x110A, {0xC3});  // ret
    g.Code(0x1200, {0xB9});  // mov ecx, screen setting
    g.Put(0x1201, g.base + 0x2410);
    g.Code(0x1205, {0xC3});  // ret
    auto getter = g.Open();
    Bindings throughGetter;
    throughGetter.addr.sceneGraphBase = g.base + 0x2700;
    throughGetter.layout.sceneCamera = 0xAC;
    throughGetter.layout.settingValue = 4;
    DiscoverAimPick(getter, throughGetter);
    CHECK(throughGetter.addr.aimPick == g.base + 0x1100);
    CHECK(throughGetter.addr.aimPickSceneLoads.empty());

    Fixture f;
    AimPickSettings(f);
    const uint32_t distance = f.base + 0x2404, screen = f.base + 0x2414;
    // Both settings read by value, the shape DiscoverAimPick takes.
    auto movss = [&](size_t at, uint32_t value) {
        f.Code(at, {0xF3, 0x0F, 0x10, 0x05});  // movss xmm0, [value]
        f.Put(at + 4, value);
    };
    movss(0x1100, distance);
    movss(0x1108, screen);
    f.Code(0x1110, {0xA1});  // mov eax, [scene]
    f.Put(0x1111, f.base + 0x2700);
    f.Code(0x1115, {0x8B, 0x80, 0xAC, 0x00, 0x00, 0x00,  // mov eax, [eax+0xAC]
                    0xC3});                              // ret
    movss(0x1200, distance);
    f.Code(0x1208, {0xC3});  // ret
    movss(0x1300, screen);
    f.Code(0x1308, {0xC3});  // ret
    auto one = f.Open();
    Bindings found;
    found.addr.sceneGraphBase = f.base + 0x2700;
    found.layout.sceneCamera = 0xAC;
    found.layout.settingValue = 4;
    DiscoverAimPick(one, found);
    CHECK(found.addr.aimPick == f.base + 0x1100);
    CHECK((found.addr.aimPickSceneLoads == std::vector<std::uintptr_t>{f.base + 0x1111}));
    movss(0x1208, screen);
    f.Code(0x1210, {0xC3});  // ret
    auto two = f.Open();
    Bindings refused;
    refused.addr.sceneGraphBase = f.base + 0x2700;
    refused.layout.sceneCamera = 0xAC;
    refused.layout.settingValue = 4;
    Reject([&] { DiscoverAimPick(two, refused); });
}

// The pick's loads of the SceneGraph global that only take its camera, the
// shape SceneCameraLoads accepts; a loaded scene graph put to any other use, a
// branch into the stretch between the load and the camera, a jump table, or a
// load not on the code that runs on from the entry, is refused.
void TestSceneCameraLoads() {
    Fixture f;
    const uint32_t scene = f.base + 0x2700;
    f.Code(0x1100, {0xA1});  // mov eax, [scene]
    f.Put(0x1101, scene);
    f.Code(0x1105, {0x33, 0xFF,                          // xor edi, edi
                    0x8B, 0x80, 0xAC, 0x00, 0x00, 0x00,  // mov eax, [eax+0xAC]
                    0x8B, 0x0D});                        // mov ecx, [scene]
    f.Put(0x110F, scene);
    f.Code(0x1113, {0x8B, 0x89, 0xAC, 0x00, 0x00, 0x00,  // mov ecx, [ecx+0xAC]
                    0xC3});                              // ret
    auto image = f.Open();
    CHECK((SceneCameraLoads(image, f.base + 0x1100, scene, 0xAC) == std::vector<uint32_t>{f.base + 0x1101, f.base + 0x110F}));
    CHECK(SceneCameraLoads(image, f.base + 0x1100, f.base + 0x2800, 0xAC).empty());

    f.Code(0x1105, {0x8B, 0x10});  // mov edx,[eax]: another field
    auto other = f.Open();
    Reject([&] { SceneCameraLoads(other, f.base + 0x1100, scene, 0xAC); });
    f.Code(0x1105, {0x8A, 0xE0});  // mov ah,al: eax's byte register
    auto bytes = f.Open();
    Reject([&] { SceneCameraLoads(bytes, f.base + 0x1100, scene, 0xAC); });

    Fixture x;
    x.Code(0x1100, {0xA1});  // mov eax, [scene]
    x.Put(0x1101, scene);
    x.Code(0x1105, {0xF3, 0x0F, 0x10, 0x05});  // movss xmm0, [scene+0x10]
    x.Put(0x1109, scene + 0x10);
    x.Code(0x110D, {0x8B, 0x80, 0xAC, 0x00, 0x00, 0x00,  // mov eax, [eax+0xAC]
                    0xC3});                              // ret
    auto sse = x.Open();
    CHECK((SceneCameraLoads(sse, x.base + 0x1100, scene, 0xAC) == std::vector<uint32_t>{x.base + 0x1101}));
    x.Code(0x1105, {0xF3, 0x0F, 0x10, 0x40, 0x10,  // movss xmm0, [eax+0x10]
                    0x90, 0x90, 0x90});            // nop x3
    auto sseBase = x.Open();
    Reject([&] { SceneCameraLoads(sseBase, x.base + 0x1100, scene, 0xAC); });

    Fixture p;
    p.Code(0x1100, {0xFF, 0x35});  // push dword [scene]
    p.Put(0x1102, scene);
    p.Code(0x1106, {0xC3});  // ret
    auto pushed = p.Open();
    Reject([&] { SceneCameraLoads(pushed, p.base + 0x1100, scene, 0xAC); });

    Fixture c;
    c.Code(0x1100, {0x8B, 0x0C, 0x25});  // mov ecx, [scene] through a SIB byte
    c.Put(0x1103, scene);
    c.Code(0x1107, {0x8B, 0x89, 0xAC, 0x00, 0x00, 0x00,  // mov ecx, [ecx+0xAC]
                    0xC3});                              // ret
    auto sib = c.Open();
    CHECK((SceneCameraLoads(sib, c.base + 0x1100, scene, 0xAC) == std::vector<uint32_t>{c.base + 0x1103}));
    // shl eax, cl reads ecx.
    c.Code(0x1107, {0xD3, 0xE0,                          // shl eax, cl
                    0x8B, 0x89, 0xAC, 0x00, 0x00, 0x00,  // mov ecx, [ecx+0xAC]
                    0xC3});                              // ret
    auto shifted = c.Open();
    Reject([&] { SceneCameraLoads(shifted, c.base + 0x1100, scene, 0xAC); });
    c.Code(0x1107, {0x8B, 0x89, 0xAC, 0x00, 0x00, 0x00,  // mov ecx, [ecx+0xAC]
                    0xFF, 0xE0});                        // jmp eax
    auto table = c.Open();
    Reject([&] { SceneCameraLoads(table, c.base + 0x1100, scene, 0xAC); });

    Fixture j;
    j.Code(0x1100, {0x75, 0x06,    // jne to the xor
                    0x8B, 0x0D});  // mov ecx, [scene]
    j.Put(0x1104, scene);
    j.Code(0x1108, {0x33, 0xFF,                          // xor edi, edi
                    0x8B, 0x89, 0xAC, 0x00, 0x00, 0x00,  // mov ecx, [ecx+0xAC]
                    0xC3});                              // ret
    auto branched = j.Open();
    Reject([&] { SceneCameraLoads(branched, j.base + 0x1100, scene, 0xAC); });
    j.Code(0x1100, {0x75, 0x08});  // jne to the camera read itself
    auto onRead = j.Open();
    Reject([&] { SceneCameraLoads(onRead, j.base + 0x1100, scene, 0xAC); });

    Fixture g;
    g.Code(0x1100, {0xEB, 0x10});  // jmp over a gap
    g.Code(0x1112, {0x8B, 0x0D});  // mov ecx, [scene]
    g.Put(0x1114, scene);
    g.Code(0x1118, {0x8B, 0x89, 0xAC, 0x00, 0x00, 0x00,  // mov ecx, [ecx+0xAC]
                    0xC3});                              // ret
    auto gap = g.Open();
    Reject([&] { SceneCameraLoads(gap, g.base + 0x1100, scene, 0xAC); });
    // The same jump over alignment nops, as a compiler pads before a loop head.
    for (size_t at = 0x1102; at < 0x1112; at += 4) g.Code(at, {0x0F, 0x1F, 0x40, 0x00});  // nop dword [eax+0]
    auto aligned = g.Open();
    CHECK((SceneCameraLoads(aligned, g.base + 0x1100, scene, 0xAC) == std::vector<uint32_t>{g.base + 0x1114}));
}

// An axis-aligned ray is turned just off the axis, keeping each component's
// sign; an ordinary one is left as it was. Both come out unit length.
void TestCastDirection() {
    using cameraunlock::math::Vec3;
    const Vec3 north = CastDirection(Vec3(3.34103e-14f, 1.0f, 3.89561e-06f));
    CHECK(std::fabs(north.x - 1e-3f) < 1e-6f);
    CHECK(std::fabs(north.z - 1e-3f) < 1e-6f);
    CHECK(north.y > 0.999f);
    const Vec3 south = CastDirection(Vec3(-0.0f, -1.0f, -1e-9f));
    CHECK(south.x < 0.0f && south.z < 0.0f && south.y < -0.999f);
    const Vec3 any = CastDirection(Vec3(0.6f, 0.0f, 0.8f));
    CHECK(std::fabs(any.x - 0.6f) < 1e-5f && std::fabs(any.z - 0.8f) < 1e-5f && std::fabs(any.y - 1e-3f) < 1e-5f);
    for (const Vec3& v : {north, south, any})
        CHECK(std::fabs(std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z) - 1.0f) < 1e-5f);
}

// Side planes built the way NiFrustumPlanes builds them (normal through the
// eye and an edge's corner rays, constant the normal dotted with the eye) fit
// the view they came from, and not a 20 times wider frustum or the view turned.
void BuildSidePlanes(const float m[9], const float eye[3], const float lens[4], float sides[16]) {
    using V = cameraunlock::math::Vec3;
    const V forward = Axis(m, 0), up = Axis(m, 1), right = Axis(m, 2);
    const auto corner = [&](float x, float y) { return forward + right * x + up * y; };
    const V pairs[4][2] = {{corner(lens[0], lens[3]), corner(lens[0], lens[2])}, {corner(lens[1], lens[2]), corner(lens[1], lens[3])},
                           {corner(lens[1], lens[2]), corner(lens[0], lens[2])}, {corner(lens[0], lens[3]), corner(lens[1], lens[3])}};
    const V e{eye[0], eye[1], eye[2]};
    for (int p = 0; p < 4; ++p) {
        const V n = V::Cross(pairs[p][0], pairs[p][1]).Normalized();
        sides[4 * p] = n.x, sides[4 * p + 1] = n.y, sides[4 * p + 2] = n.z, sides[4 * p + 3] = V::Dot(n, e);
    }
}

void TestSidePlanesFit() {
    float clean[9], posed[9];
    Camera(10, 0, clean);
    Camera(35, -12, posed);
    const float eye[3] = {1200.0f, -3400.0f, 512.0f};
    const float lens[4] = {-0.7f, 0.7f, 0.39f, -0.39f};
    float sides[16];
    BuildSidePlanes(posed, eye, lens, sides);
    const PlaneFit same = SidePlanesFit(sides, posed, eye, lens);
    CHECK(same.degrees < 0.01 && same.units < 0.05);
    const PlaneFit turned = SidePlanesFit(sides, clean, eye, lens);
    CHECK(turned.degrees > 10.0);
    const float wide[4] = {lens[0] * 20, lens[1] * 20, lens[2] * 20, lens[3] * 20};
    float widened[16];
    BuildSidePlanes(posed, eye, wide, widened);
    CHECK(SidePlanesFit(widened, posed, eye, lens).degrees > 30.0);
    const float moved[3] = {eye[0] + 7.0f, eye[1], eye[2]};
    CHECK(SidePlanesFit(sides, posed, moved, lens).units > 1.0);
    float zero[16];
    std::memcpy(zero, sides, sizeof(zero));
    zero[0] = zero[1] = zero[2] = 0.0f;
    CHECK(!std::isfinite(SidePlanesFit(zero, posed, eye, lens).units));
}

// The reticle's screen point: a point ahead lands at the centre, one off to
// the right and up lands right and above (down is positive), the lens edge is
// still on screen, and a point behind the eye, past the lens or not finite is not.
void TestAimOnScreen() {
    float nx = 9, ny = 9;
    const float ahead[3] = {10, 0, 0};
    CHECK(AimOnScreen(ahead, 0.5f, 0.4f, nx, ny) && nx == 0.0f && ny == 0.0f);
    const float offset[3] = {2, 0.4f, 0.5f};
    CHECK(AimOnScreen(offset, 0.5f, 0.4f, nx, ny));
    CHECK(Near(nx, 0.5, 1e-6) && Near(ny, -0.5, 1e-6));
    const float edge[3] = {2, 0, 1};
    CHECK(AimOnScreen(edge, 0.5f, 0.4f, nx, ny) && nx == 1.0f);
    const float past[3] = {2, 0, 1.01f};
    CHECK(!AimOnScreen(past, 0.5f, 0.4f, nx, ny));
    const float behind[3] = {-2, 0, 0};
    CHECK(!AimOnScreen(behind, 0.5f, 0.4f, nx, ny));
    const float level[3] = {0, 0, 0};
    CHECK(!AimOnScreen(level, 0.5f, 0.4f, nx, ny));
    const float lost[3] = {NAN, 0, 0};
    CHECK(!AimOnScreen(lost, 0.5f, 0.4f, nx, ny));
}

// The overlay's 0xAABBGGRR as Direct3D 9's 0xAARRGGBB.
void TestD3dColorOfOverlay() {
    CHECK(D3dColorOfOverlay(0x80112233u) == 0x80332211u);
    CHECK(D3dColorOfOverlay(0xFF0000FFu) == 0xFFFF0000u);
    CHECK(D3dColorOfOverlay(0x00FF0000u) == 0x000000FFu);
}

int main() {
    uht::test::Run("TestCastDirection", [] { TestCastDirection(); });
    uht::test::Run("TestAimOnScreen", [] { TestAimOnScreen(); });
    uht::test::Run("TestD3dColorOfOverlay", [] { TestD3dColorOfOverlay(); });
    uht::test::Run("TestCommandsAndFields", [] { TestCommandsAndFields(); });
    uht::test::Run("TestVirtualOwners", [] { TestVirtualOwners(); });
    uht::test::Run("TestMalformedCodeAndImages", [] { TestMalformedCodeAndImages(); });
    uht::test::Run("TestMenuModes", [] { TestMenuModes(); });
    uht::test::Run("TestConstructorTypes", [] { TestConstructorTypes(); });
    uht::test::Run("TestCallSitesAndStrings", [] { TestCallSitesAndStrings(); });
    uht::test::Run("TestReferences", [] { TestReferences(); });
    uht::test::Run("TestSettingValueAndObjectName", [] { TestSettingValueAndObjectName(); });
    uht::test::Run("TestFrustumOrtho", [] { TestFrustumOrtho(); });
    uht::test::Run("TestSidePlanes", [] { TestSidePlanes(); });
    uht::test::Run("TestCameraSize", [] { TestCameraSize(); });
    uht::test::Run("TestNodeChildren", [] { TestNodeChildren(); });
    uht::test::Run("TestAimPick", [] { TestAimPick(); });
    uht::test::Run("TestSceneCameraLoads", [] { TestSceneCameraLoads(); });
    uht::test::Run("TestRecompiledShapes", [] { TestRecompiledShapes(); });
    uht::test::Run("TestSharedFrame", [] { TestSharedFrame(); });
    uht::test::Run("TestHeadTurn", [] { TestHeadTurn(); });
    uht::test::Run("TestSidePlanesFit", [] { TestSidePlanesFit(); });
    uht::test::Run("TestWeaponView", [] { TestWeaponView(); });
    uht::test::Run("TestWeaponForEyes", [] { TestWeaponForEyes(); });
    uht::test::Run("TestFrameStep", [] { TestFrameStep(); });
    uht::test::Run("TestSeenRooms", [] { TestSeenRooms(); });
    uht::test::Run("TestRigLean", [] { TestRigLean(); });
    uht::test::Run("TestProfiles", [] { TestProfiles(); });
    return uht::test::Tally();
}
