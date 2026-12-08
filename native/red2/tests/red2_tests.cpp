// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "check.h"
#include "discover.h"
#include <cameraunlock/memory/msvc_rtti.h>
#include "profile.h"
#include "red_math.h"

using namespace uht::red2;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;
using uht::test::Throws;

namespace {

namespace cu = ::cameraunlock::unreal;

Vec3 SharedAxis(const Rot& r, double x, double y, double z) {
    const cu::FVector v = cu::QuatRotateVec(cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll), cu::FVector{x, y, z});
    return {v.X, v.Y, v.Z};
}

bool Same(const Vec3& a, const Vec3& b, double tol = 1e-9) { return Near(a.x, b.x, tol) && Near(a.y, b.y, tol) && Near(a.z, b.z, tol); }

// The camera's angles turned into the shared frame point its forward, right
// and up where the game's EulerAngles-to-matrix rows do, with roll, pitch and
// yaw at once.
void TheAnglesTurnTheSameAxes() {
    const Euler cases[] = {{0, 0, 0}, {0, 0, 90}, {0, 30, 0}, {20, 0, 0}, {15, -35, 140}, {-40, 60, -75}, {170, 10, 200}};
    for (const Euler& e : cases) {
        const Axes red = AxesOf(e);
        const Rot shared = ToSharedRot(e);
        CHECK(Same(ToSharedDirection(red.forward), SharedAxis(shared, 1, 0, 0)));
        CHECK(Same(ToSharedDirection(red.right), SharedAxis(shared, 0, 1, 0)));
        CHECK(Same(ToSharedDirection(red.up), SharedAxis(shared, 0, 0, 1)));
    }
}

void TheSignsAreTheGamesOwn() {
    CHECK(Same(ToSharedDirection(AxesOf({0, 0, 90}).forward), {0, -1, 0}));
    CHECK(Near(ToSharedRot({0, 0, 90}).yaw, -90));
    CHECK(Near(ToSharedRot({0, 25, 0}).pitch, 25));
    CHECK(AxesOf({30, 0, 0}).right.z < 0);
    CHECK(Near(ToSharedRot({30, 0, 0}).roll, 30));
}

void PointsAndAnglesGoBothWays() {
    const V3 p{1.5, -2.25, 3.0};
    const Vec3 s = ToSharedPoint(p);
    CHECK(Near(s.x, -225) && Near(s.y, 150) && Near(s.z, 300));
    const V3 back = FromSharedPoint(s);
    CHECK(Near(back.x, p.x) && Near(back.y, p.y) && Near(back.z, p.z));
    const Euler e{12, -34, 56};
    const Euler round = FromSharedRot(ToSharedRot(e));
    CHECK(Near(round.roll, e.roll) && Near(round.pitch, e.pitch) && Near(round.yaw, e.yaw));
}

void TheEyeOffsetFollowsTheHeading() {
    const double ahead[3] = {0, 0, 1};
    const V3 a = AlongHeading({0, 0, 0}, 0, ahead);
    CHECK(Near(a.x, 0) && Near(a.y, 1) && Near(a.z, 0));
    const V3 b = AlongHeading({0, 0, 0}, 90, ahead);
    CHECK(Near(b.x, -1, 1e-12) && Near(b.y, 0, 1e-12));
}

// A hand-made 32-bit image: headers, .text at 0x1000, .rdata at 0x2000 and
// .data at 0x3000, each 0x1000 long.
struct Fixture {
    static constexpr std::uint32_t kBase = 0x400000;
    std::vector<std::uint8_t> data = std::vector<std::uint8_t>(0x4000);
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
        Put(0x80, nt);
        const char* names[] = {".text", ".rdata", ".data"};
        for (int i = 0; i < 3; ++i) {
            IMAGE_SECTION_HEADER s{};
            std::memcpy(s.Name, names[i], std::strlen(names[i]));
            s.VirtualAddress = 0x1000 * (i + 1);
            s.Misc.VirtualSize = 0x1000;
            Put(0x80 + sizeof(nt) + i * sizeof(s), s);
        }
        std::fill(data.begin() + 0x1000, data.begin() + 0x2000, std::uint8_t{0xCC});
    }
    template <class T>
    void Put(std::size_t at, const T& value) {
        std::memcpy(data.data() + at, &value, sizeof(value));
    }
    void Pointer(std::size_t at, std::uint32_t rva) { Put(at, kBase + rva); }
    void Code(std::size_t at, std::initializer_list<std::uint8_t> bytes) { std::copy(bytes.begin(), bytes.end(), data.begin() + at); }
    void Wide(std::size_t at, const wchar_t* text) { std::memcpy(data.data() + at, text, (std::wcslen(text) + 1) * sizeof(wchar_t)); }
    void Nops(std::size_t at, std::size_t n) { std::fill_n(data.begin() + at, n, std::uint8_t{0x90}); }
    // A registration in the shape NativeNamed matches: the member pointer
    // {function, adjustment} stored, then the name pushed.
    void Registration(std::uint32_t at, std::uint32_t function, std::uint32_t name, bool zeroAdjust, bool zeroed = true) {
        if (zeroed) Code(at, {0x33, 0xC9});  // xor ecx, ecx
        else Nops(at, 2);
        Nops(at + 2, 5);
        if (zeroAdjust) {
            Code(at + 7, {0x89, 0x4D, 0xF0});  // mov [ebp-10h], ecx
            Nops(at + 10, 4);
        } else {
            Code(at + 7, {0xC7, 0x45, 0xF0, 0x08, 0, 0, 0});  // mov dword [ebp-10h], 8
        }
        Code(at + 14, {0xC7, 0x45, 0xEC});  // mov dword [ebp-14h], function
        Pointer(at + 17, function);
        Nops(at + 21, 9);
        Code(at + 30, {0x68});  // push name
        Pointer(at + 31, name);
    }
    cameraunlock::memory::pe::Image Open() const { return cameraunlock::memory::pe::Image(data.data(), kBase); }
};

