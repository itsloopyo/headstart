// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "check.h"
#include "discover.h"
#include "head_hide.h"
#include "held.h"
#include <cameraunlock/memory/pe_image.h>
#include "resources.h"
#include "odyssey_math.h"
#include "profile.h"

using namespace uht::odyssey;
using uht::kPi;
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
bool Same(const V3& a, const V3& b, double tol = 1e-9) { return Near(a.x, b.x, tol) && Near(a.y, b.y, tol) && Near(a.z, b.z, tol); }

Quat AxisAngle(double x, double y, double z, double deg) {
    const double h = deg * kDegToRad / 2, n = std::sqrt(x * x + y * y + z * z);
    return {std::cos(h), x / n * std::sin(h), y / n * std::sin(h), z / n * std::sin(h)};
}

// The same turn: q and -q are one rotation.
bool SameTurn(const Quat& a, const Quat& b) {
    const double dot = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    return Near(std::fabs(dot), 1.0, 1e-9);
}

const Quat kCases[] = {
    AxisAngle(1, 0, 0, 90),                                // level, facing +Y
    Mul(AxisAngle(0, 0, 1, 40), AxisAngle(1, 0, 0, 90)),   // level, turned left 40 about world up
    Mul(AxisAngle(0, 0, 1, -130), AxisAngle(1, 0, 0, 70)), // looking down 20, turned right 130
    Mul(AxisAngle(0, 1, 0, 15), AxisAngle(1, 0, 0, 110)),  // looking up 20, rolled
    AxisAngle(0.3, -0.5, 0.8, 75),
};

// The orientation turned into the shared frame points its forward, right and
// up where the camera's own axes are, swapped into the shared frame.
void TheOrientationTurnsTheSameAxes() {
    for (const Quat& q : kCases) {
        const Axes a = AxesOf(q);
        const Rot shared = ToSharedRot(q);
        CHECK(Same(ToSharedDirection(a.forward), SharedAxis(shared, 1, 0, 0)));
        CHECK(Same(ToSharedDirection(a.right), SharedAxis(shared, 0, 1, 0)));
        CHECK(Same(ToSharedDirection(a.up), SharedAxis(shared, 0, 0, 1)));
        CHECK(SameTurn(FromSharedRot(shared), q));
    }
}

// The signs seen in the game (rig run k2): a camera level and facing +Y is
// the shared frame's neutral view, turning it left about Z up is a negative
// shared yaw, and tipping its forward up is a positive pitch.
void TheSignsAreTheGamesOwn() {
    const Quat level = AxisAngle(1, 0, 0, 90);
    CHECK(Same(AxesOf(level).forward, {0, 1, 0}));
    const Rot r = ToSharedRot(level);
    CHECK(Near(r.pitch, 0, 1e-9) && Near(r.yaw, 0, 1e-9) && Near(r.roll, 0, 1e-9));
    CHECK(Near(ToSharedRot(Mul(AxisAngle(0, 0, 1, 30), level)).yaw, -30, 1e-9));
    CHECK(Near(ToSharedRot(AxisAngle(1, 0, 0, 115)).pitch, 25, 1e-9));
    // The shared yaw turns right: forward goes from +Y towards +X.
    const Quat right = FromSharedRot({0, 30, 0});
    CHECK(AxesOf(right).forward.x > 0.49);
}

void PointsGoBothWays() {
    const V3 p{1.5, -2.25, 3.0};
    const Vec3 s = ToSharedPoint(p);
    CHECK(Near(s.x, -225) && Near(s.y, 150) && Near(s.z, 300));
    CHECK(Same(FromSharedPoint(s), p));
}

// What the draw keeps of its pose, in the clean camera's frame (view.cpp's
// Drawn), puts the same pose back on that camera, and moves with it when the
// camera moves.
void TheDrawnPoseRidesTheCamera() {
    const Quat clean = kCases[2];
    const Quat posed = Mul(clean, AxisAngle(0, 1, 0, -25));
    const V3 cleanAt{4, 5, 1.6}, posedAt = Add(cleanAt, Turn(clean, {0.1, 0, -0.05}));
    const Quat turn = Mul(Conj(clean), posed);
    const V3 offset = Turn(Conj(clean), Sub(posedAt, cleanAt));
    CHECK(SameTurn(Mul(clean, turn), posed));
    CHECK(Same(Add(cleanAt, Turn(clean, offset)), posedAt));
    CHECK(Same(offset, {0.1, 0, -0.05}));
    // The camera turned 10 degrees left since the draw: the head's turn goes with it.
    const Quat moved = Mul(AxisAngle(0, 0, 1, 10), clean);
    CHECK(SameTurn(Mul(moved, turn), Mul(AxisAngle(0, 0, 1, 10), posed)));
}

void TheEyeOffsetFollowsTheHeading() {
    const double ahead[3] = {0, 0, 1};
    const V3 a = AlongHeading({0, 0, 0}, {0, 1, -0.5}, ahead);
    CHECK(Same(a, {0, 1, 0}));
    const double right[3] = {1, 0.2, 0};
    const V3 b = AlongHeading({1, 1, 1}, {0, 1, 0}, right);
    CHECK(Same(b, {2, 1, 1.2}));
}

// A model faces its +Y; the shared yaw of that heading turns a camera to face
// the same way (the head's look-at point is laid along it).
void AModelsHeadingIsASharedYaw() {
    for (const double deg : {-81.9, 0.0, 30.0, 170.0}) {
        const V3 facing = Turn(AxisAngle(0, 0, 1, deg), {0, 1, 0});
        const Rot body{0, std::atan2(facing.x, facing.y) / kDegToRad, 0};
        CHECK(Same(AxesOf(FromSharedRot(body)).forward, facing));
    }
}

