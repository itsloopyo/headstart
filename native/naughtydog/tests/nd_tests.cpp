// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "camera_classes.h"
#include "check.h"
#include "discover.h"
#include "nd_math.h"
#include "profile.h"

using namespace uht::nd;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

namespace {

bool NearV(const V3& a, const V3& b, double tol = 1e-6) { return Near(a.x, b.x, tol) && Near(a.y, b.y, tol) && Near(a.z, b.z, tol); }

// A camera looking along world +Z with +Y up has, right-handed, +X on its left.
void TheWorldIsMirroredIntoTheSharedFrame() {
    const Camera c{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 2, 3}};
    Vec3 l;
    Rot r;
    ToShared(c, l, r);
    CHECK(Near(r.pitch, 0) && Near(r.yaw, 0) && Near(r.roll, 0));
    // Shared (forward, right, up) = (z, -x, y), metres to centimetres.
    CHECK(Near(l.x, 300) && Near(l.y, -100) && Near(l.z, 200));
    // Looking along world -X: the camera's left is then +Z; in the shared frame that is a quarter turn right.
    const Camera turned{{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}, {}};
    ToShared(turned, l, r);
    CHECK(Near(r.yaw, 90, 1e-4) && Near(r.pitch, 0, 1e-4));
    // Looking up and along +Z: positive pitch.
    const double s = std::sqrt(0.5);
    const Camera up{{1, 0, 0}, {0, s, -s}, {0, s, s}, {}};
    ToShared(up, l, r);
    CHECK(Near(r.pitch, 45, 1e-4) && Near(r.yaw, 0, 1e-4));
}

void AViewGoesBackAsItCame() {
    const double s = std::sqrt(0.5);
    const Camera c{{s, 0, -s}, {0, 1, 0}, {s, 0, s}, {-4.5, 1.6, 12.25}};
    Vec3 l;
    Rot r;
    ToShared(c, l, r);
    const Camera back = FromShared(l, r);
    CHECK(NearV(back.left, c.left, 1e-9) && NearV(back.up, c.up, 1e-9) && NearV(back.dir, c.dir, 1e-9) && NearV(back.pos, c.pos, 1e-9));
    // The axes stay right-handed: left x up = direction.
    r.roll = 20;
    r.pitch = -30;
    const Camera tilted = FromShared(l, r);
    CHECK(NearV(Cross(tilted.left, tilted.up), tilted.dir, 1e-9));
}

// A projection of 90 degrees across and 2:1, the engine's x pointing left.
void TheReticleGoesWhereTheCleanAimIsDrawn() {
    const Camera clean{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {}};
    const double m00 = -1.0, m11 = 2.0, deep = 100.0;
    double x = 0.3, y = -0.2;
    CHECK(Reproject(clean, clean, m00, m11, deep, x, y) && Near(x, 0.3, 1e-12) && Near(y, -0.2, 1e-12));
    // Turned right by a: its left swings toward the old direction, and the clean centre is drawn tan a to the left.
    const double a = std::atan(0.5);
    const Camera right{{std::cos(a), 0, std::sin(a)}, {0, 1, 0}, {-std::sin(a), 0, std::cos(a)}, {}};
    x = 0;
    y = 0;
    CHECK(Reproject(clean, right, m00, m11, deep, x, y) && Near(x, -0.5, 1e-12) && Near(y, 0, 1e-12));
    // Looking up by b: the clean centre drops below the middle by m11 tan b.
    const double b = 0.1;
    const Camera up{{1, 0, 0}, {0, std::cos(b), -std::sin(b)}, {0, std::sin(b), std::cos(b)}, {}};
    x = 0;
    y = 0;
    CHECK(Reproject(clean, up, m00, m11, deep, x, y) && Near(x, 0, 1e-12) && Near(y, -2.0 * std::tan(b), 1e-12));
    // Leaning a metre left, a point 10 m ahead is seen a tenth of the way to the right.
    const Camera leaned{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 0}};
    x = 0;
    y = 0;
    CHECK(Reproject(clean, leaned, m00, m11, 10.0, x, y) && Near(x, 0.1, 1e-12) && Near(y, 0, 1e-12));
    // Aimed at nothing, the point is at infinity, and a lean does not move it.
    x = 0.2;
    y = -0.1;
    CHECK(Reproject(clean, leaned, m00, m11, std::numeric_limits<double>::infinity(), x, y) && Near(x, 0.2, 1e-12) && Near(y, -0.1, 1e-12));
    // Turned all the way round, the point is behind the view and is left as it was.
    const Camera back{{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}, {}};
    x = 0.25;
    y = 0.5;
    CHECK(!Reproject(clean, back, m00, m11, deep, x, y) && x == 0.25 && y == 0.5);
}

