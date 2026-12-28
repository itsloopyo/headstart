// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "check.h"
#include "eyes_math.h"
#include "off_centre.h"

using namespace uht::re;

namespace {

constexpr std::size_t kDrawn = 0x540 / 4, kBefore = 0x6c0 / 4, kPlain = 0xf40 / 4, kPlainProjection = 0x1000 / 4;

void Put(std::vector<float>& layer, std::size_t at, const Mat4& m) { std::memcpy(&layer[at], &m, sizeof m); }
bool Holds(const std::vector<float>& layer, std::size_t at, const Mat4& m) {
    const float* const want = &m.m[0][0];
    return std::equal(want, want + 16, &layer[at], [](float a, float b) { return std::fabs(a - b) < 1e-3f; });
}
Mat4 Centred(Mat4 projection) {
    projection.m[2][0] = projection.m[2][1] = 0;
    return projection;
}

}  // namespace

// What the engine wrote for the frame before and for the picture without jitter becomes the eye's own again, for a head
// that turns and one that does not, and nothing else in the layer changes.
void RunOffCentreTests() {
    Mat4 projection{};
    projection.m[2][2] = -1.0001f;
    projection.m[2][3] = -1;
    projection.m[3][2] = -0.01f;
    Mat4 plain = projection;
    plain.m[0][0] = 1.19f, plain.m[1][1] = 2.12f;
    eyes::SetEdges(projection, {-1.4f, 0.84f, 1.03f, -1.14f});
    CHECK(projection.m[2][0] < -0.2f);

    const auto viewAt = [](float turn) { return eyes::CameraToEye({{-4.6f + turn, 5.1f, 7.6f}, {0, std::sin(turn / 2), 0, std::cos(turn / 2)}}); };
    OffCentre offCentre;
    Mat4 before = viewAt(0);
    for (int frame = 0; frame < 24; ++frame) {
        const Mat4 view = viewAt(0.1f * static_cast<float>(std::max(0, frame - 3)));
        std::vector<float> layer(OffCentre::kFloats, 0.25f);
        Put(layer, kDrawn, eyes::Times(view, projection));
        Put(layer, kBefore, eyes::Times(before, Centred(projection)));
        Put(layer, kPlain, eyes::Times(view, Centred(projection)));
        Put(layer, kPlainProjection, Centred(projection));
        CHECK(offCentre.Give(layer, 0, view, projection) == 3);
        CHECK(Holds(layer, kDrawn, eyes::Times(view, projection)) && Holds(layer, kBefore, eyes::Times(before, projection)));
        CHECK(Holds(layer, kPlain, eyes::Times(view, projection)) && Holds(layer, kPlainProjection, projection));
        CHECK(std::ranges::count(layer, 0.25f) == static_cast<std::ptrdiff_t>(OffCentre::kFloats - 64));
        before = view;
    }
    CHECK(offCentre.Looked() && offCentre.Places() == 3);

    // A picture for a screen is centred, and stays as the engine has it.
    std::vector<float> layer(OffCentre::kFloats, 0.25f);
    Put(layer, kPlainProjection, plain);
    const std::vector<float> was = layer;
    CHECK(offCentre.Give(layer, 0, viewAt(0), plain) == 0 && layer == was);
}
