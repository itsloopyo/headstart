// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>

#include <cameraunlock/memory/safe_memory.h>
#include <cameraunlock/unreal/ue_math.h>

#include "creation_discovery.h"
#include "view_types.h"

// A node transform as stored, and the way between a camera's frame and the
// rotator and centimetres the shared pose code works in.
//
// The Creation world is right-handed, Z up; a camera's own axes are X forward,
// Y up, Z right. The shared frame is Unreal's: X forward, Y right, Z up,
// left-handed, centimetres. Negating world Y takes one to the other and keeps
// right as right on screen.
namespace uht::creation {

namespace cu = ::cameraunlock::unreal;

struct Transform {
    double rot[3][3];  // rows as stored
    double t[3];
    double scale = 1.0;
};

// What `mem.Ascii(at, 128) == name` says, without building the string: a
// printable name under 128 characters sits at `at`, its terminator included.
inline bool AsciiIs(const cameraunlock::memory::Memory& mem, std::uintptr_t at, const std::string& name) {
    constexpr std::size_t kMax = 128;
    if (name.empty() || name.size() >= kMax) return name.empty() && mem.Ascii(at, kMax).empty();
    for (const char c : name)
        if (c < 0x20 || c > 0x7e) return false;
    char buf[kMax];
    return mem.Read(at, buf, name.size() + 1) && std::memcmp(buf, name.c_str(), name.size() + 1) == 0;
}

inline bool ReadTransform(const cameraunlock::memory::Memory& mem, std::uintptr_t at, Storage s, Transform& out) {
    float f[16] = {};
    const std::size_t stride = RowStride(s);
    for (int r = 0; r < 3; ++r)
        if (!mem.Read(at + r * stride, &f[r * 4], 12)) return false;
    float t[4];
    if (!mem.Read(at + TranslateAt(s), t, 16)) return false;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out.rot[r][c] = f[r * 4 + c];
    for (int k = 0; k < 3; ++k) out.t[k] = t[k];
    out.scale = t[3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            if (!std::isfinite(out.rot[r][c])) return false;
    return std::isfinite(out.t[0]) && std::isfinite(out.t[1]) && std::isfinite(out.t[2]) && std::isfinite(out.scale);
}

// Writes a transform's place alone, `by` from `own`.
inline bool ShiftedFrom(std::uintptr_t at, Storage s, const std::array<float, 3>& own, const std::array<double, 3>& by) {
    std::array<float, 3> to;
    for (int k = 0; k < 3; ++k) to[k] = static_cast<float>(own[k] + by[k]);
    return cameraunlock::memory::SafeWriteBytes(at + TranslateAt(s), to.data(), sizeof to);
}

// The rotation applied to a vector, in the stored order.
inline void Rotate(const double m[3][3], Orientation o, const double v[3], double out[3]) {
    for (int i = 0; i < 3; ++i)
        out[i] = o == Orientation::AxesInColumns ? m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2]
                                                 : m[0][i] * v[0] + m[1][i] * v[1] + m[2][i] * v[2];
}

inline void RotateInverse(const double m[3][3], Orientation o, const double v[3], double out[3]) {
    Rotate(m, o == Orientation::AxesInColumns ? Orientation::AxesInRows : Orientation::AxesInColumns, v, out);
}

inline void MulStored(const double a[3][3], const double b[3][3], double out[3][3]) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
}

inline void Transpose(const double m[3][3], double out[3][3]) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[i][j] = m[j][i];
}

// world = parent applied to local.
inline Transform Compose(const Transform& parent, const Transform& local, Orientation o) {
    Transform w;
    if (o == Orientation::AxesInColumns) MulStored(parent.rot, local.rot, w.rot);
    else MulStored(local.rot, parent.rot, w.rot);
    double v[3] = {local.t[0] * parent.scale, local.t[1] * parent.scale, local.t[2] * parent.scale}, r[3];
    Rotate(parent.rot, o, v, r);
    for (int k = 0; k < 3; ++k) w.t[k] = parent.t[k] + r[k];
    w.scale = parent.scale * local.scale;
    return w;
}

