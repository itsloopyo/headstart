// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "body.h"
#include "check.h"
#include "discover.h"
#include <cameraunlock/memory/pe_image.h>
#include "profile.h"

using namespace uht::avalanche1;
using uht::test::Throws;

namespace {

// An exe's image as it runs: one .text section holding the code and the data,
// and the camera's code in the shapes discover.cpp looks for.
struct Fixture {
    static constexpr std::uint32_t kBase = 0x400000;
    std::vector<std::uint8_t> data = std::vector<std::uint8_t>(0x6000);
    std::size_t at = 0;

    Fixture() {
        IMAGE_DOS_HEADER dos{};
        dos.e_magic = IMAGE_DOS_SIGNATURE;
        dos.e_lfanew = 0x80;
        Put(0, dos);
        IMAGE_NT_HEADERS32 nt{};
        nt.Signature = IMAGE_NT_SIGNATURE;
        nt.FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
        nt.FileHeader.NumberOfSections = 1;
        nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER32);
        nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
        nt.OptionalHeader.SizeOfImage = static_cast<DWORD>(data.size());
        nt.OptionalHeader.ImageBase = kBase;
        Put(0x80, nt);
        IMAGE_SECTION_HEADER s{};
        std::memcpy(s.Name, ".text", 5);
        s.VirtualAddress = 0x1000;
        s.Misc.VirtualSize = 0x5000;
        Put(0x80 + sizeof(nt), s);
        std::fill(data.begin() + 0x1000, data.end(), std::uint8_t{0xCC});

