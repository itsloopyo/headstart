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
#include "dark_math.h"
#include "discover.h"
#include "map_image.h"
#include "world.h"

using namespace uht::dark;
namespace code = ::uht::lionhead::code;
namespace tools = ::uht::lionhead::tools;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

namespace {

constexpr std::uint16_t kQuarterTurn = 16384;

std::uint8_t g_code[16];

std::optional<code::Insn> DecodeBytes(std::initializer_list<std::uint8_t> bytes) {
    std::fill(std::begin(g_code), std::end(g_code), std::uint8_t{0x90});
    std::copy(bytes.begin(), bytes.end(), g_code);
    code::SetCopyOffset(0);
    return code::Decode(reinterpret_cast<std::uintptr_t>(g_code));
}

void TheDecoderReadsTheStoresDiscoveryLooksFor() {
    // mov word ptr [0x008729F4], ax: a 16-bit store to a moffs keeps its 32-bit address.
    std::optional<code::Insn> in = DecodeBytes({0x66, 0xA3, 0xF4, 0x29, 0x87, 0x00});
    CHECK(in && in->len == 6 && in->opcode == 0xA3 && in->has_imm && static_cast<std::uint32_t>(in->imm) == 0x008729F4u && in->opsize16);
    // mov word ptr [edx+4], ax, and mov dword ptr [edx+4], eax.
    in = DecodeBytes({0x66, 0x89, 0x42, 0x04});
    CHECK(in && in->opcode == 0x89 && in->opsize16 && in->base == code::kEdx && in->disp == 4);
    in = DecodeBytes({0x89, 0x42, 0x04});
    CHECK(in && in->opcode == 0x89 && !in->opsize16 && in->base == code::kEdx && in->disp == 4);
    // cmp byte ptr [0x00A38F75], 0.
    in = DecodeBytes({0x80, 0x3D, 0x75, 0x8F, 0xA3, 0x00, 0x00});
    CHECK(in && in->opcode == 0x80 && in->reg == 7 && in->IsAbsolute() && in->has_imm && in->imm == 0);
    // cmp dword ptr [eax+0x24], 7.
    in = DecodeBytes({0x83, 0x78, 0x24, 0x07});
    CHECK(in && in->opcode == 0x83 && in->reg == 7 && in->base == code::kEax && in->disp == 0x24 && in->imm == 7);
    // cmp eax, 7.
    in = DecodeBytes({0x83, 0xF8, 0x07});
    CHECK(in && in->opcode == 0x83 && in->reg == 7 && in->mod == 3 && in->rm == code::kEax && in->imm == 7);
}

// The immediates discovery compares, read back the way the old decoder gave
// them: an imm32 and cmp's sign-extended imm8 as 32 bits, a byte compare's
// imm8 as a byte (it never reads as 0 unless it is 0).
void TheImmediatesReadAsDiscoveryComparesThem() {
    // mov dword ptr [eax+0x10], -1.0f: the zoom's 1.0 test must not see it.
    std::optional<code::Insn> in = DecodeBytes({0xC7, 0x40, 0x10, 0x00, 0x00, 0x80, 0xBF});
    CHECK(in && !in->opsize16 && static_cast<std::uint32_t>(in->imm) == 0xBF800000u && static_cast<std::uint32_t>(in->imm) != 0x3F800000u);
    in = DecodeBytes({0xC7, 0x40, 0x10, 0x00, 0x00, 0x80, 0x3F});
    CHECK(in && static_cast<std::uint32_t>(in->imm) == 0x3F800000u);
    // cmp dword ptr [eax+0x20], -1: the mode a setter singles out reads as -1.
    in = DecodeBytes({0x83, 0x78, 0x20, 0xFF});
    CHECK(in && static_cast<std::int32_t>(in->imm) == -1 && static_cast<std::uint32_t>(in->imm) == 0xFFFFFFFFu);
    // cmp byte ptr [0x00A38F75], 0xFF is not the cursor flag's test of 0.
    in = DecodeBytes({0x80, 0x3D, 0x75, 0x8F, 0xA3, 0x00, 0xFF});
    CHECK(in && in->imm != 0 && static_cast<std::uint8_t>(in->imm) == 0xFF);
    // mov eax, [0x80001000] (A1 moffs above 2 GB) keeps its address.
    in = DecodeBytes({0xA1, 0x00, 0x10, 0x00, 0x80});
    CHECK(in && static_cast<std::uint32_t>(in->imm) == 0x80001000u);
    // push word 0x8000 (66 68 iw): 0x8000 to the old decoder, 0xFFFF8000 read
    // as 32 bits, and neither is an address in the code.
    in = DecodeBytes({0x66, 0x68, 0x00, 0x80});
    CHECK(in && static_cast<std::uint16_t>(in->imm) == 0x8000u && static_cast<std::uint32_t>(in->imm) == 0xFFFF8000u);
}

void AnglesAreBankPitchHeadingTurnedHeadingFirst() {
    // No turn: forward is +x, left +y, up +z.
    Axes a = AxesOf({});
    CHECK(Near(a.forward.x, 1) && Near(a.left.y, 1) && Near(a.up.z, 1));
    // A quarter turn of heading faces +y, the world's left of +x.
    a = AxesOf({0, 0, kQuarterTurn});
    CHECK(Near(a.forward.y, 1, 1e-9) && Near(a.left.x, -1, 1e-9));
    // A positive pitch looks down.
    a = AxesOf({0, 4096, 0});
    CHECK(a.forward.z < -0.3);
    // Every orientation reads back as the angles it was made from.
    for (const Angles in : {Angles{100, 2000, 30000}, Angles{65000, 60000, 12345}, Angles{0, 15000, 50000}}) {
        const Angles out = AnglesOf(AxesOf(in));
        CHECK(out.bank == in.bank && out.pitch == in.pitch && out.heading == in.heading);
    }
}

void TheCameraGoesIntoTheSharedFrame() {
    Vec3 location;
    Rot rotation;
    ToShared({1, 2, 3}, {}, location, rotation);
    // Shared is forward, right, up: the world's x, -y, z, in centimetres.
    CHECK(Near(location.x, 30.48) && Near(location.y, -60.96) && Near(location.z, 91.44));
    CHECK(Near(rotation.pitch, 0, 1e-6) && Near(rotation.yaw, 0, 1e-6) && Near(rotation.roll, 0, 1e-6));
    // The engine's heading turns left, the shared yaw right.
    ToShared({}, {0, 0, kQuarterTurn}, location, rotation);
    CHECK(Near(rotation.yaw, -90, 1e-3) && Near(rotation.pitch, 0, 1e-3));
    // The engine's pitch looks down, the shared pitch up.
    ToShared({}, {0, 8192, 0}, location, rotation);
    CHECK(Near(rotation.pitch, -45, 1e-3) && Near(rotation.yaw, 0, 1e-3));
}

void AViewSurvivesTheRoundTrip() {
    const Angles in{1500, 62000, 40000};
    Vec3 location;
    Rot rotation;
    ToShared({10, -20, 5}, in, location, rotation);
    const Angles out = AnglesFromShared(rotation);
    // One unit of 65536 to a turn either way is the rounding of the angles.
    const auto close = [](std::uint16_t a, std::uint16_t b) { return static_cast<std::uint16_t>(a - b + 1) <= 2; };
    CHECK(close(out.bank, in.bank) && close(out.pitch, in.pitch) && close(out.heading, in.heading));
    const V3 back = FromSharedPoint(location);
    CHECK(Near(back.x, 10, 1e-9) && Near(back.y, -20, 1e-9) && Near(back.z, 5, 1e-9));
    // A head turned right turns the engine's heading down.
    rotation.yaw += 30;
    const Angles turned = AnglesFromShared(rotation);
    CHECK(static_cast<std::int16_t>(turned.heading - in.heading) < -5000);
}

void ARollRightLowersTheViewsRight() {
    const Axes a = AxesFromShared({0, 0, 20});
    // Rolled right (clockwise as the player sees it), up leans to the right, away from left.
    CHECK(Dot(a.up, AxesOf({}).left) < -0.3);
    const Angles b = AnglesFromShared({0, 0, 20});
    CHECK(Near(AxesOf(b).up.y, a.up.y, 1e-3));
}

void ZoomOneIsNinetyDegreesWide() {
    CHECK(Near(FovX43Deg(1.0), 90, 1e-9));
    CHECK(FovX43Deg(2.0) < 90);
}

void TheAimShowsWhereTheDrawnViewPutsIt() {
    const V3 eye{0, 0, 0};
    const V3 ahead{1, 0, 0};
    double x = 0, y = 0;
    // Unposed, the aim at infinity is the screen's centre.
    CHECK(OnScreen(ahead, true, eye, {}, 1.0, false, 400, 300, x, y) && Near(x, 400) && Near(y, 300));
    // Pure roll keeps it there.
    CHECK(OnScreen(ahead, true, eye, {3000, 0, 0}, 1.0, false, 400, 300, x, y) && Near(x, 400, 1e-6) && Near(y, 300, 1e-6));
    // The head turned right (heading down) shows the aim left of centre, and only sideways.
    const std::uint16_t right10 = static_cast<std::uint16_t>(65536 - 1820);
    CHECK(OnScreen(ahead, true, eye, {0, 0, right10}, 1.0, false, 400, 300, x, y) && x < 400 && Near(y, 300, 1e-6));
    // Hor+: the height keeps the 4:3 FOV, so at zoom 1 a point 45 degrees left lands at cx - cy * 4/3.
    CHECK(OnScreen({1, 1, 0}, true, eye, {}, 1.0, false, 640, 360, x, y) && Near(x, 640 - 480, 1e-6));
    CHECK(OnScreen({1, 1, 0}, true, eye, {}, 1.0, true, 640, 360, x, y) && Near(x, 0, 1e-6));
    // The head pitched down (positive pitch) shows the aim above centre, and only up.
    CHECK(OnScreen(ahead, true, eye, {0, 1820, 0}, 1.0, false, 400, 300, x, y) && y < 300 && Near(x, 400, 1e-6));
    // A lean left keeps a near point where it is in the world: it shows right of centre.
    CHECK(OnScreen({10, 0, 0}, false, {0, 1, 0}, {}, 1.0, false, 400, 300, x, y) && x > 400);
    // Behind the drawn view nothing shows.
    CHECK(!OnScreen(ahead, true, eye, {0, 0, 32768}, 1.0, false, 400, 300, x, y));
}

void TheTraceFindsTheFirstSolid() {
    // Air up to x = 3.37, solid past it.
    int calls = 0;
    const auto cell = [&](const V3& p, int& hint) {
        ++calls;
        hint = 0;
        return p.x < 3.37 ? 0 : -1;
    };
    const auto hit = world::FirstSolid(cell, {0, 0, 0}, {1, 0, 0}, 10, 0.25, 0.01);
    CHECK(hit && Near(*hit, 3.37, 0.011) && *hit < 3.37);
    const auto none = world::FirstSolid(cell, {0, 0, 0}, {-1, 0, 0}, 10, 0.25, 0.01);
    CHECK(none && Near(*none, 10));
    CHECK(!world::FirstSolid(cell, {5, 0, 0}, {1, 0, 0}, 10, 0.25, 0.01));
    CHECK(calls > 0);
}

struct InstalledBuild {
    const char* game;
    std::uint32_t timeDateStamp, sizeOfImage;
    std::uintptr_t playerCamera, renderFrame, zoomScale;
    std::uintptr_t cell;
    bool cellInEax;
    std::uintptr_t modeHolder;
    std::int32_t modeOffset;
    std::uintptr_t cursor;                                    // 0 for none
    std::uintptr_t crosshairDraw, crosshairBitmap, crosshairCentre;  // 0 for none
    std::uintptr_t pickX, pickY;
};

// What discovery must find on the builds installed here: the Steam builds of
// Thief Gold (THIEF.EXE and THIEF_no_ddfix.EXE share their code) and Thief
// II (thief2.exe, thief2_no_ddfix.exe), and System Shock 2's NewDark 2.48
// SS2.exe. Read off each exe's code by hand (2026-11-11): the camera is the
// global the one caller of the "user_camera_offset" reader stores to, the
// render the call in the render client's handler that reads it, the cell
// lookup the call after a location's "no cell" checks, the mode the getter
// the "is it dead (7)" checks call or read through, and SS2's crosshair the overlay
// whose setup loads "crosshai". The pick's screen point is what the
// "PickBias" reader that scores the pick compares each drawn object with (TG
// 0x004901C0, TII 0x004B3AD0, SS2 0x005C2580), set from the screen's size.
std::vector<InstalledBuild> InstalledBuilds() {
    return {
        {"Thief Gold (THIEF.EXE)", 0x37EACE78, 0x0034D000, 0x0062D364, 0x00433500, 0x005E8FDC, 0x004FEC10, false, 0x0062D370, 0x20, 0, 0,
         0, 0, 0x0064CDB4, 0x0064CDB8},
        {"Thief II (thief2.exe)", 0x38DFB97A, 0x003DB000, 0x0069009C, 0x004392D0, 0x00639E74, 0x005429C0, false, 0x006900AC, 0x24, 0, 0,
         0, 0, 0x006C2FA4, 0x006C2FA8},
        {"System Shock 2, NewDark 2.48 (SS2.exe)", 0x5D052185, 0x00925000, 0x00A3ACB8, 0x006017D0, 0x007E5D98, 0x00524200, true,
         0x00A3ACE0, 0x24, 0x00A38F75, 0x0044CF80, 0x008729F8, 0x008729F4, 0x0093D5DC, 0x0093D5D8},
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
    CHECK(f.core.playerCamera == b->playerCamera && f.core.playerObject == b->playerCamera - 4);
    CHECK(f.core.renderFrame == b->renderFrame && f.core.zoomScale == b->zoomScale);
    // The camera's and a location's layouts, and the dead mode, are the same
    // in all three builds: what the backend took as fixed until 2026-11-25.
    const found::CameraLayout& cam = f.core.camera;
    CHECK(cam.mode == 0 && cam.attached == 0 && cam.zoom == 4 && cam.eye == 8 && cam.angles == 0x14 && cam.object == 0x20);
    if (!f.cell.value) std::printf("   no cell lookup: %s\n", f.cell.why.c_str());
    CHECK(f.cell.value && f.cell.value->function == b->cell && f.cell.value->inEax == b->cellInEax);
    CHECK(f.cell.value && f.cell.value->point == 0 && f.cell.value->cell == 0xC && f.cell.value->hint == 0xE);
    if (!f.mode.value) std::printf("   no mode: %s\n", f.mode.why.c_str());
    CHECK(f.mode.value && f.mode.value->holder == b->modeHolder && f.mode.value->offset == b->modeOffset && f.mode.value->dead == 7);
    if (b->cursor) CHECK(f.cursor.value && f.cursor.value->flag == b->cursor && f.hasCursorCommand);
    else CHECK(!f.cursor.value && !f.hasCursorCommand);
    if (b->crosshairDraw) {
        if (!f.crosshair.value) std::printf("   no crosshair: %s\n", f.crosshair.why.c_str());
        CHECK(f.crosshair.value && f.crosshair.value->draw == b->crosshairDraw && f.crosshair.value->bitmap == b->crosshairBitmap &&
              f.crosshair.value->centre == b->crosshairCentre);
    } else {
        CHECK(!f.crosshair.value);
    }
    if (!f.pick.value) std::printf("   no pick: %s\n", f.pick.why.c_str());
    CHECK(f.pick.value && f.pick.value->x == b->pickX && f.pick.value->y == b->pickY);
}

}  // namespace

int main() {
    uht::test::Run("TheDecoderReadsTheStoresDiscoveryLooksFor", [] { TheDecoderReadsTheStoresDiscoveryLooksFor(); });
    uht::test::Run("TheImmediatesReadAsDiscoveryComparesThem", [] { TheImmediatesReadAsDiscoveryComparesThem(); });
    uht::test::Run("AnglesAreBankPitchHeadingTurnedHeadingFirst", [] { AnglesAreBankPitchHeadingTurnedHeadingFirst(); });
    uht::test::Run("TheCameraGoesIntoTheSharedFrame", [] { TheCameraGoesIntoTheSharedFrame(); });
    uht::test::Run("AViewSurvivesTheRoundTrip", [] { AViewSurvivesTheRoundTrip(); });
    uht::test::Run("ARollRightLowersTheViewsRight", [] { ARollRightLowersTheViewsRight(); });
    uht::test::Run("ZoomOneIsNinetyDegreesWide", [] { ZoomOneIsNinetyDegreesWide(); });
    uht::test::Run("TheAimShowsWhereTheDrawnViewPutsIt", [] { TheAimShowsWhereTheDrawnViewPutsIt(); });
    uht::test::Run("TheTraceFindsTheFirstSolid", [] { TheTraceFindsTheFirstSolid(); });
    const char* exes = std::getenv("DARK_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No exe named in DARK_GAME_EXES: the installed-game check did not run.\n");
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
