// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

// The vector arithmetic the backends' own maths share. A V3 is a point or a
// direction in one game's world: which way its axes point and in what unit is
// the backend's to say, in its own math header, which pulls these in with
// `using namespace ::uht::vec;`. Both spellings the backends were written in
// are here, operators and Add/Sub/Scale.
namespace uht::vec {

struct V3 {
    double x = 0, y = 0, z = 0;
};

inline V3 operator+(const V3& a, const V3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(const V3& a, const V3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator-(const V3& a) { return {-a.x, -a.y, -a.z}; }
inline V3 operator*(const V3& a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline V3 Add(const V3& a, const V3& b) { return a + b; }
inline V3 Sub(const V3& a, const V3& b) { return a - b; }
inline V3 Scale(const V3& a, double s) { return a * s; }
inline double Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double Length(const V3& a) { return std::sqrt(Dot(a, a)); }
inline V3 Cross(const V3& a, const V3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline bool Finite(const V3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

}  // namespace uht::vec