// A hand-made 32-bit image: headers, .text at 0x1000, .rdata at 0x2000 and
// .data at 0x3000, each 0x1000 long.
struct Fixture {
    static constexpr std::uint32_t kBase = 0x400000;
    std::vector<std::uint8_t> data = std::vector<std::uint8_t>(0x4000);
    IMAGE_NT_HEADERS32 nt{};
    Fixture() {
        IMAGE_DOS_HEADER dos{};
        dos.e_magic = IMAGE_DOS_SIGNATURE;
        dos.e_lfanew = 0x80;
        Put(0, dos);
        nt.Signature = IMAGE_NT_SIGNATURE;
        nt.FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
        nt.FileHeader.NumberOfSections = 3;
        nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER32);
        nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
        nt.OptionalHeader.SizeOfImage = static_cast<DWORD>(data.size());
        nt.OptionalHeader.ImageBase = kBase;
        nt.OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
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
    void Text(std::size_t at, const char* text) { std::memcpy(data.data() + at, text, std::strlen(text) + 1); }
    void Call(std::uint32_t at, std::uint32_t target) {
        Code(at, {0xE8});
        Put(at + 1, static_cast<std::int32_t>(target - (at + 5)));
    }
    // An import directory at .rdata 0x2800 naming `function` from `dll`.
    void Import(const char* dll, const char* function) {
        nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT] = {0x2800, 2 * sizeof(IMAGE_IMPORT_DESCRIPTOR)};
        Put(0x80, nt);
        IMAGE_IMPORT_DESCRIPTOR d{};
        d.OriginalFirstThunk = 0x2880;
        d.FirstThunk = 0x2900;
        d.Name = 0x2980;
        Put(0x2800, d);
        Put(0x2880, std::uint32_t{0x29A0});
        Put(0x2884, std::uint32_t{IMAGE_ORDINAL_FLAG32 | 7});
        Put(0x2888, std::uint32_t{0x29C0});
        Put(0x2900, std::uint32_t{0x77001000});  // the loader's address, not a name
        Put(0x2908, std::uint32_t{0x77002000});
        Text(0x2980, dll);
        Text(0x29A2, "glOther");
        Text(0x29C2, function);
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
    CHECK(cameraunlock::memory::pe::Find(image, 0x1000, 0x1000, cameraunlock::memory::pe::Pattern("CC CC")) == 0x1000u);
    CHECK(cameraunlock::memory::pe::FindLast(image, 0x1000, 0x10, cameraunlock::memory::pe::Pattern("CC CC")) == 0x100Eu);
    CHECK(Throws([] { cameraunlock::memory::pe::Pattern("?? 8B"); }));
    CHECK(Throws([] { cameraunlock::memory::pe::Pattern("8B 4"); }));
    std::vector<std::uint8_t> bad(f.data);
    bad[0] = 0;
    CHECK(Throws([&] { cameraunlock::memory::pe::Image(bad.data(), Fixture::kBase); }));
}

void CallsAndPushesAreFoundByTarget() {
    Fixture f;
    f.Call(0x1100, 0x1800);
    f.Call(0x1200, 0x1800);
    f.Call(0x1300, 0x1840);
    f.Code(0x1400, {0x68});
    f.Pointer(0x1401, 0x2100);
    const cameraunlock::memory::pe::Image image = f.Open();
    const std::vector<std::uint32_t> calls = cameraunlock::memory::pe::CallsTo(image, 0x1800);
    CHECK(calls.size() == 2 && calls[0] == 0x1100u && calls[1] == 0x1200u);
    const std::vector<std::uint32_t> targets = cameraunlock::memory::pe::CallTargetsIn(image, 0x1800, 0x80);
    CHECK(targets.size() == 2 && targets[0] == 0x1800u && targets[1] == 0x1840u);
    const std::vector<std::uint32_t> pushes = cameraunlock::memory::pe::Pushes(image, 0x2100);
    CHECK(pushes.size() == 1 && pushes[0] == 0x1400u);
}

// A string is found only where it stands alone and only once.
void AStringIsFoundOnce() {
    Fixture f;
    f.Text(0x2101, "CExoInput error");
    f.Text(0x2201, "xCExoInput error");
    CHECK(cameraunlock::memory::pe::UniqueString(f.Open(), "CExoInput error") == 0x2101u);
    f.Text(0x2301, "CExoInput error");
    CHECK(!cameraunlock::memory::pe::UniqueString(f.Open(), "CExoInput error").has_value());
}

// An import is found by name through the lookup table, which the loader
// leaves alone, past an import by ordinal; the DLL's name in any case.
void AnImportIsFoundByName() {
    Fixture f;
    f.Import("GLU32.dll", "gluPerspective");
    const cameraunlock::memory::pe::Image image = f.Open();
    CHECK(cameraunlock::memory::pe::ImportSlot(image, "glu32.DLL", "gluPerspective") == 0x2908u);
    CHECK(!cameraunlock::memory::pe::ImportSlot(image, "GLU32.dll", "gluLookAt").has_value());
    CHECK(!cameraunlock::memory::pe::ImportSlot(image, "OPENGL32.dll", "gluPerspective").has_value());
}

