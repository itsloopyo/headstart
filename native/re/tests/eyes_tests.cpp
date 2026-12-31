// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

#include "check.h"
#include "eyes_math.h"

namespace {

using namespace uht::re;
using eyes::Placed;
using uht::vr::Quat;

bool Near(double a, double b, double tol = 1e-4) { return std::fabs(a - b) <= tol; }

constexpr float kDeg = std::numbers::pi_v<float> / 180;
Quat About(int axis, float degrees) {
    Quat q{0, 0, 0, std::cos(degrees * kDeg / 2)};
    q[static_cast<std::size_t>(axis)] = std::sin(degrees * kDeg / 2);
    return q;
}

// `p` as a row vector through `m`.
std::array<float, 3> Through(const std::array<float, 3>& p, const Mat4& m) {
    std::array<float, 3> out{};
    for (int i = 0; i < 3; ++i)
        out[static_cast<std::size_t>(i)] = p[0] * m.m[0][i] + p[1] * m.m[1][i] + p[2] * m.m[2][i] + m.m[3][i];
    return out;
}

void TestPlaced() {
    const Placed p{{1, 2, 3}, About(1, 40)};
    const Placed back = eyes::PlacedAt(eyes::World(p));
    for (std::size_t i = 0; i < 3; ++i) CHECK(Near(back.at[i], p.at[i]));
    for (std::size_t i = 0; i < 4; ++i) CHECK(Near(back.turn[i], p.turn[i]));
    // Turned a quarter to the left, what is ahead of the parent's -z is at -x.
    const Placed child = eyes::On({{1, 2, 3}, About(1, 90)}, {{0, 0, -1}, {0, 0, 0, 1}}, 2);
    CHECK(Near(child.at[0], -1) && Near(child.at[1], 2) && Near(child.at[2], 3));
}

void TestEyeViews() {
    // The right eye sees what is straight ahead of the camera to its left.
    const auto seen = Through({0, 0, -5}, eyes::CameraToRight(0.064f));
    CHECK(Near(seen[0], -0.064) && Near(seen[1], 0) && Near(seen[2], -5));
    // The camera's view times this is the inverse of where the eye is in the world.
    const Placed camera{{4, 1, -2}, About(1, 30)};
    const uht::vr::Pose pose{{0.03f, 0.01f, -0.02f}, {0, std::sin(5 * kDeg), 0, std::cos(5 * kDeg)}};
    const Mat4 cameraView = eyes::CameraToEye(camera);
    const Mat4 view = eyes::Times(cameraView, eyes::CameraToEye(eyes::On({}, pose, 1)));
    const Mat4 none = eyes::Times(eyes::World(eyes::On(camera, pose, 1)), view);
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column) CHECK(Near(none.m[row][column], row == column));
}

void TestEdges() {
    Mat4 p{};
    p.m[2][2] = -1.001f, p.m[3][2] = -0.05f, p.m[2][3] = -1;
    const uht::vr::Edges e{-1.2f, 0.9f, 1.0f, -1.1f};
    eyes::SetEdges(p, e);
    const auto at = [&](float x, float y) {
        const float z = -3, w = -z;
        return std::array{(x * w * p.m[0][0] + z * p.m[2][0]) / w, (y * w * p.m[1][1] + z * p.m[2][1]) / w};
    };
    CHECK(Near(at(e.left, 0)[0], -1) && Near(at(e.right, 0)[0], 1));
    CHECK(Near(at(0, e.up)[1], 1) && Near(at(0, e.down)[1], -1));
    CHECK(p.m[2][2] == -1.001f && p.m[3][2] == -0.05f && p.m[2][3] == -1);
}

void TestMeasured() {
    CHECK(eyes::Measured(-1, false) && eyes::Measured(1, false));
    CHECK(!eyes::Measured(2, false) && !eyes::Measured(0, false) && !eyes::Measured(3, false));
    CHECK(eyes::Measured(2, true));
}

// The engine's part: an output that has a camera has a layer from the next frame on, and one that has none loses it.
struct Outputs {
    bool right = false, huds = false;
    eyes::Lent Frame(bool followed, bool lost = false) {
        const eyes::Lent l = eyes::LentTo(followed, lost, right, huds);
        // Over a flat picture the HUD's would be all there is to see.
        CHECK(followed || !l.huds);
        CHECK(!l.drawn || (l.right && l.huds && right && huds));
        right = l.right;
        huds = l.huds;
        return l;
    }
};

void TestLent() {
    Outputs o;
    CHECK(!o.Frame(false).right);
    // Without the camera the right eye's layer went while the HUD's were made, and 3D never came on (run x31).
    CHECK(!o.Frame(true).drawn);
    CHECK(!o.Frame(true).drawn);
    for (int i = 0; i < 3; ++i) CHECK(o.Frame(true).drawn);
    // One frame that is not followed is flat, and costs the right eye no layer.
    CHECK(!o.Frame(false).drawn);
    CHECK(o.right && !o.huds);
    CHECK(!o.Frame(true).drawn);
    CHECK(o.Frame(true).drawn);
    // Frames that are not followed for long leave nothing of ours in the game.
    CHECK(!o.Frame(false, true).right);
    CHECK(!o.right && !o.huds);
}

