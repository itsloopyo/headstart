// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>

#include <cameraunlock/unreal/ue_math.h>

#include "check.h"
#include "discover.h"
#include <cameraunlock/memory/pe_image.h>
#include "map_module.h"
#include "profile.h"
#include "titanium_math.h"

using namespace uht::titanium;
using uht::kPi;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

namespace {

bool Same(const V3& a, const V3& b, double tol = 1e-6) { return Near(a.x, b.x, tol) && Near(a.y, b.y, tol) && Near(a.z, b.z, tol); }

const Rot kViews[] = {{0, 0, 0}, {0, 40, 0}, {-20, -130, 0}, {25, 75, 15}, {-60, 200, -30}};

// A view taken into the game's frame and back is the same view.
void TheFrameRoundTrips() {
    for (const Rot& r : kViews) {
        const Vec3 eye{120, -340, 75};
        const Frame f = FromShared(eye, r);
        CHECK(FrameError(f) < 1e-9);
        Vec3 e2;
        Rot r2;
        ToShared(f, e2, r2);
        CHECK(Near(e2.x, eye.x) && Near(e2.y, eye.y) && Near(e2.z, eye.z));
        const Frame back = FromShared(e2, r2);
        CHECK(Same(back.right, f.right) && Same(back.up, f.up) && Same(back.ahead, f.ahead));
    }
}

// The shared neutral view looks along the game's Z with its Y up, and a
// shared yaw to the right turns the game's ahead towards its X.
void TheAxesGoAcrossAsATurn() {
    const Frame level = FromShared({}, {0, 0, 0});
    CHECK(Same(level.ahead, {0, 0, 1}) && Same(level.right, {1, 0, 0}) && Same(level.up, {0, 1, 0}));
    const Frame right = FromShared({}, {0, 30, 0});
    CHECK(right.ahead.x > 0.4 && Near(right.ahead.y, 0));
    const Frame up = FromShared({}, {20, 0, 0});
    CHECK(up.ahead.y > 0.3);
    CHECK(Same(FromSharedPoint({100, 200, 300}), {2, 3, 1}));
}

// The view written beside the world matrix is its inverse: a point through the
// world matrix and back through the view lands where it started.
void TheViewInvertsTheWorldMatrix() {
    for (const Rot& r : kViews) {
        const Frame f = FromShared({250, 80, -40}, r);
        float world[16], view[16];
        ToWorld(f, world);
        ToView(f, view);
        const double p[4] = {0.3, -1.2, 4.0, 1.0};
        double w[4] = {}, back[4] = {};
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 4; ++k) w[c] += p[k] * world[k * 4 + c];
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 4; ++k) back[c] += w[k] * view[k * 4 + c];
        for (int i = 0; i < 4; ++i) CHECK(Near(back[i], p[i], 1e-4));
        CHECK(Same(FromWorld(world).eye, f.eye, 1e-4));
    }
}

// A second camera moved as the first was keeps where it sits from the first.
void ASecondCameraMovesAlike() {
    const Frame clean = FromShared({0, 0, 170}, {0, 10, 0});
    const Frame posed = FromShared({5, 20, 172}, {-8, 35, 4});
    const Frame b = FromShared({-200, 30, 190}, {-5, 12, 0});
    const Frame moved = MovedAlike(clean, posed, b);
    CHECK(FrameError(moved) < 1e-9);
    const V3 offset = b.eye - clean.eye;
    const V3 local{Dot(offset, clean.right), Dot(offset, clean.up), Dot(offset, clean.ahead)};
    const V3 movedOffset = moved.eye - posed.eye;
    CHECK(Same({Dot(movedOffset, posed.right), Dot(movedOffset, posed.up), Dot(movedOffset, posed.ahead)}, local));
    CHECK(Near(Dot(moved.ahead, posed.ahead), Dot(b.ahead, clean.ahead)));
    const Frame same = MovedAlike(clean, posed, clean);
    CHECK(Same(same.eye, posed.eye) && Same(same.ahead, posed.ahead) && Same(same.up, posed.up));
}

// A right-handed or scaled matrix is not a camera.
void ABentFrameIsRefused() {
    Frame f = FromShared({}, {0, 0, 0});
    CHECK(FrameError(f) < 1e-9);
    Frame mirrored = f;
    mirrored.right = f.right * -1.0;
    CHECK(FrameError(mirrored) > kMostSkew);
    Frame scaled = f;
    scaled.up = f.up * 1.1;
    CHECK(FrameError(scaled) > kMostSkew);
}

