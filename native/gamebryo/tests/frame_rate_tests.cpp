// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The frame-rate unlock's discovery against a synthetic image whose timer
// update is written by hand in the shape frame_rate::Find matches, the step
// and physics step it counts, the detour on a timer of the layout the scan
// expects, the check for another frame-rate mod, and the [frame_rate] profile
// section.

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>

#include "../../common/tests/check.h"
#include "frame_rate.h"
#include "frame_rate_scan.h"
#include "gamebryo_profile.h"

using namespace uht::gamebryo;
using uht::test::Near;

namespace {

constexpr std::uint32_t kBase = 0x400000;

// The timer's update in the shape frame_rate::Find matches. Only the
// instructions the scan reads are here, with nops between them, so it is not a
// working update. The cap and floor are this test's own; the three absolute
// operands are left 0 for the fixture to fill.
const std::vector<std::uint8_t> kUpdate = {
    0x51,                                      // push ecx
    0x56,                                      // push esi
    0x8B, 0xF1,                                // mov esi, ecx
    0x57,                                      // push edi
    0x8B, 0x7C, 0x24, 0x10,                    // mov edi, [esp+0x10]: the tick
    0x2B, 0x7E, 0x14,                          // sub edi, [esi+0x14]
    0x80, 0x3E, 0x00,                          // cmp byte [esi], 0
    0x90,                                      // nop
    0xF3, 0x0F, 0x10, 0x46, 0x04,              // movss xmm0, [esi+4]: the clamp
    0x90,                                      // nop
    0x90,                                      // nop
    0x90,                                      // nop
    0xC6, 0x46, 0x19, 0x01,                    // mov byte [esi+0x19], 1
    0x90,                                      // nop
    0x81, 0xF9, 0xC8, 0x00, 0x00, 0x00,        // cmp ecx, 200: the cap
    0x90,                                      // nop
    0x90,                                      // nop
    0x83, 0xF9, 0x05,                          // cmp ecx, 5: the floor
    0x90,                                      // nop
    0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,        // call [Sleep]
    0x90,                                      // nop
    0xF3, 0x0F, 0x59, 0x05, 0x00, 0x00, 0x00, 0x00,  // mulss xmm0, [0.001]
    0x90,                                      // nop
    0xF3, 0x0F, 0x59, 0x05, 0x00, 0x00, 0x00, 0x00,  // mulss xmm0, [multiplier]
    0x89, 0x7E, 0x10,                          // mov [esi+0x10], edi
    0xF3, 0x0F, 0x11, 0x46, 0x0C,              // movss [esi+0xC], xmm0
    0x90,                                      // nop
    0x90,                                      // nop
    0x90,                                      // nop
    0xC2, 0x04, 0x00};                         // ret 4
constexpr std::size_t kUpdateSleepSlot = 0x2B, kUpdateThousandth = 0x34, kUpdateMultiplier = 0x3D;

// .text 0x1000-0x3000, .rdata 0x3000-0x4000, .data 0x4000-0x6000.
struct Fixture {
    std::vector<std::uint8_t> data = std::vector<std::uint8_t>(0x6000);

    static constexpr std::uint32_t kSleepSlot = 0x4004, kClampSetting = 0x4100, kStepSetting = 0x4120, kTimer = 0x4400,
                                   kMultiplier = 0x4500, kThousandth = 0x3300, kUpdateAt = 0x1200, kOtherMethod = 0x1300;

    Fixture() {
        IMAGE_DOS_HEADER dos{};
        dos.e_magic = IMAGE_DOS_SIGNATURE;
        dos.e_lfanew = 0x80;
        Put(0, dos);
        IMAGE_NT_HEADERS32 nt{};
        nt.Signature = IMAGE_NT_SIGNATURE;
        nt.FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
        nt.FileHeader.NumberOfSections = 3;
        nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER32);
        nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
        nt.OptionalHeader.SizeOfImage = static_cast<DWORD>(data.size());
        nt.OptionalHeader.ImageBase = kBase;
        nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT] = {0x3000, 2 * sizeof(IMAGE_IMPORT_DESCRIPTOR)};
        Put(0x80, nt);
        const std::uint32_t sections = 0x80 + sizeof(nt);
        Section(sections, 0x1000, 0x2000, IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_EXECUTE);
        Section(sections + sizeof(IMAGE_SECTION_HEADER), 0x3000, 0x1000, IMAGE_SCN_MEM_READ);
        Section(sections + 2 * sizeof(IMAGE_SECTION_HEADER), 0x4000, 0x2000, IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE);
        std::fill(data.begin() + 0x1000, data.begin() + 0x3000, std::uint8_t{0xCC});

        IMAGE_IMPORT_DESCRIPTOR kernel{};
        kernel.OriginalFirstThunk = 0x3040;
        kernel.Name = 0x3060;
        kernel.FirstThunk = 0x4000;
        Put(0x3000, kernel);
        Put(0x3040, std::uint32_t{0x3070});
        Put(0x3044, std::uint32_t{0x3080});
        Text(0x3060, "KERNEL32.dll");
        Text(0x3072, "GetTickCount");
        Text(0x3082, "Sleep");