void TheLeanStopsTheStandoffOffAWallAtAnyAngle() {
    const double r = 0.32, probe = 0.05;
    // A wall 1 m ahead, met straight on: the eye stops the standoff short of it.
    const V3 eye{0, 0, 0}, ahead{0, 0, 1};
    CHECK(Near(LeanRoom(eye, ahead, {0, 0, 1 - probe}, {0, 0, 1}, r), 1 - r, 1e-12));
    // Met at 60 degrees from straight on, the eye goes twice the standoff short along the lean, so it is still the
    // standoff off the wall.
    const double slant = 60.0 / kDegPerRad;
    const V3 along{std::sin(slant), 0, std::cos(slant)};
    const V3 touching = along * ((1 - probe) / std::cos(slant));
    const double room = LeanRoom(eye, along, touching, touching + V3{0, 0, probe}, r);
    CHECK(Near(room, 2 * (1 - r), 1e-12) && Near(1 - (along * room).z, r, 1e-12));
    // Leaning along or away from the wall is not held back by it.
    CHECK(std::isinf(LeanRoom(eye, {1, 0, 0}, {0, 0, 1 - probe}, {0, 0, 1}, r)));
    CHECK(std::isinf(LeanRoom(eye, {0, 0, -1}, {0, 0, 1 - probe}, {0, 0, 1}, r)));
    // An eye already nearer than the standoff has no room; a centre on the contact gives none either.
    CHECK(LeanRoom({0, 0, 0.9}, ahead, {0, 0, 1 - probe}, {0, 0, 1}, r) < 0);
    CHECK(LeanRoom(eye, ahead, {0, 0, 1}, {0, 0, 1}, r) == 0);
}

void TheLightTurnsFurtherThanTheHead() {
    const Camera clean{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {}};
    const auto turned = [](double a) { return Camera{{std::cos(a), 0, std::sin(a)}, {0, 1, 0}, {-std::sin(a), 0, std::cos(a)}, {}}; };
    const double a = 20.0 / kDegPerRad;
    // At 1x the beam goes where the drawn view looks; at 1.5x half as far again about the same axis.
    const V3 same = TurnedWithHead(clean, turned(a), clean.dir, 1.0);
    CHECK(Near(same.x, -std::sin(a), 1e-6) && Near(same.y, 0, 1e-6) && Near(same.z, std::cos(a), 1e-6));
    const V3 led = TurnedWithHead(clean, turned(a), clean.dir, 1.5);
    CHECK(Near(led.x, -std::sin(1.5 * a), 1e-6) && Near(led.y, 0, 1e-6) && Near(led.z, std::cos(1.5 * a), 1e-6));
    // A beam pointed off the view keeps its place relative to it.
    const V3 down{0, -std::sin(0.3), std::cos(0.3)};
    const V3 downLed = TurnedWithHead(clean, turned(a), down, 1.5);
    CHECK(Near(downLed.y, down.y, 1e-6) && Near(downLed.x, -std::sin(1.5 * a) * std::cos(0.3), 1e-6));
    // No turn, or a multiplier of 0, leaves the beam as the game aimed it.
    const V3 still = TurnedWithHead(clean, clean, down, 1.5);
    const V3 pinned = TurnedWithHead(clean, turned(a), down, 0.0);
    CHECK(Near(still.x, down.x, 1e-6) && Near(still.y, down.y, 1e-6) && Near(still.z, down.z, 1e-6));
    CHECK(Near(pinned.x, down.x, 1e-6) && Near(pinned.y, down.y, 1e-6) && Near(pinned.z, down.z, 1e-6));
}

// The HUD's canvas is the 1920 x 1080 screen scaled by 2/3, the reticle's place measured down from its top left.
void TheReticleMovesOnTheCanvas() {
    const Camera clean{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {}};
    const double m00 = -1.428, m11 = 2.539, width = 2.0 * 960.0f * (2.0f / 3.0f), height = 2.0 * 540.0f * (2.0f / 3.0f);
    float p[2] = {640.0f, 360.0f};
    CHECK(ReprojectOnCanvas(clean, clean, m00, m11, 10.0, width, height, p) && Near(p[0], 640, 1e-3) && Near(p[1], 360, 1e-3));
    // Leaning 10 cm left, a point 10 m ahead is drawn 1.428 / 100 of half the canvas to the right of the middle.
    const Camera leaned{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0.1, 0, 0}};
    CHECK(ReprojectOnCanvas(clean, leaned, m00, m11, 10.0, width, height, p) && Near(p[0], 640 + 0.01428 * 640, 1e-3) && Near(p[1], 360, 1e-3));
    // Above the middle the place goes up the canvas, its y shrinking: 0.1 up on the screen is 36 pixels.
    float q[2] = {640.0f, 324.0f};
    CHECK(ReprojectOnCanvas(clean, clean, m00, m11, 10.0, width, height, q) && Near(q[0], 640, 1e-3) && Near(q[1], 324, 1e-3));
    // Behind the drawn view the place is left as it was.
    const Camera back{{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}, {}};
    float r[2] = {100.0f, 200.0f};
    CHECK(!ReprojectOnCanvas(clean, back, m00, m11, 10.0, width, height, r) && r[0] == 100.0f && r[1] == 200.0f);
}

