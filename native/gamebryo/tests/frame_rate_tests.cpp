// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The frame-rate unlock's discovery against a synthetic image whose timer
// update is written by hand in the shape frame_rate::Find matches, the step
// and physics step it counts, the detour on a timer of the layout the scan
// expects, the check for another frame-rate mod, and the [frame_rate] profile
// section.

#include <Windows.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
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

void TestCountedStep() {
    std::printf("-- frame rate: the step is the frame's own length up to the game's cap; physics follows short frames\n");
    CHECK(Near(frame_rate::Counted(1.0 / 240, 200), 1.0 / 240));
    CHECK(Near(frame_rate::Counted(0.002, 200), 0.002));
    CHECK(Near(frame_rate::Counted(0.5, 200), 0.2));
    CHECK(Near(frame_rate::PhysicsStep(1.0 / 240, 0.016f), 1.0 / 240, 1e-7));
    CHECK(frame_rate::PhysicsStep(1.0 / 30, 0.016f) == 0.016f);
    CHECK(frame_rate::PhysicsStep(0.016, 0.016f) == 0.016f);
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
    CHECK(!nv.frameRate);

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
alignas(4) std::uint8_t g_timer[0x20];
alignas(4) std::uint8_t g_otherTimer[0x20];
float g_multiplier = 1.0f;
float g_physicsStep = 0.016f;
int g_gameCounted = 0;

__declspec(noinline) void __fastcall GameUpdate(std::uint8_t* timer, void*, std::uint32_t tick) {
    ++g_gameCounted;
    *reinterpret_cast<std::uint32_t*>(timer + frame_rate::kElapsedMs) = tick - *reinterpret_cast<std::uint32_t*>(timer + frame_rate::kStartTick);
    *reinterpret_cast<float*>(timer + frame_rate::kStep) = 0.010f * g_multiplier;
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

float Step(const std::uint8_t* timer) { return *reinterpret_cast<const float*>(timer + frame_rate::kStep); }

void TestDetour() {
    std::printf("-- frame rate: the detour counts each free frame's own length on the game's timer, and leaves the rest to the game\n");
    static_assert(sizeof(void*) == 4, "the Gamebryo backend and its timer addresses are 32-bit");
    CHECK(cameraunlock::hooks::HookManager::Instance().Initialize() == cameraunlock::hooks::HookStatus::Ok);
    *reinterpret_cast<std::uint32_t*>(g_timer + frame_rate::kStartTick) = 1000;
    frame_rate::Timer t;
    t.timer = Address(g_timer);
    t.update = Address(reinterpret_cast<const void*>(&GameUpdate));
    t.multiplier = Address(&g_multiplier);
    t.physicsStep = Address(&g_physicsStep);
    t.floorMs = 5;
    t.capMs = 200;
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
    g_timer[frame_rate::kNoTimePassed] = 1;
    const std::int64_t before = Now();
    update(g_timer, 2030);
    const std::int64_t after = Now();
    CHECK(g_gameCounted == 1);
    CHECK(Step(g_timer) >= 2.0 * std::min(Seconds(before - counted), 0.2) - 1e-5 && Step(g_timer) <= 2.0 * Seconds(after - first) + 1e-5);
    CHECK(g_timer[frame_rate::kNoTimePassed] == 0);
    CHECK(*reinterpret_cast<std::uint32_t*>(g_timer + frame_rate::kElapsedMs) == 1030);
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
    *reinterpret_cast<float*>(g_timer + frame_rate::kClamp) = 16.6667f;
    update(g_timer, 2240);
    CHECK(g_gameCounted == 2 && g_physicsStep == 0.016f);
    *reinterpret_cast<float*>(g_timer + frame_rate::kClamp) = 0.0f;
    update(g_timer, 2250);
    CHECK(g_gameCounted == 3);
    update(g_timer, 2251);
    CHECK(g_gameCounted == 3);

    // A disabled timer, and any other timer object, are the game's.
    g_timer[frame_rate::kDisabled] = 1;
    update(g_timer, 2260);
    CHECK(g_gameCounted == 4);
    g_timer[frame_rate::kDisabled] = 0;
    update(g_otherTimer, 2270);
    CHECK(g_gameCounted == 5 && Step(g_otherTimer) == 0.010f);
    update(g_timer, 2280);
    CHECK(g_gameCounted == 6);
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
    uht::test::Run("TestCountedStep", [] { TestCountedStep(); });
    uht::test::Run("TestProfileSection", [] { TestProfileSection(); });
    uht::test::Run("TestDetour", [] { TestDetour(); });
    uht::test::Run("TestOtherFrameRateMods", [] { TestOtherFrameRateMods(); });
    return uht::test::Tally();
}
