// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <tuple>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "avalanche2_math.h"
#include "check.h"
#include "discover.h"
#include <cameraunlock/memory/msvc_rtti.h>
#include "laid_out.h"
#include "profile.h"

using namespace uht::avalanche2;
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

bool Same(const Vec3& a, const Vec3& b, double tol = 1e-6) { return Near(a.x, b.x, tol) && Near(a.y, b.y, tol) && Near(a.z, b.z, tol); }
bool Same(const V3& a, const V3& b, double tol = 1e-6) { return Near(a.x, b.x, tol) && Near(a.y, b.y, tol) && Near(a.z, b.z, tol); }

// A camera transform from where it looks and a world up, in the game's
// right-handed world.
Transform Looking(const V3& forward, const V3& at) {
    const double n = Length(forward);
    const V3 f = Scale(forward, 1 / n);
    const V3 worldUp{0, 1, 0};
    V3 right = Cross(f, worldUp);
    right = Scale(right, 1 / Length(right));
    return {right, Cross(right, f), f, at};
}

// The rotation found from a transform turns the shared frame's forward, right
// and up onto the transform's own rows.
void TheTransformTurnsTheSameAxes() {
    const V3 forwards[] = {{0, 0, 1}, {1, 0, 0}, {0.910, 0.145, -0.388}, {-0.3, -0.6, 0.5}, {0.2, 0.9, -0.1}};
    for (const V3& f : forwards) {
        const Transform t = Looking(f, {1, 2, 3});
        CHECK(Orthonormal(t));
        Vec3 location{};
        Rot rotation{};
        ToShared(t, location, rotation);
        CHECK(Same(ToSharedDirection(t.forward), SharedAxis(rotation, 1, 0, 0)));
        CHECK(Same(ToSharedDirection(t.right), SharedAxis(rotation, 0, 1, 0)));
        CHECK(Same(ToSharedDirection(t.up), SharedAxis(rotation, 0, 0, 1)));
        const Transform back = FromShared(location, rotation);
        CHECK(Same(back.forward, t.forward) && Same(back.right, t.right) && Same(back.up, t.up) && Same(back.position, t.position));
    }
}

// Read off the running game: a camera's right, up and back rows from rig run
// r2 of 2026-11-12, where right x up = back.
void TheGamesOwnRowsAreATransform() {
    const float m[16] = {-0.392f, 0, -0.920f, 0, -0.134f, 0.989f, 0.057f, 0, 0.910f, 0.145f, -0.388f, 0, 1707.19f, 226.39f, 1721.19f, 1};
    CHECK(Orthonormal(FromRows(m)));
    float mirrored[16];
    std::memcpy(mirrored, m, sizeof m);
    for (int i = 0; i < 3; ++i) mirrored[i] = -mirrored[i];
    CHECK(!Orthonormal(FromRows(mirrored)));
    float scaled[16];
    std::memcpy(scaled, m, sizeof m);
    scaled[8] *= 2;
    CHECK(!Orthonormal(FromRows(scaled)));
}

void TheSignsAreTheSharedFramesOwn() {
    Vec3 location{};
    Rot rotation{};
    // Looking along +x with +y up is a quarter turn right of looking along -z.
    ToShared(Looking({1, 0, 0}, {}), location, rotation);
    CHECK(Near(rotation.yaw, 90, 1e-6) && Near(rotation.pitch, 0, 1e-6) && Near(rotation.roll, 0, 1e-6));
    ToShared(Looking({0, 1, -1}, {}), location, rotation);
    CHECK(Near(rotation.pitch, 45, 1e-6) && Near(rotation.yaw, 0, 1e-6));
}

// Rig run r5 of 2026-11-12: a head turned right must turn the camera toward
// its first row (the screen's right), and a head raised toward its second.
void TheHeadTurnsTheGamesCameraTheRightWay() {
    const float m[16] = {-0.920f, 0, -0.392f, 0, 0, 1, 0, 0, 0.392f, 0, -0.920f, 0, 1705.54f, 225.99f, 1719.80f, 1};
    const Transform t = FromRows(m);
    Vec3 location{};
    Rot rotation{};
    ToShared(t, location, rotation);
    Rot right = rotation;
    right.yaw += 30;
    CHECK(Dot(FromShared(location, right).forward, t.right) > 0.4);
    Rot up = rotation;
    up.pitch += 20;
    CHECK(Dot(FromShared(location, up).forward, t.up) > 0.3);
    Rot rolled = rotation;
    rolled.roll += 20;
    CHECK(Dot(FromShared(location, rolled).right, t.up) < -0.3);
    float back[16];
    ToRows(FromShared(location, rotation), back);
    for (int i = 0; i < 16; ++i) CHECK(Near(back[i], m[i], 1e-3));
}

