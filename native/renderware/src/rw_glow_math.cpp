// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_glow_math.h"

#include <array>
#include <cmath>

namespace uht::rw::glow {
namespace {

// A corner in the camera's space: x and y over the view window's half-extents, so |x| <= z and |y| <= z is on the
// screen, and z the distance ahead.
struct Corner {
    double x, y, z, u, v, strength;
};

Corner Between(const Corner& a, const Corner& b, double t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
            a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t, a.strength + (b.strength - a.strength) * t};
}

std::uint32_t Scaled(std::uint32_t argb, double by) {
    std::uint32_t out = argb & 0xFF000000u;
    for (int shift = 0; shift < 24; shift += 8) out |= static_cast<std::uint32_t>(((argb >> shift) & 0xFF) * by + 0.5) << shift;
    return out;
}

template <typename Inside>
void Cut(std::vector<Corner>& shape, Inside inside) {
    std::vector<Corner> kept;
    for (std::size_t i = 0; i < shape.size(); ++i) {
        const Corner &a = shape[i], &b = shape[(i + 1) % shape.size()];
        const double da = inside(a), db = inside(b);
        if (da >= 0) kept.push_back(a);
        if ((da >= 0) != (db >= 0)) kept.push_back(Between(a, b, da / (da - db)));
    }
    shape = std::move(kept);
}

}  // namespace

Sheet SheetAt(const V3& eye, const V3& centre, double halfWidth, double halfHeight, const V3& worldUp) {
    const V3 away = Normalized(centre - eye);
    // Straight above or below the eye no side is level; any will do.
    const V3 level = std::fabs(Dot(away, worldUp)) < 0.9999 ? worldUp : V3{worldUp.y, worldUp.z, worldUp.x};
    const V3 right = Normalized(Cross(away, level));
    return {centre, right, Cross(right, away), halfWidth, halfHeight};
}

void Project(const Sheet& s, const CameraAxes& camera, const V2& window, double nearest, int width, int height, const Depth& depth,
             std::uint32_t colour, std::vector<clip2d::Vertex>& out) {
    out.clear();
    // `across` and `up` run from -1 to 1 over the sheet; its picture starts at the top left.
    const auto corner = [&](double across, double up, double strength) {
        const V3 rel = s.centre + s.right * (across * s.halfWidth) + s.up * (up * s.halfHeight) - camera.eye;
        return Corner{Dot(rel, camera.screenRight) / window.x, Dot(rel, camera.up) / window.y, Dot(rel, camera.forward),
                      (across + 1) * 0.5, (1 - up) * 0.5, strength};
    };
    const std::array<std::array<double, 2>, 4> round{{{-1, 1}, {1, 1}, {1, -1}, {-1, -1}}};
    const auto inner = [&](std::size_t i) { return corner(round[i % 4][0] * kFull, round[i % 4][1] * kFull, 1); };
    const auto outer = [&](std::size_t i) { return corner(round[i % 4][0], round[i % 4][1], 0); };
    const auto add = [&](std::vector<Corner> shape) {
        Cut(shape, [nearest](const Corner& c) { return c.z - nearest; });
        Cut(shape, [](const Corner& c) { return c.z - c.x; });
        Cut(shape, [](const Corner& c) { return c.z + c.x; });
        Cut(shape, [](const Corner& c) { return c.z - c.y; });
        Cut(shape, [](const Corner& c) { return c.z + c.y; });
        const auto vertex = [&](const Corner& c) {
            return clip2d::Vertex{static_cast<float>((c.x / c.z + 1) * 0.5 * width), static_cast<float>((1 - c.y / c.z) * 0.5 * height),
                                  static_cast<float>(depth.scale / c.z + depth.shift), static_cast<float>(1 / c.z), Scaled(colour, c.strength),
                                  static_cast<float>(c.u), static_cast<float>(c.v)};
        };
        for (std::size_t i = 2; i < shape.size(); ++i)
            for (const Corner& c : {shape[0], shape[i - 1], shape[i]}) out.push_back(vertex(c));
    };
    add({inner(0), inner(1), inner(2), inner(3)});
    for (std::size_t i = 0; i < round.size(); ++i) add({outer(i), outer(i + 1), inner(i + 1), inner(i)});
}

Matrix LookingAt(const V3& eye, const V3& target) {
    const V3 ahead = Normalized(target - eye);
    const double from = -Dot(ahead, eye);
    Matrix m{};
    ToMatrix({{ahead.x * 0.5, ahead.x * 0.5, ahead.x}, {ahead.y * 0.5, ahead.y * 0.5, ahead.y}, {ahead.z * 0.5, ahead.z * 0.5, ahead.z}, {from * 0.5, from * 0.5, from}}, m);
    return m;
}

}  // namespace uht::rw::glow