void TheImageIsReadAsTheLoaderLaysItOut() {
    Fixture f;
    const cameraunlock::memory::pe::Image image = f.Open();
    CHECK(image.Text().rva == 0x1000 && image.Rdata().rva == 0x2000 && image.Data().rva == 0x3000);
    CHECK(image.RvaOf(Fixture::kBase + 0x1234) == 0x1234u);
    CHECK(!image.RvaOf(Fixture::kBase - 4).has_value());
    CHECK(!image.RvaOf(Fixture::kBase + 0x4000).has_value());
    f.Code(0x1100, {0xE9, 0xFB, 0x00, 0x00, 0x00});  // jmp 0x1200
    CHECK(cameraunlock::memory::pe::Through(f.Open(), 0x1100) == 0x1200u);
    CHECK(cameraunlock::memory::pe::Find(image, 0x1000, 0x1000, cameraunlock::memory::pe::Pattern("CC CC")) == 0x1000u);
    CHECK(Throws([] { cameraunlock::memory::pe::Pattern("?? 8B"); }));
    CHECK(Throws([] { cameraunlock::memory::pe::Pattern("8B 4"); }));
    std::vector<std::uint8_t> bad(f.data);
    bad[0] = 0;
    CHECK(Throws([&] { cameraunlock::memory::pe::Image(bad.data(), Fixture::kBase); }));
}

// A class whose locator, descriptors and vtable are laid out as MSVC lays
// out 32-bit RTTI: its vtable is found by name and its slots read as code.
void TheRttiIsReadByName() {
    Fixture f;
    const char name[] = ".?AVCFixtureGame@@";
    std::memcpy(f.data.data() + 0x3008, name, sizeof name);  // the type descriptor at .data 0x3000
    f.Put(0x2100, std::uint32_t{0});                         // the locator: signature 0
    f.Put(0x2104, std::uint32_t{0x30});                      // the subobject's offset
    f.Pointer(0x210C, 0x3000);                               // the type descriptor
    f.Pointer(0x2110, 0x2200);                               // the hierarchy descriptor
    f.Put(0x2208, std::uint32_t{1});                         // one base, itself
    f.Pointer(0x220C, 0x2240);
    f.Pointer(0x2240, 0x2260);
    f.Pointer(0x2260, 0x3000);
    f.Put(0x2268, std::int32_t{0x30});
    f.Pointer(0x2300, 0x2100);  // the vtable's locator, then its slots
    f.Pointer(0x2304, 0x1100);
    f.Pointer(0x2308, 0x1180);
    const cameraunlock::memory::pe::Image image = f.Open();
    const cameraunlock::memory::pe::Rtti rtti(image);
    CHECK(rtti.Count() == 1);
    CHECK(rtti.VtableAt(name, 0x30) == 0x2304u);
    CHECK(Throws([&] { rtti.VtableAt(name, 0); }));
    CHECK(rtti.Slot(0x2304, 1) == 0x1180u);
    const auto bases = rtti.Bases(name);
    CHECK(bases.size() == 1 && bases[0].name == name && bases[0].mdisp == 0x30);
}