        // The camera's update at 0x1100, its body 0x8C bytes in.
        Org(0x1100);
        I("83 EC 5C");  // sub esp, 0x5C
        I("53");        // push ebx
        I("8B D9");     // mov ebx, ecx
        I("D9 43 54");  // fld dword [ebx + 0x54]
        I("8D 43 24");  // lea eax, [ebx + 0x24]
        I("D9 40 34");  // fld dword [eax + 0x34]
        Org(0x118C);
        I("8D AB A4 00 00 00");  // lea ebp, [ebx + 0xA4]
        I("55");                 // push ebp
        I("6A 00");              // push 0
        I("B9 10 00 00 00");     // mov ecx, 0x10
        I("8D 74 24 28");        // lea esi, [esp + 0x28]
        I("8B FD");              // mov edi, ebp
        I("55");                 // push ebp
        I("F3 A5");              // rep movsd
        CallTo(0x1F00);          // call inverse
        I("8A 43 06");           // mov al, [ebx + 6]
        I("84 C0");              // test al, al
        I("74 07");              // je +7
        I("8B CB");              // mov ecx, ebx
        CallTo(0x1400);          // call projection
        I("8D 83 E4 00 00 00");  // lea eax, [ebx + 0xE4]
        I("50");                 // push eax
        I("8D 4B 64");           // lea ecx, [ebx + 0x64]
        I("51");                 // push ecx
        I("55");                 // push ebp
        CallTo(0x1F00);          // call multiply
        I("83 C4 0C");           // add esp, 12
        I("8B CB");              // mov ecx, ebx
        CallTo(0x1F00);          // call planes
        I("5F");                 // pop edi
        I("5E");                 // pop esi
        I("5D");                 // pop ebp
        I("5B");                 // pop ebx
        I("83 C4 5C");           // add esp, 0x5C
        I("C3");                 // ret
        // The projection at 0x1400 and its perspective arguments.
        Org(0x1400);
        I("83 EC 08");                 // sub esp, 8
        I("56");                       // push esi
        I("8B F1");                    // mov esi, ecx
        I("8B 86 C8 02 00 00");        // mov eax, [esi + 0x2C8]
        I("85 C0");                    // test eax, eax
        I("C7 44 24 04 00 00 80 3F");  // mov dword [esp + 4], 1.0f
        I("89 44 24 08");              // mov [esp + 8], eax
        I("74 0E");                    // je +0xE
        I("DB 86 C4 02 00 00");        // fild dword [esi + 0x2C4]
        I("DA 74 24 08");              // fidiv dword [esp + 8]
        I("D9 5C 24 04");              // fstp dword [esp + 4]
        I("D9 44 24 04");              // fld dword [esp + 4]
        I("8A 46 18");                 // mov al, [esi + 0x18]
        I("84 C0");                    // test al, al
        I("D8 8E C0 02 00 00");        // fmul dword [esi + 0x2C0]
        Org(0x1488);
        I("D9 86 B0 02 00 00");  // fld dword [esi + 0x2B0]
        I("D9 1C 24");           // fstp dword [esp]
        I("D9 86 AC 02 00 00");  // fld dword [esi + 0x2AC]
        I("51");                 // push ecx
        I("51");                 // push ecx
        I("D9 1C 24");           // fstp dword [esp]
        I("52");                 // push edx
        CallTo(0x1F00);          // call perspective
        // The view's getter, and the vtable with the update in slot 10.
        Org(0x1600);
        I("8D 81 A4 00 00 00");  // lea eax, [ecx + 0xA4]
        I("C3");                 // ret
        Pointer(0x3000, 0x1600);
        Pointer(0x3000 + 4 * 10, 0x1100);
        // The manager's update, the main camera's startup and a call of the update on the manager's global at 0x4000.
        Org(0x1700);
        I("83 EC 08");              // sub esp, 8
        I("56");                    // push esi
        I("8B F1");                 // mov esi, ecx
        I("8B 46 04");              // mov eax, [esi + 4]
        I("85 C0");                 // test eax, eax
        I("57");                    // push edi
        I("74 0E");                 // je +0xE
        I("89 46 10");              // mov [esi + 0x10], eax
        I("C7 46 04 00 00 00 00");  // mov dword [esi + 4], 0
        I("C6 40 06 01");           // mov byte [eax + 6], 1
        Org(0x1800);
        I("8B 35");                 // mov esi, [global]
        Pointer(at, 0x4000);
        at += 4;
        I("83 C6 20");              // add esi, 0x20
        I("68 00 60 EA 46");        // push 30000.0f
        CallManager(0x1900, 0x4000);
        FirstPerson();
    }
    // What first person reads, in the shapes discover.cpp looks for: the
    // player test, the head's lookup and position, the palette's build and the
    // camera system's mode test, calling a ret at 0x2F00 where it does not matter.
    void FirstPerson() {
        Org(0x2F00);
        I("C3");
        // The player test: the game object from the global at 0x4100.
        Org(0x2000);
        I("8B 0D");
        Pointer(at, 0x4100);
        at += 4;
        CallTo(0x2080);
        I("89 45 FC 83 7D FC 00 74 10 8B 4D FC");
        CallTo(0x20A0);
        I("89 45 F8 8B 45 F8 8B 08 89 4D F4 8B 55 F4 3B 55 F0 75 04");
        Org(0x2080);
        I("55 8B EC 51 89 4D FC 8B 45 FC 8B 40 30 8B E5 5D C3");  // return [this + 0x30]
        Org(0x20A0);
        I("55 8B EC 51 89 4D FC 8B 45 FC 83 C0 1C 8B E5 5D C3");  // return this + 0x1C
        // The lookup of "head", its result kept at +0x2E0.
        std::memcpy(data.data() + 0x4200, "head", 5);
        Org(0x2100);
        I("68");
        Pointer(at, 0x4200);
        at += 4;
        CallTo(0x2F00);
        I("83 C4 04 50 68");
        Pointer(at, 0x4200);
        at += 4;
        I("8D 8D 80 FE FF FF");
        CallTo(0x2F00);
        I("C6 45 FC 0F 8D 95 80 FE FF FF 52 8B 8D CC F9 FF FF");
        CallTo(0x2200);
        I("8B 8D CC F9 FF FF 89 81 E0 02 00 00");
        // A second lookup of "head", through the lookup that gives its index
        // (no multiply by 64 in it), kept at +0x314: not the matrix.
        Org(0x2160);
        I("68");
        Pointer(at, 0x4200);
        at += 4;
        CallTo(0x2F00);
        I("83 C4 04 50 68");
        Pointer(at, 0x4200);
        at += 4;
        I("8D 8D 80 FE FF FF");
        CallTo(0x2F00);
        I("C6 45 FC 10 8D 95 80 FE FF FF 52 8B 8D CC F9 FF FF");
        CallTo(0x2E00);
        I("8B 8D CC F9 FF FF 89 81 14 03 00 00");
        // The lookup itself, the bone's matrix at +0x294 plus its index times 64.
        Org(0x2210);
        I("8B 82 94 02 00 00 89 45 D4 8B 4D D4 89 4D DC 8B 55 F4 C1 E2 06");
        // The head's position: the model at +0xDC, the world matrix at +0x5D8.
        Org(0x2300);
        I("55 8B EC 83 EC 08 89 4D F8 8B 4D F8 81 C1 DC 00 00 00");
        CallTo(0x2380);
        I("89 45 FC 83 7D FC 00 74 21 8B 45 F8 05 D8 05 00 00 50 8B 4D FC 83 C1 30 51 8B 55 08 52");
        CallTo(0x2F00);
        Org(0x2380);
        I("55 8B EC 51 89 4D FC 8B 45 FC 8B 80 E0 02 00 00 8B E5 5D C3");
        // The palette's build: the definition at +0xC, 0x9C bytes a bone.
        Org(0x2400);
        I("83 EC 48 8B 41 0C 8B 50 04 85 D2 56 89 4C 24 08 74 18 8B 70 08 2B F2 B8 D3 20 0D D2 F7 EE");
        Org(0x2440);
        I("81 C5 9C 00 00 00 83 C3 40 B9 10 00 00 00");
        // The model's call of it: the vector +0x290, the palette +0x288, the skeleton +0x2A4.
        Org(0x2500);
        I("8B 95 BC FD FF FF 81 C2 90 02 00 00 52 8B 85 BC FD FF FF 8B 88 88 02 00 00 51 8B 95 BC FD FF FF 8B 8A A4 02 00 00");
        CallTo(0x2400);
        // The walk over a bone's children, the parent at +0x58.
        Org(0x2600);
        I("8B 56 04 8B 44 24 54 39 44 1A 58 75 12 8B 4C 24 5C 8B 54 24 58 51 52 57 8B CD");
        CallTo(0x2F00);
        I("47 81 C3 9C 00 00 00");
        // The camera system at 0x4300: camera 1 asked for, then its mode +4 tested against 1.
        Org(0x2700);
        I("6A 01 8B 0D");
        Pointer(at, 0x4300);
        at += 4;
        CallTo(0x2F00);
        I("89 85 C4 FE FF FF 8B 15");
        Pointer(at, 0x4300);
        at += 4;
        I("8B 42 04 89 85 AC FB FF FF 83 BD AC FB FF FF 01 75 0B 8B 0D");
        Pointer(at, 0x4300);
        at += 4;
        CallTo(0x2F00);
        // The death test, the health at +0x4C against the 0.0f at 0x4400.
        std::memset(data.data() + 0x4400, 0, 4);
        Org(0x2800);
        I("55 8B EC 83 EC 10 89 4D F8 8B 45 F8 D9 40 4C D8 1D");
        Pointer(at, 0x4400);
        at += 4;
        I("DF E0 F6 C4 41 7A 09 C7 45 F4 01 00 00 00 EB 07 C7 45 F4 00 00 00 00 0F B6 4D F4 85 C9 74 48 8B 4D F8 81 C1 14 05 00 00");
        CallTo(0x2F00);
    }
    template <class T>
    void Put(std::size_t to, const T& value) {
        std::memcpy(data.data() + to, &value, sizeof(value));
    }
    void Pointer(std::size_t to, std::uint32_t rva) { Put(to, kBase + rva); }
    void Org(std::size_t to) { at = to; }
    void I(const char* hex) {
        for (const char* p = hex; *p; p += p[2] ? 3 : 2) data[at++] = static_cast<std::uint8_t>(std::strtoul(std::string(p, 2).c_str(), nullptr, 16));
    }
    void CallTo(std::uint32_t target) {
        I("E8");
        Put(at, static_cast<std::int32_t>(target - (at + 4)));
        at += 4;
    }
    // mov ecx, [global]; call the manager's update.
    void CallManager(std::size_t to, std::uint32_t global) {
        Org(to);
        I("8B 0D");
        Pointer(at, global);
        at += 4;
        CallTo(0x1700);
    }
    cameraunlock::memory::pe::Image Open() const { return cameraunlock::memory::pe::Image(data.data(), kBase); }
};