        Text(0x3100, "iFPSClamp:General");
        Text(0x3120, "fMaxTime:HAVOK");
        Pointer(kClampSetting, 0x3200);
        Pointer(kClampSetting + 8, 0x3100);
        Pointer(kStepSetting, 0x3200);
        Put(kStepSetting + 4, 0.016f);
        Pointer(kStepSetting + 8, 0x3120);
        Put(kMultiplier, 1.0f);
        Put(kThousandth, 0.001f);

        // The clamp setting's reader.
        Code(0x1000, {0xA1});                      // mov eax, [clamp]
        Pointer(0x1001, kClampSetting + 4);
        Code(0x1005, {0x90});                      // nop
        Code(0x1006, {0x90});                      // nop
        Code(0x1007, {0xF3, 0x0F, 0x11, 0x0D});    // movss [timer+4], xmm1
        Pointer(0x100B, kTimer + 4);
        Code(0x100F, {0x90});                      // nop
        Code(0x1010, {0x90});                      // nop
        Code(0x1011, {0xC7, 0x05});                // mov dword [timer+4], 0
        Pointer(0x1013, kTimer + 4);
        Put(0x1017, std::uint32_t{0});
        Code(0x101B, {0xC3});                      // ret
        // The main loop: mov ecx, timer; call update, and another method called on the timer.
        Call(0x1100, kUpdateAt);
        Call(0x1180, kOtherMethod);
        Code(kOtherMethod, {0x80, 0x01, 0x01});    // add byte [ecx], 1
        Code(kOtherMethod + 3, {0xC3});            // ret
        std::copy(kUpdate.begin(), kUpdate.end(), data.begin() + kUpdateAt);
        Pointer(kUpdateAt + kUpdateSleepSlot, kSleepSlot);
        Pointer(kUpdateAt + kUpdateThousandth, kThousandth);
        Pointer(kUpdateAt + kUpdateMultiplier, kMultiplier);
        // The Havok scheduler: movss xmm4, [fMaxTime]
        Code(0x1400, {0xF3, 0x0F, 0x10, 0x25});    // movss xmm4, [fMaxTime]
        Pointer(0x1404, kStepSetting + 4);
        Code(0x1408, {0xC3});                      // ret
    }
    template <class T>
    void Put(std::size_t at, const T& value) {
        std::memcpy(data.data() + at, &value, sizeof(value));
    }
    void Pointer(std::size_t at, std::uint32_t rva) { Put(at, kBase + rva); }
    void Text(std::size_t at, const char* text) { std::memcpy(data.data() + at, text, std::strlen(text) + 1); }
    void Code(std::size_t at, std::initializer_list<std::uint8_t> bytes) { std::copy(bytes.begin(), bytes.end(), data.begin() + at); }
    void Section(std::size_t at, std::uint32_t rva, std::uint32_t size, std::uint32_t flags) {
        IMAGE_SECTION_HEADER s{};
        s.VirtualAddress = rva;
        s.Misc.VirtualSize = size;
        s.Characteristics = flags;
        Put(at, s);
    }
    void Call(std::size_t at, std::uint32_t target) {
        Code(at, {0xB9});      // mov ecx, timer
        Pointer(at + 1, kTimer);
        Code(at + 5, {0xE8});  // call target
        Put(at + 6, static_cast<std::uint32_t>(target - (at + 10)));
        Code(at + 10, {0xC3});  // ret
    }
    bool Find(frame_rate::Timer& t, std::string& why) const {
        return frame_rate::Find(data.data(), data.size(), kBase, "iFPSClamp:General", "fMaxTime:HAVOK", 4, t, why);
    }
};

void TestFindsTheTimer() {
    std::printf("-- frame rate: the timer, its update and the physics step\n");
    const Fixture f;
    frame_rate::Timer t;
    std::string why;
    CHECK(f.Find(t, why));
    CHECK(t.timer == kBase + Fixture::kTimer);
    CHECK(t.update == kBase + Fixture::kUpdateAt);
    CHECK(t.multiplier == kBase + Fixture::kMultiplier);
    CHECK(t.physicsStep == kBase + Fixture::kStepSetting + 4);
    CHECK(t.floorMs == 5 && t.capMs == 200);
}

