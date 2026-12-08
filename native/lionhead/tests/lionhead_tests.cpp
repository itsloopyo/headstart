// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "code.h"
#include "discover.h"
#include "lh_math.h"
#include "map_image.h"
#include "screen_fit.h"

using namespace uht::lionhead;
using uht::test::Near;

namespace {

constexpr double kPi = 3.14159265358979323846;

// The decoder reads through code::Bytes, which with no copy offset is the
// address itself, so a buffer here decodes where it lies. It is padded with
// nops to the 15 bytes an instruction may take, which the decoder may read.
std::uint8_t g_code[16];
std::uintptr_t CodeAt() { return reinterpret_cast<std::uintptr_t>(g_code); }

std::optional<code::Insn> DecodeBytes(std::initializer_list<std::uint8_t> bytes) {
    std::fill(std::begin(g_code), std::end(g_code), std::uint8_t{0x90});
    std::copy(bytes.begin(), bytes.end(), g_code);
    code::SetCopyOffset(0);
    return code::Decode(CodeAt());
}

bool DecodesAs(std::initializer_list<std::uint8_t> bytes, bool (*is)(const code::Insn&)) {
    const auto in = DecodeBytes(bytes);
    return in && is(*in);
}

void TheDecoderReadsCallsJumpsAndReturns() {
    // call +0x10: the target is past the five-byte call.
    auto in = DecodeBytes({0xE8, 0x10, 0x00, 0x00, 0x00});
    CHECK(in && in->len == 5 && code::Call(*in) && !code::Jump(*in) && in->target == CodeAt() + 0x15 && code::Next(*in) == CodeAt() + 5);
    // je -2 (0F 84 rel32) is a two-byte opcode and goes back.
    in = DecodeBytes({0x0F, 0x84, 0xFE, 0xFF, 0xFF, 0xFF});
    CHECK(in && in->map == 1 && in->opcode2 == 0x84 && in->len == 6 && in->target == CodeAt() + 4);
    CHECK(in && !code::Call(*in) && !code::Jump(*in) && code::ConditionalJump(*in));
    CHECK(DecodesAs({0x74, 0x02}, code::ConditionalJump) && !DecodesAs({0xE2, 0x02}, code::ConditionalJump));
    // jmp short +0, ret 4, plain ret.
    CHECK(DecodesAs({0xEB, 0x00}, code::Jump));
    in = DecodeBytes({0xC2, 0x04, 0x00});
    CHECK(in && code::Ret(*in) && in->has_imm && static_cast<std::uint16_t>(in->imm) == 4);
    CHECK(DecodesAs({0xC3}, code::Ret));
    // call eax: FF /2 on a register, no memory operand.
    in = DecodeBytes({0xFF, 0xD0});
    CHECK(in && in->opcode == 0xFF && in->reg == 2 && in->mod == 3 && !in->HasMemory() && !code::Call(*in) && code::IndirectCall(*in) &&
          !code::IndirectJump(*in));
    // call [0x00401000] and jmp [eax*4+0x1000] (a switch's table).
    CHECK(DecodesAs({0xFF, 0x15, 0x00, 0x10, 0x40, 0x00}, code::IndirectCall));
    in = DecodeBytes({0xFF, 0x24, 0x85, 0x00, 0x10, 0x00, 0x00});
    CHECK(in && code::IndirectJump(*in) && !code::IndirectCall(*in) && !code::Jump(*in));
    CHECK(DecodesAs({0xCC}, code::Int3));
}

void TheDecoderReadsOperands() {
    // mov ecx, [0x11223344]: an absolute operand.
    auto in = DecodeBytes({0x8B, 0x0D, 0x44, 0x33, 0x22, 0x11});
    CHECK(in && in->opcode == 0x8B && in->reg == code::kEcx && in->IsAbsolute() && in->HasMemory() && (in->mod != 0 || in->base == code::Insn::kNone) && in->disp == 0x11223344);
    // mov eax, [esp+8]: through the SIB byte, with esp as the base and no index.
    in = DecodeBytes({0x8B, 0x44, 0x24, 0x08});
    CHECK(in && in->HasMemory() && !in->IsAbsolute() && in->base == code::kEsp && in->index < 0 && in->disp == 8);
    // mov eax, [eax*4+0x1000]: an index and no base is not absolute.
    in = DecodeBytes({0x8B, 0x04, 0x85, 0x00, 0x10, 0x00, 0x00});
    CHECK(in && in->HasMemory() && !in->IsAbsolute() && in->base < 0 && in->index == code::kEax && in->scale == 4 && in->disp == 0x1000);
    // mov eax, [moffs32] comes back as an immediate.
    in = DecodeBytes({0xA1, 0x78, 0x56, 0x34, 0x12});
    CHECK(in && in->opcode == 0xA1 && !in->has_modrm && in->has_imm && static_cast<std::uint32_t>(in->imm) == 0x12345678);
    // add eax, -1 widens its byte; mov al, 0xFF does not. The decoder
    // sign-extends both, so each is read back at its own width.
    in = DecodeBytes({0x83, 0xC0, 0xFF});
    CHECK(in && in->has_imm && static_cast<std::uint32_t>(in->imm) == 0xFFFFFFFFu && in->mod == 3 && in->rm == code::kEax);
    CHECK(in && in->imm == -1);
    in = DecodeBytes({0xB0, 0xFF});
    CHECK(in && in->has_imm && static_cast<std::uint8_t>(in->imm) == 0xFF);
    CHECK(in && in->imm == -1);
    // ret 0x8000 pops 0x8000 bytes: its word is read unsigned.
    in = DecodeBytes({0xC2, 0x00, 0x80});
    CHECK(in && in->imm == -0x8000 && static_cast<std::uint16_t>(in->imm) == 0x8000);
    // push 0x1C4.
    in = DecodeBytes({0x68, 0xC4, 0x01, 0x00, 0x00});
    CHECK(in && in->opcode == 0x68 && in->has_imm && static_cast<std::uint32_t>(in->imm) == 0x1C4);
    // fld dword [0x00402468]: x87 /0 on an absolute operand.
    in = DecodeBytes({0xD9, 0x05, 0x68, 0x24, 0x40, 0x00});
    CHECK(in && in->opcode == 0xD9 && in->reg == 0 && in->IsAbsolute() && static_cast<std::uint32_t>(in->disp) == 0x00402468u);
}

void TestingTheAccumulatorWritesNoRegister() {
    // test al, 1 (A8 ib), test ax, 1 (66 A9 iw) and test eax, 1 (A9 id) sit
    // among the string instructions but write no register, and each is the
    // length of its immediate.
    const auto writesAny = [](const code::Insn& in) {
        for (int r = 0; r < 8; ++r)
            if (code::Writes(in, r)) return true;
        return false;
    };
    auto in = DecodeBytes({0xA8, 0x01});
    CHECK(in && in->len == 2 && !writesAny(*in));
    in = DecodeBytes({0x66, 0xA9, 0x01, 0x00});
    CHECK(in && in->len == 4 && !writesAny(*in));
    in = DecodeBytes({0xA9, 0x01, 0x00, 0x00, 0x00});
    CHECK(in && in->len == 5 && !writesAny(*in));
    // movsd: esi, edi and ecx (with rep); stosd: edi and ecx; lodsd: eax, esi and ecx.
    in = DecodeBytes({0xA5});
    CHECK(in && code::Writes(*in, code::kEsi) && code::Writes(*in, code::kEdi) && code::Writes(*in, code::kEcx) && !code::Writes(*in, code::kEax));
    in = DecodeBytes({0xF3, 0xAB});
    CHECK(in && code::Writes(*in, code::kEdi) && code::Writes(*in, code::kEcx) && !code::Writes(*in, code::kEsi) && !code::Writes(*in, code::kEax));
    in = DecodeBytes({0xAD});
    CHECK(in && code::Writes(*in, code::kEax) && code::Writes(*in, code::kEsi) && code::Writes(*in, code::kEcx) && !code::Writes(*in, code::kEdi));
}

// Which of the eight registers `bytes` writes, one bit each (bit 0 eax .. bit 7 edi).
unsigned WrittenBy(std::initializer_list<std::uint8_t> bytes) {
    const auto in = DecodeBytes(bytes);
    CHECK(in && in->len == bytes.size());
    if (!in) return 0;
    unsigned out = 0;
    for (int r = 0; r < 8; ++r)
        if (code::Writes(*in, r)) out |= 1u << r;
    return out;
}

void TestingWhatEachFormWrites() {
    constexpr unsigned eax = 1u << code::kEax, ecx = 1u << code::kEcx, edx = 1u << code::kEdx, ebx = 1u << code::kEbx;
    constexpr unsigned esp = 1u << code::kEsp, ebp = 1u << code::kEbp;
    // The accumulator's own forms write eax alone.
    CHECK(WrittenBy({0xA0, 0x68, 0x24, 0x40, 0x00}) == eax);        // mov al, [0x402468]
    CHECK(WrittenBy({0xA1, 0x68, 0x24, 0x40, 0x00}) == eax);        // mov eax, [0x402468]
    CHECK(WrittenBy({0x98}) == eax);                                // cwde
    CHECK(WrittenBy({0x66, 0x98}) == eax);                          // cbw
    CHECK(WrittenBy({0x9F}) == eax);                                // lahf
    CHECK(WrittenBy({0xD7}) == eax);                                // xlat
    CHECK(WrittenBy({0x05, 0x01, 0x00, 0x00, 0x00}) == eax);        // add eax, 1
    CHECK(WrittenBy({0x24, 0x0F}) == eax);                          // and al, 0xf
    CHECK(WrittenBy({0x3D, 0x01, 0x00, 0x00, 0x00}) == 0);          // cmp eax, 1
    CHECK(WrittenBy({0x99}) == edx);                                // cdq
    CHECK(WrittenBy({0x93}) == (eax | ebx));                        // xchg eax, ebx
    // mov r, imm and the byte registers ah to bh.
    CHECK(WrittenBy({0xBB, 0x01, 0x00, 0x00, 0x00}) == ebx);        // mov ebx, 1
    CHECK(WrittenBy({0xB4, 0x01}) == eax);                          // mov ah, 1
    CHECK(WrittenBy({0x8A, 0xE1}) == eax);                          // mov ah, cl
    CHECK(WrittenBy({0x32, 0xFF}) == ebx);                          // xor bh, bh
    CHECK(WrittenBy({0x0F, 0x94, 0xC4}) == eax);                    // sete ah
    CHECK(WrittenBy({0x0F, 0xB6, 0xC4}) == eax);                    // movzx eax, ah
    CHECK(WrittenBy({0x0F, 0xB6, 0xCF}) == ecx);                    // movzx ecx, bh
    CHECK(WrittenBy({0x0F, 0x94, 0xC7}) == ebx);                    // sete bh
    // A call leaves eax, ecx and edx to the callee; leave, popad, loop.
    CHECK(WrittenBy({0xE8, 0x00, 0x00, 0x00, 0x00}) == (eax | ecx | edx));
    CHECK(WrittenBy({0xFF, 0xD6}) == (eax | ecx | edx));            // call esi
    CHECK(WrittenBy({0xC9}) == (esp | ebp));                        // leave
    CHECK(WrittenBy({0xC8, 0x10, 0x00, 0x00}) == (esp | ebp));      // enter 0x10, 0
    CHECK(WrittenBy({0x61}) == 0xFFu);                              // popad
    CHECK(WrittenBy({0xE2, 0xFE}) == ecx);                          // loop
    // Forms that read their operands and write none.
    CHECK(WrittenBy({0xF7, 0xC1, 0x01, 0x00, 0x00, 0x00}) == 0);    // test ecx, 1
    CHECK(WrittenBy({0x83, 0xF9, 0x01}) == 0);                      // cmp ecx, 1
    CHECK(WrittenBy({0xF7, 0xD9}) == ecx);                          // neg ecx
    CHECK(WrittenBy({0x0F, 0xCB}) == ebx);                          // bswap ebx
    CHECK(WrittenBy({0x0F, 0x4C, 0xC1}) == eax);                    // cmovl eax, ecx
    CHECK(WrittenBy({0x66, 0x0F, 0x7E, 0xC1}) == ecx);              // movd ecx, xmm0
}

// A camera at `eye` looking along +z with x right and y up, turned by `yawDeg`
// about world up, as the game's builders would make it.
void Camera(double yawDeg, const V3& eye, float* view) {
    const double a = yawDeg * kPi / 180.0;
    const Axes axes{{std::cos(a), 0, -std::sin(a)}, {0, 1, 0}, {std::sin(a), 0, std::cos(a)}};
    ViewOf(axes, eye, view);
}

void TheGameFrameGoesIntoTheSharedFrame() {
    float view[12];
    Camera(0, {10, 20, 30}, view);
    uht::Vec3 location;
    uht::Rot rotation;
    ToShared(AxesOf(view), {10, 20, 30}, 2.5, location, rotation);
    // Shared is forward, right, up: the game's z, x, y.
    CHECK(Near(location.x, 75) && Near(location.y, 25) && Near(location.z, 50));
    CHECK(Near(rotation.pitch, 0, 1e-4) && Near(rotation.yaw, 0, 1e-4) && Near(rotation.roll, 0, 1e-4));
    // Turned towards its own right (+x), the camera has yawed right.
    Camera(90, {}, view);
    ToShared(AxesOf(view), {}, 2.5, location, rotation);
    CHECK(Near(rotation.yaw, 90, 1e-3) && Near(rotation.pitch, 0, 1e-3));
    CHECK(Handedness(AxesOf(view)) > 0.99);
}

void AViewSurvivesTheRoundTrip() {
    float view[12];
    Camera(37, {100, -5, 42}, view);
    uht::Vec3 location;
    uht::Rot rotation;
    ToShared(AxesOf(view), {100, -5, 42}, 2.5, location, rotation);
    rotation.pitch += 20;
    float back[12];
    ViewOf(AxesFromShared(rotation), {100, -5, 42}, back);
    uht::Vec3 location2;
    uht::Rot rotation2;
    ToShared(AxesOf(back), {100, -5, 42}, 2.5, location2, rotation2);
    CHECK(Near(rotation2.pitch, rotation.pitch, 1e-3) && Near(rotation2.yaw, rotation.yaw, 1e-3) && Near(rotation2.roll, 0, 1e-3));
    // Pitched up, the camera's forward rises in the world.
    CHECK(AxesOf(back).forward.y > 0.3);
    // Row 3 is the eye taken off along each axis.
    const Axes a = AxesOf(back);
    CHECK(Near(back[9], -Dot({100, -5, 42}, a.right), 1e-3) && Near(back[11], -Dot({100, -5, 42}, a.forward), 1e-3));
}

void ALeanForwardMovesTheEyeAlongTheView() {
    // Shared x is forward: 10 cm of it at 0.4 units a cm is 4 units along the game's z.
    const V3 d = WorldOffset({10, 0, 0}, 0.4);
    CHECK(Near(d.x, 0) && Near(d.y, 0) && Near(d.z, 4));
    const V3 up = WorldOffset({0, 0, 10}, 0.4);
    CHECK(Near(up.y, 4));
}

void TheCursorLandsWhereTheDrawnViewShowsIt() {
    const Screen s{960, 540, 0.7, 0.394, 1.0};
    float clean[12], drawn[12];
    Camera(0, {}, clean);
    Camera(0, {}, drawn);
    double x = 0, y = 0;
    CHECK(OnScreenOf(s, AxesOf(drawn), AxesOf(clean), 300, 200, x, y) && Near(x, 300, 1e-6) && Near(y, 200, 1e-6));
    // The head turned right: what is drawn at the centre is right of the clean centre.
    Camera(10, {}, drawn);
    CHECK(OnScreenOf(s, AxesOf(drawn), AxesOf(clean), 960, 540, x, y));
    CHECK(Near(x, 960 + std::tan(10 * kPi / 180) * 960 / 0.7, 1e-3) && Near(y, 540, 1e-6));
    // Turned right round, the drawn centre is behind the clean view.
    Camera(180, {}, drawn);
    CHECK(!OnScreenOf(s, AxesOf(drawn), AxesOf(clean), 960, 540, x, y));
}

void TheHandShowsOnTheDrawnScreenWhereItsRayGoes() {
    const Screen s{960, 540, 0.7, 0.394, 1.0};
    float clean[12], drawn[12];
    Camera(0, {}, clean);
    // The head turned right: the clean view's centre, where the hand is, shows left of the drawn centre.
    Camera(10, {}, drawn);
    double x = 0, y = 0;
    CHECK(OnScreenOf(s, AxesOf(clean), AxesOf(drawn), 960, 540, x, y));
    CHECK(Near(x, 960 - std::tan(10 * kPi / 180) * 960 / 0.7, 1e-3) && Near(y, 540, 1e-6));
    // And the two maps undo each other.
    double bx = 0, by = 0;
    CHECK(OnScreenOf(s, AxesOf(drawn), AxesOf(clean), x, y, bx, by) && Near(bx, 960, 1e-6) && Near(by, 540, 1e-6));
}

// The game's own maths, to show why the marker's pixel has to come off the
// clean view; the hooks themselves need the game.
// World to screen (0x00819390 on 1.42): the point through the scaled view, its depth the view's.
void ToPixel(const Screen& s, const float* scaled, const V3& p, double& x, double& y, double& depth) {
    const auto column = [&](int c) { return p.x * scaled[c] + p.y * scaled[3 + c] + p.z * scaled[6 + c] + scaled[9 + c]; };
    depth = column(2);
    x = (1 + column(0) / depth) * s.halfX;
    y = (1 - column(1) / depth) * s.halfY;
}

// And its ray back (0x0081B370 on 1.42), from the eye to `depth` along the view.
V3 FromPixel(const Screen& s, const float* view, const V3& eye, double x, double y, double depth) {
    const Axes a = AxesOf(view);
    return eye + a.right * ((x - s.halfX) / s.halfX * s.nearHalfX * depth / s.nearPlane) +
           a.up * ((s.halfY - y) / s.halfY * s.nearHalfY * depth / s.nearPlane) + a.forward * depth;
}

void APixelCastThroughTheCleanViewHasToComeOffIt() {
    const Screen s{960, 540, 0.7, 0.39375, 1.0};
    const V3 eye{5, 40, -20}, hand{25, 30, 80};
    float clean[12], drawn[12], cleanScaled[12], drawnScaled[12];
    Camera(0, eye, clean);
    Camera(15, eye, drawn);
    ScaledOf(clean, static_cast<float>(1 / s.nearHalfX), static_cast<float>(1 / s.nearHalfY), cleanScaled);
    ScaledOf(drawn, static_cast<float>(1 / s.nearHalfX), static_cast<float>(1 / s.nearHalfY), drawnScaled);
    double x = 0, y = 0, depth = 0, handX = 0, handY = 0, shownX = 0, shownY = 0, ignored = 0;
    ToPixel(s, drawnScaled, hand, handX, handY, ignored);
    // The hand's pixel off the clean view, cast back through it, is the hand.
    ToPixel(s, cleanScaled, hand, x, y, depth);
    ToPixel(s, drawnScaled, FromPixel(s, clean, eye, x, y, depth), shownX, shownY, ignored);
    CHECK(Near(shownX, handX, 0.01) && Near(shownY, handY, 0.01));
    // Off the drawn view it is the head's turn away from the hand again, about 15 degrees of the screen.
    ToPixel(s, drawnScaled, hand, x, y, depth);
    ToPixel(s, drawnScaled, FromPixel(s, clean, eye, x, y, depth), shownX, shownY, ignored);
    CHECK(handX - shownX > 300);
}

void ARollRightDipsTheCamerasRight() {
    uht::Rot rotation{0, 0, 20};
    const Axes a = AxesFromShared(rotation);
    // Rolled right (clockwise as the player sees it), the right side drops and up leans right.
    CHECK(a.right.y < -0.3 && a.up.x > 0.3);
    CHECK(Handedness(a) > 0.99);
}

void AWiderScreenShowsMoreAtTheSidesAndAsMuchUpAndDown() {
    namespace screen = uht::lionhead::screen;
    const double deg = kPi / 180;
    // 1920x1080 to a 32:9 desktop, the game's 70 degrees across.
    const double wide = screen::WideOf(1920, 1080, 5120, 1440);
    CHECK(Near(wide, 2, 1e-9));
    const double across = screen::WidenFov(static_cast<float>(70 * deg), wide);
    CHECK(Near(across / deg, 108.9, 0.1));
    CHECK(Near(std::tan(across / 2) * 1440 / 5120, std::tan(35 * deg) * 1080 / 1920, 1e-5));
    // The same shape at another size is the same view, and a narrower desktop does not cut the width.
    CHECK(screen::WideOf(1920, 1080, 3840, 2160) == 1 && screen::WideOf(1920, 1080, 1024, 768) == 1);
    // From 4:3, and from an ultrawide mode picked in the game's Setup.
    CHECK(Near(screen::WideOf(1024, 768, 1920, 1080), 4.0 / 3, 1e-9));
    CHECK(Near(screen::WideOf(5120, 1440, 5120, 1440), 2, 1e-9));
}

void OnlyModesOfTheDesktopsShapeAreTaken() {
    namespace screen = uht::lionhead::screen;
    CHECK(screen::SameShape(3840, 1080, 5120, 1440) && screen::SameShape(1366, 768, 1920, 1080));
    CHECK(!screen::SameShape(2560, 1080, 5120, 1440) && !screen::SameShape(1920, 1200, 1920, 1080));
}

void TheScreensLayoutKeepsItsShapeOnAWiderScreen() {
    namespace screen = uht::lionhead::screen;
    // A cinematic's bars are (height - width * share) / 2: as the game has them up to 16:9, none past it.
    CHECK(screen::BarShare(1024, 768) == 0.5625f && screen::BarShare(1920, 1080) == 0.5625f);
    CHECK(Near(1440 - 5120 * screen::BarShare(5120, 1440), 0, 1e-3));
    // A 4:3 video given the whole screen goes in the middle of it at its own shape.
    int x = 0, width = 5120;
    screen::FitAcross(640, 480, x, width, 1440);
    CHECK(x == 1600 && width == 1920);
    x = 10, width = 400;
    screen::FitAcross(640, 480, x, width, 600);
    CHECK(x == 10 && width == 400);
    // Subtitles keep to the middle.
    int left = 0, right = 5120;
    screen::Narrow(left, right, 2);
    CHECK(left == 1280 && right == 3840);
    // The gestures' corner stays the same share of the height.
    CHECK(Near(screen::TowardsEdge(5120 - 256, 5120, 2), 5120 - 128, 1e-3) && screen::TowardsEdge(1440, 1440, 2) == 1440);
}

struct InstalledBuild {
    const char* game;
    std::uint32_t timeDateStamp, sizeOfImage;
    std::uintptr_t build, buildScripted, view, eye, scaled, screenToWorld, worldDraw;
    std::uintptr_t pick, snapshot, pickRayReturn, objectPick;
    std::uintptr_t nameBox;
    std::vector<std::uintptr_t> nameBoxRayReturns;
    std::uintptr_t project;
    std::vector<std::uintptr_t> castBackReturns;
    std::uintptr_t markerRayReturn, markerLabel, markerLabelReturn;
    std::uintptr_t gesturePlace;
    std::vector<std::uintptr_t> gestureRayReturns;
    std::uintptr_t sea, landHeight, menuPanel;
    std::vector<std::uintptr_t> sessionVtables;
    // The screen, its mode switch and flip, the sprites' drop and remaking,
    // their lock and the screen's placing, the projection's size and FOV, the
    // sea strip's freeing and making, the picture draw, a gesture's place, the
    // bars' constant, the drag's and its operand, the hardware transforms' flag,
    // and the text's rectangle and the return of its update.
    std::vector<std::uintptr_t> display;
    std::vector<std::uintptr_t> barOperands;
};

// What discovery must find on the builds installed here. On fan patch 1.42
// the builders, the world draw, the ray, the object pick and the sea are the
// fleet mod's pins (black-and-white-headtracking src/camera_hook.cpp:37-42),
// the view, eye, scaled view and land height its src/engine_addresses.h, and
// the pick's snapshot the one its object pick hook moves (camera_hook.cpp:674).
// The name box is the function at 0x008334C0 and the two calls to the ray in it that
// kNameBoxS2W_A/B return to (camera_hook.cpp). The pick's own function and
// the menu's panel were never pinned: they are what discovery found, the
// panel probed in game (2026-11-04). The session's vtable is the exe's own
// copy of LHSession's, read off its RTTI (2026-12-05). World to screen, the
// camera marker's call to it (0x00456E54, in the function at 0x00456E00), the
// logo's (0x005F9779), the one in the uncalled 0x004568F0 and the gesture
// glow's ray were read in a disassembly (2026-12-06), as was the display.
std::vector<InstalledBuild> InstalledBuilds() {
    return {
        {"Black & White, fan patch 1.42", 0x3D0ECF82, 0x00BC6000, 0x00819920, 0x00819F50, 0x00EA1D28, 0x00EA1DB8, 0x00EA9E40,
         0x0081B370, 0x0054DA80, 0x005E42E0, 0x00EA1AC8, 0x005E44C3, 0x00519960, 0x008334C0, {0x0083372E, 0x0083390B},
         0x00819390, {0x0045694A, 0x00456E59, 0x005F977E}, 0x00456F9A, 0x00447EA0, 0x004572A2, 0x0068B420, {0x0068B46C}, 0x00879930, 0x00803090, 0x00C4CD20,
         {0x0092B3E8},
         {0x00E85050, 0x007DDCB0, 0x007DE090, 0x007E69B0, 0x007E6960, 0x00E90650, 0x007DE820, 0x00819030, 0x008195B0, 0x008794A0, 0x008792E0, 0x00845740,
          0x0068AED0, 0x008C7A50, 0x008AB5F8, 0x0044F6F4, 0x00ECA60C, 0x005C57B0, 0x005C6C0D},
         {0x00456F2A, 0x0045B980, 0x0045D067, 0x0054DBF9, 0x005C578E, 0x0081E8BE}},
    };
}

void InstalledGame(const std::string& path) {
    std::printf("installed game %s\n", path.c_str());
    const std::uintptr_t base = tools::MapImage(path.c_str());
    const std::uintptr_t nt = base + code::U32(base + 0x3C);
    const std::uint32_t stamp = code::U32(nt + 8), size = code::U32(nt + 0x50);
    const std::vector<InstalledBuild> builds = InstalledBuilds();
    const auto b = std::find_if(builds.begin(), builds.end(),
                                [&](const InstalledBuild& x) { return x.timeDateStamp == stamp && x.sizeOfImage == size; });
    if (b == builds.end()) {
        CHECK(!"the build is one of those with values to compare");
        std::printf("   time_date_stamp 0x%08X, size_of_image 0x%08X\n", stamp, size);
        return;
    }
    std::printf("   %s\n", b->game);
    const code::Code code(code::FromHeaders(base));
    const found::Found f = found::Discover(code);
    const found::Core& c = f.core;
    CHECK(c.build == b->build && c.buildScripted == b->buildScripted);
    CHECK(c.view == b->view && c.eye == b->eye && c.scaled == b->scaled);
    CHECK(c.screenToWorld == b->screenToWorld && c.worldDraw == b->worldDraw);
    CHECK(f.pick.value.has_value());
    if (f.pick.value) {
        const found::Pick& p = *f.pick.value;
        CHECK(p.pick == b->pick && p.snapshot == b->snapshot && p.rayReturn == b->pickRayReturn && p.objectPick == b->objectPick);
    }
    if (!f.nameBox.value) std::printf("   no name box: %s\n", f.nameBox.why.c_str());
    CHECK(f.nameBox.value.has_value());
    if (f.nameBox.value) {
        CHECK(f.nameBox.value->setup == b->nameBox);
        CHECK(f.nameBox.value->rayReturns == b->nameBoxRayReturns);
        // The pick's own ray is not one of the box's.
        if (f.pick.value)
            CHECK(std::find(f.nameBox.value->rayReturns.begin(), f.nameBox.value->rayReturns.end(), f.pick.value->rayReturn) ==
                  f.nameBox.value->rayReturns.end());
    }
    if (!f.castBack.value) std::printf("   no cast back: %s\n", f.castBack.why.c_str());
    CHECK(f.castBack.value && f.castBack.value->project == b->project && f.castBack.value->returns == b->castBackReturns);
    CHECK(f.castBack.value && f.castBack.value->markerRayReturn == b->markerRayReturn && f.castBack.value->label == b->markerLabel &&
          f.castBack.value->labelReturn == b->markerLabelReturn);
    if (!f.gestureGlow.value) std::printf("   no gesture glow: %s\n", f.gestureGlow.why.c_str());
    CHECK(f.gestureGlow.value && f.gestureGlow.value->place == b->gesturePlace && f.gestureGlow.value->rayReturns == b->gestureRayReturns);
    CHECK(f.sea.value && f.sea.value->draw == b->sea);
    CHECK(f.land.value && f.land.value->height == b->landHeight);
    CHECK(f.menu.value && f.menu.value->activePanel == b->menuPanel);
    CHECK(f.multiplayer.value && f.multiplayer.value->sessionVtables == b->sessionVtables);
    if (!f.display.value) std::printf("   no display: %s\n", f.display.why.c_str());
    CHECK(f.display.value.has_value());
    if (f.display.value) {
        const found::Display& d = *f.display.value;
        const std::vector<std::uintptr_t> got{d.screen,  d.setMode, d.flip,        d.dropSprites,    d.remakeSprites, d.spriteLock,  d.placeScreen,
                                              d.setSize, d.setFov,  d.seaFree, d.seaMake, d.picture,       d.gestureRect, d.barConstant,
                                              d.dragConstant, d.dragOperand, d.hardwareTnl, d.textRect, d.textRectReturn};
        CHECK(got == b->display);
        CHECK(d.barOperands == b->barOperands);
    }
}

}  // namespace