// The head look-at in the shapes FindHead matches: the look-at called after
// "hturn_g" is pushed, its stop, the vtable holding both, the controller it
// builds, that controller's stop flag and the call its update makes on the
// target node, and the walk over attached models.
void TheHeadLookAtIsFoundFromItsCalls() {
    const auto build = [](bool flagStop) {
        Fixture f;
        f.Text(0x2100, "hturn_g");
        f.Code(0x1100, {0x68});  // push "hturn_g"
        f.Pointer(0x1101, 0x2100);
        f.Code(0x1110, {0x8B, 0xCB,                           // mov ecx, ebx
                        0xFF, 0x96, 0x00, 0x01, 0x00, 0x00});  // call [esi+0x100]
        f.Code(0x1200, {0x8B, 0x89, 0x04, 0x01, 0x00, 0x00,    // mov ecx, [ecx+0x104]
                        0x85, 0xC9,                            // test ecx, ecx
                        0x74, 0x05,                            // je +5
                        0x8B, 0x01,                            // mov eax, [ecx]
                        0xFF, 0x60, 0x08});                    // jmp [eax+8]
        f.Code(0x1300, {0x8B, 0x86, 0x04, 0x01, 0x00, 0x00});  // mov eax, [esi+0x104]
        f.Code(0x1320, {0x52,                                  // push edx
                        0x8B, 0xC8});                          // mov ecx, eax
        f.Call(0x1323, 0x1400);
        f.Code(0x1400, {0xC7, 0x06});  // mov dword [esi], vtable
        f.Pointer(0x1402, 0x2400);
        f.Pointer(0x2200 + 0x100, 0x1300);
        f.Pointer(0x2200 + 0x104, 0x1200);
        f.Pointer(0x2408, 0x1500);
        f.Pointer(0x240C, 0x1600);
        if (flagStop)
            f.Code(0x1500, {0xC6, 0x41, 0x08, 0x01,  // mov byte [ecx+8], 1
                            0xC3});                  // ret
        f.Code(0x1600, {0x8B, 0x4E, 0x10,                            // mov ecx, [esi+0x10]
                        0x83, 0xC4, 0x0C,                            // add esp, 0xC
                        0x8D, 0x84, 0x24, 0x20, 0x00, 0x00, 0x00});  // lea eax, [esp+0x20]
        f.Code(0x1640, {0x8B, 0x11,          // mov edx, [ecx]
                        0x50,                // push eax
                        0xFF, 0x52, 0x14});  // call [edx+0x14]
        f.Code(0x1700, {0x8B, 0x8E, 0x00, 0x02, 0x00, 0x00,  // mov ecx, [esi+0x200]
                        0x8B, 0x0C, 0xB9,                    // mov ecx, [ecx+edi*4]
                        0x8B, 0x86, 0x08, 0x02, 0x00, 0x00,  // mov eax, [esi+0x208]
                        0x8B, 0x11,                          // mov edx, [ecx]
                        0x6A, 0x00,                          // push 0
                        0x50,                                // push eax
                        0xFF, 0x92, 0x40, 0x00, 0x00, 0x00,  // call [edx+0x40]
                        0x8B, 0x86, 0x04, 0x02, 0x00, 0x00,  // mov eax, [esi+0x204]
                        0x47,                                // inc edi
                        0x3B, 0xF8});                        // cmp edi, eax
        return f;
    };
    const Fixture f = build(true);
    const found::Head h = found::FindHead(f.Open());
    CHECK(h.lookAt == 0x100u && h.builder == 0x1300u && h.controllerInModel == 0x104u && h.controllerVtable == 0x2400u);
    CHECK(h.stoppedInController == 8u && h.targetInController == 0x10u && h.nodeWorld == 0x14u);
    CHECK(h.children == 0x200u && h.childCount == 0x204u);
    const Fixture noFlag = build(false);
    CHECK(Throws([&] { found::FindHead(noFlag.Open()); }));
}

// A model's parts in the shapes FindParts matches: two lookups of
// "cutscenedummy" from the root part (one with `sub esp` between), the find
// by name reading a part's node and walking its children, and the render
// queues setting a part up and drawing it, the registers either way round.
void TheModelPartsAreFoundFromTheirCode() {
    const auto build = [](std::uint8_t otherRoot, std::uint8_t otherDraw) {
        Fixture f;
        f.Put(0x20FC, 6.2831855f);  // the float the game keeps straight before the name
        f.Text(0x2100, "cutscenedummy");
        f.Code(0x1100, {0x8B, 0x41, 0x6C,                 // mov eax, [ecx+0x6C]
                        0x83, 0xEC, 0x1C,                 // sub esp, 0x1C
                        0x68});                           // push "cutscenedummy"
        f.Pointer(0x1107, 0x2100);
        f.Code(0x110B, {0x50});  // push eax
        f.Call(0x110C, 0x1800);
        f.Code(0x1200, {0x8B, 0x4E, otherRoot,  // mov ecx, [esi+root]
                        0x68});                 // push "cutscenedummy"
        f.Pointer(0x1204, 0x2100);
        f.Code(0x1208, {0x51});  // push ecx
        f.Call(0x1209, 0x1800);
        f.Code(0x1810, {0x8B, 0x4F, 0x04,  // mov ecx, [edi+4]
                        0x55});            // push ebp
        f.Call(0x1814, 0x1C00);
        f.Code(0x1830, {0x8B, 0x4F, 0x34,                    // mov ecx, [edi+0x34]
                        0x33, 0xC0,                          // xor eax, eax
                        0x85, 0xC9,                          // test ecx, ecx
                        0x89, 0x44, 0x24, 0x3C,              // mov [esp+0x3C], eax
                        0x0F, 0x8E, 0x00, 0x01, 0x00, 0x00,  // jle
                        0x8B, 0x4F, 0x30,                    // mov ecx, [edi+0x30]
                        0x8B, 0x34, 0x81});                  // mov esi, [ecx+eax*4]
        f.Code(0x1900, {0x8B, 0x16, 0x8B, 0xCE, 0xFF, 0x52, 0x60,                    // mov edx, [esi]; mov ecx, esi; call [edx+0x60]
                        0x8B, 0x06, 0x6A, 0x00, 0x8B, 0xCE, 0xFF, 0x50, 0x64});    // mov eax, [esi]; push 0; mov ecx, esi; call [eax+0x64]
        f.Code(0x1940, {0x8B, 0x06, 0x8B, 0xCE, 0xFF, 0x50, static_cast<std::uint8_t>(otherDraw - 4),
                        0x8B, 0x16, 0x6A, 0x00, 0x8B, 0xCE, 0xFF, 0x52, otherDraw});
        return f;
    };
    const Fixture f = build(0x6C, 0x64);
    const found::Parts p = found::FindParts(f.Open());
    CHECK(p.root == 0x6Cu && p.node == 4u && p.children == 0x30u && p.childCount == 0x34u && p.draw == 0x64u);
    const Fixture otherRoot = build(0x70, 0x64);
    CHECK(Throws([&] { found::FindParts(otherRoot.Open()); }));
    const Fixture otherDraw = build(0x6C, 0x68);
    CHECK(Throws([&] { found::FindParts(otherDraw.Open()); }));
}