// The reticle at 16:9, 21:9 and 32:9 and with a 16:9 picture between bars on a 32:9 screen, head yaw +-20 and
// pitch +-10. Where the 1280 x 720 canvas, the picture and the window are one shape, every centred way of laying the
// canvas over the screen puts the moved reticle within 0.5 px of a pinhole of the clean aim through its resting
// place; at any other shape the reticle holds the pose, because a canvas stretched over the screen (the old reading)
// and one fitted by its height disagree there.
void TheReticleIsOnTheShotAtEveryShape() {
    namespace rendering = ::cameraunlock::rendering;
    const double kRad = 3.14159265358979323846 / 180;
    const double canvasW = 2.0 * 960.0f * (2.0f / 3.0f), canvasH = 2.0 * 540.0f * (2.0f / 3.0f);
    struct Shape {
        const char* name;
        double w, h;
        rendering::PixelRect picture;
    };
    const Shape shapes[] = {{"1920x1080", 1920, 1080, {0, 0, 1920, 1080}},
                            {"2560x1440", 2560, 1440, {0, 0, 2560, 1440}},
                            {"3440x1440", 3440, 1440, {0, 0, 3440, 1440}},
                            {"5120x1440", 5120, 1440, {0, 0, 5120, 1440}},
                            {"5120x1440 with a 16:9 picture", 5120, 1440, {1280, 0, 2560, 1440}}};
    const double turns[][2] = {{20, 0}, {-20, 0}, {0, 10}, {0, -10}, {20, 10}, {-20, -10}, {20, -10}, {-20, 10}};
    const double tanV = 0.6;
    const V3 left{1, 0, 0}, up{0, 1, 0}, dir{0, 0, 1}, right = -left;
    const Camera clean{left, up, dir, {2, 1, -3}};
    int worstFitted = 0;
    for (const Shape& s : shapes) {
        const double shape = s.picture.width / s.picture.height, tanH = tanV * shape;
        // The engine's x points left, so its m00 is negative (nd_math.h HorizontalFovDeg).
        const double m00 = -1.0 / tanH, m11 = 1.0 / tanV;
        const std::string why = CanvasUnsettled(canvasW, canvasH, PictureShape(m00, m11), s.w, s.h);
        const bool accepted = std::fabs(s.w / s.h - 16.0 / 9.0) < 1e-9 && s.picture.width == s.w;
        CHECK(why.empty() == accepted);
        if (!accepted) std::printf("  %s holds: %s\n", s.name, why.c_str());
        for (const auto& turn : turns) {
            const double yaw = turn[0] * kRad, pitch = turn[1] * kRad;
            // The drawn camera, turned right by yaw and up by pitch about the clean camera's own axes.
            const V3 level = dir * std::cos(yaw) + right * std::sin(yaw);
            const V3 dRight = right * std::cos(yaw) - dir * std::sin(yaw);
            const Camera drawn{-dRight, up * std::cos(pitch) - level * std::sin(pitch), level * std::cos(pitch) + up * std::sin(pitch), clean.pos};
            // The reticle resting at the canvas's middle and off it, as sway leaves it.
            for (const auto& rest : {std::array<double, 2>{640, 360}, std::array<double, 2>{700, 330}}) {
                const bool middle = rest[0] == 640 && rest[1] == 360;
                if (!accepted && !middle) continue;
                // The pinhole of the clean aim through the resting place, a fraction of the picture as it rests at a
                // fraction of the canvas (any centred laying-on agrees at the canvas's own shape, and at its middle).
                const double fx = rest[0] / canvasW * 2 - 1, fy = 1 - rest[1] / canvasH * 2;
                const V3 aim = dir + right * (fx * tanH) + up * (fy * tanV);
                const double z = Dot(aim, drawn.dir);
                const double wantX = s.picture.x + s.picture.width * 0.5 * (1 + Dot(aim, -drawn.left) / z / tanH);
                const double wantY = s.picture.y + s.picture.height * 0.5 * (1 - Dot(aim, drawn.up) / z / tanV);
                float p[2] = {static_cast<float>(rest[0]), static_cast<float>(rest[1])};
                CHECK(ReprojectOnCanvas(clean, drawn, m00, m11, std::numeric_limits<double>::infinity(), canvasW, canvasH, p));
                const auto off = [&](rendering::HudScaleMode mode) {
                    const rendering::HudSpace canvas{canvasW, canvasH, 0, 0, false, mode};
                    const rendering::PixelPoint px = rendering::HudToBackBuffer({p[0], p[1]}, s.w, s.h, canvas);
                    return std::hypot(px.x - wantX, px.y - wantY);
                };
                if (accepted) {
                    for (const rendering::HudScaleMode mode : {rendering::HudScaleMode::Stretch, rendering::HudScaleMode::FitHeight,
                                                               rendering::HudScaleMode::FitWidth, rendering::HudScaleMode::ShowAll,
                                                               rendering::HudScaleMode::NoBorder}) {
                        if (!(off(mode) < 0.5))
                            std::printf("  %s yaw %+.0f pitch %+.0f mode %d: %.3f px off\n", s.name, turn[0], turn[1], static_cast<int>(mode), off(mode));
                        CHECK(off(mode) < 0.5);
                    }
                } else if (turn[0] != 0 && s.picture.width == s.w) {
                    CHECK(off(rendering::HudScaleMode::Stretch) < 0.5 && off(rendering::HudScaleMode::FitHeight) > 50);
                    worstFitted = std::max(worstFitted, static_cast<int>(off(rendering::HudScaleMode::FitHeight)));
                }
            }
        }
    }
    CHECK(!CanvasUnsettled(canvasW, canvasH, 16.0 / 9.0, 0, 0).empty());
    CHECK(!CanvasUnsettled(canvasW, canvasH, PictureShape(0, 2.539), 1920, 1080).empty());
    std::printf("  a canvas fitted by its height would put the reticle up to %d px off at 21:9 and 32:9\n", worstFitted);
}