void TestRefusesWhatIsNotTheShape() {
    std::printf("-- frame rate: a patched, changed or ambiguous timer is not taken\n");
    frame_rate::Timer t;
    std::string why;

    Fixture hooked;
    hooked.Code(Fixture::kUpdateAt, {0xE9, 0x00, 0x10, 0x00, 0x00});  // jmp +0x1000
    CHECK(!hooked.Find(t, why) && why.find("another mod has already patched the frame timer") != std::string::npos);
    CHECK(t.update == 0);

    Fixture noSleep;
    noSleep.Code(Fixture::kUpdateAt + kUpdateSleepSlot - 2, {0x90, 0x90, 0x90, 0x90, 0x90, 0x90});  // nop x6
    CHECK(!noSleep.Find(t, why));

    Fixture anotherLayout;
    anotherLayout.Code(Fixture::kUpdateAt + 11, {0x18});  // sub edi, [esi+0x18]
    CHECK(!anotherLayout.Find(t, why));

    Fixture twoClampSettings;
    twoClampSettings.Text(0x3140, "iFPSClamp:General");
    twoClampSettings.Pointer(0x4140, 0x3200);
    twoClampSettings.Pointer(0x4148, 0x3140);
    CHECK(!twoClampSettings.Find(t, why) && why.find("iFPSClamp:General") != std::string::npos);

    Fixture noClampWrite;
    noClampWrite.Code(0x1011, {0x90, 0x90});  // nop x2: the zero store's opcode, leaving an orphan disp32
    CHECK(!noClampWrite.Find(t, why));

    Fixture unreadStep;
    unreadStep.Code(0x1400, {0xC3,                                       // ret
                             0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC});  // int3 padding
    CHECK(!unreadStep.Find(t, why) && why.find("fMaxTime:HAVOK") != std::string::npos);

    Fixture noSleepImport;
    noSleepImport.Text(0x3082, "Slept");
    CHECK(!noSleepImport.Find(t, why) && why.find("Sleep") != std::string::npos);

    Fixture noNameTable;
    noNameTable.Put(0x3000, std::uint32_t{0});
    CHECK(!noNameTable.Find(t, why) && why.find("no name table") != std::string::npos);

    Fixture twoUpdates;
    std::copy(kUpdate.begin(), kUpdate.end(), twoUpdates.data.begin() + Fixture::kOtherMethod);
    twoUpdates.Pointer(Fixture::kOtherMethod + kUpdateSleepSlot, Fixture::kSleepSlot);
    twoUpdates.Pointer(Fixture::kOtherMethod + kUpdateThousandth, Fixture::kThousandth);
    twoUpdates.Pointer(Fixture::kOtherMethod + kUpdateMultiplier, Fixture::kMultiplier);
    CHECK(!twoUpdates.Find(t, why) && why.find("2 methods of its update's shape") != std::string::npos);
}

// New Vegas's update in the shape frame_rate::Find matches, with nops for the
// instructions the scan does not read, so it is not a working update either.
const std::vector<std::uint8_t> kNewVegasUpdate = {
    0x55, 0x8B, 0xEC,                          // push ebp; mov ebp, esp
    0x83, 0xEC, 0x20,                          // sub esp, 0x20
    0x89, 0x4D, 0xE8,                          // mov [ebp-0x18], ecx: the timer
    0x8B, 0x45, 0xE8,                          // mov eax, [ebp-0x18]
    0x8B, 0x4D, 0x08,                          // mov ecx, [ebp+8]: the tick
    0x2B, 0x48, 0x18,                          // sub ecx, [eax+0x18]
    0x89, 0x4D, 0xF8,                          // mov [ebp-8], ecx
    0x8B, 0x55, 0xE8,                          // mov edx, [ebp-0x18]
    0x0F, 0xB6, 0x02,                          // movzx eax, byte [edx]
    0x90, 0x90,                                // nop x2
    0xD9, 0x42, 0x04,                          // fld dword [edx+4]: the clamp
    0xDC, 0x1D, 0x00, 0x00, 0x00, 0x00,        // fcomp qword [0.0]
    0x90,                                      // nop
    0x2B, 0x48, 0x14, 0x89, 0x4D, 0xF0,        // sub ecx, [eax+0x14]; mov [ebp-0x10], ecx
    0xC6, 0x42, 0x1D, 0x01,                    // mov byte [edx+0x1D], 1
    0xC6, 0x40, 0x1D, 0x00,                    // mov byte [eax+0x1D], 0
    0x81, 0x7D, 0xF0, 0xC8, 0x00, 0x00, 0x00,  // cmp dword [ebp-0x10], 200: the cap
    0x76, 0x07,                                // jbe
    0x83, 0x7D, 0xF0, 0x05,                    // cmp dword [ebp-0x10], 5: the floor
    0x73, 0x08,                                // jae
    0x52, 0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,  // push edx; call [Sleep]
    0x89, 0x42, 0x14,                          // mov [edx+0x14], eax
    0xD9, 0x42, 0x0C, 0xD9, 0x59, 0x10,        // fld dword [edx+0xC]; fstp dword [ecx+0x10]
    0xD9, 0x40, 0x0C,                          // fld dword [eax+0xC]
    0xD8, 0x0D, 0x00, 0x00, 0x00, 0x00,        // fmul dword [multiplier]
    0x8B, 0x4D, 0xE8,                          // mov ecx, [ebp-0x18]
    0xD9, 0x59, 0x0C,                          // fstp dword [ecx+0xC]
    0x8B, 0xE5, 0x5D,                          // mov esp, ebp; pop ebp
    0xC2, 0x04, 0x00};                         // ret 4
constexpr std::size_t kNewVegasSleepSlot = 0x47, kNewVegasMultiplier = 0x59, kNewVegasKeptStep = 0x4E;