// The camera's update in the shape FindMousePitch matches (Steam build
// 4143502's bytes at +0x1F5E92, its calls moved into the fixture): the turn
// is called with the getter's second value, which is the input's second float.
void TheMousePitchIsFoundFromTheCamerasUpdate() {
    const auto build = [](std::uint8_t turnedBy, std::uint8_t secondField) {
        Fixture f;
        f.Code(0x1100, {0x8D, 0x4C, 0x24, 0x18, 0x51, 0x8B, 0x0D, 0xE4, 0x39, 0x7A, 0x00, 0x8D, 0x54, 0x24, 0x20, 0x52,
                        0xC7, 0x44, 0x24, 0x24, 0x00, 0x00, 0x00, 0x00, 0xC7, 0x44, 0x24, 0x20, 0x00, 0x00, 0x00, 0x00});
        f.Call(0x1120, 0x1400);
        f.Code(0x1125, {0x8B, 0x1D, 0xA4, 0x22, 0x7A, 0x00, 0x33, 0xC0, 0x85, 0xDB, 0x0F, 0x95, 0xC0, 0x51, 0x8B, 0x4E, 0x18,
                        0x8D, 0x44, 0x00, 0xFF, 0x89, 0x44, 0x24, 0x18, 0xDB, 0x44, 0x24, 0x18, 0xD9, 0x44, 0x24, turnedBy,
                        0xD8, 0x4C, 0x24, 0x24, 0xDE, 0xC9, 0xD9, 0x1C, 0x24});
        f.Call(0x114F, 0x1600);
        f.Code(0x1400, {0x8B, 0x49, 0x04});
        f.Code(0x1403, {0xE9});
        f.Put(0x1404, static_cast<std::int32_t>(0x1500 - 0x1408));
        f.Code(0x1500, {0x8B, 0x81, 0xA0, 0x03, 0x00, 0x00, 0x8B, 0x54, 0x24, 0x04, 0x89, 0x02, 0x8B, 0x81, secondField, 0x03, 0x00, 0x00,
                        0x8B, 0x4C, 0x24, 0x08, 0x89, 0x01, 0xC2, 0x08, 0x00});
        return f;
    };
    CHECK(found::FindMousePitch(build(0x1C, 0xA4).Open()) == 0x1600u);
    const Fixture sideways = build(0x20, 0xA4);
    CHECK(Throws([&] { found::FindMousePitch(sideways.Open()); }));
    const Fixture apart = build(0x1C, 0xA8);
    CHECK(Throws([&] { found::FindMousePitch(apart.Open()); }));
}

// The mouse pitches the view up and down, and stops at the limit without
// winding up past it.
void TheMousePitchStopsShortOfStraightUpAndDown() {
    CHECK(Near(MousePitched(0, 24.85), 24.85));
    CHECK(Near(MousePitched(10, -30), -20));
    CHECK(Near(MousePitched(70, 24.85), kMostMousePitchDeg));
    CHECK(Near(MousePitched(-75, -24.85), -kMostMousePitchDeg));
    CHECK(Near(MousePitched(MousePitched(70, 500), -10), kMostMousePitchDeg - 10));
}

// From the eye the head is always left out; flying in or out, only once the
// camera is close enough to be inside it.
void TheHeadIsHiddenFromTheEyeAndCloseToIt() {
    CHECK(head_hide::Hidden(true, false, std::nullopt));
    CHECK(head_hide::Hidden(false, true, 0.2));
    CHECK(!head_hide::Hidden(false, true, 0.5));
    CHECK(!head_hide::Hidden(false, true, std::nullopt));
    CHECK(!head_hide::Hidden(false, false, 0.1));
}

// A part in memory as the backend reads one: its vtable, its node, its
// children and their count.
struct FakePart {
    std::uintptr_t vtable = 0;
    std::uintptr_t node = 0;
    std::uintptr_t children = 0;
    int count = 0;
};
constexpr found::Parts kFakeParts{0x10, 4, 8, 12, 0x64};

// The mesh parts are collected depth first from the root part, past dummies
// and empty child slots; a tree that does not read leaves the list as it was.
void AModelsMeshPartsAreWalkedFromItsRoot() {
    std::uint16_t dummy = 0x1, mesh = 0x21, skin = 0x61;
    FakePart root, meshPart, inner, skinPart;
    root.node = reinterpret_cast<std::uintptr_t>(&dummy);
    meshPart.node = reinterpret_cast<std::uintptr_t>(&mesh);
    inner.node = reinterpret_cast<std::uintptr_t>(&dummy);
    skinPart.node = reinterpret_cast<std::uintptr_t>(&skin);
    std::uintptr_t rootChildren[] = {reinterpret_cast<std::uintptr_t>(&meshPart), reinterpret_cast<std::uintptr_t>(&inner), 0};
    root.children = reinterpret_cast<std::uintptr_t>(rootChildren);
    root.count = 3;
    std::uintptr_t innerChildren[] = {reinterpret_cast<std::uintptr_t>(&skinPart)};
    inner.children = reinterpret_cast<std::uintptr_t>(innerChildren);
    inner.count = 1;
    std::uintptr_t model[8] = {};
    model[kFakeParts.root / 4] = reinterpret_cast<std::uintptr_t>(&root);
    const auto at = [](const FakePart& part) { return reinterpret_cast<std::uintptr_t>(&part); };
    std::vector<std::uintptr_t> parts;
    CHECK(head_hide::MeshParts(kFakeParts, reinterpret_cast<std::uintptr_t>(model), parts));
    CHECK(parts.size() == 2 && parts[0] == at(meshPart) && parts[1] == at(skinPart));
    inner.count = 100000;
    parts = {7};
    CHECK(!head_hide::MeshParts(kFakeParts, reinterpret_cast<std::uintptr_t>(model), parts));
    CHECK(parts.size() == 1 && parts[0] == 7u);
    inner.count = 1;
    model[kFakeParts.root / 4] = 0;
    CHECK(!head_hide::MeshParts(kFakeParts, reinterpret_cast<std::uintptr_t>(model), parts));
}

