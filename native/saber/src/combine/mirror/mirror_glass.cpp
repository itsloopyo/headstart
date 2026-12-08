// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "combine/mirror/mirror_glass.h"

#include <cmath>

namespace uht::saber::combine::mirror {
namespace {

// A face counts as looking back along the truck within about 70 degrees of it.
constexpr float kMinRearFacing = 0.35f;
// Coplanar within half a degree and two millimetres.
constexpr float kSameNormal = 0.99996f;
constexpr float kSamePlane = 0.002f;

struct Face {
    Vec3 normal;
    float area;
};

}  // namespace

bool FindGlass(const std::vector<Triangle>& triangles, Vec3 rear, float min_area, Glass& out) {
    std::vector<Face> faces;
    faces.reserve(triangles.size());
    for (const Triangle& t : triangles) {
        const Vec3 n = Cross(Sub(t.b, t.a), Sub(t.c, t.a));
        const float twice = Length(n);
        faces.push_back({twice > 0.0f ? Scale(n, 1.0f / twice) : Vec3{0, 0, 0}, twice * 0.5f});
    }

    const Vec3 back = Normalize(rear);
    std::vector<bool> taken(triangles.size(), false);
    float best_area = 0.0f;
    std::vector<size_t> best;
    Plane best_plane{};
    for (size_t i = 0; i < triangles.size(); ++i) {
        if (taken[i] || faces[i].area <= 0.0f || Dot(faces[i].normal, back) < kMinRearFacing) continue;
        const Plane plane = PlaneFromPointNormal(triangles[i].a, faces[i].normal);
        std::vector<size_t> group;
        float area = 0.0f;
        for (size_t j = i; j < triangles.size(); ++j) {
            if (taken[j] || faces[j].area <= 0.0f) continue;
            if (Dot(faces[j].normal, plane.n) < kSameNormal) continue;
            const Triangle& t = triangles[j];
            if (std::fabs(SignedDistance(plane, t.a)) > kSamePlane
                || std::fabs(SignedDistance(plane, t.b)) > kSamePlane
                || std::fabs(SignedDistance(plane, t.c)) > kSamePlane) {
                continue;
            }
            taken[j] = true;
            group.push_back(j);
            area += faces[j].area;
        }
        if (area > best_area) {
            best_area = area;
            best = group;
            best_plane = plane;
        }
    }
    if (best_area < min_area) return false;

    out.triangles.clear();
    out.sources = best;
    Vec3 weighted = {0, 0, 0};
    for (size_t j : best) {
        const Triangle& t = triangles[j];
        out.triangles.push_back(t);
        const Vec3 mid = Scale(Add(Add(t.a, t.b), t.c), 1.0f / 3.0f);
        weighted = Add(weighted, Scale(mid, faces[j].area));
    }
    out.plane = best_plane;
    out.centre = Scale(weighted, 1.0f / best_area);
    out.area = best_area;
    return true;
}

}  // namespace uht::saber::combine::mirror