// A native is found by the name its registration pushes, with its member
// pointer's function and adjustment, past a push of the same name that is no
// registration.
void ANativeIsFoundByItsRegistration() {
    Fixture f;
    f.Wide(0x2402, L"IsFixture");
    f.Code(0x1000, {0x68});  // a push of the name with no member pointer before it
    f.Pointer(0x1001, 0x2402);
    f.Registration(0x1100, 0x1800, 0x2402, true);
    const found::Native n = found::NativeNamed(f.Open(), L"IsFixture");
    CHECK(n.rva == 0x1800u && n.adjust == 0 && n.registration == 0x1100u + 30);

    // A register stored as the adjustment counts as zero only where the
    // registration shows it zeroed.
    f.Registration(0x1100, 0x1800, 0x2402, true, false);
    CHECK(Throws([&] { found::NativeNamed(f.Open(), L"IsFixture"); }));

    f.Registration(0x1100, 0x1800, 0x2402, false);
    CHECK(found::NativeNamed(f.Open(), L"IsFixture").adjust == 8);

    CHECK(Throws([&] { found::NativeNamed(f.Open(), L"IsMissing"); }));
    f.Registration(0x1200, 0x1900, 0x2402, true);
    CHECK(Throws([&] { found::NativeNamed(f.Open(), L"IsFixture"); }));
}

const char* const kHead = "schema = 1\n[game]\nname = \"x\"\nexe = \"x.exe\"\nengine = \"red2\"\nanticheat = []\n";

void TheProfileReadsFirstPerson() {
    const profile::Profile p = profile::Parse(std::string(kHead) +
                                                  "[first_person]\neye_offset_m = [0, 0.1, 0.2]\nfov = 70\nnear_clip_m = 0.04\n"
                                                  "[hotkeys]\nfirst_person = \"F9\"\n[collision]\nradius_cm = 20\n",
                                              "x.toml");
    CHECK(p.firstPerson.has_value());
    CHECK(Near(p.firstPerson->eyeOffsetM[2], 0.2) && Near(p.firstPerson->fov, 70) && Near(p.firstPerson->nearClipM, 0.04));
    CHECK(p.firstPerson->key == "F9");
    CHECK(Near(p.collision.radiusCm, 20));
}

void TheProfileRefusesWhatItCannotRead() {
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[hotkeys]\nfirst_person = \"F9\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\neye_offset_m = [0, 2, 0]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[game2]\n", "x.toml"); }));
}

// A camera reads as one only with every field finite and in range; the
// bounds themselves are out.
void ACameraReadsAsOneOnlyInRange() {
    const V3 at{1, 2, 3};
    const Euler angles{5, -10, 120};
    CHECK(ReadsAsCamera(at, angles, 60, 16.0 / 9, 0.2));
    CHECK(!ReadsAsCamera({std::nan(""), 2, 3}, angles, 60, 16.0 / 9, 0.2));
    CHECK(!ReadsAsCamera({1, 2, INFINITY}, angles, 60, 16.0 / 9, 0.2));
    CHECK(!ReadsAsCamera(at, {5, std::nan(""), 120}, 60, 16.0 / 9, 0.2));
    CHECK(!ReadsAsCamera(at, angles, 1, 16.0 / 9, 0.2) && !ReadsAsCamera(at, angles, 179, 16.0 / 9, 0.2));
    CHECK(ReadsAsCamera(at, angles, 1.01, 16.0 / 9, 0.2) && ReadsAsCamera(at, angles, 178.9, 16.0 / 9, 0.2));
    CHECK(!ReadsAsCamera(at, angles, 60, 0.1, 0.2) && !ReadsAsCamera(at, angles, 60, 10, 0.2));
    CHECK(!ReadsAsCamera(at, angles, 60, 16.0 / 9, 0) && !ReadsAsCamera(at, angles, 60, 16.0 / 9, 100));
    CHECK(ReadsAsCamera(at, angles, 60, 16.0 / 9, 99.9));
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "red2_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("TheAnglesTurnTheSameAxes", [] { TheAnglesTurnTheSameAxes(); });
    uht::test::Run("TheSignsAreTheGamesOwn", [] { TheSignsAreTheGamesOwn(); });
    uht::test::Run("PointsAndAnglesGoBothWays", [] { PointsAndAnglesGoBothWays(); });
    uht::test::Run("TheEyeOffsetFollowsTheHeading", [] { TheEyeOffsetFollowsTheHeading(); });
    uht::test::Run("TheImageIsReadAsTheLoaderLaysItOut", [] { TheImageIsReadAsTheLoaderLaysItOut(); });
    uht::test::Run("TheRttiIsReadByName", [] { TheRttiIsReadByName(); });
    uht::test::Run("ANativeIsFoundByItsRegistration", [] { ANativeIsFoundByItsRegistration(); });
    uht::test::Run("ACameraReadsAsOneOnlyInRange", [] { ACameraReadsAsOneOnlyInRange(); });
    uht::test::Run("TheProfileReadsFirstPerson", [] { TheProfileReadsFirstPerson(); });
    uht::test::Run("TheProfileRefusesWhatItCannotRead", [] { TheProfileRefusesWhatItCannotRead(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