// A skipped part draws through a copy of its vtable whose draw does nothing
// and every other slot is its own, a slot outside the code included, until
// Restore puts its vtable back; a part whose vtable changed since is left
// alone, and a vtable whose draw is not code swaps nothing.
void ASkippedPartDrawsNothingUntilRestored() {
    const auto inCode = [](std::uintptr_t fn) { return fn >= 0x401000 && fn < 0x402000; };
    std::uintptr_t vtable[64] = {}, shortVtable[64] = {};
    for (std::uintptr_t i = 0; i < 40; ++i) vtable[i] = 0x401000 + 0x10 * i;
    vtable[30] = 0x9999;
    for (std::uintptr_t i = 0; i < 20; ++i) shortVtable[i] = 0x401000 + 0x10 * i;
    const std::uintptr_t own = reinterpret_cast<std::uintptr_t>(vtable);
    FakePart a, b, c;
    a.vtable = b.vtable = own;
    c.vtable = reinterpret_cast<std::uintptr_t>(shortVtable);
    const auto at = [](const FakePart& part) { return reinterpret_cast<std::uintptr_t>(&part); };
    head_hide::Skipper skipper(kFakeParts.draw, inCode);
    const char* why = nullptr;
    CHECK(skipper.Skip({at(a), at(b), at(a)}, why));
    CHECK(a.vtable != own && a.vtable == b.vtable);
    const auto* copy = reinterpret_cast<const std::uintptr_t*>(a.vtable);
    CHECK(copy[0x64 / 4] == reinterpret_cast<std::uintptr_t>(&head_hide::SkipDraw));
    CHECK(copy[0x60 / 4] == vtable[0x60 / 4] && copy[0x5C / 4] == vtable[0x5C / 4] && copy[30] == 0x9999u && copy[39] == vtable[39]);
    reinterpret_cast<void(__fastcall*)(void*, void*, std::uint32_t)>(copy[0x64 / 4])(&a, nullptr, 0);
    const std::uintptr_t rebuilt = 0x1234;
    b.vtable = rebuilt;
    skipper.Restore();
    CHECK(a.vtable == own && b.vtable == rebuilt);
    b.vtable = own;
    CHECK(!skipper.Skip({at(a), at(c)}, why) && why != nullptr);
    CHECK(a.vtable == own && c.vtable == reinterpret_cast<std::uintptr_t>(shortVtable));
    skipper.Restore();
    CHECK(skipper.Skip({at(b)}, why) && b.vtable == reinterpret_cast<std::uintptr_t>(copy));
    skipper.Restore();
    CHECK(b.vtable == own);
}

// A binary 2DA with the columns `key` and `name`, and a row per label.
std::vector<std::uint8_t> TwoDa(const std::vector<std::pair<std::string, std::string>>& rows) {
    std::string text = "2DA V2.b\nkey\tname\t";
    text.push_back('\0');
    const std::uint32_t count = static_cast<std::uint32_t>(rows.size());
    text.append(reinterpret_cast<const char*>(&count), 4);
    for (const auto& r : rows) text += r.first + "\t";
    std::string data = "x";
    data.push_back('\0');
    std::vector<std::uint16_t> offsets;
    for (const auto& r : rows) {
        offsets.push_back(0);
        offsets.push_back(static_cast<std::uint16_t>(data.size()));
        data += r.second;
        data.push_back('\0');
    }
    for (const std::uint16_t o : offsets) text.append(reinterpret_cast<const char*>(&o), 2);
    const std::uint16_t size = static_cast<std::uint16_t>(data.size());
    text.append(reinterpret_cast<const char*>(&size), 2);
    text += data;
    return {text.begin(), text.end()};
}

// keymap.2da's actions are the numbers in their rows' labels, the two rows
// of a pair sharing one ("action153a/b"). The numbers are the test's own.
void KeymapActionsAreTheNumbersInTheirLabels() {
    const std::vector<resources::Row> rows = resources::ParseRows(TwoDa({{"action150a", "ActionUp"},
                                                                  {"action153a", "ActionLeft"},
                                                                  {"action153b", "ActionRight"},
                                                                  {"action157a", "CameraRotateLeft"},
                                                                  {"action157b", "CameraRotateRight"}}));
    CHECK(rows.size() == 5 && rows[1].label == "action153a" && rows[1].name == "ActionLeft");
    CHECK(resources::PairAction(rows, "ActionLeft", "ActionRight") == 153);
    CHECK(resources::PairAction(rows, "CameraRotateLeft", "CameraRotateRight") == 157);
    CHECK(Throws([&] { resources::PairAction(rows, "ActionLeft", "CameraRotateRight"); }));
    CHECK(Throws([&] { resources::PairAction(rows, "ActionLeft", "ArrowLeft"); }));
    CHECK(Throws([&] {
        resources::PairAction(resources::ParseRows(TwoDa({{"action153a", "ActionLeft"}, {"action154a", "ActionLeft"}, {"action153b", "ActionRight"}})),
                           "ActionLeft", "ActionRight");
    }));
    CHECK(Throws([] { resources::ParseRows({'2', 'D', 'A', ' ', 'V', '2', '.', '0', '\n'}); }));
}