int main() {
    uht::test::Run("TheDecoderReadsCallsJumpsAndReturns", [] { TheDecoderReadsCallsJumpsAndReturns(); });
    uht::test::Run("TheDecoderReadsOperands", [] { TheDecoderReadsOperands(); });
    uht::test::Run("TestingTheAccumulatorWritesNoRegister", [] { TestingTheAccumulatorWritesNoRegister(); });
    uht::test::Run("TestingWhatEachFormWrites", [] { TestingWhatEachFormWrites(); });
    uht::test::Run("TheGameFrameGoesIntoTheSharedFrame", [] { TheGameFrameGoesIntoTheSharedFrame(); });
    uht::test::Run("AViewSurvivesTheRoundTrip", [] { AViewSurvivesTheRoundTrip(); });
    uht::test::Run("ALeanForwardMovesTheEyeAlongTheView", [] { ALeanForwardMovesTheEyeAlongTheView(); });
    uht::test::Run("TheCursorLandsWhereTheDrawnViewShowsIt", [] { TheCursorLandsWhereTheDrawnViewShowsIt(); });
    uht::test::Run("TheHandShowsOnTheDrawnScreenWhereItsRayGoes", [] { TheHandShowsOnTheDrawnScreenWhereItsRayGoes(); });
    uht::test::Run("APixelCastThroughTheCleanViewHasToComeOffIt", [] { APixelCastThroughTheCleanViewHasToComeOffIt(); });
    uht::test::Run("AWiderScreenShowsMoreAtTheSidesAndAsMuchUpAndDown", [] { AWiderScreenShowsMoreAtTheSidesAndAsMuchUpAndDown(); });
    uht::test::Run("OnlyModesOfTheDesktopsShapeAreTaken", [] { OnlyModesOfTheDesktopsShapeAreTaken(); });
    uht::test::Run("TheScreensLayoutKeepsItsShapeOnAWiderScreen", [] { TheScreensLayoutKeepsItsShapeOnAWiderScreen(); });
    uht::test::Run("ARollRightDipsTheCamerasRight", [] { ARollRightDipsTheCamerasRight(); });
    const char* exes = std::getenv("LIONHEAD_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No runblack.exe named in LIONHEAD_GAME_EXES: the installed-game check did not run.\n");
    } else {
        const std::string list = exes;
        for (std::size_t start = 0; start <= list.size();) {
            const std::size_t end = list.find(';', start);
            const std::string one = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!one.empty()) {
                try {
                    InstalledGame(one);
                } catch (const std::exception& e) {
                    ++uht::test::g_failures;
                    std::printf("FAIL InstalledGame %s threw: %s\n", one.c_str(), e.what());
                }
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    return uht::test::Tally();
}