void PointsGoBothWays() {
    const V3 p{1.5, -2.25, 3.0};
    const Vec3 s = ToSharedPoint(p);
    CHECK(Near(s.x, -300) && Near(s.y, 150) && Near(s.z, -225));
    CHECK(Same(FromSharedPoint(s), p));
    CHECK(Same(FromSharedDirection(ToSharedDirection(p)), p));
}

void TheEyeOffsetFollowsTheHeading() {
    const double ahead[3] = {0, 0, 1};
    CHECK(Same(AlongHeading({0, 0, 0}, {0, 0.5, 2}, ahead), V3{0, 0, 1}));
    CHECK(Same(AlongHeading({0, 0, 0}, {3, -1, 0}, ahead), V3{1, 0, 0}));
    const double right[3] = {1, 0.5, 0};
    const Transform t = Looking({3, -1, 0}, {});
    const V3 r = AlongHeading({0, 0, 0}, t.forward, right);
    CHECK(Same(r, Add(t.right, V3{0, 0.5, 0})));
}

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
    const char name[] = ".?AVCFixtureCamera@NGraphicsEngine@@";
    std::memcpy(f.data.data() + 0x3008, name, sizeof name);
    f.Put(0x2100, std::uint32_t{0});
    f.Put(0x2104, std::uint32_t{0});
    f.Pointer(0x210C, 0x3000);
    f.Pointer(0x2110, 0x2200);
    f.Put(0x2208, std::uint32_t{1});
    f.Pointer(0x220C, 0x2240);
    f.Pointer(0x2240, 0x2260);
    f.Pointer(0x2260, 0x3000);
    f.Pointer(0x2300, 0x2100);
    f.Pointer(0x2304, 0x1100);
    f.Pointer(0x2308, 0x1180);
    const cameraunlock::memory::pe::Image image = f.Open();
    const cameraunlock::memory::pe::Rtti rtti(image);
    CHECK(rtti.Count() == 1);
    CHECK(rtti.VtableAt(name, 0) == 0x2304u);
    CHECK(rtti.Slot(0x2304, 1) == 0x1180u);
    CHECK(Throws([&] { rtti.VtableAt(name, 4); }));
}

// A class with a base 0xF0 into it, as its class hierarchy descriptor lists
// them: the base is found there, and refused when it is virtual or absent.
void TheBaseIsWhereTheHierarchySaysItSits() {
    Fixture f;
    const char derived[] = ".?AVCFixture@@";
    const char base[] = ".?AVCFixtureBase@N@@";
    std::memcpy(f.data.data() + 0x3008, derived, sizeof derived);
    std::memcpy(f.data.data() + 0x3108, base, sizeof base);
    for (const auto& [col, td, chd] : {std::tuple{0x2100u, 0x3000u, 0x2200u}, std::tuple{0x2120u, 0x3100u, 0x2300u}}) {
        f.Put(col, std::uint32_t{0});
        f.Pointer(col + 12, td);
        f.Pointer(col + 16, chd);
    }
    f.Put(0x2208, std::uint32_t{2});
    f.Pointer(0x220C, 0x2240);
    f.Pointer(0x2240, 0x2260);
    f.Pointer(0x2244, 0x2280);
    f.Pointer(0x2260, 0x3000);
    f.Put(0x226C, std::int32_t{-1});
    f.Pointer(0x2280, 0x3100);
    f.Put(0x2288, std::uint32_t{0xF0});
    f.Put(0x228C, std::int32_t{-1});
    {
        const cameraunlock::memory::pe::Image image = f.Open();
        const cameraunlock::memory::pe::Rtti rtti(image);
        CHECK(rtti.BaseAt(derived, base) == 0xF0u);
        CHECK(Throws([&] { rtti.BaseAt(base, derived); }));
    }
    f.Put(0x228C, std::int32_t{0});
    const cameraunlock::memory::pe::Image image = f.Open();
    const cameraunlock::memory::pe::Rtti rtti(image);
    CHECK(Throws([&] { rtti.BaseAt(derived, base); }));
}