void TheEyeSitsOffTheHeadJointAlongTheHeading() {
    // Looking along +Z, the camera's left is +X, so its right is -X; a camera pitched down keeps the same heading.
    const Camera level{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {}};
    const double s = std::sqrt(0.5);
    const Camera down{{1, 0, 0}, {0, s, s}, {0, -s, s}, {}};
    const V3 joint{2, 1.6, -3};
    CHECK(NearV(EyeAt(joint, level, {0, 0, 0}), joint, 1e-12));
    CHECK(NearV(EyeAt(joint, level, {0.1, 0.05, 0.2}), {1.9, 1.65, -2.8}, 1e-12));
    CHECK(NearV(EyeAt(joint, down, {0.1, 0.05, 0.2}), {1.9, 1.65, -2.8}, 1e-12));
    CHECK(Near(DegreesFromCos(0.5), 60, 1e-9) && Near(DegreesFromCos(1.0000001), 0, 1e-9) && Near(DegreesFromCos(-2), 180, 1e-9));
}

void TheBodyFacesTheViewsLevelHeading() {
    float h[4] = {9, 9, 9, 9};
    // A view pitched 45 degrees down along +Z heads +Z; one turned a quarter left heads +X.
    const double s = std::sqrt(0.5);
    CHECK(LevelHeading({0, -s, s}, h) && Near(h[0], 0, 1e-6) && h[1] == 0 && Near(h[2], 1, 1e-6) && h[3] == 0);
    CHECK(LevelHeading({3, 0, 0}, h) && Near(h[0], 1, 1e-6) && Near(h[2], 0, 1e-6));
    CHECK(LevelHeading({-0.6, 0.5, -0.8}, h) && Near(h[0], -0.6, 1e-6) && Near(h[2], -0.8, 1e-6));
    // Straight down there is no heading, and what was there stays.
    float kept[4] = {1, 2, 3, 4};
    CHECK(!LevelHeading({0.01, -1, 0.01}, kept) && kept[0] == 1 && kept[1] == 2 && kept[2] == 3 && kept[3] == 4);
    // The heading goes when the view's level part is under 0.05 long, 2.9 degrees off straight up or down.
    CHECK(!LevelHeading({0, -1, 0.049}, kept) && LevelHeading({0, -1, 0.051}, h) && Near(h[0], 0, 1e-6) && Near(h[2], 1, 1e-6));
}

void TheTopCameraIsNamedByItsClasses() {
    using view::CameraName;
    using view::Top;
    CHECK(CameraName(Top::NoManager, 0) == "no camera manager");
    CHECK(CameraName(Top::NoStack, 0) == "no camera stack");
    CHECK(CameraName(Top::Empty, 0) == "an empty camera stack");
    CHECK(CameraName(Top::NoCamera, 0) == "no top camera");
    CHECK(CameraName(Top::Gone, 0) == "a top camera that has gone");
    CHECK(CameraName(Top::Classes, 0) == "a camera of no class named here");
    // Bits 16 and 30 are CameraControlFollow and CameraControlStrafe; the names keep the classes' order.
    CHECK(CameraName(Top::Classes, (std::uint64_t{1} << 30) | (std::uint64_t{1} << 16)) == "CameraControlFollow CameraControlStrafe");
    CHECK(CameraName(Top::Classes, std::uint64_t{1} << 38) == "CameraControlZoom");
    bool threw = false;
    try {
        CameraName(Top::Fault, 0);
    } catch (const std::runtime_error& e) {
        threw = std::string(e.what()) == "reading the top of the camera stack faulted";
    }
    CHECK(threw);
}

void TheTopCameraAndTheClockHoldThePose() {
    using view::HeldReason;
    CHECK(HeldReason("", true, false) == "the game has not finished a frame's camera yet");
    CHECK(HeldReason("an empty camera stack", true, false) == "there is an empty camera stack");
    CHECK(HeldReason("CameraControlAnimated CameraControlAnimatedStick", true, false) ==
          "the camera is CameraControlAnimated CameraControlAnimatedStick");
    CHECK(HeldReason("CameraControlBuddyDeath", true, false) == "the camera is CameraControlBuddyDeath");
    CHECK(HeldReason("CameraControlSnorricam", true, false) == "the camera is CameraControlSnorricam");
    CHECK(HeldReason("CameraControlFollow", false, false) == "the game clock cannot be read");
    CHECK(HeldReason("CameraControlFollow", false, true) == "the game clock cannot be read");
    CHECK(HeldReason("CameraControlFollow", true, true) == "the game clock is stopped (paused, a menu or loading)");
    CHECK(HeldReason("CameraControlStrafe CameraControlStrafeBase", true, false).empty());
    CHECK(HeldReason("CameraControlZoom", true, false).empty());
}

void NamesHashAsTheEngineDoes() {
    // The constant CameraManager::IsAnimated tests against.
    CHECK(found::NameHash("CameraControlAnimated") == 0xCAC32C559251D31Eull);
}

void TheFovIsReadAcrossFromTheProjection() {
    CHECK(Near(HorizontalFovDeg(1.0), 90, 1e-9));
    CHECK(Near(HorizontalFovDeg(1.0 / std::tan(30.0 / kDegPerRad)), 60, 1e-9));
    CHECK(Near(HorizontalFovDeg(-1.0), 90, 1e-9));
    CHECK(HorizontalFovDeg(0) == 0);
}