void TheCameraAndItsManagerAreFoundByTheirCode() {
    Fixture f;
    const found::Found found = found::Discover(f.Open());
    const found::Camera& c = found.camera;
    CHECK(c.update == 0x1100u && c.slot == 0x3028u && c.vtable == 0x3000u);
    CHECK(c.transform == 0x24u && c.view == 0xA4u && c.viewProj == 0xE4u && c.rebuild == 6u);
    CHECK(c.fov == 0x2ACu && c.nearPlane == 0x2B0u && c.width == 0x2C4u && c.height == 0x2C8u && c.aspectScale == 0x2C0u && c.ortho == 0x18u);
    CHECK(found.manager.instance == 0x4000u && found.manager.main == 0x20u && found.manager.current == 0x10u);
}

void ACameraThatIsNotTheGamesIsRefused() {
    // The view's getter is not the vtable's first slot.
    Fixture noGetter;
    noGetter.Org(0x1600);
    noGetter.I("8D 81 54 00 00 00");  // lea eax, [ecx + 0x54]
    CHECK(Throws([&] { found::Discover(noGetter.Open()); }));
    // A second pointer to the update.
    Fixture twice;
    twice.Pointer(0x3100, 0x1100);
    CHECK(Throws([&] { found::Discover(twice.Open()); }));
    // The manager's update called on another global.
    Fixture elsewhere;
    elsewhere.CallManager(0x1A00, 0x4100);
    CHECK(Throws([&] { found::Discover(elsewhere.Open()); }));
    // The update returns with ret 4, so it takes an argument the swap does not pass on.
    Fixture takesArgument;
    takesArgument.Org(0x118C + 0x4C);
    takesArgument.I("C2 04 00");  // ret 4
    CHECK(Throws([&] { found::Discover(takesArgument.Open()); }));
    // A direct call of the update, which the vtable swap would miss.
    Fixture direct;
    direct.Org(0x1B00);
    direct.CallTo(0x1100);
    CHECK(Throws([&] { found::Discover(direct.Open()); }));
    // The projection without its perspective arguments.
    Fixture noPerspective;
    noPerspective.Org(0x1488);
    noPerspective.I("CC");  // int3
    CHECK(Throws([&] { found::Discover(noPerspective.Open()); }));
    // The manager's update sets another byte than the camera's rebuild flag.
    Fixture otherFlag;
    otherFlag.Org(0x1700 + 0x1A);
    otherFlag.I("05");
    CHECK(Throws([&] { found::Discover(otherFlag.Open()); }));
    // A field read at a negative displacement.
    Fixture negative;
    negative.Org(0x1700 + 0x10);
    negative.I("F8");
    CHECK(Throws([&] { found::Discover(negative.Open()); }));
    // No .text.
    Fixture bare;
    std::memcpy(bare.data.data() + 0x80 + sizeof(IMAGE_NT_HEADERS32), ".code", 5);
    std::string why;
    try {
        found::Discover(bare.Open());
    } catch (const std::runtime_error& e) {
        why = e.what();
    }
    CHECK(why == "the image has no .text section");
}

