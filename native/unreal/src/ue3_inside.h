// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

#include "headset_math.h"
#include "ue3_reticle.h"
#include "ue3_two_eyes.h"
#include "vr/vr_math.h"
#include "vr/vr_view.h"

// What an Unreal Engine 3 is made to draw for a player who stands inside the game with a VR headset on. Its matrices are
// row by row, for a point written as a row in front of them.
namespace uht::ue3inside {

// The engine draws every picture with where the eye looks in its middle, and a headset's lens shows more on one side than
// on the other. So an eye's picture is one that holds all of what both lenses show, as sharp as they are, and the lens gets
// a part of it.
struct Shape {
    double tanH = 0, tanV = 0;  // half its size one unit ahead
    ue3::Extent size;
};

// `across` is how many times as wide as high a game draws whatever it is asked for, where it does.
inline Shape ShapeFor(const vr::View& view, std::optional<double> across = {}) {
    Shape s;
    // Pixels for each unit one unit ahead. The engine draws square ones, and a lens has not quite as many up as across.
    double fine = 0;
    for (const vr::Eye& eye : view.eyes) {
        const vr::Edges e = headset::EdgesOf(eye.fov);
        s.tanH = std::max({s.tanH, std::fabs(double{e.left}), std::fabs(double{e.right})});
        s.tanV = std::max({s.tanV, std::fabs(double{e.up}), std::fabs(double{e.down})});
        fine = std::max({fine, view.width / (double{e.right} - e.left), view.height / (double{e.up} - e.down)});
    }
    if (across) {
        s.tanH = std::max(s.tanH, s.tanV * *across);
        s.tanV = s.tanH / *across;
    }
    // The engine's own pictures of a frame are in steps of 8.
    const auto step = [](double pixels) { return static_cast<int>(std::ceil(pixels / 8)) * 8; };
    s.size.width = step(2 * s.tanH * fine);
    s.size.height = step(s.tanV / s.tanH * s.size.width);
    s.tanV = s.tanH * s.size.height / s.size.width;
    return s;
}

// The part of each eye's picture that its lens shows, both of one size, and the angles at which that part ends.
struct Cuts {
    ue3::Extent size;
    struct Corner {
        int x = 0, y = 0;
    };
    std::array<Corner, 2> from;
    std::array<vr::Fov, 2> fov{};
};

inline Cuts CutsFor(const vr::View& view, const Shape& drawn) {
    struct Side {
        int from, to;
    };
    // From the left, or the top, of a picture `size` across that reaches `tan` to either side of its middle.
    const auto side = [](double from, double to, double tan, int size) {
        const auto at = [&](double t) { return (t + tan) / (2 * tan) * size; };
        constexpr double kRounding = 1e-3;
        return Side{std::clamp(static_cast<int>(std::floor(at(from) + kRounding)), 0, size), std::clamp(static_cast<int>(std::ceil(at(to) - kRounding)), 0, size)};
    };
    std::array<Side, 2> across{}, down{};
    Cuts out;
    for (std::size_t i = 0; i < 2; ++i) {
        const vr::Edges e = headset::EdgesOf(view.eyes[i].fov);
        across[i] = side(e.left, e.right, drawn.tanH, drawn.size.width);
        down[i] = side(-double{e.up}, -double{e.down}, drawn.tanV, drawn.size.height);
        out.size.width = std::max(out.size.width, across[i].to - across[i].from);
        out.size.height = std::max(out.size.height, down[i].to - down[i].from);
    }
    for (std::size_t i = 0; i < 2; ++i) {
        out.from[i] = {std::min(across[i].from, drawn.size.width - out.size.width), std::min(down[i].from, drawn.size.height - out.size.height)};
        const auto angle = [](int at, double tan, int size) { return static_cast<float>(std::atan((2.0 * at / size - 1) * tan)); };
        out.fov[i] = {angle(out.from[i].x, drawn.tanH, drawn.size.width), angle(out.from[i].x + out.size.width, drawn.tanH, drawn.size.width),
                      -angle(out.from[i].y, drawn.tanV, drawn.size.height), -angle(out.from[i].y + out.size.height, drawn.tanV, drawn.size.height)};
    }
    return out;
}

// By how much wider the engine draws than half the tangent of the FOV it is given says, for a picture of one shape: which
// side the FOV is for is the game's to choose, and so is what it adds.
class Lens {
public:
    // The FOV, in degrees, that a picture `tanH` wide to each side is asked for by.
    double DegFor(double tanH) const { return 2 * std::atan(tanH / gain_) * 180 / kPi; }
    // What was asked for that way came out `drawn` wide. False once it has kept coming out as something else: what the game
    // draws by is not the FOV it was given.
    bool Drew(double asked, double drawn) {
        const double off = drawn / asked;
        if (std::fabs(off - 1) < 0.01) {
            wrong_ = 0;
            return true;
        }
        gain_ *= off;
        return ++wrong_ < kTries;
    }

private:
    static constexpr double kPi = 3.14159265358979323846;
    static constexpr int kTries = 30;
    double gain_ = 1;
    int wrong_ = 0;
};

using Matrix = std::array<double, 16>;

// From the world to the picture, for an eye at `at` turned as `axes` through `lens`. `deep` is the engine's own projection,
// whose depth it keeps.
inline Matrix WorldToPicture(const Vec3& at, const ue3reticle::Basis& axes, const foreground::Lens& lens, const float* deep) {
    const Vec3 of[3] = {axes.right, axes.up, axes.forward};
    double to[4][3];
    for (int a = 0; a < 3; ++a) {
        to[0][a] = of[a].x, to[1][a] = of[a].y, to[2][a] = of[a].z;
        to[3][a] = -ue3reticle::Dot(at, of[a]);
    }
    Matrix m{};
    for (std::size_t r = 0; r < 4; ++r) {
        const double right = to[r][0], up = to[r][1], ahead = to[r][2];
        m[r * 4] = right * lens.m00 + ahead * lens.m20;
        m[r * 4 + 1] = up * lens.m11 + ahead * lens.m21;
        m[r * 4 + 2] = ahead * deep[10] + (r == 3 ? deep[14] : 0);
        m[r * 4 + 3] = ahead;
    }
    return m;
}

// Every place in `bytes` that holds `was`, of an eye at `at`, gets `with`. Answers how many.
inline int Replace(std::span<std::uint8_t> bytes, const Matrix& was, const Matrix& with, const Vec3& at) {
    // The engine takes its sines from a table with a place for every 4 of the 65536 parts of a turn, and never the next one
    // up. Its last row is as far off as that turns the way from the world's middle to the eye.
    constexpr double kTable = 1e-3;
    const double farOff = std::sqrt(ue3reticle::Dot(at, at));
    std::array<double, 4> scale;
    for (std::size_t c = 0; c < 4; ++c) scale[c] = std::max(1.0, std::hypot(was[c], was[4 + c], was[8 + c]));
    int found = 0;
    for (std::size_t i = 0; i + 16 * sizeof(float) <= bytes.size(); i += 4) {
        std::array<float, 16> has;
        std::memcpy(has.data(), bytes.data() + i, sizeof has);
        bool same = true;
        for (std::size_t k = 0; same && k < 16; ++k) same = std::fabs(has[k] - was[k]) <= kTable * scale[k % 4] * (k < 12 ? 1 : 50 + farOff);
        if (!same) continue;
        std::ranges::transform(with, has.begin(), [](double v) { return static_cast<float>(v); });
        std::memcpy(bytes.data() + i, has.data(), sizeof has);
        ++found;
    }
    return found;
}

// How the HUD's panel is seen, as the lens of an eye that looks along HudSight::from. The panel shows the whole screen, of
// which the game's picture may be a part in the middle: `share` of its width and of its height.
inline foreground::Lens LensOf(const headset::HudSight& sight, double aspect, const std::array<double, 2>& share = {1, 1}) {
    return {1 / (sight.across * share[0]), aspect / (sight.across * share[1]), -sight.aside[0] / share[0], -sight.aside[1] / share[1]};
}

}  // namespace uht::ue3inside