// The local that puts a child of `parent` at `world`.
inline Transform LocalFor(const Transform& parent, const Transform& world, Orientation o) {
    Transform l;
    double pt[3][3];
    Transpose(parent.rot, pt);
    if (o == Orientation::AxesInColumns) MulStored(pt, world.rot, l.rot);
    else MulStored(world.rot, pt, l.rot);
    const double d[3] = {world.t[0] - parent.t[0], world.t[1] - parent.t[1], world.t[2] - parent.t[2]};
    double r[3];
    RotateInverse(parent.rot, o, d, r);
    const double s = parent.scale != 0 ? parent.scale : 1.0;
    for (int k = 0; k < 3; ++k) l.t[k] = r[k] / s;
    l.scale = world.scale / s;
    return l;
}

// The parent a child with `local` must have to stand at `world`.
inline Transform ParentFor(const Transform& world, const Transform& local, Orientation o) {
    Transform p;
    double lt[3][3];
    Transpose(local.rot, lt);
    if (o == Orientation::AxesInColumns) MulStored(world.rot, lt, p.rot);
    else MulStored(lt, world.rot, p.rot);
    p.scale = local.scale != 0 ? world.scale / local.scale : 1.0;
    double v[3] = {local.t[0] * p.scale, local.t[1] * p.scale, local.t[2] * p.scale}, r[3];
    Rotate(p.rot, o, v, r);
    for (int k = 0; k < 3; ++k) p.t[k] = world.t[k] - r[k];
    return p;
}

// The rotation as the matrix that takes a vector in the node's frame to the
// world (columns are its axes), whichever way it is stored; the same call
// takes it back.
inline void AsOperator(const double m[3][3], Orientation o, double out[3][3]) {
    if (o == Orientation::AxesInColumns) {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) out[i][j] = m[i][j];
    } else {
        Transpose(m, out);
    }
}

// The rotation `turn` (an operator) through `multiplier` times its angle about
// the same axis.
inline void ScaleTurn(const double turn[3][3], double multiplier, double out[3][3]) {
    double axis[3] = {turn[2][1] - turn[1][2], turn[0][2] - turn[2][0], turn[1][0] - turn[0][1]};
    const double twoSin = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    const double cosAngle = std::fmax(-1.0, std::fmin(1.0, (turn[0][0] + turn[1][1] + turn[2][2] - 1.0) / 2.0));
    if (twoSin < 1e-12) {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) out[i][j] = turn[i][j];
        return;
    }
    for (double& a : axis) a /= twoSin;
    const double angle = std::atan2(twoSin / 2.0, cosAngle) * multiplier;
    const double k = std::cos(angle), s = std::sin(angle), t = 1.0 - k;
    const double x = axis[0], y = axis[1], z = axis[2];
    const double r[3][3] = {{k + t * x * x, t * x * y - s * z, t * x * z + s * y},
                            {t * x * y + s * z, k + t * y * y, t * y * z - s * x},
                            {t * x * z - s * y, t * y * z + s * x, k + t * z * z}};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[i][j] = r[i][j];
}

// Where something the head carries goes: whatever turn took the clean camera to
// the drawn one, through `multiplier` times its angle, is laid on the node's
// clean world transform about the eye, and the eye's lean is carried 1:1
// (starfield-headtracking src/game/head_attached.h).
inline Transform CarriedWorld(const Transform& node, const Transform& clean, const Transform& view, Orientation o,
                              double multiplier) {
    double c[3][3], v[3][3], ct[3][3], turn[3][3], scaled[3][3], n[3][3], out[3][3];
    AsOperator(clean.rot, o, c);
    AsOperator(view.rot, o, v);
    Transpose(c, ct);
    MulStored(v, ct, turn);
    ScaleTurn(turn, multiplier, scaled);
    AsOperator(node.rot, o, n);
    MulStored(scaled, n, out);
    Transform w = node;
    AsOperator(out, o, w.rot);
    const double fromEye[3] = {node.t[0] - clean.t[0], node.t[1] - clean.t[1], node.t[2] - clean.t[2]};
    for (int i = 0; i < 3; ++i)
        w.t[i] = view.t[i] + scaled[i][0] * fromEye[0] + scaled[i][1] * fromEye[1] + scaled[i][2] * fromEye[2];
    return w;
}

