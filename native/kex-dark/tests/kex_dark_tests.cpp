// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "discover.h"
#include "kex_math.h"
#include <cameraunlock/memory/process_memory.h>
#include "scan_image.h"

using namespace uht::kexdark;
using uht::test::Near;
namespace dark = uht::dark;

namespace {

constexpr std::uint16_t kQuarterTurn = 16384;

// A 1280x720 screen, at a zoom and ratio of 1.
constexpr double kCx = 640, kCy = 360, kZoom = 1.0, kRatio = 1.0;

void AimAheadIsTheScreensCentre() {
    double x = 0, y = 0;
    CHECK(OnScreen({10, 0, 0}, false, {}, {}, kZoom, kRatio, kCx, kCy, x, y) && Near(x, kCx) && Near(y, kCy));
    CHECK(OnScreen({1, 0, 0}, true, {}, {}, kZoom, kRatio, kCx, kCy, x, y) && Near(x, kCx) && Near(y, kCy));
    // Turned a quarter left, the world's +y is ahead.
    CHECK(OnScreen({0, 5, 0}, false, {}, {0, 0, kQuarterTurn}, kZoom, kRatio, kCx, kCy, x, y) && Near(x, kCx, 1e-6) && Near(y, kCy, 1e-6));
}

void TheFrustumsEdgesAreTheScreensEdges() {
    // The frustum is 1 / zoom wide either side: a point that far to the left
    // for each unit ahead is on the screen's left edge.
    const double zoom = 1.25, ratio = 0.9;
    double x = 0, y = 0;
    CHECK(OnScreen({1, 1 / zoom, 0}, true, {}, {}, zoom, ratio, kCx, kCy, x, y) && Near(x, 0, 1e-9) && Near(y, kCy, 1e-9));
    CHECK(OnScreen({1, -1 / zoom, 0}, true, {}, {}, zoom, ratio, kCx, kCy, x, y) && Near(x, 2 * kCx, 1e-9));
    // It is height * ratio / (width * zoom) high: that far up is the top edge.
    const double up = (2 * kCy) * ratio / ((2 * kCx) * zoom);
    CHECK(OnScreen({1, 0, up}, true, {}, {}, zoom, ratio, kCx, kCy, x, y) && Near(x, kCx, 1e-9) && Near(y, 0, 1e-9));
    CHECK(OnScreen({1, 0, -up}, true, {}, {}, zoom, ratio, kCx, kCy, x, y) && Near(y, 2 * kCy, 1e-9));
}

void APointBehindOrAnUnknownViewIsNotOnTheScreen() {
    double x = 0, y = 0;
    CHECK(!OnScreen({-1, 0, 0}, true, {}, {}, kZoom, kRatio, kCx, kCy, x, y));
    CHECK(!OnScreen({0, 1, 0}, true, {}, {}, kZoom, kRatio, kCx, kCy, x, y));
    // Before the first render the context's zoom and ratio are not known.
    CHECK(!OnScreen({1, 0, 0}, true, {}, {}, 0, kRatio, kCx, kCy, x, y));
    CHECK(!OnScreen({1, 0, 0}, true, {}, {}, kZoom, 0, kCx, kCy, x, y));
}

void ALeanLeftPutsTheAimRightOfCentre() {
    // The aim meets a wall 10 feet ahead of the clean eye; the drawn eye is
    // half a foot to its left (+y) and a little up.
    double x = 0, y = 0;
    CHECK(OnScreen({10, 0, 0}, false, {0, 0.5, 0.2}, {}, kZoom, kRatio, kCx, kCy, x, y) && x > kCx && y > kCy);
    // The same aim at infinity does not move with the eye.
    CHECK(OnScreen({1, 0, 0}, true, {0, 0.5, 0.2}, {}, kZoom, kRatio, kCx, kCy, x, y) && Near(x, kCx) && Near(y, kCy));
    // A head turned left puts the aim right of centre; looking down puts it up.
    CHECK(OnScreen({1, 0, 0}, true, {}, {0, 0, 1000}, kZoom, kRatio, kCx, kCy, x, y) && x > kCx && Near(y, kCy, 1e-6));
    CHECK(OnScreen({1, 0, 0}, true, {}, {0, 1000, 0}, kZoom, kRatio, kCx, kCy, x, y) && y < kCy && Near(x, kCx, 1e-6));
}

// The zoom an FOV setting of 100 gives, unwidened (cam_user.cfg "fov 100"; the
// camera's zoom times the FOV scale is 0.8391 in the owner's log of
// 2026-12-04). The zoom setter widens it further where the display mode asks.
constexpr double kZoom100 = 0.83910;
constexpr double kPi = 3.14159265358979323846;

// Where KEX puts a direction in the camera's frame (ahead, left, up) on a
// canvas, as its projection is built (Steam build 0x32B920): 1 / zoom wide
// either side and height * ratio / (width * zoom) high, from the canvas's own
// width and height; then into pixels round the screen's centre, (cx, cy).
void KexProjects(double ahead, double left, double up, double zoom, double ratio, double width, double height, double cx, double cy,
                 double& x, double& y) {
    const double halfWide = 1 / zoom, halfHigh = height * ratio / (width * zoom);
    x = cx * (1 - left / ahead / halfWide);
    y = cy * (1 - up / ahead / halfHigh);
}

struct Screen {
    const char* name;
    double width, height;
};
constexpr Screen kScreens[] = {{"16:9", 1280, 720}, {"16:9", 2560, 1440}, {"21:9", 3440, 1440}, {"32:9", 5120, 1440}, {"4:3", 1024, 768}};

// A head turned and tipped, with the aim straight ahead of the clean view:
// the crosshair goes where KEX draws that direction, at every screen shape
// and at the owner's FOV and two others, and at a ratio other than 1.
void TheCrosshairIsWhereKexDrawsTheAim() {
    const double turn = 20 * kPi / 180, tip = 10 * kPi / 180;
    const Angles drawn{0, dark::FromRadians(-tip), dark::FromRadians(-turn)};
    const dark::Axes d = dark::AxesOf(drawn);
    const V3 aim{1, 0, 0};
    for (const Screen& s : kScreens)
        for (const double zoom : {kZoom100, 1.0, 1.6})
            for (const double ratio : {1.0, 0.75}) {
                const double cx = s.width / 2, cy = s.height / 2;
                double x = 0, y = 0, kx = 0, ky = 0;
                KexProjects(dark::Dot(aim, d.forward), dark::Dot(aim, d.left), dark::Dot(aim, d.up), zoom, ratio, s.width, s.height, cx, cy,
                            kx, ky);
                const bool on = OnScreen(aim, true, {}, drawn, zoom, ratio, cx, cy, x, y);
                if (!(on && Near(x, kx, 1e-6) && Near(y, ky, 1e-6)))
                    std::printf("   %s %.0fx%.0f zoom %.4f ratio %.2f: (%.2f, %.2f), KEX draws it at (%.2f, %.2f)\n", s.name,
                                s.width, s.height, zoom, ratio, x, y, kx, ky);
                CHECK(on && Near(x, kx, 1e-6) && Near(y, ky, 1e-6));
                // Turned right and tipped up, the aim is left of centre and below it.
                CHECK(x < cx && y > cy);
            }
}

// The owner's report (2026-12-04): at FOV 100 on a 1280x720 screen the
// crosshair moved too far for the head's turn, put on the screen at the zoom
// of 1.0 the context held when the view was set up. At a drawn zoom of 0.8391
// a head turned 20 degrees right shows the aim tan(20) * 0.8391 of the half
// width left of centre, where a zoom of 1.0 put it tan(20) of it left.
void AtZoom0839A20DegreeTurnMovesTheCrosshair195Pixels() {
    const double turn = 20 * kPi / 180;
    double x = 0, y = 0;
    CHECK(OnScreen({1, 0, 0}, true, {}, {0, 0, dark::FromRadians(-turn)}, kZoom100, 1.0, kCx, kCy, x, y));
    CHECK(Near(x, kCx - std::tan(turn) * kZoom100 * kCx, 0.05) && Near(x, 444.5, 0.1) && Near(y, kCy, 1e-6));
    CHECK(OnScreen({1, 0, 0}, true, {}, {0, 0, dark::FromRadians(-turn)}, 1.0, 1.0, kCx, kCy, x, y) && Near(x, 407.1, 0.1));
}

// What discovery finds in a build, as offsets from the image's base. The
// Steam build's were read off it before discovery was written. The
// Epic build is a different exe of the same code (EOS in place of Steam,
// stamped 15 minutes apart); its values are discovery's own, with the world
// render's reads of the player's object and camera and the view setup's
// reads of the angles and the context checked in its bytes, and every offset
// between them the same as in the Steam build.
struct InstalledBuild {
    const char* game;
    std::uint32_t timeDateStamp, sizeOfImage;
    std::uintptr_t playerCamera, renderFrame, zoomScale, viewSetup, viewContext;
    std::int32_t viewZoom, viewRatio;
    std::uintptr_t raycastService;
    std::int32_t raycastSlot;
    std::uintptr_t modeHolder;
    std::int32_t modeOffset;
    std::uintptr_t cursor, crosshairDraw, crosshairBitmap, crosshairCentre, pickX, pickY;
    // The view's zoom setter. The Steam build's was read off it in Ghidra: at
    // 0x8DBA80 it stores xmm0 at [context + 0x1A8] and jumps to the frustum's
    // update.
    std::optional<std::uintptr_t> zoomSet;
};

// The camera's layout and the dead mode, the same in both builds, as the
// backend kept them before discovery read them: the world render at the Steam
// build's 0x27C1C6 loads the camera into r14 and reads the mode at +0
// (compared with 3 and 4), the eye at +8, the angles at +0x14, the object at
// +0x20 and the interpolated eye through lea rax, [r14 + 0x24]; the Dark
// Engine's toggle_mouse handler (0x30C100) leaves on its cmp dword [rax + 0x24], 7
// at 0x30C141.
constexpr found::CameraLayout kCamera{0x00, 0x08, 0x14, 0x20, 0x24};
constexpr std::int32_t kDeadMode = 7;

std::vector<InstalledBuild> InstalledBuilds() {
    return {
        {"Steam, 2026-02-16 (SystemShock2Remastered.exe, 16,670,792 bytes)", 0x6992894B, 0x01676000, 0x14DE720, 0x27C0B0, 0xDC237C,
         0x8DB740, 0x127AAD0, 0x1A8, 0x1AC, 0x14DD020, 0xA0, 0x14DE728, 0x24, 0x14D147C, 0x617C0, 0x1345CF0, 0x1316988, 0x1317938, 0x13179B8,
         0x8DBA80},
        {"Epic (SystemShock2Remastered.exe, 16,383,488 bytes)", 0x69928CC4, 0x0162D000, 0x14D1518, 0x2736A0, 0xDB636C, 0x8D2AC0, 0x126D9C0, 0x1A8,
         0x1AC, 0x14CFE20, 0xA0, 0x14D1520, 0x24, 0x14C43EC, 0x613C0, 0x1338C60, 0x1309878, 0x130A828, 0x130A8A8,
         // The Epic exe has not been on this machine since before the zoom
         // setter was found (2026-12-04), so it was not read.
         std::nullopt},
    };
}

void InstalledGame(const std::wstring& path) {
    std::printf("installed game %ls\n", path.c_str());
    const std::uintptr_t base = tools::MapImage(path);
    const auto nt = base + *reinterpret_cast<const std::uint32_t*>(base + 0x3C);
    const std::uint32_t stamp = *reinterpret_cast<const std::uint32_t*>(nt + 8);
    const std::uint32_t size = *reinterpret_cast<const std::uint32_t*>(nt + 0x50);
    const std::vector<InstalledBuild> builds = InstalledBuilds();
    const auto b = std::find_if(builds.begin(), builds.end(),
                                [&](const InstalledBuild& x) { return x.timeDateStamp == stamp && x.sizeOfImage == size; });
    if (b == builds.end()) {
        CHECK(!"the build is one of those with values to compare");
        std::printf("   time_date_stamp 0x%08X, size_of_image 0x%08X\n", stamp, size);
        return;
    }
    std::printf("   %s\n", b->game);
    const cameraunlock::memory::ProcessMemory mem;
    const cameraunlock::memory::LoadedModule module(base, cameraunlock::memory::Pages::Copied);
    const found::Found f = found::Discover(mem, module.Map(), module);
    const auto o = [&](std::uintptr_t a) { return a - base; };
    CHECK(o(f.core.playerCamera) == b->playerCamera && o(f.core.playerObject) == b->playerCamera - 8);
    CHECK(o(f.core.renderFrame) == b->renderFrame && o(f.core.zoomScale) == b->zoomScale);
    const found::CameraLayout& c = f.core.camera;
    CHECK(c.mode == kCamera.mode && c.eye == kCamera.eye && c.angles == kCamera.angles && c.object == kCamera.object &&
          c.interpolatedEye == kCamera.interpolatedEye);
    if (!f.view.value) std::printf("   no view: %s\n", f.view.why.c_str());
    CHECK(f.view.value && o(f.view.value->setup) == b->viewSetup && o(f.view.value->context) == b->viewContext && f.view.value->zoom == b->viewZoom &&
          f.view.value->ratio == b->viewRatio);
    if (f.view.value && !b->zoomSet)
        std::printf("   no zoom setter recorded for this build; discovery finds it at +%llX\n",
                    static_cast<unsigned long long>(o(f.view.value->zoomSet)));
    if (b->zoomSet) CHECK(f.view.value && o(f.view.value->zoomSet) == *b->zoomSet);
    if (!f.raycast.value) std::printf("   no raycast: %s\n", f.raycast.why.c_str());
    CHECK(f.raycast.value && o(f.raycast.value->service) == b->raycastService && f.raycast.value->slot == b->raycastSlot);
    if (!f.mode.value) std::printf("   no mode: %s\n", f.mode.why.c_str());
    CHECK(f.mode.value && o(f.mode.value->holder) == b->modeHolder && f.mode.value->offset == b->modeOffset && f.mode.value->dead == kDeadMode);
    if (!f.cursor.value) std::printf("   no cursor: %s\n", f.cursor.why.c_str());
    CHECK(f.cursor.value && o(f.cursor.value->flag) == b->cursor);
    if (!f.crosshair.value) std::printf("   no crosshair: %s\n", f.crosshair.why.c_str());
    CHECK(f.crosshair.value && o(f.crosshair.value->draw) == b->crosshairDraw && o(f.crosshair.value->bitmap) == b->crosshairBitmap &&
          o(f.crosshair.value->centre) == b->crosshairCentre);
    if (!f.pick.value) std::printf("   no pick: %s\n", f.pick.why.c_str());
    CHECK(f.pick.value && o(f.pick.value->x) == b->pickX && o(f.pick.value->y) == b->pickY);
}

}  // namespace