// --- profiles

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"naughtydog\"\n";

void ProfilesNameNoPaths() {
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"));
    CHECK(profile::Parse(kGame + "[collision]\nradius_cm = 12\n", "test.toml").collision.radiusCm == 12.0);
    CHECK(ThrowsWith(kGame + "[collision]\nfilter = \"x\"\n", "filter"));
    CHECK(ThrowsWith(kGame + "[absent]\nswoop = \"x\"\n", "is not a feature [absent] can name here"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the naughtydog backend"));
}

void FirstPersonIsReadFromItsSection() {
    const profile::Profile p = profile::Parse(kGame + "[first_person]\neye_offset_m = [0.01, 0.08, 0.1]\n", "test.toml");
    CHECK(p.firstPerson && p.firstPerson->eyeOffsetM[1] == 0.08 && p.firstPerson->eyeOffsetM[2] == 0.1);
    CHECK(!profile::Parse(kGame, "test.toml").firstPerson);
    CHECK(!p.firstPerson->faceView);
    CHECK(profile::Parse(kGame + "[first_person]\nface_view = true\n", "test.toml").firstPerson->faceView);
    CHECK(ThrowsWith(kGame + "[first_person]\nface_view = 1\n", "face_view"));
    CHECK(ThrowsWith(kGame + "[first_person]\nface_veiw = true\n", "face_veiw"));
    CHECK(ThrowsWith(kGame + "[first_person]\neye_offset_m = [0, 0.08]\n", "eye_offset_m must be"));
    CHECK(ThrowsWith(kGame + "[first_person]\neye_offset_m = [0, 1.5, 0]\n", "each within 1"));
    CHECK(ThrowsWith(kGame + "[hotkeys]\nfirst_person = \"F9\"\n", "needs a [first_person] section"));
    CHECK(ThrowsWith(kGame + "[first_person]\n[absent]\nfirst-person = \"x\"\n", "beside a [first_person] section"));
}

// --- discovery over installed exes

std::vector<std::uint8_t> MapImage(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not an MZ file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) throw std::runtime_error("not a 64-bit PE file");
    std::vector<std::uint8_t> image(nt->OptionalHeader.SizeOfImage);
    std::memcpy(image.data(), file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (s->PointerToRawData >= file.size() || s->VirtualAddress >= image.size()) continue;
        std::size_t n = (std::min)(static_cast<std::size_t>(s->SizeOfRawData), file.size() - s->PointerToRawData);
        n = (std::min)(n, image.size() - s->VirtualAddress);
        std::memcpy(image.data() + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    return image;
}

struct Build {
    std::uint32_t timeDateStamp;
    found::Found expected;
    std::uint32_t cameraBytes, previousCamera;
    std::vector<std::uint32_t> previousCameraReturns;
    std::uint32_t canvas;
    std::vector<std::uint32_t> hudReturns;
    found::Cast cast;
    std::uint32_t player;
    found::Found::LookAt lookAt;
    found::Found::Flashlights flashlights;
    found::Found::Joints joints;
    std::uint32_t moveFacing;
    std::uint32_t shotRay, shotOrigin, shotDirection;
    std::uint32_t place;
    std::vector<std::uint32_t> placeReturns;
    std::uint32_t layoutAt, layerFlag;
    std::uint8_t layerBit;
};

// What discovery found in each build, by the exe's link time; for 1.6.10721.0105 the copy, the update, the
// rows, the camera stack's walk with its lock, the clock and last frame's camera with the job's five reads of it were read by
// hand in tlou-ii.exe and agree, as do last frame's camera and its five reads in tlou-ii-l.exe, and in both the reticle's canvas
// function with its fourteen callers, the ten called from tables of virtual functions kept (in tlou-ii.exe, the Hud2 reticle
// widgets', ReticleCircle's slot +0x80 among them) and the four called directly left out. The cast job and the aim probe's
// settings were read by hand in tlou-ii.exe from CharacterWallHandIK::FreeSpaceCheck, the job's open and
// CameraControlStrafe::KickAimTargetPointJob and agree. The ray through the reticle and where it keeps its origin were
// read by hand in tlou-ii.exe at c72440 (the origin from 1393ba0's rdx, stored at +0x10, the direction from its r8 at +0x20); c71c20
// copies the camera the same way and stores the direction alone. Each reticle's call handing its place to its layout and
// GetClipPrimitives' parent search testing +0x22d bit 0x40 were read by hand in both.
const Build kBuilds[] = {
    {0x687DF976,
     {0x2A1440, 0x2A1E0B, 0x29CB30, 0x13530, 0x138EA80, 0x824BF20, {0x240, 0x310, 0x320, 0x330, 0x340, 0x80},
      {0x1B21440, 0x14CCB30, 0x108, 0x8, 0x10, 0x18, 0x8, 0x94, 0x40, 0x1246DF0, 0x1247490, 0xB60, 0x2F1A360, 1327, 0x2F1AB68},
      {0x2BEBD0, 0x1270A80, 1, 0xF8}},
     0x3D0, 0x1390750, {0x2A23A5, 0x2A23E1, 0x2A2426, 0x2A2470, 0x2A2534},
     0xC72670, {0xF7046D, 0xF71BB6, 0xF72EE2, 0xF73922, 0xF74509, 0xF751D5, 0xF758AF, 0xF75D1F, 0xF762FB, 0xF7B33F},
     {0xE0, 0x1E808E0, 0x2B23C80, 0x1E83900, 0x1E836B0, 0x1CA4660, 0x1CA3950, 0x1E7F9F0, 0xAE6290, 0x10, {0, 4, 8}, 0x1020, 14,
      0x34, 0x100000, 0x48, 0xC0, 0xC8, 0xD0, 0xD8, 0x40, 0x30, 0x20, 0x30, 0x60},
     0xDABEA0, {0x3000, 0x30}, {0x40D78C0, 0xD0, 32, 0x60, 0x10, 0x13ED8, 0x3FE9F0, 0x50, 0}, {0x1B01FE0, 0x1C0, 0x1B01BE0, 0x40, 0x1353B80}, 0xC34750,
     0xC72440, 0x10, 0x20,
     0x20032B0, {0xF704BB, 0xF71C08, 0xF72F38, 0xF7395D, 0xF745D0, 0xF75227, 0xF75901, 0xF75D71, 0xF7634D, 0xF7B391}, 0x188, 0x22D, 0x40},  // tlou-ii.exe
    {0x687DFAA4,
     {0x2A14A0, 0x2A1E6B, 0x29CB90, 0x13530, 0x13A4260, 0x8283F20, {0x240, 0x310, 0x320, 0x330, 0x340, 0x80},
      {0x1B428A0, 0x14E3990, 0x108, 0x8, 0x10, 0x18, 0x8, 0x94, 0x40, 0x1258A80, 0x1259120, 0xB60, 0x2F4F5A0, 1327, 0x2F4FDA8},
      {0x2BEA60, 0x12833C0, 1, 0xF8}},
     0x3D0, 0x13A64E0, {0x2A240E, 0x2A2448, 0x2A248B, 0x2A24D2, 0x2A2596},
     0xC7CB90, {0xF7E3FD, 0xF7FB66, 0xF80F12, 0xF81992, 0xF825B9, 0xF832C5, 0xF839DF, 0xF83E8F, 0xF844AB, 0xF895EF},
     {0xE0, 0x1EA9D90, 0x2B58CA0, 0x1EACDE0, 0x1EACB90, 0x1CC8640, 0x1CC7930, 0x1EA8EA0, 0xAEF610, 0x10, {0, 4, 8}, 0x1020, 14,
      0x34, 0x100000, 0x48, 0xC0, 0xC8, 0xD0, 0xD8, 0x40, 0x30, 0x20, 0x30, 0x60},
     0xDB7200, {0x3000, 0x30}, {0x410F8C0, 0xD0, 32, 0x60, 0x10, 0x13ED8, 0x3FF270, 0x50, 0}, {0x1B22EC0, 0x1C0, 0x1B22A80, 0x40, 0x1367EE0}, 0xC3ED20,
     0xC7C960, 0x10, 0x20,
     0x2032600, {0xF7E44B, 0xF7FBB8, 0xF80F68, 0xF819CD, 0xF82680, 0xF83317, 0xF83A31, 0xF83EE1, 0xF844FD, 0xF89641}, 0x188, 0x22D, 0x40},  // tlou-ii-l.exe
};

void InstalledBuilds() {
    const char* list = std::getenv("ND_GAME_EXES");
    if (!list || !*list) {
        std::printf("ND_GAME_EXES is not set; no installed exe is read\n");
        return;
    }
    std::string rest = list;
    while (!rest.empty()) {
        const std::size_t semi = rest.find(';');
        const std::string path = rest.substr(0, semi);
        rest = semi == std::string::npos ? std::string() : rest.substr(semi + 1);
        if (path.empty()) continue;
        const std::vector<std::uint8_t> bytes = MapImage(path);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(bytes.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes.data())->e_lfanew);
        const found::Image image(bytes.data(), bytes.size(), nt->OptionalHeader.ImageBase);
        found::Found f;
        try {
            f = found::Discover(image);
        } catch (const std::exception& e) {
            std::printf("FAIL %s: %s\n", path.c_str(), e.what());
            CHECK(false);
            continue;
        }
        const found::Layout& l = f.layout;
        std::printf("%s (linked %08X): job %X, copy %X called at %X into +%X, update %X, global position %X; origin +%X left +%X up +%X "
                    "dir +%X position +%X projection +%X\n",
                    path.c_str(), static_cast<unsigned>(nt->FileHeader.TimeDateStamp), f.prepareJob, f.copy, f.copyCall, f.frameCamera,
                    f.updateMatrices, f.globalPosition, l.origin, l.left, l.up, l.dir, l.position, l.projection);
        const found::CameraStack& c = f.cameras;
        std::printf("  camera manager %X, isA %X, stack +%X first +%X handle +%X id +%X process +%X process id +%X type +%X; "
                    "lock %X unlock %X at +%X (file %X line %u function %X); camera finalized %X, component %X(%u) time step +%X\n",
                    c.getManager, c.isA, c.stack, c.first, c.handle, c.handleId, c.process, c.processId, c.type, c.lock, c.unlock, c.lockAt,
                    c.lockFile, c.lockLine, c.lockFunction, f.clock.cameraFinalized, f.clock.getComponent, f.clock.index, f.clock.delta);
        std::printf("  the camera's fields end by +%X; last frame's camera %X, read by the job returning to", f.cameraBytes, f.previousCamera);
        for (const std::uint32_t r : f.previousCameraReturns) std::printf(" %X", r);
        std::printf("\n  the HUD places the reticle on a canvas through %X, (%g %g) * %g, from", f.reticle.canvas, f.reticle.centreX,
                    f.reticle.centreY, f.reticle.scale);
        for (const std::uint32_t r : f.reticle.hudReturns) std::printf(" %X", r);
        std::printf("\n");
        const found::Cast& k = f.cast;
        std::printf("  cast job of %X bytes: construct %X table %X open %X kick %X wait %X close %X filter done %X; settings %X "
                    "(filter +%X); open flags %X client %u; flags +%X done %X probe count +%X; probes +%X (%X) filters +%X to +%X "
                    "counts +%X hits +%X (%X) fraction +%X\n",
                    k.bytes, k.construct, k.vtable, k.open, k.kick, k.wait, k.close, k.filterDone, k.settings, k.settingsFilter,
                    k.openFlags, k.client, k.flags, k.done, k.probeCount, k.probes, k.probeBytes, k.filters, k.filtersEnd, k.hitCounts, k.hits,
                    k.hitBytes, k.hitT);
        std::printf("  the player's getter %X, look-at controller +%X request +%X\n", f.player, f.lookAt.controller, f.lookAt.request);
        const auto& fl = f.flashlights;
        std::printf("  flashlights at %X, %u slots of %X bytes, direction +%X flags +%X, handle +%X, the player's slot %u; the frame's "
                    "copy at +%X, gathered by %X\n", fl.table, fl.count, fl.slotBytes, fl.direction, fl.flags, fl.handle, fl.playerSlot,
                    fl.frameCopy, fl.collector);
        std::printf("  joints: animation data %X (+%X), index %X, locator %X (cache +%X)\n", f.joints.animOf, f.joints.anim, f.joints.indexOf,
                    f.joints.locatorOf, f.joints.cache);
        std::printf("  the move controller's facing step %X\n", f.moveFacing);
        std::printf("  the ray through the reticle %X, its origin at +%X and direction at +%X%s%s\n", f.reticle.shotRay, f.reticle.shotOrigin,
                    f.reticle.shotDirection, f.reticle.shotRayMissing.empty() ? "" : ", not found: ", f.reticle.shotRayMissing.c_str());
        std::printf("  the reticles hand their place to their layout (+%X) through %X, returning to", f.reticle.layoutAt, f.reticle.place);
        for (const std::uint32_t r : f.reticle.placeReturns) std::printf(" %X", r);
        std::printf("; a widget is layered while +%X holds %X%s%s\n", f.reticle.layerFlag, f.reticle.layerBit,
                    f.reticle.layerMissing.empty() ? "" : ", not found: ", f.reticle.layerMissing.c_str());
        bool known = false;
        for (const Build& b : kBuilds) {
            if (b.timeDateStamp != nt->FileHeader.TimeDateStamp) continue;
            known = true;
            const found::Found& e = b.expected;
            CHECK(f.prepareJob == e.prepareJob && f.copy == e.copy && f.copyCall == e.copyCall && f.frameCamera == e.frameCamera);
            CHECK(f.updateMatrices == e.updateMatrices && f.globalPosition == e.globalPosition);
            CHECK(l.origin == e.layout.origin && l.left == e.layout.left && l.up == e.layout.up && l.dir == e.layout.dir &&
                  l.position == e.layout.position && l.projection == e.layout.projection);
            CHECK(((f.copyCall + 1) & 7) <= 4);
            const found::CameraStack& ec = e.cameras;
            CHECK(c.getManager == ec.getManager && c.isA == ec.isA && c.lock == ec.lock && c.unlock == ec.unlock && c.lockAt == ec.lockAt);
            CHECK(c.lockFile == ec.lockFile && c.lockLine == ec.lockLine && c.lockFunction == ec.lockFunction);
            CHECK(c.stack == ec.stack && c.first == ec.first && c.handle == ec.handle && c.handleId == ec.handleId && c.process == ec.process &&
                  c.processId == ec.processId && c.type == ec.type);
            CHECK(f.clock.cameraFinalized == e.clock.cameraFinalized && f.clock.getComponent == e.clock.getComponent &&
                  f.clock.index == e.clock.index && f.clock.delta == e.clock.delta);
            CHECK(f.cameraBytes == b.cameraBytes && f.previousCamera == b.previousCamera && f.previousCameraReturns == b.previousCameraReturns);
            CHECK(f.reticle.canvas == b.canvas && f.reticle.hudReturns == b.hudReturns && f.reticle.centreX == 960.0f &&
                  f.reticle.centreY == 540.0f && f.reticle.scale == 2.0f / 3.0f);
            const found::Cast& ek = b.cast;
            CHECK(k.bytes == ek.bytes && k.construct == ek.construct && k.vtable == ek.vtable && k.open == ek.open && k.kick == ek.kick &&
                  k.wait == ek.wait && k.close == ek.close && k.filterDone == ek.filterDone);
            CHECK(k.settings == ek.settings && k.settingsFilter == ek.settingsFilter && k.settingsFloats == ek.settingsFloats &&
                  k.openFlags == ek.openFlags && k.client == ek.client);
            CHECK(k.flags == ek.flags && k.done == ek.done && k.probeCount == ek.probeCount && k.probes == ek.probes &&
                  k.filters == ek.filters && k.hitCounts == ek.hitCounts && k.hits == ek.hits && k.hitBytes == ek.hitBytes && k.hitT == ek.hitT &&
                  k.probeBytes == ek.probeBytes && k.filterBytes == ek.filterBytes && k.filtersEnd == ek.filtersEnd);
            CHECK(f.player == b.player);
            CHECK(f.lookAt.controller == b.lookAt.controller && f.lookAt.request == b.lookAt.request);
            const auto& gl = f.flashlights;
            const auto& el = b.flashlights;
            CHECK(gl.table == el.table && gl.slotBytes == el.slotBytes && gl.count == el.count && gl.flags == el.flags &&
                  gl.direction == el.direction && gl.frameCopy == el.frameCopy && gl.collector == el.collector && gl.handle == el.handle &&
                  gl.playerSlot == el.playerSlot);
            CHECK(f.joints.animOf == b.joints.animOf && f.joints.anim == b.joints.anim && f.joints.indexOf == b.joints.indexOf &&
                  f.joints.cache == b.joints.cache && f.joints.locatorOf == b.joints.locatorOf);
            CHECK(f.moveFacing == b.moveFacing);
            CHECK(f.reticle.shotRay == b.shotRay && f.reticle.shotOrigin == b.shotOrigin && f.reticle.shotDirection == b.shotDirection);
            CHECK(f.reticle.place == b.place && f.reticle.placeReturns == b.placeReturns && f.reticle.layoutAt == b.layoutAt &&
                  f.reticle.layerFlag == b.layerFlag && f.reticle.layerBit == b.layerBit);
            // The glance's constants were read by hand at bfbcfc to bfbd6f in tlou-ii.exe 1.6.10721.0105, the collector's
            // drawn test at 3feb1c (and al, 7; cmp al, 3).
            CHECK(f.lookAt.glance && f.lookAt.glance->priority == 1 && f.lookAt.glance->chain == 2 && f.lookAt.glance->mode == 2 &&
                  f.lookAt.glance->rate == 3.0f);
            CHECK(gl.drawn && gl.drawn->mask == 7 && gl.drawn->value == 3);
        }
        if (!known) std::printf("  (no values are recorded for this build; discovery ran without a check against them)\n");
    }
}

void TheShippedProfileLoadsForBothExes() {
    const std::wstring dir = L"" UHT_ND_PROFILES;
    for (const wchar_t* exe : {L"tlou-ii.exe", L"tlou-ii-l.exe"}) {
        const profile::Profile p = profile::Load(dir, exe);
        CHECK(p.source.rfind("engine defaults", 0) != 0 && p.source.find("tlou-ii.toml") != std::string::npos);
    }
    CHECK(profile::Load(dir, L"Unknown.exe").source.rfind("engine defaults", 0) == 0);
}

}  // namespace

int main() {
    uht::test::Run("TheWorldIsMirroredIntoTheSharedFrame", [] { TheWorldIsMirroredIntoTheSharedFrame(); });
    uht::test::Run("AViewGoesBackAsItCame", [] { AViewGoesBackAsItCame(); });
    uht::test::Run("TheFovIsReadAcrossFromTheProjection", [] { TheFovIsReadAcrossFromTheProjection(); });
    uht::test::Run("TheReticleGoesWhereTheCleanAimIsDrawn", [] { TheReticleGoesWhereTheCleanAimIsDrawn(); });
    uht::test::Run("TheLeanStopsTheStandoffOffAWallAtAnyAngle", [] { TheLeanStopsTheStandoffOffAWallAtAnyAngle(); });
    uht::test::Run("TheLightTurnsFurtherThanTheHead", [] { TheLightTurnsFurtherThanTheHead(); });
    uht::test::Run("TheReticleMovesOnTheCanvas", [] { TheReticleMovesOnTheCanvas(); });
    uht::test::Run("TheReticleIsOnTheShotAtEveryShape", [] { TheReticleIsOnTheShotAtEveryShape(); });
    uht::test::Run("TheEyeSitsOffTheHeadJointAlongTheHeading", [] { TheEyeSitsOffTheHeadJointAlongTheHeading(); });
    uht::test::Run("TheBodyFacesTheViewsLevelHeading", [] { TheBodyFacesTheViewsLevelHeading(); });
    uht::test::Run("TheTopCameraIsNamedByItsClasses", [] { TheTopCameraIsNamedByItsClasses(); });
    uht::test::Run("TheTopCameraAndTheClockHoldThePose", [] { TheTopCameraAndTheClockHoldThePose(); });
    uht::test::Run("NamesHashAsTheEngineDoes", [] { NamesHashAsTheEngineDoes(); });
    uht::test::Run("ProfilesNameNoPaths", [] { ProfilesNameNoPaths(); });
    uht::test::Run("FirstPersonIsReadFromItsSection", [] { FirstPersonIsReadFromItsSection(); });
    uht::test::Run("InstalledBuilds", [] { InstalledBuilds(); });
    uht::test::Run("TheShippedProfileLoadsForBothExes", [] { TheShippedProfileLoadsForBothExes(); });
    return uht::test::Tally();
}