// The same settings and timer, handed about the way New Vegas does it.
struct NewVegasFixture : Fixture {
    static constexpr std::uint32_t kSetClamp = 0x1500, kValueOf = 0x1540, kThunk = 0x1580, kTickOf = 0x15C0;

    NewVegasFixture() {
        std::fill(data.begin() + 0x1000, data.begin() + 0x3000, std::uint8_t{0xCC});
        Code(0x1000, {0xB9});  // mov ecx, clamp setting
        Pointer(0x1001, kClampSetting);
        CallAt(0x1005, kValueOf);
        Code(0x100A, {0x8B, 0x00, 0x50, 0xB9});  // mov eax, [eax]; push eax; mov ecx, timer
        Pointer(0x100E, kTimer);
        CallAt(0x1012, kSetClamp);
        Code(0x1017, {0xC3});                                            // ret
        Code(kValueOf, {0x8D, 0x41, 0x04, 0xC3});                        // lea eax, [ecx+4]; ret
        Code(kSetClamp, {0x90, 0xD9, 0x59, 0x04, 0xC2, 0x04, 0x00});     // nop; fstp dword [ecx+4]; ret 4
        Call(0x1100, kThunk);
        Code(kThunk, {0x55, 0x8B, 0xEC, 0x51, 0x89, 0x4D, 0xFC});        // push ebp; mov ebp, esp; push ecx; mov [ebp-4], ecx
        CallAt(kThunk + 7, kTickOf);
        Code(kThunk + 12, {0x50, 0x8B, 0x4D, 0xFC});                     // push eax; mov ecx, [ebp-4]
        CallAt(kThunk + 16, kUpdateAt);
        Code(kThunk + 21, {0x8B, 0xE5, 0x5D, 0xC3});                     // mov esp, ebp; pop ebp; ret
        Code(kTickOf, {0x33, 0xC0, 0xC3});                               // xor eax, eax; ret
        std::copy(kNewVegasUpdate.begin(), kNewVegasUpdate.end(), data.begin() + kUpdateAt);
        Pointer(kUpdateAt + kNewVegasSleepSlot, kSleepSlot);
        Pointer(kUpdateAt + kNewVegasMultiplier, kMultiplier);
        Code(0x1400, {0xD9, 0x05});  // fld dword [fMaxTime]
        Pointer(0x1402, kStepSetting + 4);
        Code(0x1406, {0xC3});  // ret
    }
    void CallAt(std::size_t at, std::uint32_t target) {
        Code(at, {0xE8});
        Put(at + 1, static_cast<std::uint32_t>(target - (at + 5)));
    }
};

void TestFindsTheNewVegasTimer() {
    std::printf("-- frame rate: New Vegas's timer, found through the methods its setting and its tick go by\n");
    const NewVegasFixture f;
    frame_rate::Timer t;
    std::string why;
    CHECK(f.Find(t, why));
    CHECK(why.empty());
    CHECK(t.timer == kBase + Fixture::kTimer);
    CHECK(t.update == kBase + Fixture::kUpdateAt);
    CHECK(t.multiplier == kBase + Fixture::kMultiplier);
    CHECK(t.physicsStep == kBase + Fixture::kStepSetting + 4);
    CHECK(t.floorMs == 5 && t.capMs == 200);
    CHECK(t.fields.startTick == 0x18 && t.fields.elapsedMs == 0x14 && t.fields.realStep == 0x10 && t.fields.noTimePassed == 0x1D);

    frame_rate::Timer fallout3;
    CHECK(Fixture().Find(fallout3, why));
    CHECK(fallout3.fields.startTick == 0x14 && fallout3.fields.elapsedMs == 0x10 && fallout3.fields.realStep == 0 &&
          fallout3.fields.noTimePassed == 0x19);
}

void TestRefusesWhatIsNotTheNewVegasShape() {
    std::printf("-- frame rate: a patched or changed New Vegas timer is not taken\n");
    frame_rate::Timer t;
    std::string why;

    for (std::uint32_t patched : {Fixture::kUpdateAt, NewVegasFixture::kThunk}) {
        NewVegasFixture hooked;
        hooked.Code(patched, {0xE9, 0x00, 0x10, 0x00, 0x00});  // jmp +0x1000
        CHECK(!hooked.Find(t, why) && why.find("another mod has already patched the frame timer") != std::string::npos);
    }

    NewVegasFixture noSleep;
    noSleep.Code(Fixture::kUpdateAt + kNewVegasSleepSlot - 2, {0x90, 0x90, 0x90, 0x90, 0x90, 0x90});  // nop x6
    CHECK(!noSleep.Find(t, why));

    NewVegasFixture anotherLayout;
    anotherLayout.Code(Fixture::kUpdateAt + kNewVegasKeptStep + 5, {0x28});  // fstp dword [ecx+0x28]
    CHECK(!anotherLayout.Find(t, why));

    NewVegasFixture constantMultiplier;
    constantMultiplier.Pointer(Fixture::kUpdateAt + kNewVegasMultiplier, Fixture::kThousandth);
    CHECK(!constantMultiplier.Find(t, why));

    NewVegasFixture otherSetter;
    otherSetter.Code(NewVegasFixture::kSetClamp + 1, {0xD9, 0x59, 0x08});  // fstp dword [ecx+8]
    CHECK(!otherSetter.Find(t, why) && why.find("handed to 0 timers") != std::string::npos);

    NewVegasFixture unreadStep;
    unreadStep.Code(0x1400, {0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC});  // ret; int3 padding
    CHECK(!unreadStep.Find(t, why) && why.find("fMaxTime:HAVOK") != std::string::npos);
}