// The clean aim's spot on the screen, seen from the head: unmoved with the
// head level, across by the turn's tangent over the lens's for a turn,
// nearer the middle by the tangents' ratio through a wider lens, and nowhere
// for a direction behind the head.
void TheAimIsReprojected() {
    const double tanX = std::tan(35 * kPi / 180), tanY = tanX / (16.0 / 9);
    const Tangents lens{tanX, tanY};
    const Frame clean = FromShared({0, 0, 170}, {0, 10, 0});
    const ScreenPoint aim{0.5, 0.42};
    const std::optional<ScreenPoint> same = Reprojected(clean, lens, clean, lens, aim);
    CHECK(same && Near(same->x, 0.5) && Near(same->y, 0.42));
    const std::optional<ScreenPoint> moved = Reprojected(clean, lens, FromShared({30, -20, 175}, {0, 10, 0}), lens, aim);
    CHECK(moved && Near(moved->x, 0.5) && Near(moved->y, 0.42));
    const std::optional<ScreenPoint> right = Reprojected(clean, lens, FromShared({0, 0, 170}, {0, 30, 0}), lens, {0.5, 0.5});
    CHECK(right && Near(right->x, 0.5 - std::tan(20 * kPi / 180) / (2 * tanX), 1e-9) && Near(right->y, 0.5, 1e-9));
    const std::optional<ScreenPoint> up = Reprojected(clean, lens, FromShared({0, 0, 170}, {15, 10, 0}), lens, {0.5, 0.5});
    CHECK(up && Near(up->x, 0.5, 1e-9) && Near(up->y, 0.5 + std::tan(15 * kPi / 180) / (2 * tanY), 1e-9));
    const std::optional<ScreenPoint> wider = Reprojected(clean, lens, clean, {2 * tanX, 2 * tanY}, {0.7, 0.42});
    CHECK(wider && Near(wider->x, 0.6, 1e-9) && Near(wider->y, 0.46, 1e-9));
    CHECK(!Reprojected(clean, lens, FromShared({0, 0, 170}, {0, 190, 0}), lens, aim));
}

bool ParseThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::exception& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"titanium\"\n";

// The backend finds what it reads in the game's code, so a profile names no
// path, and it reads no lean standoff.
void AProfileNamesNoPath() {
    CHECK(profile::Parse(kGame, "test.toml").name == "X");
    CHECK(ParseThrowsWith(kGame + "[collision]\nradius_cm = 12\n", "collision"));
    CHECK(ParseThrowsWith(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"a\"\n", "reads nothing by name"));
    CHECK(ParseThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "reads nothing by name"));
    CHECK(ParseThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"hpl\"\n", "titanium"));
}

void FirstPersonReadsItsEye() {
    const profile::Profile p = profile::Parse(
        kGame + "[first_person]\njoint = \"Head\"\neye_offset_m = [0, 0.05, 0.1]\nnear_clip_m = 0.05\n[hotkeys]\nfirst_person = \"End\"\n", "test.toml");
    CHECK(p.firstPerson && p.firstPerson->joint == "Head" && p.firstPerson->eyeOffsetM[1] == 0.05 && p.firstPerson->eyeOffsetM[2] == 0.1 &&
          p.firstPerson->nearClipM == 0.05 && p.firstPerson->key == "End");
    CHECK(!profile::Parse(kGame, "test.toml").firstPerson);
    CHECK(ParseThrowsWith(kGame + "[first_person]\neye_offset_m = [0, 0, 0]\n", "joint"));
    CHECK(ParseThrowsWith(kGame + "[first_person]\njoint = \"Head\"\nnear_clip_m = 2\n", "near_clip_m"));
    CHECK(ParseThrowsWith(kGame + "[hotkeys]\nfirst_person = \"End\"\n", "needs a [first_person]"));
}

// What discovery finds in one installed prototype2engine.dll, the values the
// backend used in the running game on 2026-11-12, where the posed hand-over
// moved the drawn view and the running states and the camera manager's bits
// read the menus, the pause screen and play apart.
struct InstalledBuild {
    const char* game;
    std::uint32_t timeDateStamp, sizeOfImage;
    std::uint32_t cameraVtable, handover, copy, managerGlobal, stateTable, runningStates, inGameVtable;
    std::uint32_t hudUpdate, hudVariable, hudSet, hudFlush, stageAcross, stageDown, stageLeft, stageTop;
    std::uint32_t localPlayer, jointPosition, inVehicle, dead;
};

