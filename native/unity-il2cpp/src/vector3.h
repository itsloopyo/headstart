// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "unity_frame.h"

namespace uht::unity {

inline Vector3 Sum(const Vector3& a, const Vector3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vector3 Difference(const Vector3& a, const Vector3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline float Dot(const Vector3& a, const Vector3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
// The point `distance` from `origin` along `direction`.
inline Vector3 Along(const Vector3& origin, const Vector3& direction, float distance) {
    return {origin.x + direction.x * distance, origin.y + direction.y * distance, origin.z + direction.z * distance};
}

}  // namespace uht::unity