void TestCountedStep() {
    std::printf("-- frame rate: the step is the frame's own length up to the game's cap; physics follows short frames\n");
    CHECK(Near(frame_rate::Counted(1.0 / 240, 200), 1.0 / 240));
    CHECK(Near(frame_rate::Counted(0.002, 200), 0.002));
    CHECK(Near(frame_rate::Counted(0.5, 200), 0.2));
    CHECK(Near(frame_rate::PhysicsStep(1.0 / 240, 0.016f), 1.0 / 240, 1e-7));
    CHECK(frame_rate::PhysicsStep(1.0 / 30, 0.016f) == 0.016f);
    CHECK(frame_rate::PhysicsStep(0.016, 0.016f) == 0.016f);
    CHECK(frame_rate::Eased(1.0f, 1.1f, 1.0 / 60) == 1.1f && frame_rate::Eased(1.0f, 0.9f, 1.0 / 25) == 0.9f);
    CHECK(frame_rate::Eased(1.0f, 0.95f, 0.002) == 0.95f && frame_rate::Eased(0.21f, 0.2f, 0.002) == 0.2f);
    CHECK(frame_rate::Eased(1.0f, 1.0f, 0.002) == 1.0f && frame_rate::Eased(0.0f, 1.0f, 0.002) == 1.0f);
    // From 1 to a fifth by the game's rule, at 60 and at 240 frames a second.
    const auto slowsIn = [](double seconds) {
        double taken = 0;
        for (float now = 1.0f; now > 0.2f; taken += seconds) now = frame_rate::Eased(now, std::max(now * (1.0f - 0.1f), 0.2f), seconds);
        return taken;
    };
    CHECK(Near(slowsIn(1.0 / 60), 16.0 / 60, 1e-6) && Near(slowsIn(1.0 / 240), slowsIn(1.0 / 60), 0.025));
    CHECK(frame_rate::PhysicsStep(0.0001, 0.016f) == frame_rate::kShortestPhysicsStep);
}

std::string ReadText(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

void TestProfileSection() {
    std::printf("-- frame rate: [frame_rate] in the profiles\n");
    const auto fo3 = profile::Parse(ReadText(std::filesystem::path(UHT_PROFILES_DIR) / "Fallout3.toml"), "Fallout3.toml");
    CHECK(fo3.frameRate && fo3.frameRate->timerClamp == "iFPSClamp:General" && fo3.frameRate->physicsStep == "fMaxTime:HAVOK");
    CHECK(fo3.frameRate && !fo3.frameRate->mods.empty());
    const auto nv = profile::Parse(ReadText(std::filesystem::path(UHT_PROFILES_DIR) / "FalloutNV.toml"), "FalloutNV.toml");
    CHECK(nv.frameRate && nv.frameRate->timerClamp == "iFPSClamp:General" && nv.frameRate->physicsStep == "fMaxTime:HAVOK");
    CHECK((nv.frameRate && nv.frameRate->mods == std::vector<std::string>{"Data/NVSE/Plugins/NVTF.dll",
                                                                          "Data/NVSE/Plugins/sr_New_Vegas_Stutter_Remover.dll"}));

    const std::string base = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"gamebryo\"\n";
    const auto throws = [](const std::string& text) { return uht::test::Throws([&] { profile::Parse(text, "test"); }); };
    CHECK(!throws(base + "[frame_rate]\ntimer_clamp = \"a:b\"\nphysics_step = \"c:d\"\n"));
    CHECK(throws(base + "[frame_rate]\ntimer_clamp = \"a:b\"\n"));
    CHECK(throws(base + "[frame_rate]\nphysics_step = \"c:d\"\n"));
    CHECK(throws(base + "[frame_rate]\ntimer_clamp = \"a:b\"\nphysics_step = \"c:d\"\nfloor_ms = 1\n"));
    try {
        profile::Parse(base + "[frame_rate]\ntimer_clamp = \"a:b\"\nphysics_step = \"c:d\"\non_by_default = true\n", "test");
        CHECK(false);
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("has no key 'on_by_default'") != std::string::npos);
    }
}


// A timer laid out as the update reads it, and a stand-in for the game's
// update with the same calling convention (ecx the timer, the tick on the
// stack, popped by the callee): it counts the floor, as the game's does for a
// short frame.
constexpr frame_rate::Fields kFields = frame_rate::kFallout3Fields;
alignas(4) std::uint8_t g_timer[0x20];
alignas(4) std::uint8_t g_otherTimer[0x20];
float g_multiplier = 1.0f;
float g_physicsStep = 0.016f;
int g_gameCounted = 0;