// Integer constants declared `int NAME = value;`, with decoys around them.
// The values are the test's own.
void ScriptConstantsAreReadFromTheirDeclarations() {
    const std::string text =
        "// OBJECT_TYPE_DOOR is a door\n"
        "int OBJECT_TYPE_CREATURE =  3;\n"
        "int  OBJECT_TYPE_DOOR\t= 11;\n"
        "int OBJECT_TYPE_DOOR_LOCKED = 99;\n"
        "int Lookup(int nType = OBJECT_TYPE_DOOR);\n"
        "int OBJECT_TYPE_NEGATIVE = -3;\n"
        "// int OBJECT_TYPE_CREATURE = 5;\n"
        "/* int OBJECT_TYPE_DOOR = 6;\n"
        "   int OBJECT_TYPE_DOOR = 7; */\n";
    CHECK(resources::ScriptInteger(text, "OBJECT_TYPE_CREATURE") == 3);
    CHECK(resources::ScriptInteger(text, "OBJECT_TYPE_DOOR") == 11);
    CHECK(resources::ScriptInteger(text, "OBJECT_TYPE_NEGATIVE") == -3);
    CHECK(Throws([&] { resources::ScriptInteger(text, "OBJECT_TYPE_ITEM"); }));
    CHECK(Throws([&] { resources::ScriptInteger(text + "int OBJECT_TYPE_DOOR = 9;\n", "OBJECT_TYPE_DOOR"); }));
    CHECK(Throws([&] { resources::ScriptInteger("int OBJECT_TYPE_DOOR = 0x8;\n", "OBJECT_TYPE_DOOR"); }));
}

// A switch that turns the game's object kinds into script values: the kind
// less 3 indexes a table of cases, each `mov esi, value`, 0x7FFF for a kind
// with no script value. The kinds and values are the test's own.
void TheObjectTypesAreTheCasesOfTheScriptSwitch() {
    const auto build = [](bool doorTwice) {
        Fixture f;
        f.Code(0x1100, {0x0F, 0xB6, 0xC0,  // movzx eax, al
                        0x83, 0xC0, 0xFD,  // add eax, -3
                        0x83, 0xF8, 0x05,  // cmp eax, 5
                        0x77, 0x40,        // ja default
                        0xFF, 0x24, 0x85});  // jmp [eax*4 + table]
        f.Pointer(0x110E, 0x2400);
        // Kinds 3 to 8: creature 3, item 5, trigger 7, none, placeable 20, door 11.
        const std::uint32_t values[] = {3, 5, 7, 0x7FFF, 20, 11};
        for (std::uint32_t c = 0; c < 6; ++c) {
            const std::uint32_t at = 0x1200 + c * 8;
            f.Code(at, {0xBE});
            f.Put(at + 1, values[c]);
            f.Pointer(0x2400 + c * 4, at);
        }
        if (doorTwice) f.Put(0x1200 + 3 * 8 + 1, std::uint32_t{11});
        return f;
    };
    found::ScriptObjectTypes script;
    script.creature = 3;
    script.item = 5;
    script.door = 11;
    script.placeable = 20;
    const found::ObjectTypes t = found::FindObjectTypes(build(false).Open(), script);
    CHECK(t.item == 4 && t.placeable == 7 && t.door == 8);
    // Two kinds answer OBJECT_TYPE_DOOR: the door cannot be told.
    CHECK(Throws([&] { found::FindObjectTypes(build(true).Open(), script); }));
    // No case answers the value nwscript.nss gives.
    found::ScriptObjectTypes moved = script;
    moved.placeable = 40;
    CHECK(Throws([&] { found::FindObjectTypes(build(false).Open(), moved); }));
}

// Each keymap.2da column name is pushed, then its class's bit set in a mask:
// `push "ICPC"; ...; or dword [esi + 0x2c4], 1`.
void TheInputClassesAreTheBitsTheirColumnsSet() {
    const char* names[] = {"ICPC", "ICMiniGame", "ICPCGUI", "ICDialog", "ICFreeLook", "ICMovie"};
    const std::uint8_t order[] = {0, 1, 2, 3, 5, 4};
    const auto build = [&](bool twice) {
        Fixture f;
        for (std::uint32_t i = 0; i < 6; ++i) {
            const std::uint32_t text = 0x2100 + i * 0x10, code = 0x1100 + i * 0x40;
            f.Text(text, names[i]);
            f.Code(code, {0x68});
            f.Pointer(code + 1, text);
            f.Code(code + 5, {0x8D, 0x4C, 0x24, 0x24,                                    // lea ecx, [esp+0x24]
                              0x83, 0x8E, 0xC4, 0x02, 0x00, 0x00, std::uint8_t(1u << order[i])});  // or dword [esi+0x2c4], bit
        }
        if (twice) f.Code(0x1100 + 5 * 0x40 + 15, {0x01});
        return f;
    };
    const Fixture f = build(false);
    const found::InputClasses c = found::FindInputClasses(f.Open());
    CHECK(c.pc == 0 && c.miniGame == 1 && c.gui == 2 && c.dialog == 3 && c.freeLook == 5 && c.movie == 4);
    // ICMovie sets ICPC's bit: no class can be told.
    const Fixture same = build(true);
    CHECK(Throws([&] { found::FindInputClasses(same.Open()); }));
}