// A ray cast at 0x1100 in the shape ReadHit reads: the hit taken from its
// fifth argument (or, with `hidden`, those bytes only inside a mov's
// immediate), a miss writing 1.0 at +0x10 and a zero x at +4, and a hit's
// copy of the normal to +4 and the fraction to +`copiedFraction`.
cameraunlock::memory::pe::Image CastImage(Fixture& f, bool hidden, std::uint8_t copiedFraction) {
    f.Put(0x2000, 1.0f);
    std::vector<std::uint8_t> c = {0x53, 0x8B, 0xDC};  // push ebx; mov ebx, esp
    if (hidden) c.insert(c.end(), {0xB8, 0x8B, 0x7B, 0x14, 0x00});  // mov eax, 0x147B8B
    else c.insert(c.end(), {0x8B, 0x7B, 0x14});                     // mov edi, [ebx+0x14]
    c.insert(c.end(), {0xF3, 0x0F, 0x10, 0x05});                     // movss xmm0, [1.0]
    const std::uint32_t one = Fixture::kBase + 0x2000;
    for (int k = 0; k < 4; ++k) c.push_back(static_cast<std::uint8_t>(one >> (8 * k)));
    c.insert(c.end(), {0x0F, 0x57, 0xC9,                             // xorps xmm1, xmm1
                       0x89, 0x07,                                   // mov [edi], eax
                       0xF3, 0x0F, 0x11, 0x47, 0x10,                 // movss [edi+0x10], xmm0
                       0xF3, 0x0F, 0x11, 0x4F, 0x04});               // movss [edi+4], xmm1
    c.insert(c.end(), {0x89, 0x07,                                   // mov [edi], eax
                       0xD9, 0x46, 0x20,                             // fld dword [esi+0x20]
                       0xB0, 0x01,                                   // mov al, 1
                       0xD9, 0x5F, 0x04,                             // fstp dword [edi+4]
                       0xD9, 0x46, 0x24,                             // fld dword [esi+0x24]
                       0xD9, 0x5F, 0x08,                             // fstp dword [edi+8]
                       0xD9, 0x46, 0x28,                             // fld dword [esi+0x28]
                       0xD9, 0x5F, 0x0C,                             // fstp dword [edi+0xC]
                       0xD9, 0x46, 0x30,                             // fld dword [esi+0x30]
                       0xD9, 0x5F, copiedFraction,                   // fstp dword [edi+copiedFraction]
                       0xC3});                                       // ret
    std::copy(c.begin(), c.end(), f.data.begin() + 0x1100);
    return f.Open();
}

void TheHitsFractionAndNormalAreReadOffTheCast() {
    Fixture f;
    const cameraunlock::memory::pe::Image image = CastImage(f, false, 0x10);
    found::Ray r;
    r.cast = 0x1100;
    found::ReadHit(image, r);
    CHECK(r.fraction == 0x10 && r.normal == 4);
}

void ACopyThatDisagreesWithTheMissLeavesTheNormalOut() {
    Fixture f;
    const cameraunlock::memory::pe::Image image = CastImage(f, false, 0x14);
    found::Ray r;
    r.cast = 0x1100;
    found::ReadHit(image, r);
    CHECK(r.fraction == 0x10 && !r.normal && !r.normalWhy.empty());
}

void TheHitsArgumentInsideAnotherInstructionIsNotIt() {
    Fixture f;
    const cameraunlock::memory::pe::Image image = CastImage(f, true, 0x10);
    found::Ray r;
    r.cast = 0x1100;
    CHECK(Throws([&] { found::ReadHit(image, r); }));
}

const char* const kHead = "schema = 1\n[game]\nname = \"x\"\nexe = \"x.exe\"\nengine = \"avalanche2\"\nanticheat = []\n";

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