__declspec(noinline) void __fastcall GameUpdate(std::uint8_t* timer, void*, std::uint32_t tick) {
    ++g_gameCounted;
    *reinterpret_cast<std::uint32_t*>(timer + kFields.elapsedMs) = tick - *reinterpret_cast<std::uint32_t*>(timer + kFields.startTick);
    *reinterpret_cast<float*>(timer + kFields.step) = 0.010f * g_multiplier;
}

using Update = void(__thiscall*)(void* timer, std::uint32_t tick);

std::uint32_t Address(const void* p) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p)); }

double Seconds(std::int64_t ticks) {
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(ticks) / static_cast<double>(frequency.QuadPart);
}

std::int64_t Now() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

float Step(const std::uint8_t* timer) { return *reinterpret_cast<const float*>(timer + kFields.step); }

void TestDetour() {
    std::printf("-- frame rate: the detour counts each free frame's own length on the game's timer, and leaves the rest to the game\n");
    static_assert(sizeof(void*) == 4, "the Gamebryo backend and its timer addresses are 32-bit");
    CHECK(cameraunlock::hooks::HookManager::Instance().Initialize() == cameraunlock::hooks::HookStatus::Ok);
    *reinterpret_cast<std::uint32_t*>(g_timer + kFields.startTick) = 1000;
    frame_rate::Timer t;
    t.timer = Address(g_timer);
    t.update = Address(reinterpret_cast<const void*>(&GameUpdate));
    t.multiplier = Address(&g_multiplier);
    t.physicsStep = Address(&g_physicsStep);
    t.floorMs = 5;
    t.capMs = 200;
    t.fields = kFields;
    frame_rate::Install(t);
    // Through a pointer clang cannot see through, as the game's own call is: clang takes a
    // __thiscall call to a function it knows is __fastcall as undefined, and compiles it to a trap.
    Update volatile gameCalls = reinterpret_cast<Update>(reinterpret_cast<void*>(&GameUpdate));
    const Update update = gameCalls;

    // The first free frame is the game's to count, from its own last tick.
    const std::int64_t first = Now();
    update(g_timer, 2000);
    const std::int64_t counted = Now();
    CHECK(g_gameCounted == 1);

    // Then each frame is its own length, with no floor, times the multiplier.
    Sleep(30);
    g_multiplier = 2.0f;
    g_timer[kFields.noTimePassed] = 1;
    const std::int64_t before = Now();
    update(g_timer, 2030);
    const std::int64_t after = Now();
    CHECK(g_gameCounted == 1);
    CHECK(Step(g_timer) >= 2.0 * std::min(Seconds(before - counted), 0.2) - 1e-5 && Step(g_timer) <= 2.0 * Seconds(after - first) + 1e-5);
    CHECK(g_timer[kFields.noTimePassed] == 0);
    CHECK(*reinterpret_cast<std::uint32_t*>(g_timer + kFields.elapsedMs) == 1030);
    CHECK(g_physicsStep == 0.016f);
    g_multiplier = 1.0f;

    // The last frame's tick was taken between before and after, so this frame is at least
    // shortFrom - after long and at most end - before. Under load the thread can lose more
    // than 10 ms in between, so a short frame is asked for only when it got one.
    const std::int64_t shortFrom = Now();
    update(g_timer, 2030);
    const std::int64_t end = Now();
    CHECK(Step(g_timer) >= std::min(Seconds(shortFrom - after), 0.2) - 1e-5 && Step(g_timer) <= Seconds(end - before) + 1e-5);
    if (Seconds(end - before) < 0.010) {
        CHECK(Step(g_timer) < 0.010f);
        CHECK(g_physicsStep < 0.016f && g_physicsStep >= frame_rate::kShortestPhysicsStep);
    }

    Sleep(250);
    const std::int64_t longFrom = Now();
    update(g_timer, 2230);
    CHECK(Step(g_timer) == 0.2f);
    CHECK(g_physicsStep == 0.016f);

    // With iFPSClamp set the game counts its fixed step, and the physics step is the game's again.
    // The frame before it is short only when the thread was not held up for 16 ms in between.
    update(g_timer, 2231);
    if (Seconds(Now() - longFrom) < 0.016) CHECK(g_physicsStep < 0.016f);
    *reinterpret_cast<float*>(g_timer + kFields.clamp) = 16.6667f;
    update(g_timer, 2240);
    CHECK(g_gameCounted == 2 && g_physicsStep == 0.016f);
    *reinterpret_cast<float*>(g_timer + kFields.clamp) = 0.0f;
    update(g_timer, 2250);
    CHECK(g_gameCounted == 3);
    update(g_timer, 2251);
    CHECK(g_gameCounted == 3);

    // The HUD's own timer, updated in the same frame, counts that frame and does not sleep one out; and the easing
    // into slow motion, a tenth a frame, is softened in a short one.
    bool inTime = false;
    for (int attempt = 0; attempt < 50 && !inTime; ++attempt) {
        update(g_timer, 2252);
        const std::int64_t from = Now();
        // Two updates can come within one tick of the counter, which no two frames do.
        while (Seconds(Now() - from) < 0.001) {}
        g_multiplier = 0.9f;
        update(g_timer, 2253);
        const float eased = g_multiplier, step = Step(g_timer);
        update(g_otherTimer, 2253);
        const float other = Step(g_otherTimer);
        g_multiplier = 1.0f;
        inTime = Seconds(Now() - from) < 0.010;
        if (!inTime) continue;
        CHECK(eased > 0.9f && eased < 1.0f && step < 0.010f);
        CHECK(other == step);
    }
    CHECK(inTime);
    g_gameCounted = 3;
    *reinterpret_cast<float*>(g_otherTimer + kFields.step) = 0;

    // A disabled timer is the game's, and so is any other once no frame is being counted.
    g_timer[frame_rate::kDisabled] = 1;
    update(g_timer, 2260);
    CHECK(g_gameCounted == 4);
    g_timer[frame_rate::kDisabled] = 0;
    update(g_otherTimer, 2270);
    CHECK(g_gameCounted == 5 && Step(g_otherTimer) == 0.010f);
    update(g_timer, 2280);
    CHECK(g_gameCounted == 6);
}

