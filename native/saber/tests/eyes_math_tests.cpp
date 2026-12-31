// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Where each eye of a player with a headset on is, for a camera of SnowRunner's.

#include "combine/eyes_math.h"

#include "test_support.h"

#include <cmath>
#include <tuple>
#include <utility>

using namespace uht;
using namespace uht::saber;
using saber_test::Check;
using saber_test::CheckClose;

namespace {

constexpr float kHalf = 0.032f;

vr::View View() {
    vr::View v;
    v.id = 1;
    for (auto* const turn : {v.head.turn, v.eyes[0].fromHead.turn, v.eyes[1].fromHead.turn}) turn[0] = turn[1] = turn[2] = 0, turn[3] = 1;
    for (auto* const at : {v.head.at, v.eyes[0].fromHead.at, v.eyes[1].fromHead.at}) at[0] = at[1] = at[2] = 0;
    v.eyes[0].fromHead.at[0] = -kHalf, v.eyes[1].fromHead.at[0] = kHalf;
    return v;
}

// As the drive camera has it: metres, Y up, right x up = forward's own hand.
basis::Basis Camera(float pitchDown) {
    const float c = std::cos(pitchDown), s = std::sin(pitchDown);
    return {{1, 0, 0}, {0, c, s}, {0, -s, c}, {10, 2, 30}};
}

void Close(const float (&a)[3], float x, float y, float z, const char* what) {
    Check(std::fabs(a[0] - x) < 1e-4f && std::fabs(a[1] - y) < 1e-4f && std::fabs(a[2] - z) < 1e-4f, what);
}

void Level() {
    const auto s = combine::eyes::StandIn(Camera(0.4f), View());
    Close(s.head.eye, 10, 2, 30, "a head that has not moved is where the camera is");
    Close(s.head.forward, 0, 0, 1, "it faces the way the camera does, and looks level where the camera looks down");
    Close(s.eyes[0].eye, 10 - kHalf, 2, 30, "the left eye is to the left of it");
    Close(s.eyes[1].eye, 10 + kHalf, 2, 30, "and the right eye to the right");
    Close(s.eyes[1].up, 0, 1, 0, "both are upright");
}

void Turned() {
    vr::View v = View();
    // A quarter turn to the right about up, half a metre up and one ahead.
    v.head.turn[1] = -std::sqrt(0.5f), v.head.turn[3] = std::sqrt(0.5f);
    v.head.at[1] = 0.5f, v.head.at[2] = -1;
    const auto s = combine::eyes::StandIn(Camera(0), v);
    Close(s.head.eye, 10, 2.5f, 31, "a head that leans ahead and up does so in the game's metres");
    Close(s.head.forward, 1, 0, 0, "one that is turned to the right looks to the camera's right");
    Close(s.eyes[0].eye, 10, 2.5f, 31 + kHalf, "and its left eye is ahead of it then");
}

void Lens() {
    const auto lens = combine::eyes::LensOf({-0.9f, 0.7f, 0.6f, -0.8f});
    CheckClose(lens.fov.left, -0.9f, "a lens reaches as far to each side as to its widest");
    CheckClose(lens.fov.right, 0.9f, "on the right too");
    CheckClose(lens.vertical, 1.6f, "and as far up as down");
    CheckClose(lens.aspect, std::tan(0.9f) / std::tan(0.8f), "its shape goes by how wide that is one metre ahead");
}

void Both() {
    vr::View v = View();
    for (vr::Eye& eye : v.eyes) eye.fov = {-0.9f, 0.7f, 0.6f, -0.8f};
    auto wide = combine::eyes::LensOfBoth(v);
    Check(wide.vertical > 2 * 0.86f && wide.vertical < 2 * 1.1f, "the lens for both reaches further than an eye's up and down");
    Check(std::atan(std::tan(wide.vertical / 2) * wide.aspect) > 0.97f, "and to the sides");
    // Turned out by 0.2 to each side, as the displays of some headsets are.
    v.eyes[0].fromHead.turn[1] = std::sin(0.1f), v.eyes[0].fromHead.turn[3] = std::cos(0.1f);
    v.eyes[1].fromHead.turn[1] = -std::sin(0.1f), v.eyes[1].fromHead.turn[3] = std::cos(0.1f);
    const auto canted = combine::eyes::LensOfBoth(v);
    Check(canted.vertical >= wide.vertical && std::tan(canted.vertical / 2) * canted.aspect >= std::tan(1.19f), "eyes that are turned outwards are both in it");
    for (vr::Eye& eye : v.eyes) eye.fov = {-1.5f, 1.5f, 1.5f, -1.5f};
    wide = combine::eyes::LensOfBoth(v);
    Check(wide.vertical > 0 && wide.vertical <= 2.8001f && wide.aspect > 0, "it is never one that sees behind itself");
}

// What the game got ready for where the head was a frame ago holds all that both eyes see now, wherever the head is turned.
void Covers() {
    constexpr float kDeg = 0.0174533f;
    const auto look = [](float yaw, float pitch) {
        vr::View v = View();
        for (vr::Eye& eye : v.eyes) eye.fov = {-0.94f, 0.79f, 0.75f, -0.96f};
        const float y = -yaw * kDeg / 2, p = pitch * kDeg / 2;
        const float turn[4] = {std::cos(y) * std::sin(p), std::sin(y) * std::cos(p), -std::sin(y) * std::sin(p), std::cos(y) * std::cos(p)};
        for (int k = 0; k < 4; ++k) v.head.turn[k] = turn[k];
        return v;
    };
    for (const auto& [yaw, pitch] : {std::pair{0.0f, 0.0f}, {60.0f, 0.0f}, {-60.0f, 0.0f}, {60.0f, 45.0f}, {-60.0f, -45.0f}, {0.0f, 45.0f}, {0.0f, -45.0f}}) {
        const vr::View before = look(yaw, pitch), now = look(yaw + 4, pitch + 3);
        const auto wide = combine::eyes::LensOfBoth(before);
        const auto head = combine::eyes::StandIn(Camera(0.3f), before).head;
        const auto eyes = combine::eyes::StandIn(Camera(0.3f), now).eyes;
        const float up = std::tan(wide.vertical / 2), across = up * wide.aspect;
        bool all = true;
        for (int i = 0; i < 2; ++i) {
            const auto lens = combine::eyes::LensOf(now.eyes[i].fov).fov;
            for (const float x : {-1.0f, 1.0f})
                for (const float y : {-1.0f, 1.0f}) {
                    float at[3]{};  // a corner of the eye's picture, 10 metres off, from the head
                    for (int k = 0; k < 3; ++k) {
                        const auto& e = eyes[i];
                        const float d = e.eye[k] - head.eye[k] + 10 * (e.forward[k] + x * std::tan(lens.right) * e.right[k] + y * std::tan(lens.up) * e.up[k]);
                        at[0] += d * head.right[k], at[1] += d * head.up[k], at[2] += d * head.forward[k];
                    }
                    all &= at[2] > 0 && std::fabs(at[0] / at[2]) < across && std::fabs(at[1] / at[2]) < up;
                }
        }
        Check(all, "the lens holds both eyes at any turn of the head");
        if (!all) std::printf("  yaw %.0f pitch %.0f\n", yaw, pitch);
    }
}

// Where a camera with that projection has `point`, from -1 to 1 across and up.
std::pair<float, float> On(const combine::eyes::PanelSight& s, const float (&point)[3]) {
    float projection[16]{};
    projection[10] = projection[11] = 1;
    combine::eyes::PutEdges(s.edges, projection);
    float at[3]{};
    for (int k = 0; k < 3; ++k) {
        const float d = point[k] - s.from.eye[k];
        at[0] += d * s.from.right[k], at[1] += d * s.from.up[k], at[2] += d * s.from.forward[k];
    }
    return {(at[0] * projection[0] + at[2] * projection[8]) / at[2], (at[1] * projection[5] + at[2] * projection[9]) / at[2]};
}

// The panel is 2 metres ahead of where the player stands, 2.8 wide, and as high as the picture's shape has it.
void Panel() {
    vr::View v = View();
    auto [x, y] = On(combine::eyes::ThroughPanel(Camera(0.4f), v, 2), {10 + 1.4f * 5, 2, 30 + 2 * 5});
    Check(std::fabs(x - 1) < 1e-3f && std::fabs(y) < 1e-3f, "what is seen through the panel's right edge is put on it");
    // The head turned away sees it in the same place.
    v.head.turn[1] = -std::sqrt(0.5f), v.head.turn[3] = std::sqrt(0.5f);
    std::tie(x, y) = On(combine::eyes::ThroughPanel(Camera(0), v, 2), {10, 2 + 0.7f * 5, 30 + 2 * 5});
    Check(std::fabs(x) < 1e-3f && std::fabs(y - 1) < 1e-3f, "a head that is turned has the panel's top where it was");
    // Half a metre to the right and one ahead, the middle of the panel is to the left and nearer.
    v = View();
    v.head.at[0] = 0.5f, v.head.at[2] = -1;
    std::tie(x, y) = On(combine::eyes::ThroughPanel(Camera(0), v, 2), {10.5f - 0.5f * 7, 2, 31 + 7});
    Check(std::fabs(x) < 1e-3f && std::fabs(y) < 1e-3f, "a head that leans sees through its middle from where it is");
    v = View();
    v.head.at[1] = 0.2f, v.raise = 0.2f;
    std::tie(x, y) = On(combine::eyes::ThroughPanel(Camera(0), v, 2), {10, 2.2f, 30 + 7});
    Check(std::fabs(x) < 1e-3f && std::fabs(y) < 1e-3f, "one that is raised has the panel go with it");
}

void Away() {
    CheckClose(static_cast<float>(combine::eyes::ScreenAway(0)), 1, "the screen is never nearer than a metre");
    CheckClose(static_cast<float>(combine::eyes::ScreenAway(3)), 3, "it is where the camera looks");
    CheckClose(static_cast<float>(combine::eyes::ScreenAway(40)), 6, "and not far beyond the truck");
}

// The scene and the pause menu give the camera no shape, which keeps the one it has: a headset's, while VR is up.
void Own() {
    combine::eyes::OwnLens own;
    CheckClose(own.Shape(-1, 1.78f), 1.78f, "without a headset the game keeps the shape its camera has");
    Check(!own.Take(), "and there is nothing to put back");
    own.Keep({0.8f, 1.78f});
    CheckClose(own.Shape(-1, 2.4f), 1.78f, "the lens for both eyes is never taken for the game's own");
    CheckClose(own.Shape(1.5f, 2.4f), 1.5f, "one that the game gives is its own");
    own.Reshape(0.93f);
    const auto back = own.Take();
    Check(back && back->vertical == 0.8f && back->aspect == 0.93f, "what is put back has the shape of the game's new size");
    Check(!own.Take(), "once");
    own.KeepFirst({0.7f, 1.6f});
    CheckClose(own.Shape(-1, 0.93f), 1.6f, "an update in the middle of an eye does not take its shape for the game's");
    own.KeepFirst({1.9f, 0.93f});
    CheckClose(own.Take()->vertical, 0.7f, "and what is kept is not taken over by an eye's");
    own.Reshape(2);
    Check(!own.Take(), "a new shape without a headset is the game's own business");
}

}  // namespace

int main() {
    saber_test::Run("level", Level);
    saber_test::Run("turned", Turned);
    saber_test::Run("lens", Lens);
    saber_test::Run("lens of both", Both);
    saber_test::Run("covers", Covers);
    saber_test::Run("panel", Panel);
    saber_test::Run("away", Away);
    saber_test::Run("own lens", Own);
    return saber_test::Summary("eyes_math");
}