void FirstPersonPartsAreFoundByTheirCode() {
    Fixture f;
    const found::Found found = found::Discover(f.Open());
    CHECK(found.player.value && found.player.value->game == 0x4100u && found.player.value->player == 0x30u && found.player.value->character == 0x1Cu);
    const auto& h = found.head.value;
    CHECK(h && h->model == 0xDCu && h->world == 0x5D8u && h->head == 0x2E0u && h->matrices == 0x294u);
    const auto& k = found.skin.value;
    CHECK(k && k->build == 0x2400u && k->definition == 0xCu && k->stride == 0x9Cu && k->vector == 0x290u && k->palette == 0x288u &&
          k->skeleton == 0x2A4u && k->parent == 0x58u);
    const auto& w = found.follow.value;
    CHECK(w && w->system == 0x4300u && w->mode == 4u && w->onFoot == 1u);
    CHECK(found.health.value && found.health.value->health == 0x4Cu);
}

void AFirstPersonPartThatIsNotTheGamesIsMissingAndSaysWhy() {
    // Another bone looked up than the head: no head, and so no palette for it.
    Fixture neck;
    std::memcpy(neck.data.data() + 0x4200, "neck", 5);
    const found::Found a = found::Discover(neck.Open());
    CHECK(!a.head.value && !a.head.why.empty() && !a.skin.value && a.player.value && a.follow.value);
    // The model hands the build another vector than the one the head's matrices are in.
    Fixture vector;
    vector.Org(0x2500 + 8);
    vector.I("80 02 00 00");
    const found::Found b = found::Discover(vector.Open());
    CHECK(b.head.value && !b.skin.value && !b.skin.why.empty());
    // The mode tested is not the camera asked for.
    Fixture mode;
    mode.Org(0x2700 + 1);
    mode.I("02");
    const found::Found c = found::Discover(mode.Open());
    CHECK(!c.follow.value && !c.follow.why.empty());
    // The player test asks the game object through something other than a field's getter.
    Fixture player;
    player.Org(0x2080 + 10);
    player.I("8B 41 30");
    const found::Found d = found::Discover(player.Open());
    CHECK(!d.player.value && !d.player.why.empty());
    // The death test compares the health with something other than 0.
    Fixture death;
    death.data[0x4400] = 1;
    const found::Found e = found::Discover(death.Open());
    CHECK(!e.health.value && !e.health.why.empty());
}