void InstalledGame(const std::string& path) {
    std::printf("installed game %s\n", path.c_str());
    const InstalledBuild builds[] = {
        {"Prototype 2, Steam build 19788008", 0x68B09A3A, 0xF64000, 0xADD080, 0x69E760, 0x7FEE90, 0xDD0864, 0xDFA290, 0xDFA294, 0x9FB328,
         0x366E70, 0x358D80, 0x6CB070, 0x6CB020, 0xC9EFD0, 0xC9EFCC, 0xC9EFC4, 0xC9EFC8, 0x698DB0, 0x399C50, 0x39B230, 0x399D90},
    };
    const tools::Mapped m = tools::MapModule(std::wstring(path.begin(), path.end()));
    const cameraunlock::memory::pe::Image image(m.bytes.data(), m.imageBase);
    const std::uint32_t nt = image.U32(0x3C);
    const std::uint32_t stamp = image.U32(nt + 8), size = image.U32(nt + 0x50);
    const InstalledBuild* b = nullptr;
    for (const InstalledBuild& x : builds)
        if (x.timeDateStamp == stamp && x.sizeOfImage == size) b = &x;
    if (!b) {
        CHECK(!"the build is one of those with values to compare");
        std::printf("   time_date_stamp 0x%08X, size_of_image 0x%08X\n", stamp, size);
        return;
    }
    std::printf("   %s\n", b->game);
    const found::Found f = found::Discover(image);
    CHECK(f.camera.vtable == b->cameraVtable && f.camera.view == 0x48 && f.camera.world == 0x88 && f.camera.hfov == 0xC && f.camera.nearPlane == 0x18);
    CHECK(f.camera.setFov == 0x7FEFB0 && f.camera.ortho == 8 && f.camera.aspect == 0x14 && f.camera.tanAcross == 0x20 && f.camera.tanDown == 0x24);
    CHECK(f.handover.function == b->handover && f.handover.copy == b->copy);
    if (!f.cameras.value) std::printf("   no camera manager: %s\n", f.cameras.why.c_str());
    CHECK(f.cameras.value && f.cameras.value->global == b->managerGlobal && f.cameras.value->flags == 0 && f.cameras.value->game == 0 &&
          f.cameras.value->dramatic == 1 && f.cameras.value->scripted == 2 && f.cameras.value->framer == 3);
    if (!f.states.value) std::printf("   no game states: %s\n", f.states.why.c_str());
    CHECK(f.states.value && f.states.value->table == b->stateTable && f.states.value->stride == 0x4C && f.states.value->running == b->runningStates &&
          f.states.value->nis == 10 && f.states.value->inGame == b->inGameVtable);
    if (!f.hud.value) std::printf("   no HUD: %s\n", f.hud.why.c_str());
    CHECK(f.hud.value && f.hud.value->update == b->hudUpdate && f.hud.value->variable == b->hudVariable && f.hud.value->set == b->hudSet &&
          f.hud.value->value == 8 && f.hud.value->flush == b->hudFlush);
    CHECK(f.hud.value && f.hud.value->across == b->stageAcross && f.hud.value->down == b->stageDown && f.hud.value->left == b->stageLeft &&
          f.hud.value->top == b->stageTop);
    CHECK(f.hud.value && f.hud.value->weapon.path == "_level0.mcAnchor.manualTargetHUD" && f.hud.value->weapon.element == 0x7A8 &&
          f.hud.value->weapon.y == 0x40 && f.hud.value->vehicle.path == "_level0.mcAnchor.vehicleReticulesHUD" && f.hud.value->vehicle.element == 0xA38 &&
          f.hud.value->vehicle.y == 0x40);
    CHECK(f.hud.value && f.hud.value->powers.path == "_level0.mcAnchor.mcSwitchReticule" && f.hud.value->powers.element == 0 &&
          f.hud.value->powers.x == 0xC10 && f.hud.value->powers.y == 0xBD8 && f.hud.value->weapon.x == 0 && f.hud.value->vehicle.x == 0);
    CHECK(f.hud.value && f.hud.value->floatingLock == 0x3668A0 && f.hud.value->lockTarget == 0x364F70 && f.hud.value->markerX == 4 &&
          f.hud.value->markerY == 8);
    if (!f.player.value) std::printf("   no player: %s\n", f.player.why.c_str());
    CHECK(f.player.value && f.player.value->local == b->localPlayer && f.player.value->joint == b->jointPosition &&
          f.player.value->inVehicle == b->inVehicle && f.player.value->dead == b->dead);
    // The pose layout read in the running game: the core pose at +0Ch, its
    // count at +4, the component's pose at +4 and a handle slot's generation
    // at +4.
    if (!f.headHide.value) std::printf("   no pose: %s\n", f.headHide.why.c_str());
    CHECK(f.headHide.value && f.headHide.value->core == 0x0C && f.headHide.value->coreCount == 4 && f.headHide.value->poseInComponent == 4 &&
          f.headHide.value->generation == 4 && f.headHide.value->skeleton == 8 && f.headHide.value->dirty == 0x30);
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "titanium_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("TheFrameRoundTrips", [] { TheFrameRoundTrips(); });
    uht::test::Run("TheAxesGoAcrossAsATurn", [] { TheAxesGoAcrossAsATurn(); });
    uht::test::Run("TheViewInvertsTheWorldMatrix", [] { TheViewInvertsTheWorldMatrix(); });
    uht::test::Run("ASecondCameraMovesAlike", [] { ASecondCameraMovesAlike(); });
    uht::test::Run("ABentFrameIsRefused", [] { ABentFrameIsRefused(); });
    uht::test::Run("TheAimIsReprojected", [] { TheAimIsReprojected(); });
    uht::test::Run("AProfileNamesNoPath", [] { AProfileNamesNoPath(); });
    uht::test::Run("FirstPersonReadsItsEye", [] { FirstPersonReadsItsEye(); });
    const char* dlls = std::getenv("TITANIUM_GAME_DLLS");
    if (!dlls || !*dlls) {
        std::printf("No module named in TITANIUM_GAME_DLLS: the installed-game check did not run.\n");
    } else {
        const std::string list = dlls;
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
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