void TestTakeSettings() {
    std::array<std::uint8_t, 0xd0> game, right{};
    game.fill(0xff);
    eyes::TakeSettings(right.data(), game.data());
    const auto taken = [&](std::size_t at, std::size_t size) { return std::all_of(right.begin() + at, right.begin() + at + size, [](std::uint8_t b) { return b == 0xff; }); };
    // Which meshes an eye leaves out: only the left one left out the head in first person.
    CHECK(taken(0xa0, 4));
    // Its object, its region, its target and its layers are its own, and so are the engine's lists.
    for (const eyes::Span own : {eyes::Span{0x10, 8}, eyes::Span{0x48, 0x10}, eyes::Span{0x70, 0x20}, eyes::Span{0xb0, 0x20}})
        CHECK(std::all_of(right.begin() + own.at, right.begin() + own.at + own.size, [](std::uint8_t b) { return b == 0; }));
}

// Resident Evil 3's menus were in neither the eyes nor the HUD's picture in 3D (run r5).
void TestTakeId() {
    std::array<std::uint8_t, 0xd0> game, hud{};
    game.fill(0xff);
    eyes::TakeId(hud.data(), game.data());
    for (std::size_t at = 0; at < hud.size(); ++at) CHECK(hud[at] == (at >= 0xa0 && at < 0xa4 ? 0xff : 0));
}

void TestAtCorner() {
    CHECK((eyes::AtCorner({0, 85, 720, 490}) == std::array<float, 4>{0, 0, 720, 405}));
    CHECK((eyes::AtCorner({0, 0, 1280, 720}) == std::array<float, 4>{0, 0, 1280, 720}));
}

void TestSteady() {
    eyes::Steady s;
    std::uint64_t now = 10000;
    // 11 ms a frame. Answers whether every one of them said `stands`.
    const auto frames = [&](int n, bool followed, bool stands) {
        bool all = true;
        for (; n; --n) all &= s.Frame(followed, now += 11) == stands;
        return all;
    };
    CHECK(frames(100, true, true));
    CHECK(frames(40, false, true));
    CHECK(frames(1, true, true));
    CHECK(frames(45, false, true));
    CHECK(frames(1, false, false));
    // One followed frame does not bring the player back.
    CHECK(frames(1, true, false) && frames(1, false, false));
    CHECK(frames(45, true, false));
    CHECK(frames(100, true, true));
    // Nor does the first frame after a loading screen throw the player out.
    now += 5000;
    CHECK(frames(40, false, true));
    CHECK(eyes::Steady().Frame(false, 10000));
}

void TestMeshIntoEachHud() {
    // Layers: 0 and 3 the HUD's, 1 and 2 the eyes', 4 one of the game's own.
    char layers[5], outs[3], mesh[3], views[2];
    const auto entry = [&](int m, int layer, int view = 0) {
        return eyes::HudMesh{nullptr, &views[view], &mesh[m], &outs[2], layer < 0 ? nullptr : &layers[layer], {}};
    };
    const std::array<void*, 2> scenes{&layers[1], &layers[2]}, huds{&layers[0], &layers[3]}, outputs{&outs[0], &outs[1]};
    // The third is drawn in the scene.
    const auto inOverlay = [&](void* m) { return m != &mesh[2]; };
    // The visor went into the HUD on white alone and was black (run x30).
    std::vector<eyes::HudMesh> list{entry(0, 1), entry(1, 1), entry(0, 2), entry(1, 2), entry(0, 3), entry(0, 4), entry(1, -1)};
    const std::size_t left = eyes::MeshIntoEachHud(std::span(list), scenes, huds, outputs, inOverlay);
    CHECK(left == 6);
    for (int m = 0; m < 2; ++m)
        for (int h = 0; h < 2; ++h)
            CHECK(std::count_if(list.begin(), list.begin() + left, [&](const eyes::HudMesh& e) { return e.mesh == &mesh[m] && e.scene == huds[h] && e.output == outputs[h]; }) == 1);
    CHECK(list[4].scene == &layers[4] && list[4].output == &outs[2]);
    CHECK(!list[5].scene && list[5].output == &outs[2]);
    CHECK(eyes::MeshIntoEachHud(std::span(list).first(left), scenes, huds, outputs, inOverlay) == left);
    CHECK(eyes::MeshIntoEachHud(std::span(list).first(0), scenes, huds, outputs, inOverlay) == 0);

    std::vector<eyes::HudMesh> world{entry(2, 1), entry(2, 2), entry(2, 0), entry(2, 3)};
    CHECK(eyes::MeshIntoEachHud(std::span(world), scenes, huds, outputs, inOverlay) == 2);
    CHECK(world[0].scene == &layers[1] && world[1].scene == &layers[2] && world[0].output == &outs[2]);

    std::vector<eyes::HudMesh> twice{entry(0, 1, 0), entry(0, 1, 1)};
    CHECK(eyes::MeshIntoEachHud(std::span(twice), scenes, huds, outputs, inOverlay) == 2);
}