void TheSceneObjectsAreFoundFromTheirCode() {
    const auto build = [](bool turn) {
        Fixture f;
        f.Code(0x1100, {0x8B, 0x47, 0x64,        // mov eax, [edi+0x64]
                        0x33, 0xF6,              // xor esi, esi
                        0x85, 0xC0,              // test eax, eax
                        0x7E, 0x10,              // jle +0x10
                        0x8B, 0x5C, 0x24, 0x10,  // mov ebx, [esp+0x10]
                        0x8B, 0x47, 0x48,        // mov eax, [edi+0x48]
                        0x8B, 0x0C, 0xB0,        // mov ecx, [eax+esi*4]
                        0x83, 0xC1, 0x3C});      // add ecx, 0x3C
        f.Code(0x1200, {0xFF, 0x52, 0x2C,        // call [edx+0x2C]
                        0x83, 0xF8, 0x04,        // cmp eax, 4
                        0x75, 0x10});            // jne +0x10
        f.Code(0x1300, {0x8D, 0x56, 0x40,                    // lea edx, [esi+0x40]
                        0x8B, 0x0A,                          // mov ecx, [edx]
                        0x8D, 0x86, 0x60, 0x00, 0x00, 0x00,  // lea eax, [esi+0x60]
                        0x89, 0x08});                        // mov [eax], ecx
        if (turn)
            f.Code(0x1316, {0x8D, 0x86, 0x50, 0x00, 0x00, 0x00,  // lea eax, [esi+0x50]
                            0x8B, 0x08,                          // mov ecx, [eax]
                            0x8B, 0x50, 0x04});                  // mov edx, [eax+4]
        f.Code(0x1400, {0x8D, 0x96, 0x10, 0x01, 0x00, 0x00,  // lea edx, [esi+0x110]
                        0x52,                                // push edx
                        0x8D, 0x86, 0x08, 0x01, 0x00, 0x00,  // lea eax, [esi+0x108]
                        0x50,                                // push eax
                        0x8D, 0x8E, 0x00, 0x01, 0x00, 0x00,  // lea ecx, [esi+0x100]
                        0x51,                                // push ecx
                        0xE8, 0x00, 0x00, 0x00, 0x00});      // call
        return f;
    };
    const Fixture f = build(true);
    found::ObjectTypes types;
    types.item = 4;
    types.placeable = 7;
    types.door = 8;
    const found::Solids s = found::FindSolids(f.Open(), types);
    CHECK(s.models == 0x48u && s.count == 0x64u && s.ownerType == 0x2Cu);
    CHECK(s.position == 0x40u && s.orientation == 0x50u && s.boxMin == 0x100u && s.boxMax == 0x108u);
    CHECK(s.types.item == 4 && s.types.placeable == 7 && s.types.door == 8);
    const Fixture noTurn = build(false);
    CHECK(Throws([&] { found::FindSolids(noTurn.Open(), types); }));
    // The held model's check compares with the item type found, so another item type finds no check.
    found::ObjectTypes other = types;
    other.item = 5;
    CHECK(Throws([&] { found::FindSolids(f.Open(), other); }));
}

// The crew quarters' door on the Endar Spire as rig run k12 read it: turned a
// quarter about Z, its box 6 m across its own X and 24 cm through its own Y.
void ASegmentMeetsATurnedBox() {
    const V3 low{-3.07, -0.12, -0.05}, high{3.09, 0.12, 3.01};
    const V3 at{21.12, 20.71, -1.32};
    const Quat back = Conj({std::sqrt(0.5), 0, 0, std::sqrt(0.5)});
    const auto local = [&](const V3& p) { return Turn(back, Sub(p, at)); };
    const V3 a{20.5, 20.71, 0.4}, b{21.5, 20.71, 0.4};
    const std::optional<double> t = EntersBox(local(a), local(b), low, high);
    CHECK(t && Near(*t, 0.5, 1e-6));
    CHECK(!EntersBox(local({20.5, 25.0, 0.4}), local({21.5, 25.0, 0.4}), low, high));
    CHECK(!EntersBox(local({21.12, 20.71, 0.4}), local({21.5, 20.71, 0.4}), low, high));
    CHECK(!EntersBox(local({20.0, 20.71, 0.4}), local({20.5, 20.71, 0.4}), low, high));
    CHECK(!EntersBox(local({20.5, 20.71, 3.5}), local({21.5, 20.71, 3.5}), low, high));
}

// A box off its own centre, turned 45 degrees about Z, as a model keeps it:
// only the turn taken from the box's frame into the world puts it on +X+Y.
void AModelsBoxIsTurnedIntoTheWorld() {
    const float place[3] = {10, 20, 0}, low[3] = {1, -0.5f, 0}, high[3] = {3, 0.5f, 2};
    const float c = static_cast<float>(std::cos(kPi / 8)), s = static_cast<float>(std::sin(kPi / 8));
    const float turn[4] = {c, 0, 0, s};
    const std::optional<TurnedBox> box = BoxOf(place, turn, low, high);
    CHECK(box.has_value());
    // The box's centre, 2 m along its own +X, lies 1.414 m along world +X and +Y.
    const V3 centre{10 + 2 * std::sqrt(0.5), 20 + 2 * std::sqrt(0.5), 1};
    const std::optional<BoxEntry> t = EntersBox(*box, {centre.x - 2, centre.y + 2, 1}, {centre.x, centre.y, 1});
    CHECK(t && Near(t->fraction, 1 - 0.5 / std::sqrt(8.0), 1e-6));
    // It enters by the box's +Y face, which faces world (-1, 1, 0) / sqrt 2.
    CHECK(t && Near(t->normal.x, -std::sqrt(0.5), 1e-6) && Near(t->normal.y, std::sqrt(0.5), 1e-6) && Near(t->normal.z, 0, 1e-6));
    CHECK(!EntersBox(*box, {10 - 2 * std::sqrt(0.5) - 2, 20 - 2 * std::sqrt(0.5) + 2, 1}, {10 - 2 * std::sqrt(0.5), 20 - 2 * std::sqrt(0.5), 1}));
    const float nan[3] = {std::nanf(""), 0, 0};
    CHECK(!BoxOf(nan, turn, low, high));
    const float flat[4] = {0, 0, 0, 0};
    CHECK(!BoxOf(place, flat, low, high));
    const float empty[3] = {-3.4e38f, -3.4e38f, -3.4e38f}, full[3] = {3.4e38f, 3.4e38f, 3.4e38f};
    CHECK(!BoxOf(place, turn, full, empty));
}