// Each exe in AVALANCHE2_GAME_EXES (;-separated) is read as the backend reads
// the game and must give what Steam build 0x4C1B5791 (buildid 251893) gave
// when the values were fixed in the source.
void InstalledGame() {
    const char* list = std::getenv("AVALANCHE2_GAME_EXES");
    if (!list || !*list) {
        std::printf("AVALANCHE2_GAME_EXES not set: no installed exe read\n");
        return;
    }
    const std::string all = list;
    for (std::size_t at = 0; at <= all.size();) {
        const std::size_t end = std::min(all.find(';', at), all.size());
        const std::string path = all.substr(at, end - at);
        at = end + 1;
        if (path.empty()) continue;
        const std::vector<std::uint8_t> bytes = tools::LaidOut(tools::ReadAll(std::wstring(path.begin(), path.end())));
        const IMAGE_NT_HEADERS32* nt = tools::Headers(bytes);
        const cameraunlock::memory::pe::Image image(bytes.data(), nt->OptionalHeader.ImageBase);
        const cameraunlock::memory::pe::Rtti rtti(image);
        const found::Found f = found::Discover(image, rtti);
        std::printf("%s: timestamp %08lX\n", path.c_str(), nt->FileHeader.TimeDateStamp);
        CHECK(nt->FileHeader.TimeDateStamp == 0x4C1B5791);
        CHECK(f.ray.value && f.ray.value->normal == 0x4 && f.ray.value->fraction == 0x10);
        CHECK(f.body.value && f.body.value->characterBase == 0xF0 && f.body.value->quaternion == 0x10 && f.body.value->scale == 0x20);
        CHECK(f.body.value && f.body.value->stride == 0x30 && f.body.value->translation == 0 && f.body.value->stale == 2 && f.body.value->root == 0xFFFF);
        CHECK(f.camera.slot == 0xB21ED8 + 4);
        CHECK(f.head.value && f.lookAt.value && f.lookAt.value->solveSlot == 0xB248EC + 4);
        CHECK(f.body.value && f.body.value->onFootSlot == 0xAC2470 + 6 * 4);
        CHECK(f.crosshair.value && f.crosshair.value->notifySlots.size() >= 1 && f.crosshair.value->notify == 0x6BAE70);
        if (!f.head.value) std::printf("head: %s\n", f.head.why.c_str());
        if (!f.lookAt.value) std::printf("look-at: %s\n", f.lookAt.why.c_str());
        if (!f.crosshair.value) std::printf("crosshair: %s\n", f.crosshair.why.c_str());
        if (!f.ray.value) std::printf("ray: %s\n", f.ray.why.c_str());
        if (!f.body.value) std::printf("body: %s\n", f.body.why.c_str());
    }
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "avalanche2_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("TheTransformTurnsTheSameAxes", [] { TheTransformTurnsTheSameAxes(); });
    uht::test::Run("TheGamesOwnRowsAreATransform", [] { TheGamesOwnRowsAreATransform(); });
    uht::test::Run("TheSignsAreTheSharedFramesOwn", [] { TheSignsAreTheSharedFramesOwn(); });
    uht::test::Run("TheHeadTurnsTheGamesCameraTheRightWay", [] { TheHeadTurnsTheGamesCameraTheRightWay(); });
    uht::test::Run("PointsGoBothWays", [] { PointsGoBothWays(); });
    uht::test::Run("TheEyeOffsetFollowsTheHeading", [] { TheEyeOffsetFollowsTheHeading(); });
    uht::test::Run("TheImageIsReadAsTheLoaderLaysItOut", [] { TheImageIsReadAsTheLoaderLaysItOut(); });
    uht::test::Run("TheRttiIsReadByName", [] { TheRttiIsReadByName(); });
    uht::test::Run("TheBaseIsWhereTheHierarchySaysItSits", [] { TheBaseIsWhereTheHierarchySaysItSits(); });
    uht::test::Run("TheHitsFractionAndNormalAreReadOffTheCast", [] { TheHitsFractionAndNormalAreReadOffTheCast(); });
    uht::test::Run("ACopyThatDisagreesWithTheMissLeavesTheNormalOut", [] { ACopyThatDisagreesWithTheMissLeavesTheNormalOut(); });
    uht::test::Run("TheHitsArgumentInsideAnotherInstructionIsNotIt", [] { TheHitsArgumentInsideAnotherInstructionIsNotIt(); });
    uht::test::Run("TheProfileReadsFirstPerson", [] { TheProfileReadsFirstPerson(); });
    uht::test::Run("TheProfileRefusesWhatItCannotRead", [] { TheProfileRefusesWhatItCannotRead(); });
    uht::test::Run("InstalledGame", [] { InstalledGame(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
