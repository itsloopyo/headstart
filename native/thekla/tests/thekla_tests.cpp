// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "check.h"
#include "discover.h"
#include <cameraunlock/memory/process_memory.h>
#include "scan_image.h"
#include "thekla_math.h"

using namespace uht::thekla;
using uht::test::Near;

namespace {

constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

Quat About(const V3& axis, double deg) {
    const double h = deg * kDegToRad / 2;
    return {axis.x * std::sin(h), axis.y * std::sin(h), axis.z * std::sin(h), std::cos(h)};
}

// A camera at `eye` looking along +x (y left, z up), with the screen's plane
// `near` ahead, as the refresh lays its basis out: u runs right across 2 *
// scale, v up, so a 16:9 screen's v runs from 0 to 9/16.
constexpr double kAspect = 9.0 / 16.0;
ScreenBasis Ahead(const V3& eye, double nearPlane = 0.06, double scale = 0.05) {
    ScreenBasis b;
    b.scale = scale;
    b.origin = eye;
    b.axisU = {0, -1, 0};
    b.axisV = {0, 0, 1};
    b.corner = eye + V3{nearPlane, 0, 0} - b.axisU * scale - b.axisV * (scale * kAspect);
    return b;
}

void AheadIsTheScreensCentre() {
    const ScreenBasis b = Ahead({3, -2, 1});
    double u = 0, v = 0;
    CHECK(Project(b, {1, 0, 0}, u, v) && Near(u, 0.5, 1e-12) && Near(v, 0.5 * kAspect, 1e-12));
    CHECK(Project(b, {40, 0, 0}, u, v) && Near(u, 0.5, 1e-12) && Near(v, 0.5 * kAspect, 1e-12));
}

void ProjectUndoesTheUnproject() {
    const ScreenBasis b = Turned(Ahead({1, 2, 3}), Normalized(Mul(About({0, 0, 1}, 33), About({0, 1, 0}, -12))));
    for (const auto& [u0, v0] : {std::pair{0.1, 0.05}, std::pair{0.5, 0.28}, std::pair{0.93, 0.5}, std::pair{-0.2, 0.7}}) {
        double u = 0, v = 0;
        CHECK(Project(b, Unproject(b, u0, v0) * 7.5, u, v) && Near(u, u0, 1e-9) && Near(v, v0, 1e-9));
    }
}

void BehindOrAlongTheScreenIsNotDrawn() {
    const ScreenBasis b = Ahead({});
    double u = 0, v = 0;
    CHECK(!Project(b, {-1, 0, 0}, u, v));
    CHECK(!Project(b, {-1, 0.3, 0.1}, u, v));
    CHECK(!Project(b, {0, 1, 0}, u, v));
}

void AHeadTurnedLeftDrawsTheCleanAimRightOfCentre() {
    // Turning left is about +z (x toward the left, +y).
    const ScreenBasis clean = Ahead({});
    double u = 0, v = 0;
    CHECK(Project(Turned(clean, About({0, 0, 1}, 10)), {1, 0, 0}, u, v) && u > 0.5 && Near(v, 0.5 * kAspect, 1e-9));
    // Looking up (x toward z, about -y) draws it below.
    CHECK(Project(Turned(clean, About({0, 1, 0}, -10)), {1, 0, 0}, u, v) && v < 0.5 * kAspect && Near(u, 0.5, 1e-9));
    // A roll leaves it at the centre.
    CHECK(Project(Turned(clean, About({1, 0, 0}, 25)), {1, 0, 0}, u, v) && Near(u, 0.5, 1e-9) && Near(v, 0.5 * kAspect, 1e-9));
}

// The basis of a camera turned by `q`, as the refresh lays it out for it.
ScreenBasis Facing(const Quat& q, const V3& eye) { return Turned(Ahead(eye), q); }

void TheHeadTurnIsTakenInTheCleanCamerasOwnFrame() {
    // A camera yawed and pitched, and the head turned 10 degrees left about
    // the camera's own up: the clean aim shows right of centre and level,
    // and the posed view's own forward at the centre.
    const Quat clean = Normalized(Mul(About({0, 0, 1}, 30), About({0, 1, 0}, 20)));
    const Quat posed = Normalized(Mul(clean, About({0, 0, 1}, 10)));
    const ScreenBasis drawn = Turned(Facing(clean, {}), HeadTurn(posed, clean));
    double u = 0, v = 0;
    CHECK(Project(drawn, Forward(clean), u, v) && u > 0.5 && Near(v, 0.5 * kAspect, 1e-9));
    CHECK(Project(drawn, Forward(posed), u, v) && Near(u, 0.5, 1e-9) && Near(v, 0.5 * kAspect, 1e-9));
    // Composed the other way round, the turn would not keep the aim level.
    const ScreenBasis wrong = Turned(Facing(clean, {}), Normalized(Mul(Conjugate(clean), posed)));
    CHECK(Project(wrong, Forward(posed), u, v) && !(Near(u, 0.5, 1e-6) && Near(v, 0.5 * kAspect, 1e-6)));
}

void TheScreensTopComesFromTheFov() {
    // The test basis is 0.06 from its eye and 0.1 wide: 9/16 of that high at
    // a vertical FOV whose half has a tangent of 0.46875.
    const double fov = 2 * std::atan(0.46875);
    CHECK(Near(VTop(Ahead({}), fov), kAspect, 1e-12));
    CHECK(Near(VTop(Facing(Normalized(Mul(About({0, 0, 1}, 70), About({1, 0, 0}, 15))), {4, 5, 6}), fov), kAspect, 1e-12));
    CHECK(OnScreen(0.5, 0.3, kAspect) && OnScreen(0, 0, kAspect) && OnScreen(1, kAspect, kAspect));
    CHECK(!OnScreen(-0.01, 0.3, kAspect) && !OnScreen(1.01, 0.3, kAspect) && !OnScreen(0.5, -0.01, kAspect) && !OnScreen(0.5, 0.57, kAspect));
    CHECK(OnScreen(0.5, 0.9, 0));
}

void ALeanLeftDrawsANearPointRightOfCentre() {
    // The drawn eye is 0.3 m left of the clean one; a wall 2 m ahead.
    const ScreenBasis clean = Ahead({});
    const V3 drawnEye{0, 0.3, 0};
    double u = 0, v = 0;
    CHECK(Project(clean, V3{2, 0, 0} - drawnEye, u, v) && u > 0.5 && Near(v, 0.5 * kAspect, 1e-9));
    // A point at infinity does not move with the eye.
    CHECK(Project(clean, V3{1, 0, 0}, u, v) && Near(u, 0.5, 1e-12));
}

// The shared frame's signs: a turn to the right there faces the Witness's -y
// (its right), up faces +z, and the conversion runs both ways.
void TheSharedFramesSigns() {
    CHECK(Forward(FromShared({0, 20, 0})).y < -0.3);
    CHECK(Forward(FromShared({15, 0, 0})).z > 0.25);
    CHECK(Near(ToShared(About({0, 0, 1}, 20)).yaw, -20, 1e-6));
    CHECK(Near(ToShared(About({0, 1, 0}, -15)).pitch, 15, 1e-6));
    // About the view's axis, left side up and right side down: a positive roll.
    CHECK(Near(ToShared(About({1, 0, 0}, 20)).roll, 20, 1e-6));
    const uht::Rot r{-11, 37, 8};
    const uht::Rot back = ToShared(FromShared(r));
    CHECK(Near(back.pitch, r.pitch, 1e-6) && Near(back.yaw, r.yaw, 1e-6) && Near(back.roll, r.roll, 1e-6));
    const V3 p{1.5, -2.25, 0.75};
    const uht::Vec3 s = ToSharedPoint(p);
    CHECK(Near(s.x, 150, 1e-9) && Near(s.y, 225, 1e-9) && Near(s.z, 75, 1e-9));
    const V3 q = FromSharedPoint(s);
    CHECK(Near(q.x, p.x, 1e-12) && Near(q.y, p.y, 1e-12) && Near(q.z, p.z, 1e-12));
}

// The head bone's override as the body's update writes it, Rx(a) * Rz(b) in
// rows, a the camera's turn off the body (left positive) and b its pitch
// negated: a head turned right lowers a, a head pitched up lowers b, and the
// sums are held at the limits unless the game's own value is further out.
void TheHeadBoneTurnsWithTheHead() {
    const auto overrideOf = [](double a, double b) {
        std::array<float, 16> m{};
        SetHeadAngles(m.data(), a, b);
        m[15] = 1;
        return m;
    };
    const auto angles = [](const std::array<float, 16>& m) {
        double a = 0, b = 0;
        HeadAngles(m.data(), a, b);
        return std::pair{a, b};
    };
    // SetHeadAngles writes Rx(a) * Rz(b): its first row is Rz's, (cos b, -sin b, 0).
    auto m = overrideOf(0.3, -0.2);
    CHECK(Near(m[0], std::cos(-0.2), 1e-6) && Near(m[1], -std::sin(-0.2), 1e-6) && m[2] == 0);
    CHECK(Near(m[6], -std::sin(0.3), 1e-6) && Near(m[10], std::cos(0.3), 1e-6));
    auto [a, b] = angles(m);
    CHECK(Near(a, 0.3, 1e-6) && Near(b, -0.2, 1e-6));
    TurnHead(m.data(), 0.25, 0.1, 1.4, 1.0);
    std::tie(a, b) = angles(m);
    CHECK(Near(a, 0.05, 1e-6) && Near(b, -0.3, 1e-6) && m[15] == 1);
    // Held at the limits.
    m = overrideOf(-0.9, -0.8);
    TurnHead(m.data(), 0.9, 0.5, 1.4, 1.0);
    std::tie(a, b) = angles(m);
    CHECK(Near(a, -1.4, 1e-6) && Near(b, -1.0, 1e-6));
    // A game value already past the limit is not pulled in, nor pushed further.
    m = overrideOf(0.2, -1.2);
    TurnHead(m.data(), 0, 0.3, 1.4, 1.0);
    std::tie(a, b) = angles(m);
    CHECK(Near(a, 0.2, 1e-6) && Near(b, -1.2, 1e-6));
    m = overrideOf(0.2, -1.2);
    TurnHead(m.data(), 0, -0.1, 1.4, 1.0);
    std::tie(a, b) = angles(m);
    CHECK(Near(b, -1.1, 1e-6));
    // A turn left and a pitch down; only the 3x3 is written.
    m = overrideOf(-0.4, 0.1);
    for (const int i : {3, 7, 11, 12, 13, 14}) m[i] = static_cast<float>(i);
    TurnHead(m.data(), -0.3, -0.2, 1.4, 1.0);
    std::tie(a, b) = angles(m);
    CHECK(Near(a, -0.1, 1e-6) && Near(b, 0.3, 1e-6) && m[2] == 0 && m[15] == 1);
    for (const int i : {3, 7, 11, 12, 13, 14}) CHECK(m[i] == static_cast<float>(i));
}

// What discovery finds in a build, as offsets from the image's base. The
// Steam build's were read off it for the-witness-headtracking
// (its src/game/steam_offsets.cpp and notes) before this discovery
// was written; the photo mode's session flag and the camera's mode were read
// off it for this backend (Ansel's session callbacks at
// +548E0 and +54950; the mode tested against 3 at +2497E7; the body's
// update reading the angles through the getter at +240FA0 and storing the
// head's override through [[rbx + 0x270] + 0x38] + 0x40 at +A6D79, the second
// override, turned on at [[rbx + 0x270] + 0x58] + 1 after naming the head
// bone at +A6753; the hit record the init at +2538A0 resets ends with its
// store at +0x68; the gathered array is the 0x10 bytes at [rsp + 0x50] the ray
// helper zeroes, its block freed through [rsp + 0x58]).
struct InstalledBuild {
    const char* game;
    std::uint32_t timeDateStamp, sizeOfImage;
    std::uintptr_t eye, orientation, simulate, setup, refresh, renderCamera, unproject;
    std::int32_t scale, origin, corner, axisU, axisV;
    std::uintptr_t projection, setting, altActive, altSetting;
    std::uintptr_t drawSprite, drawCircle, reticleReturn, cursorReturn, circleReturn;
    std::uintptr_t rayGlobals, gather, init, cast, free;
    std::uint32_t gatherMask, include, exclude;
    std::int32_t hitFlag, hitDistance;
    std::uint32_t hitRecordBytes, gatheredBytes, gatheredData;
    std::uintptr_t photoSession, cameraMode;
    std::int32_t flythrough;
    std::uintptr_t bodyUpdate, cameraTurn, cameraPitch;
    std::int32_t headLayer, headMatrices, headOverride;
};

std::vector<InstalledBuild> InstalledBuilds() {
    return {
        {"Steam, buildid 11370412 (witness64_d3d11.exe stamped 2019-01-23)", 0x5C48CF09, 0x04702000, 0x6304C0, 0x6304D0, 0x6CBB0, 0x2C9380,
         0x1D3E60, 0x62D4D0, 0x1CCAF0, 0x94, 0x9C, 0xA8, 0xB4, 0xC0, 0x2C6F80, 0x6208BC, 0x6208CC, 0x6208D0, 0x259760, 0x1CFB50, 0x1CF1FE,
         0x1CF0EF, 0x1CF03D, 0x62D0A0, 0x1934C0, 0x2538A0, 0x254FF0, 0x2E7F90, 0x4C0080, 0xFFFFFFFF, 0xB3C, 0x24, 0x0, 0x70, 0x10, 0x8, 0x62CF60, 0x62D5C4, 3, 0xA6640, 0x6303EC, 0x6303F0, 0x270, 0x38, 0x40},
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
    const found::Core& c = f.core;
    CHECK(o(c.eye) == b->eye && o(c.orientation) == b->orientation);
    CHECK(o(c.simulate) == b->simulate && o(c.setup) == b->setup && o(c.refresh) == b->refresh);
    CHECK(o(c.renderCamera) == b->renderCamera && o(c.unproject) == b->unproject);
    const found::Basis& s = f.basis;
    CHECK(s.scale == b->scale && s.origin == b->origin && s.corner == b->corner && s.axisU == b->axisU && s.axisV == b->axisV);
    if (!f.fov.value) std::printf("   no FOV: %s\n", f.fov.why.c_str());
    CHECK(f.fov.value && o(f.fov.value->projection) == b->projection && o(f.fov.value->setting) == b->setting &&
          o(f.fov.value->altActive) == b->altActive && o(f.fov.value->altSetting) == b->altSetting);
    if (!f.hud.value) std::printf("   no HUD: %s\n", f.hud.why.c_str());
    CHECK(f.hud.value && o(f.hud.value->drawSprite) == b->drawSprite && o(f.hud.value->drawCircle) == b->drawCircle &&
          o(f.hud.value->reticleReturn) == b->reticleReturn && o(f.hud.value->cursorReturn) == b->cursorReturn &&
          o(f.hud.value->circleReturn) == b->circleReturn);
    if (!f.ray.value) std::printf("   no ray: %s\n", f.ray.why.c_str());
    CHECK(f.ray.value && o(f.ray.value->globals) == b->rayGlobals && o(f.ray.value->gather) == b->gather && o(f.ray.value->init) == b->init &&
          o(f.ray.value->cast) == b->cast && o(f.ray.value->free) == b->free);
    CHECK(f.ray.value && f.ray.value->gatherMask == b->gatherMask && f.ray.value->include == b->include && f.ray.value->exclude == b->exclude &&
          f.ray.value->hitFlag == b->hitFlag && f.ray.value->hitDistance == b->hitDistance);
    CHECK(f.ray.value && f.ray.value->hitRecordBytes == b->hitRecordBytes && f.ray.value->gatheredBytes == b->gatheredBytes &&
          f.ray.value->gatheredData == b->gatheredData);
    if (!f.photo.value) std::printf("   no photo mode: %s\n", f.photo.why.c_str());
    CHECK(f.photo.value && o(f.photo.value->session) == b->photoSession);
    if (!f.camera.value) std::printf("   no camera mode: %s\n", f.camera.why.c_str());
    CHECK(f.camera.value && o(f.camera.value->mode) == b->cameraMode && f.camera.value->flythrough == b->flythrough);
    if (!f.head.value) std::printf("   no body: %s\n", f.head.why.c_str());
    CHECK(f.head.value && o(f.head.value->update) == b->bodyUpdate && o(f.head.value->turn) == b->cameraTurn &&
          o(f.head.value->pitch) == b->cameraPitch && f.head.value->layer == b->headLayer && f.head.value->matrices == b->headMatrices &&
          f.head.value->override == b->headOverride);
}

}  // namespace

int main() {
    uht::test::Run("AheadIsTheScreensCentre", [] { AheadIsTheScreensCentre(); });
    uht::test::Run("ProjectUndoesTheUnproject", [] { ProjectUndoesTheUnproject(); });
    uht::test::Run("BehindOrAlongTheScreenIsNotDrawn", [] { BehindOrAlongTheScreenIsNotDrawn(); });
    uht::test::Run("AHeadTurnedLeftDrawsTheCleanAimRightOfCentre", [] { AHeadTurnedLeftDrawsTheCleanAimRightOfCentre(); });
    uht::test::Run("TheHeadTurnIsTakenInTheCleanCamerasOwnFrame", [] { TheHeadTurnIsTakenInTheCleanCamerasOwnFrame(); });
    uht::test::Run("TheScreensTopComesFromTheFov", [] { TheScreensTopComesFromTheFov(); });
    uht::test::Run("ALeanLeftDrawsANearPointRightOfCentre", [] { ALeanLeftDrawsANearPointRightOfCentre(); });
    uht::test::Run("TheSharedFramesSigns", [] { TheSharedFramesSigns(); });
    uht::test::Run("TheHeadBoneTurnsWithTheHead", [] { TheHeadBoneTurnsWithTheHead(); });
    const wchar_t* exes = _wgetenv(L"THEKLA_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No exe named in THEKLA_GAME_EXES: the installed-game check did not run.\n");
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