// A bone the head turns in place: whatever turn took the clean camera to the
// drawn one is laid on the node's world rotation about the node's own origin,
// so a third-person head turns on its neck however far the camera sits.
inline Transform TurnedInPlace(const Transform& node, const Transform& clean, const Transform& view, Orientation o) {
    double c[3][3], v[3][3], ct[3][3], turn[3][3], n[3][3], out[3][3];
    AsOperator(clean.rot, o, c);
    AsOperator(view.rot, o, v);
    Transpose(c, ct);
    MulStored(v, ct, turn);
    AsOperator(node.rot, o, n);
    MulStored(turn, n, out);
    Transform w = node;
    AsOperator(out, o, w.rot);
    return w;
}

// The angle, in degrees, between two stored rotations.
inline double TurnBetween(const double a[3][3], const double b[3][3]) {
    double trace = 0;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) trace += a[i][j] * b[i][j];
    return std::acos(std::fmax(-1.0, std::fmin(1.0, (trace - 1.0) / 2.0))) * 180.0 / 3.14159265358979323846;
}

// Camera axis `axis` (0 forward, 1 up, 2 right) of a stored rotation, in world.
inline void Axis(const double m[3][3], Orientation o, int axis, double out[3]) {
    for (int k = 0; k < 3; ++k) out[k] = o == Orientation::AxesInColumns ? m[k][axis] : m[axis][k];
}

inline void SetAxis(double m[3][3], Orientation o, int axis, const cu::FVector& v) {
    const double a[3] = {v.X, v.Y, v.Z};
    for (int k = 0; k < 3; ++k) (o == Orientation::AxesInColumns ? m[k][axis] : m[axis][k]) = a[k];
}

// A camera's place and its edges, left, right, top and bottom, one unit ahead.
struct Lens {
    Transform at;
    std::array<float, 4> edges{};
};

inline cu::FVector Unit(const double v[3]) {
    const double n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    return {v[0] / n, v[1] / n, v[2] / n};
}