void TheBodyTurnsAboutItsUpAndItsHeadCollapses() {
    // Three bones: a root at the origin, a neck above it, a head above that,
    // and a jaw below the head ahead of it.
    float m[4 * 16] = {};
    const float at[4][3] = {{0, 0, 0}, {0, 1.5f, 0}, {0, 1.7f, 0.05f}, {0, 1.65f, 0.15f}};
    for (int j = 0; j < 4; ++j) {
        m[16 * j + 0] = m[16 * j + 5] = m[16 * j + 10] = m[16 * j + 15] = 1;
        for (int i = 0; i < 3; ++i) m[16 * j + 12 + i] = at[j][i];
    }
    // A quarter turn takes the model's forward, +Z, to +X.
    body::Turn(m, 4, 1.5707964f);
    CHECK(std::fabs(m[16 * 3 + 12] - 0.15f) < 1e-5f && std::fabs(m[16 * 3 + 14]) < 1e-5f);
    CHECK(std::fabs(m[10] ) < 1e-5f && std::fabs(m[8] - 1) < 1e-5f);
    const std::int32_t parents[4] = {-1, 0, 1, 2};
    bool under[4];
    body::Under(parents, 4, 2, under);
    CHECK(!under[0] && !under[1] && under[2] && under[3]);
    body::Hide(m, under, 4, 2);
    CHECK(m[16 * 3 + 12] == m[16 * 2 + 12] && m[16 * 3 + 13] == m[16 * 2 + 13] && m[16 * 3 + 14] == m[16 * 2 + 14]);
    CHECK(std::fabs(m[16 * 2 + 8] - body::kHiddenScale) < 1e-6f && std::fabs(m[16 * 1 + 8] - 1) < 1e-5f);
    // A view along the world's +X with the character facing +Z (its world
    // matrix the identity) is a quarter turn; straight down is none.
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float angle = 0;
    CHECK(body::FacingAngle(world, {1, 0, 0}, angle) && std::fabs(angle - 1.5707964f) < 1e-5f);
    CHECK(!body::FacingAngle(world, {0, -1, 0}, angle));
    // A character facing world -X (its right +Z), the view along world +Z
    // and a little down: turned, the model's forward lies along the view's level forward.
    const float turned[16] = {0, 0, 1, 0, 0, 1, 0, 0, -1, 0, 0, 0, 5, 0, 7, 1};
    CHECK(body::FacingAngle(turned, {0, -0.5f, 0.866f}, angle));
    float f[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    body::Turn(f, 1, angle);
    const float wx = f[8] * turned[0] + f[9] * turned[4] + f[10] * turned[8];
    const float wz = f[8] * turned[2] + f[9] * turned[6] + f[10] * turned[10];
    CHECK(std::fabs(wx) < 1e-5f && std::fabs(wz - 1) < 1e-5f);
}

const char* const kHead = "schema = 1\n[game]\nname = \"x\"\nexe = \"x.exe\"\nengine = \"avalanche1\"\nanticheat = []\n";

void TheProfileRefusesWhatItCannotRead() {
    CHECK(!Throws([] { profile::Parse(kHead, "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[[follow]]\npath = \"a.b\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[ads]\npath = \"a.b\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[collision]\nradius_cm = 20\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\nnear_clip_m = 0\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\neye_offset_m = [0, 2, 0]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[hotkeys]\nfirst_person = \"F9\"\n", "x.toml"); }));
}

void TheProfileReadsTheFirstPersonEye() {
    const profile::Profile p =
        profile::Parse(std::string(kHead) + "[first_person]\neye_offset_m = [0, 0.08, 0.12]\nnear_clip_m = 0.04\n[hotkeys]\nfirst_person = \"F9\"\n", "x.toml");
    CHECK(p.firstPerson && p.firstPerson->eyeOffsetM[1] == 0.08 && p.firstPerson->eyeOffsetM[2] == 0.12 && p.firstPerson->nearClipM == 0.04 &&
          p.firstPerson->fov == 0 && p.firstPerson->key == "F9");
    CHECK(!profile::Parse(kHead, "x.toml").firstPerson);
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "avalanche1_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("TheCameraAndItsManagerAreFoundByTheirCode", [] { TheCameraAndItsManagerAreFoundByTheirCode(); });
    uht::test::Run("ACameraThatIsNotTheGamesIsRefused", [] { ACameraThatIsNotTheGamesIsRefused(); });
    uht::test::Run("FirstPersonPartsAreFoundByTheirCode", [] { FirstPersonPartsAreFoundByTheirCode(); });
    uht::test::Run("AFirstPersonPartThatIsNotTheGamesIsMissingAndSaysWhy", [] { AFirstPersonPartThatIsNotTheGamesIsMissingAndSaysWhy(); });
    uht::test::Run("TheBodyTurnsAboutItsUpAndItsHeadCollapses", [] { TheBodyTurnsAboutItsUpAndItsHeadCollapses(); });
    uht::test::Run("TheProfileRefusesWhatItCannotRead", [] { TheProfileRefusesWhatItCannotRead(); });
    uht::test::Run("TheProfileReadsTheFirstPersonEye", [] { TheProfileReadsTheFirstPersonEye(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