void TestBody() {
    // 45 degrees to the left of the body and 20 to its right.
    const uht::vr::AimLimits limits{-45 * kDeg, 20 * kDeg};
    const auto facing = [](const uht::vr::Vec& back) { return std::atan2(back[0], back[2]) / kDeg; };
    eyes::Body body = eyes::BodyOf(About(0, 30), limits, {});
    CHECK(Near(facing(body.back), 0, 1e-2));
    body = eyes::BodyOf(About(1, 40), limits, body.back);
    CHECK(Near(facing(body.back), 0, 1e-2));
    body = eyes::BodyOf(About(1, 50), limits, body.back);
    CHECK(Near(facing(body.back), 5, 1e-2));
    body = eyes::BodyOf(About(1, -30), limits, body.back);
    CHECK(Near(facing(body.back), -10, 1e-2));
}

void TestMarks() {
    const std::array<Placed, 2> two{Placed{{-0.032f, 0, 0}}, Placed{{0.032f, 0, 0}}};
    uht::vr::AimDepth depth;
    const auto marks = eyes::AimMarks(two, {0, 0, 0}, {0, 0, -1}, 2, 1, depth, 1000);
    CHECK(marks[0].shown && marks[1].shown);
    CHECK(Near(marks[0].right, 0.016) && Near(marks[1].right, -0.016) && Near(marks[0].up, 0));
    CHECK(!eyes::MarkOn(two[0], {0, 0, 1}).shown);
    uht::vr::AimDepth close;
    CHECK(!eyes::AimMarks(two, {0, 0, 0}, {0, 0, -1}, 0.1f, 1, close, 1000)[0].shown);
}

void TestPanel() {
    // The panel is 2.8 m wide and 2 m ahead, turned 10 degrees left of a body that faces 30 left. A head off the middle
    // sees its right edge at the right edge of the picture, and its middle in the middle.
    const Placed level{{1, 2, 3}, About(1, 30)};
    const Quat panel = About(1, 10);
    const std::array<float, 3> head{1.1f, 2.05f, 2.9f};
    // The game's lens has the shape of an eye's picture, and the HUD's picture its own.
    const float x = 1.2f, y = x * 2064 / 2208;
    const auto turned = eyes::On(level, {{0, 0, 0}, {panel[0], panel[1], panel[2], panel[3]}}, 1).turn;
    const auto off = uht::vr::Turned({-turned[0], -turned[1], -turned[2], turned[3]}, {head[0] - level.at[0], head[1] - level.at[1], head[2] - level.at[2]});
    const Mat4 camera = eyes::PanelCamera(level, panel, head, {off[0], off[1], -off[2]}, 16.f / 9, x, y);
    const Mat4 clean = eyes::World(level);
    const auto onScreen = [&](float right, float up) {
        const auto place = eyes::On({level.at, eyes::On(level, {{0, 0, 0}, {panel[0], panel[1], panel[2], panel[3]}}, 1).turn}, {{right, up, -2}, {0, 0, 0, 1}}, 1);
        float moved[3];
        MovePoint(Repin(clean, camera), place.at.data(), moved);
        const auto seen = eyes::MarkOn(level, {moved[0], moved[1], moved[2]});
        return std::array{seen.right * x, seen.up * y};
    };
    CHECK(Near(onScreen(0, 0)[0], 0, 1e-3) && Near(onScreen(0, 0)[1], 0, 1e-3));
    CHECK(Near(onScreen(1.4f, 0)[0], 1, 1e-3));
    CHECK(Near(onScreen(0, 1.4f * 9 / 16)[1], 1, 1e-3));
}

void TestPlacesAndCode() {
    std::vector<std::uint8_t> bytes(32);
    bytes[8] = 7, bytes[9] = 5;
    const std::uint8_t value[4] = {7, 5, 0, 0};
    CHECK(eyes::OnlyPlace(bytes, value) == 8u);
    bytes[20] = 7, bytes[21] = 5;
    CHECK(!eyes::OnlyPlace(bytes, value));
    bytes[8] = bytes[20] = 0;
    CHECK(!eyes::OnlyPlace(bytes, value));

    const std::uintptr_t one[] = {1, 2, 3, 2}, with[] = {9, 2, 3}, other[] = {3};
    CHECK(eyes::SharedOnly(one, with, other) == std::vector<std::uintptr_t>{2});

    const auto file = eyes::RenderTexture(2560, 720, 28);
    CHECK(file[0] == 0x58455452 && file[1] == 5 && file[3] == 28 && file[4] == 2560 && file[5] == 720 && file[9] == 1 && file[11] == 1);
}

}  // namespace

void RunEyesTests() {
    TestPlaced();
    TestEyeViews();
    TestEdges();
    TestMeasured();
    TestLent();
    TestSteady();
    TestTakeSettings();
    TestTakeId();
    TestAtCorner();
    TestMeshIntoEachHud();
    TestBody();
    TestMarks();
    TestPanel();
    TestPlacesAndCode();
}