// One camera that has in view all that either of two has, up to five degrees short of a half turn. It faces between the two,
// from behind the middle of them.
inline constexpr double kWidestCover = 11.4;
inline Lens CoverOf(const std::array<Lens, 2>& eyes, Orientation o) {
    Lens cover{eyes[0].at, {0, 0, 0, 0}};
    double axes[3][3];
    for (int axis = 0; axis < 3; ++axis) {
        double a[3], b[3];
        Axis(eyes[0].at.rot, o, axis, a);
        Axis(eyes[1].at.rot, o, axis, b);
        for (int k = 0; k < 3; ++k) axes[axis][k] = a[k] + b[k];
    }
    const cu::FVector ahead = Unit(axes[0]);
    const double lean = axes[1][0] * ahead.X + axes[1][1] * ahead.Y + axes[1][2] * ahead.Z;
    const double upright[3] = {axes[1][0] - lean * ahead.X, axes[1][1] - lean * ahead.Y, axes[1][2] - lean * ahead.Z};
    const cu::FVector up = Unit(upright);
    SetAxis(cover.at.rot, o, 0, ahead);
    SetAxis(cover.at.rot, o, 1, up);
    SetAxis(cover.at.rot, o, 2, {ahead.Y * up.Z - ahead.Z * up.Y, ahead.Z * up.X - ahead.X * up.Z, ahead.X * up.Y - ahead.Y * up.X});
    std::array<std::array<double, 3>, 2> from;  // each eye from the middle, along ahead, up and right
    for (std::size_t i = 0; i < 2; ++i) {
        double off[3];
        for (int k = 0; k < 3; ++k) off[k] = (eyes[i].at.t[k] - eyes[1 - i].at.t[k]) / 2;
        RotateInverse(cover.at.rot, o, off, from[i].data());
        for (const int x : {0, 1})
            for (const int y : {2, 3}) {
                const double corner[3] = {1, eyes[i].edges[y], eyes[i].edges[x]};
                double world[3], seen[3];
                Rotate(eyes[i].at.rot, o, corner, world);
                RotateInverse(cover.at.rot, o, world, seen);
                const auto slope = [&](double aside) {
                    return static_cast<float>(seen[0] * kWidestCover <= std::fabs(aside) ? std::copysign(kWidestCover, aside) : aside / seen[0]);
                };
                cover.edges = {std::fmin(cover.edges[0], slope(seen[2])), std::fmax(cover.edges[1], slope(seen[2])), std::fmax(cover.edges[2], slope(seen[1])),
                               std::fmin(cover.edges[3], slope(seen[1]))};
            }
    }
    double back = 0;
    for (const auto& [on, high, right] : from)
        back = std::fmax(back, std::fmax(std::fmax(right / cover.edges[1], right / cover.edges[0]), std::fmax(high / cover.edges[2], high / cover.edges[3])) - on);
    const double way[3] = {ahead.X, ahead.Y, ahead.Z};
    for (int k = 0; k < 3; ++k) cover.at.t[k] = (eyes[0].at.t[k] + eyes[1].at.t[k]) / 2 - way[k] * back;
    return cover;
}

inline cu::FVector Flip(const double v[3]) { return {v[0], -v[1], v[2]}; }

// A camera's stored world rotation and translation as the shared frame.
inline void ToShared(const Transform& world, Orientation o, double unitsPerMetre, Vec3& eye, Rot& view) {
    double f[3], u[3], r[3];
    Axis(world.rot, o, 0, f);
    Axis(world.rot, o, 1, u);
    Axis(world.rot, o, 2, r);
    const cu::FRotator v = cu::QuatToRotator(cu::QuatFromAxes(Flip(f), Flip(r), Flip(u)));
    view = {v.Pitch, v.Yaw, v.Roll};
    const double cm = 100.0 / unitsPerMetre;
    eye = {world.t[0] * cm, -world.t[1] * cm, world.t[2] * cm};
}

// The way back: `world`'s rotation and translation replaced by the shared ones.
inline void FromShared(const Vec3& eye, const Rot& view, Orientation o, double unitsPerMetre, Transform& world) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll);
    const cu::FVector f = cu::QuatRotateVec(q, {1, 0, 0});
    const cu::FVector r = cu::QuatRotateVec(q, {0, 1, 0});
    const cu::FVector u = cu::QuatRotateVec(q, {0, 0, 1});
    SetAxis(world.rot, o, 0, {f.X, -f.Y, f.Z});
    SetAxis(world.rot, o, 1, {u.X, -u.Y, u.Z});
    SetAxis(world.rot, o, 2, {r.X, -r.Y, r.Z});
    const double units = unitsPerMetre / 100.0;
    world.t[0] = eye.x * units;
    world.t[1] = -eye.y * units;
    world.t[2] = eye.z * units;
}

// Has the engine work a node's world out from its local. What it reads the time from it also writes to: Fallout 4's takes
// 0x20 bytes and keeps its own flags in them, Skyrim's takes 8.
using UpdateFn = void (*)(void* node, void* time);
inline void UpdateNode(UpdateFn update, std::uintptr_t node) {
    alignas(16) std::array<std::uint8_t, 0x20> time{};
    update(reinterpret_cast<void*>(node), time.data());
}

}  // namespace uht::creation