__declspec(noinline) void __fastcall NewVegasGameUpdate(std::uint8_t* timer, void*, std::uint32_t) {
    ++g_gameCounted;
    *reinterpret_cast<float*>(timer + frame_rate::kNewVegasFields.step) = 0.010f;
}

void TestNewVegasDetour() {
    std::printf("-- frame rate: New Vegas's timer is written where its own update writes, with the step before the multiplier too\n");
    constexpr frame_rate::Fields f = frame_rate::kNewVegasFields;
    alignas(4) static std::uint8_t timer[0x20]{};
    const auto real = [](std::uint32_t at) -> float& { return *reinterpret_cast<float*>(timer + at); };
    const auto whole = [](std::uint32_t at) -> std::uint32_t& { return *reinterpret_cast<std::uint32_t*>(timer + at); };
    whole(f.startTick) = 1000;
    g_physicsStep = 0.016f;
    g_multiplier = 0.5f;
    g_gameCounted = 0;
    frame_rate::Timer t;
    t.timer = Address(timer);
    t.update = Address(reinterpret_cast<const void*>(&NewVegasGameUpdate));
    t.multiplier = Address(&g_multiplier);
    t.physicsStep = Address(&g_physicsStep);
    t.floorMs = 10;
    t.capMs = 166;
    t.fields = f;
    frame_rate::Install(t);
    Update volatile gameCalls = reinterpret_cast<Update>(reinterpret_cast<void*>(&NewVegasGameUpdate));
    const Update update = gameCalls;

    const std::int64_t first = Now();
    update(timer, 2000);
    const std::int64_t counted = Now();
    CHECK(g_gameCounted == 1);
    Sleep(30);
    timer[f.noTimePassed] = 1;
    const std::int64_t before = Now();
    update(timer, 2031);
    const std::int64_t after = Now();
    CHECK(g_gameCounted == 1);
    CHECK(real(f.realStep) >= std::min(Seconds(before - counted), 0.166) - 1e-5 && real(f.realStep) <= Seconds(after - first) + 1e-5);
    CHECK(real(f.step) == real(f.realStep) * 0.5f);
    CHECK(whole(f.elapsedMs) == 1031 && whole(f.startTick) == 1000);
    CHECK(timer[f.noTimePassed] == 0);

    // A HUD or menu timer in the same frame counts that frame, however many times it is updated, and never sleeps;
    // the game's AI threads update such timers too. Under load the updates can come after the frame is over, so
    // they are held to it only when they did not.
    alignas(4) static std::uint8_t hud[0x20]{};
    const auto hudStep = [](std::uint32_t at) { return *reinterpret_cast<float*>(hud + at); };
    *reinterpret_cast<std::uint32_t*>(hud + f.startTick) = 1500;
    bool inTime = false;
    for (int attempt = 0; attempt < 50 && !inTime; ++attempt) {
        Sleep(30);
        const std::int64_t from = Now();
        update(timer, 2031);
        const int gameCounted = g_gameCounted;
        float steps[3]{}, realStep = 0;
        for (int i = 0; i < 2; ++i) update(hud, 2031), steps[i] = hudStep(f.step);
        realStep = hudStep(f.realStep);
        const std::uint32_t elapsed = *reinterpret_cast<std::uint32_t*>(hud + f.elapsedMs);
        *reinterpret_cast<float*>(hud + f.step) = 0;
        std::thread([&] { update(hud, 2032); }).join();
        steps[2] = hudStep(f.step);
        inTime = Seconds(Now() - from) < 0.055;
        if (!inTime) continue;
        CHECK(steps[0] == real(f.step) && steps[1] == real(f.step) && steps[2] == real(f.step));
        CHECK(realStep == real(f.realStep) && elapsed == 531 && g_gameCounted == gameCounted);
    }
    CHECK(inTime);
    g_gameCounted = 1;
    // One with a clamp of its own, or disabled, is the game's.
    *reinterpret_cast<float*>(hud + f.clamp) = 20.0f;
    update(hud, 2032);
    *reinterpret_cast<float*>(hud + f.clamp) = 0.0f;
    hud[frame_rate::kDisabled] = 1;
    update(hud, 2033);
    hud[frame_rate::kDisabled] = 0;
    CHECK(g_gameCounted == 3);
    // So is every one once the frame is long over (a loading screen), also after a long one.
    Sleep(150);
    update(timer, 2190);
    CHECK(real(f.realStep) > 0.14f);
    Sleep(70);
    update(hud, 2240);
    CHECK(g_gameCounted == 4 && hudStep(f.step) == 0.010f);

    // The game's easing into slow motion is a tenth a frame; a short frame's is softened in the game's own multiplier.
    bool eased = false;
    for (int attempt = 0; attempt < 50 && !eased; ++attempt) {
        g_multiplier = 1.0f;
        update(timer, 2241);
        g_multiplier *= 0.9f;
        update(timer, 2241);
        const float seconds = real(f.realStep);
        eased = seconds < 0.010f;
        if (!eased) continue;
        CHECK(std::fabs(g_multiplier - std::pow(0.9, seconds * 60.0)) < 1e-4 && g_multiplier > 0.9f);
        CHECK(real(f.step) == seconds * g_multiplier);
    }
    CHECK(eased);

    real(f.clamp) = 16.6667f;
    update(timer, 2250);
    update(hud, 2250);
    CHECK(g_gameCounted == 6 && real(f.step) == 0.010f && g_physicsStep == 0.016f);
    g_multiplier = 1.0f;
}

