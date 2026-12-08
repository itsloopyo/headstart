// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "combine/mirror/mirror_math.h"

#include <vector>

namespace uht::saber::combine::mirror {

struct Triangle {
    Vec3 a, b, c;
};

// The reflective face of a mirror head, in the frame of the bone it hangs on.
struct Glass {
    std::vector<Triangle> triangles;
    // Where each of `triangles` was in the list FindGlass was handed.
    std::vector<size_t> sources;
    // Points out of the glass, towards whoever looks into it.
    Plane plane;
    Vec3 centre;
    float area = 0.0f;
};

// A side mirror's head is a box whose one large face looks back along the
// truck. Of the bone's triangles (each wound clockwise seen from its front, the
// Direct3D convention), the glass is the biggest group lying in one plane whose
// front faces `rear`. Returns false when no such group reaches `min_area`.
bool FindGlass(const std::vector<Triangle>& triangles, Vec3 rear, float min_area, Glass& out);

}  // namespace uht::saber::combine::mirror
