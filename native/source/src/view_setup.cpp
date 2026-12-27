// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_setup.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include "game_math.h"

namespace uht::source {
namespace {

constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kHalfDegToRad = kPi / 360.0;

float F(const std::uint8_t* p, std::size_t at) {
    float v;
    std::memcpy(&v, p + at, sizeof(v));
    return v;
}

void W(std::uint8_t* p, std::size_t at, double v) {
    const float f = static_cast<float>(v);
    std::memcpy(p + at, &f, sizeof(f));
}

bool Within(float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; }

// fov, fovViewmodel, origin, angles, zNear, zFar. Source maps reach 16384
// units from the centre; the bound leaves room for a game that goes further.
bool Run(const std::uint8_t* p, std::size_t at) {
    if (!Within(F(p, at), 1, 179) || !Within(F(p, at + 4), 1, 179)) return false;
    for (std::size_t i = 0; i < 3; ++i)
        if (!Within(F(p, at + 8 + 4 * i), -131072, 131072)) return false;
    // A view's pitch is clamped to ±90; its yaw and roll are not normalised everywhere.
    if (!Within(F(p, at + 20), -90, 90) || !Within(F(p, at + 24), -720, 720) || !Within(F(p, at + 28), -360, 360)) return false;
    const float zNear = F(p, at + 32), zFar = F(p, at + 36);
    return Within(zNear, 0.01f, 128) && Within(zFar, zNear * 8, 1e7f);
}

// Source's AngleVectors: forward, right and up of a QAngle.
void Basis(const Rot& a, Vec3& forward, Vec3& right, Vec3& up) {
    const double sp = std::sin(a.pitch * kDegToRad), cp = std::cos(a.pitch * kDegToRad);
    const double sy = std::sin(a.yaw * kDegToRad), cy = std::cos(a.yaw * kDegToRad);
    const double sr = std::sin(a.roll * kDegToRad), cr = std::cos(a.roll * kDegToRad);
    forward = {cp * cy, cp * sy, -sp};
    right = {-sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp};
    up = {cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp};
}

double Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// The QAngle whose Basis is `f`, `r`, `u`.
Rot AxesAngles(const Vec3& f, const Vec3& r, const Vec3& u) {
    return {-std::asin(std::clamp(f.z, -1.0, 1.0)) * kRadToDeg, std::atan2(f.y, f.x) * kRadToDeg, std::atan2(-r.z, u.z) * kRadToDeg};
}

}  // namespace

std::optional<std::uint32_t> FindViewRun(const std::uint8_t* bytes, std::size_t size) {
    std::optional<std::uint32_t> found;
    for (std::size_t at = 0; at + 40 <= size; at += 4) {
        if (!Run(bytes, at)) continue;
        if (found) return std::nullopt;
        found = static_cast<std::uint32_t>(at);
    }
    return found;
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> FindViewRect(const std::uint8_t* bytes) {
    const auto at = [bytes](std::uint32_t o) {
        std::int32_t v;
        std::memcpy(&v, bytes + o, sizeof(v));
        return v;
    };
    const auto size = [&](std::uint32_t o) { return at(o) >= 64 && at(o) <= 16384; };
    bool spaced = size(0x10) && size(0x18), packed = size(0x8) && size(0xC);
    // A split-screen view lower down has a y that reads as a size too; the
    // spaced layout then shows itself by each value matching its unscaled copy.
    if (spaced && packed) packed = !(at(0x0) == at(0x4) && at(0x8) == at(0xC) && at(0x10) == at(0x14));
    if (spaced == packed) return std::nullopt;
    return spaced ? std::make_pair(0x10u, 0x18u) : std::make_pair(0x8u, 0xCu);
}

std::optional<ViewFields> ViewCalibration::Feed(const std::uint8_t* bytes, std::size_t size) {
    if (streak_ >= kFrames) return fields_;
    if (++fed_ > kGiveUp)
        throw std::runtime_error("no single fov, origin, angles, zNear, zFar run and width and height in the CViewSetup RenderView was "
                                 "handed over " + std::to_string(kGiveUp) + " frames");
    const std::optional<std::uint32_t> at = FindViewRun(bytes, size);
    const auto rect = FindViewRect(bytes);
    const bool same = at && rect && at == last_ && rect == rect_;
    streak_ = same ? streak_ + 1 : at && rect ? 1 : 0;
    last_ = at;
    rect_ = rect;
    if (streak_ < kFrames) return std::nullopt;
    fields_ = ViewFields{*last_, rect_->first, rect_->second};
    return fields_;
}

SourceView ReadView(const std::uint8_t* setup, const ViewFields& f) {
    const std::uint32_t o = f.Origin(), a = f.Angles();
    return {F(setup, f.fov),
            {F(setup, o), F(setup, o + 4), F(setup, o + 8)},
            {F(setup, a), F(setup, a + 4), F(setup, a + 8)},
            F(setup, f.ZNear())};
}

void WriteView(std::uint8_t* setup, const ViewFields& f, const Vec3& origin, const Rot& angles) {
    const std::uint32_t o = f.Origin(), a = f.Angles();
    W(setup, o, origin.x);
    W(setup, o + 4, origin.y);
    W(setup, o + 8, origin.z);
    W(setup, a, angles.pitch);
    W(setup, a + 4, angles.yaw);
    W(setup, a + 8, angles.roll);
}

Vec3 Forward(const Rot& angles) {
    Vec3 f, r, u;
    Basis(angles, f, r, u);
    return f;
}

Vec3 RightOf(const Rot& angles) {
    Vec3 f, r, u;
    Basis(angles, f, r, u);
    return r;
}

void FollowHead(const Rot& clean, const Rot& posed, double multiplier, Vec3& dir, Vec3& right, Vec3& up) {
    const auto turn = [&](double from, double to) {
        double d = std::fmod(to - from, 360.0);
        if (d > 180) d -= 360;
        if (d < -180) d += 360;
        return from + d * multiplier;
    };
    const Rot light{turn(clean.pitch, posed.pitch), turn(clean.yaw, posed.yaw), turn(clean.roll, posed.roll)};
    Vec3 cf, cr, cu, lf, lr, lu;
    Basis(clean, cf, cr, cu);
    Basis(light, lf, lr, lu);
    // Each vector keeps its coordinates in the view's basis, now the light's.
    const auto carry = [&](Vec3& v) {
        const double f = Dot(v, cf), r = Dot(v, cr), u = Dot(v, cu);
        v = {f * lf.x + r * lr.x + u * lu.x, f * lf.y + r * lr.y + u * lu.y, f * lf.z + r * lr.z + u * lu.z};
    };
    carry(dir);
    carry(right);
    carry(up);
}

void QuaternionAxes(const double q[4], Vec3& forward, Vec3& right, Vec3& up) {
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    forward = {1 - 2 * y * y - 2 * z * z, 2 * x * y + 2 * w * z, 2 * x * z - 2 * w * y};
    const Vec3 left{2 * x * y - 2 * w * z, 1 - 2 * x * x - 2 * z * z, 2 * y * z + 2 * w * x};
    right = {-left.x, -left.y, -left.z};
    up = {2 * x * z + 2 * w * y, 2 * y * z - 2 * w * x, 1 - 2 * x * x - 2 * y * y};
}

void AxesQuaternion(const Vec3& forward, const Vec3& right, const Vec3& up, double q[4]) {
    // The rotation matrix's columns: forward, left, up.
    const double m[3][3] = {{forward.x, -right.x, up.x}, {forward.y, -right.y, up.y}, {forward.z, -right.z, up.z}};
    const double trace = m[0][0] + m[1][1] + m[2][2];
    if (trace > 0) {
        const double s = std::sqrt(trace + 1.0) * 2;
        q[3] = 0.25 * s;
        q[0] = (m[2][1] - m[1][2]) / s;
        q[1] = (m[0][2] - m[2][0]) / s;
        q[2] = (m[1][0] - m[0][1]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        const double s = std::sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2;
        q[3] = (m[2][1] - m[1][2]) / s;
        q[0] = 0.25 * s;
        q[1] = (m[0][1] + m[1][0]) / s;
        q[2] = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
        const double s = std::sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2;
        q[3] = (m[0][2] - m[2][0]) / s;
        q[0] = (m[0][1] + m[1][0]) / s;
        q[1] = 0.25 * s;
        q[2] = (m[1][2] + m[2][1]) / s;
    } else {
        const double s = std::sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2;
        q[3] = (m[1][0] - m[0][1]) / s;
        q[0] = (m[0][2] + m[2][0]) / s;
        q[1] = (m[1][2] + m[2][1]) / s;
        q[2] = 0.25 * s;
    }
}

Vec3 LightOnViewAxis(const Vec3& origin, const Vec3& forward, const Vec3& eye, const Vec3& viewForward) {
    const double back = Dot({eye.x - origin.x, eye.y - origin.y, eye.z - origin.z}, forward);
    if (back <= 0) return origin;
    return {origin.x + (forward.x - viewForward.x) * back, origin.y + (forward.y - viewForward.y) * back,
            origin.z + (forward.z - viewForward.z) * back};
}

Rot WeaponPassAngles(const Rot& clean, const Rot& posed, double tanRatio) {
    Vec3 f, r, u;
    Basis(posed, f, r, u);
    const Vec3 aim = Forward(clean);
    // The aim in the posed view's (forward, right, up), and where it must sit in the weapon's view.
    const Vec3 a{Dot(aim, f), Dot(aim, r), Dot(aim, u)};
    if (a.x <= 0) return posed;  // the aim is behind the view: nothing to line up
    Vec3 b{a.x, a.y / tanRatio, a.z / tanRatio};
    const double bn = std::sqrt(Dot(b, b));
    b = {b.x / bn, b.y / bn, b.z / bn};
    // The turn taking b onto a, applied to the view's own axes (Rodrigues).
    Vec3 k{b.y * a.z - b.z * a.y, b.z * a.x - b.x * a.z, b.x * a.y - b.y * a.x};
    const double s = std::sqrt(Dot(k, k)), c = Dot(a, b);
    if (s < 1e-12) return posed;
    k = {k.x / s, k.y / s, k.z / s};
    const auto turn = [&](const Vec3& v) {
        const Vec3 kv{k.y * v.z - k.z * v.y, k.z * v.x - k.x * v.z, k.x * v.y - k.y * v.x};
        const double kd = Dot(k, v) * (1 - c);
        return Vec3{v.x * c + kv.x * s + k.x * kd, v.y * c + kv.y * s + k.y * kd, v.z * c + kv.z * s + k.z * kd};
    };
    // The new axes in the posed view's coordinates, then in the world's.
    const auto world = [&](const Vec3& v) {
        return Vec3{v.x * f.x + v.y * r.x + v.z * u.x, v.x * f.y + v.y * r.y + v.z * u.y, v.x * f.z + v.y * r.z + v.z * u.z};
    };
    return AxesAngles(world(turn({1, 0, 0})), world(turn({0, 1, 0})), world(turn({0, 0, 1})));
}

void CarryPose(const Vec3& fromOrigin, const Rot& fromAngles, const Vec3& toOrigin, const Rot& toAngles, Vec3& origin, Rot& angles) {
    Vec3 f1, r1, u1, f2, r2, u2;
    Basis(fromAngles, f1, r1, u1);
    Basis(toAngles, f2, r2, u2);
    // A direction in `from`'s axes, laid on `to`'s.
    const auto carry = [&](const Vec3& v) {
        const double a = Dot(v, f1), b = Dot(v, r1), c = Dot(v, u1);
        return Vec3{a * f2.x + b * r2.x + c * u2.x, a * f2.y + b * r2.y + c * u2.y, a * f2.z + b * r2.z + c * u2.z};
    };
    const Vec3 d = carry({origin.x - fromOrigin.x, origin.y - fromOrigin.y, origin.z - fromOrigin.z});
    origin = {toOrigin.x + d.x, toOrigin.y + d.y, toOrigin.z + d.z};
    Vec3 f, r, u;
    Basis(angles, f, r, u);
    angles = AxesAngles(carry(f), carry(r), carry(u));
}

void CarryViewModel(const FrameViews& last, const Vec3& eye, const Rot& eyeAngles, Vec3& origin, Rot& angles) {
    Vec3 posedOrigin = last.posedOrigin;
    Rot posedAngles = last.posedAngles;
    CarryPose(last.cleanOrigin, last.cleanAngles, eye, eyeAngles, posedOrigin, posedAngles);
    const double ratio = FovTanRatio(last.fov, last.fovViewmodel);
    CarryPose(posedOrigin, WeaponPassAngles(eyeAngles, posedAngles, ratio), posedOrigin, posedAngles, origin, angles);
}

double FovTanRatio(double worldFovDeg, double weaponFovDeg) {
    return std::tan(worldFovDeg * kHalfDegToRad) / std::tan(weaponFovDeg * kHalfDegToRad);
}

double WidenedFov(double fov4x3, int width, int height) {
    return 2.0 * std::atan(std::tan(fov4x3 * kDegToRad / 2.0) * (static_cast<double>(width) / height) / (4.0 / 3.0)) / kDegToRad;
}

bool Project(const Vec3& point, const Vec3& origin, const Rot& angles, double fovDeg, int width, int height, double& x,
             double& y) {
    Vec3 f, r, u;
    Basis(angles, f, r, u);
    const Vec3 d{point.x - origin.x, point.y - origin.y, point.z - origin.z};
    const double depth = Dot(d, f);
    if (depth <= 0) return false;
    const double scale = (width / 2.0) / std::tan(fovDeg * kDegToRad / 2.0);
    x = width / 2.0 + Dot(d, r) / depth * scale;
    y = height / 2.0 - Dot(d, u) / depth * scale;
    return true;
}

// Source's world is X forward, Y left, Z up in inches; a QAngle's pitch is
// positive down and its yaw positive to the left.
Vec3 ToNeutral(const Vec3& s) { return {s.x * kInchToCm, -s.y * kInchToCm, s.z * kInchToCm}; }
Rot ToNeutral(const Rot& s) { return {-s.pitch, -s.yaw, s.roll}; }
Vec3 ToSource(const Vec3& n) { return {n.x / kInchToCm, -n.y / kInchToCm, n.z / kInchToCm}; }
Vec3 ToSourceDirection(const Vec3& n) { return {n.x, -n.y, n.z}; }
Rot ToSource(const Rot& n) { return {-n.pitch, -n.yaw, n.roll}; }

}  // namespace uht::source