void TestOtherFrameRateMods() {
    std::printf("-- frame rate: another frame-rate mod is seen by its file or by the game's timer imports\n");
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "uht_frame_rate_mods";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "Data" / "FOSE" / "Plugins");
    const std::vector<std::string> mods = {"Data/FOSE/Plugins/sr.dll", "Data/other.dll"};
    CHECK(frame_rate::OtherFrameRateMods(dir.wstring(), mods).empty());
    std::ofstream(dir / "Data" / "FOSE" / "Plugins" / "sr.dll") << "x";
    const auto found = frame_rate::OtherFrameRateMods(dir.wstring(), mods);
    CHECK(found.size() == 1 && found[0] == "Data/FOSE/Plugins/sr.dll is beside the game");
    std::filesystem::remove_all(dir);

    // This test's own Sleep import, pointed at code in this test as a mod's hook would be.
    const auto* image = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    const IMAGE_DATA_DIRECTORY dir32 = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    std::uint32_t* sleepSlot = nullptr;
    for (const auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(image + dir32.VirtualAddress); d->Name; ++d) {
        const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA32*>(image + d->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA32*>(const_cast<std::uint8_t*>(image) + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots)
            if (!(names->u1.Ordinal & IMAGE_ORDINAL_FLAG32) &&
                std::strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(image + names->u1.AddressOfData)->Name, "Sleep") == 0)
                sleepSlot = reinterpret_cast<std::uint32_t*>(&slots->u1.Function);
    }
    CHECK(sleepSlot != nullptr);
    if (!sleepSlot) return;
    DWORD protection = 0;
    CHECK(VirtualProtect(sleepSlot, 4, PAGE_READWRITE, &protection));
    const std::uint32_t windows = *sleepSlot;
    *sleepSlot = Address(reinterpret_cast<const void*>(&GameUpdate));
    const auto hooked = frame_rate::OtherFrameRateMods(L"C:\\nowhere", {});
    *sleepSlot = windows;
    VirtualProtect(sleepSlot, 4, protection, &protection);
    CHECK(hooked.size() == 1 && hooked[0] == "the game's Sleep leads into uht_gamebryo_frame_rate_tests.exe");
}

}  // namespace

int main() {
    uht::test::Run("TestFindsTheTimer", [] { TestFindsTheTimer(); });
    uht::test::Run("TestRefusesWhatIsNotTheShape", [] { TestRefusesWhatIsNotTheShape(); });
    uht::test::Run("TestFindsTheNewVegasTimer", [] { TestFindsTheNewVegasTimer(); });
    uht::test::Run("TestRefusesWhatIsNotTheNewVegasShape", [] { TestRefusesWhatIsNotTheNewVegasShape(); });
    uht::test::Run("TestCountedStep", [] { TestCountedStep(); });
    uht::test::Run("TestProfileSection", [] { TestProfileSection(); });
    uht::test::Run("TestDetour", [] { TestDetour(); });
    uht::test::Run("TestNewVegasDetour", [] { TestNewVegasDetour(); });
    uht::test::Run("TestOtherFrameRateMods", [] { TestOtherFrameRateMods(); });
    return uht::test::Tally();
}
