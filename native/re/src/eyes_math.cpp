// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes_math.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace uht::re::eyes {
namespace {

vr::Quat Multiply(const vr::Quat& a, const vr::Quat& b) {
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}

vr::Quat Conjugate(const vr::Quat& q) { return {-q[0], -q[1], -q[2], q[3]}; }

}  // namespace

Mat4 Times(const Mat4& a, const Mat4& b) {
    Mat4 out{};
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column)
            for (int k = 0; k < 4; ++k) out.m[row][column] += a.m[row][k] * b.m[k][column];
    return out;
}

Placed On(const Placed& parent, const vr::Pose& child, float scale) {
    const vr::Vec moved = vr::Turned(parent.turn, {child.at[0] * scale, child.at[1] * scale, child.at[2] * scale});
    return {{parent.at[0] + moved[0], parent.at[1] + moved[1], parent.at[2] + moved[2]},
            Multiply(parent.turn, {child.turn[0], child.turn[1], child.turn[2], child.turn[3]})};
}

Mat4 World(const Placed& p) { return TransformMatrix(p.at.data(), {p.turn[0], p.turn[1], p.turn[2], p.turn[3]}); }

Placed PlacedAt(const Mat4& world) {
    const EngineQuat q = ToEngine(CameraQuat(ToNeutral(world).rotation));
    return {{world.m[3][0], world.m[3][1], world.m[3][2]}, {q.x, q.y, q.z, q.w}};
}

Mat4 CameraToEye(const Placed& eye) {
    const vr::Quat back = Conjugate(eye.turn);
    const vr::Vec at = vr::Turned(back, {-eye.at[0], -eye.at[1], -eye.at[2]});
    return TransformMatrix(at.data(), {back[0], back[1], back[2], back[3]});
}

Mat4 CameraToRight(float right) { return CameraToEye({{right, 0, 0}}); }

Body BodyOf(const vr::Quat& clean, vr::AimLimits limits, const vr::Vec& previousBack) {
    // Level measures a turn to the left as positive about this y, and its limits are those of a turn to the right.
    const vr::Quat level = vr::Level(clean, 1, {-limits.right, -limits.left}, previousBack);
    return {level, vr::Turned(level, {0, 0, 1})};
}

void SetEdges(Mat4& projection, const vr::Edges& e) {
    const float across = e.right - e.left, tall = e.up - e.down;
    projection.m[0][0] = 2 / across;
    projection.m[1][1] = 2 / tall;
    // The engine's clip w is -z, so these are added to a point's x and y as they are.
    projection.m[2][0] = (e.right + e.left) / across;
    projection.m[2][1] = (e.up + e.down) / tall;
}

Mat4 PanelCamera(const Placed& level, const std::array<float, 4>& panel, const std::array<float, 3>& head, float scale, float aspect, float scaleX, float scaleY) {
    const Placed sight{head, Multiply(level.turn, panel)};
    const vr::Vec off = vr::Turned(Conjugate(sight.turn), {(head[0] - level.at[0]) / scale, (head[1] - level.at[1]) / scale, (head[2] - level.at[2]) / scale});
    const vr::Edges e = vr::EdgesOfHud({off[0], off[1], -off[2]}, aspect);
    const float across = (e.right - e.left) / 2, tall = (e.up - e.down) / 2, right = (e.right + e.left) / 2, up = (e.up + e.down) / 2;
    Mat4 m = World(sight);
    for (int i = 0; i < 3; ++i) {
        m.m[2][i] -= right * m.m[0][i] + up * m.m[1][i];
        m.m[0][i] *= across * scaleX;
        m.m[1][i] *= tall * scaleY;
    }
    return m;
}

vr::Mark MarkOn(const Placed& eye, const std::array<float, 3>& point) {
    const vr::Vec v = vr::Turned(Conjugate(eye.turn), {point[0] - eye.at[0], point[1] - eye.at[1], point[2] - eye.at[2]});
    if (!(v[2] < -1e-4f)) return {};
    return {true, v[0] / -v[2], v[1] / -v[2]};
}

std::array<vr::Mark, 2> AimMarks(const std::array<Placed, 2>& eyes, const std::array<float, 3>& from, const std::array<float, 3>& direction,
                                 float along, float scale, vr::AimDepth& depth, double nowMs) {
    const float distance = depth.Update(along / scale, nowMs) * scale;
    if (along <= 0.2f * scale) return {};
    const std::array<float, 3> at{from[0] + direction[0] * distance, from[1] + direction[1] * distance, from[2] + direction[2] * distance};
    const auto &a = eyes[0].at, &b = eyes[1].at;
    const float nearHead = std::hypot(at[0] - (a[0] + b[0]) / 2, at[1] - (a[1] + b[1]) / 2, at[2] - (a[2] + b[2]) / 2);
    const float opacity = vr::AimOpacity(std::min({along, distance, nearHead}) / scale);
    if (opacity <= 0) return {};
    std::array marks{MarkOn(eyes[0], at), MarkOn(eyes[1], at)};
    for (vr::Mark& mark : marks) mark.opacity = opacity;
    return marks;
}

std::optional<std::size_t> OnlyPlace(std::span<const std::uint8_t> bytes, std::span<const std::uint8_t> value) {
    std::optional<std::size_t> found;
    for (std::size_t i = 0; i + value.size() <= bytes.size(); i += 4) {
        if (std::memcmp(bytes.data() + i, value.data(), value.size()) != 0) continue;
        if (found) return std::nullopt;
        found = i;
    }
    return found;
}

std::array<std::uint32_t, 16> RenderTexture(std::uint32_t width, std::uint32_t height, std::uint32_t dxgiFormat) {
    constexpr std::uint32_t kMagic = 0x58455452, kVersion = 5, kFlat = 4;
    return {kMagic, kVersion, kFlat, dxgiFormat, width, height, 1, 0, 0, /*drawn into*/ 1, /*written by compute*/ 0, /*mips*/ 1, /*sized by the screen*/ 0, 0, 0, 0};
}

std::vector<std::uintptr_t> SharedOnly(std::span<const std::uintptr_t> one, std::span<const std::uintptr_t> with, std::span<const std::uintptr_t> other) {
    std::vector<std::uintptr_t> out;
    for (const std::uintptr_t f : one)
        if (std::ranges::count(with, f) && !std::ranges::count(other, f) && !std::ranges::count(out, f)) out.push_back(f);
    return out;
}

}  // namespace uht::re::eyes