int main() {
    uht::test::Run("AimAheadIsTheScreensCentre", [] { AimAheadIsTheScreensCentre(); });
    uht::test::Run("TheFrustumsEdgesAreTheScreensEdges", [] { TheFrustumsEdgesAreTheScreensEdges(); });
    uht::test::Run("APointBehindOrAnUnknownViewIsNotOnTheScreen", [] { APointBehindOrAnUnknownViewIsNotOnTheScreen(); });
    uht::test::Run("ALeanLeftPutsTheAimRightOfCentre", [] { ALeanLeftPutsTheAimRightOfCentre(); });
    uht::test::Run("TheCrosshairIsWhereKexDrawsTheAim", [] { TheCrosshairIsWhereKexDrawsTheAim(); });
    uht::test::Run("AtZoom0839A20DegreeTurnMovesTheCrosshair195Pixels", [] { AtZoom0839A20DegreeTurnMovesTheCrosshair195Pixels(); });
    const wchar_t* exes = _wgetenv(L"KEX_DARK_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No exe named in KEX_DARK_GAME_EXES: the installed-game check did not run.\n");
    } else {
        const std::wstring list = exes;
        for (std::size_t start = 0; start <= list.size();) {
            const std::size_t end = list.find(L';', start);
            const std::wstring one = list.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
            if (!one.empty()) {
                try {
                    InstalledGame(one);
                } catch (const std::exception& e) {
                    ++uht::test::g_failures;
                    std::printf("FAIL InstalledGame %ls threw: %s\n", one.c_str(), e.what());
                }
            }
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
    }
    return uht::test::Tally();
}