const char* const kHead = "schema = 1\n[game]\nname = \"x\"\nexe = \"x.exe\"\nengine = \"odyssey\"\nanticheat = []\n";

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
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\nnear_clip_m = 0\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[game2]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\nfov = 180\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\nfov = -1\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[[follow]]\ncomponent = \"Torch\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[ads]\naiming = \"aim\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[head]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[head]\narc_deg = [30]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[head]\narc_deg = [0, 15]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[head]\narc_deg = [30, 120]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[head]\narc_deg = [90, 15]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[head]\narc_deg = [\"a\", 15]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[head]\narc_deg = [30, 15]\nrate = 1\n", "x.toml"); }));
    const profile::Profile p = profile::Parse(std::string(kHead) + "[head]\narc_deg = [40, 10]\n", "x.toml");
    CHECK(p.head && Near(p.head->arcAcrossDeg, 40) && Near(p.head->arcUpDownDeg, 10));
}

// Play, free look and conversations draw the pose; menus, movies, minigames,
// no client and any class the game does not name hold it.
void TheInputClassHoldsThePose() {
    using uht::odyssey::view::HeldBy;
    found::InputClasses k;
    k.pc = 0, k.miniGame = 1, k.gui = 2, k.dialog = 3, k.freeLook = 4, k.movie = 5;
    CHECK(HeldBy(k.pc, k).empty() && HeldBy(k.freeLook, k).empty() && HeldBy(k.dialog, k).empty());
    CHECK(HeldBy(k.gui, k) == "a menu is open");
    CHECK(HeldBy(k.movie, k) == "a movie is playing");
    CHECK(HeldBy(k.miniGame, k) == "a minigame is on");
    CHECK(HeldBy(std::nullopt, k) == "there is no client (a load)");
    CHECK(HeldBy(9, k) == "the client asks for input class 9");
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "odyssey_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("TheOrientationTurnsTheSameAxes", [] { TheOrientationTurnsTheSameAxes(); });
    uht::test::Run("TheSignsAreTheGamesOwn", [] { TheSignsAreTheGamesOwn(); });
    uht::test::Run("PointsGoBothWays", [] { PointsGoBothWays(); });
    uht::test::Run("TheDrawnPoseRidesTheCamera", [] { TheDrawnPoseRidesTheCamera(); });
    uht::test::Run("TheEyeOffsetFollowsTheHeading", [] { TheEyeOffsetFollowsTheHeading(); });
    uht::test::Run("AModelsHeadingIsASharedYaw", [] { AModelsHeadingIsASharedYaw(); });
    uht::test::Run("TheImageIsReadAsTheLoaderLaysItOut", [] { TheImageIsReadAsTheLoaderLaysItOut(); });
    uht::test::Run("CallsAndPushesAreFoundByTarget", [] { CallsAndPushesAreFoundByTarget(); });
    uht::test::Run("AStringIsFoundOnce", [] { AStringIsFoundOnce(); });
    uht::test::Run("AnImportIsFoundByName", [] { AnImportIsFoundByName(); });
    uht::test::Run("TheHeadLookAtIsFoundFromItsCalls", [] { TheHeadLookAtIsFoundFromItsCalls(); });
    uht::test::Run("TheModelPartsAreFoundFromTheirCode", [] { TheModelPartsAreFoundFromTheirCode(); });
    uht::test::Run("TheMousePitchIsFoundFromTheCamerasUpdate", [] { TheMousePitchIsFoundFromTheCamerasUpdate(); });
    uht::test::Run("TheMousePitchStopsShortOfStraightUpAndDown", [] { TheMousePitchStopsShortOfStraightUpAndDown(); });
    uht::test::Run("TheHeadIsHiddenFromTheEyeAndCloseToIt", [] { TheHeadIsHiddenFromTheEyeAndCloseToIt(); });
    uht::test::Run("AModelsMeshPartsAreWalkedFromItsRoot", [] { AModelsMeshPartsAreWalkedFromItsRoot(); });
    uht::test::Run("ASkippedPartDrawsNothingUntilRestored", [] { ASkippedPartDrawsNothingUntilRestored(); });
    uht::test::Run("TheInputClassesAreTheBitsTheirColumnsSet", [] { TheInputClassesAreTheBitsTheirColumnsSet(); });
    uht::test::Run("KeymapActionsAreTheNumbersInTheirLabels", [] { KeymapActionsAreTheNumbersInTheirLabels(); });
    uht::test::Run("TheSceneObjectsAreFoundFromTheirCode", [] { TheSceneObjectsAreFoundFromTheirCode(); });
    uht::test::Run("ScriptConstantsAreReadFromTheirDeclarations", [] { ScriptConstantsAreReadFromTheirDeclarations(); });
    uht::test::Run("TheObjectTypesAreTheCasesOfTheScriptSwitch", [] { TheObjectTypesAreTheCasesOfTheScriptSwitch(); });
    uht::test::Run("ASegmentMeetsATurnedBox", [] { ASegmentMeetsATurnedBox(); });
    uht::test::Run("TheInputClassHoldsThePose", [] { TheInputClassHoldsThePose(); });
    uht::test::Run("AModelsBoxIsTurnedIntoTheWorld", [] { AModelsBoxIsTurnedIntoTheWorld(); });
    uht::test::Run("TheProfileReadsFirstPerson", [] { TheProfileReadsFirstPerson(); });
    uht::test::Run("TheProfileRefusesWhatItCannotRead", [] { TheProfileRefusesWhatItCannotRead(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
