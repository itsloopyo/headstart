// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <string>

#include "discover.h"

namespace uht::arx::world {
namespace {

// An entry's shown value while its object is in the scene.
constexpr std::int32_t kInScene = 1;

template <class T>
T Read(std::uintptr_t a) {
    return *reinterpret_cast<const T*>(a);
}

V3 Point(std::uintptr_t at) { return {Read<float>(at), Read<float>(at + 4), Read<float>(at + 8)}; }

V3 Corner(std::uintptr_t poly, const found::Polygons& p, int i) { return Point(poly + p.corners + i * p.cornerSize); }

// Where the line enters the box, if it does before `best`.
bool MeetsBox(const V3& from, const V3& direction, const V3& lo, const V3& hi, double best) {
    double enter = 0, leave = best;
    const double o[3] = {from.x, from.y, from.z}, d[3] = {direction.x, direction.y, direction.z};
    const double a[3] = {lo.x, lo.y, lo.z}, b[3] = {hi.x, hi.y, hi.z};
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(d[i]) < 1e-12) {
            if (o[i] < a[i] || o[i] > b[i]) return false;
            continue;
        }
        double t0 = (a[i] - o[i]) / d[i], t1 = (b[i] - o[i]) / d[i];
        if (t0 > t1) std::swap(t0, t1);
        enter = std::max(enter, t0);
        leave = std::min(leave, t1);
        if (enter > leave) return false;
    }
    return true;
}

// The polygons of the grid cell (x, z) that `skip` lets stop the line,
// nearer than `best`.
void TestCell(std::uintptr_t cells, int width, int x, int z, const found::Grid& grid, const found::Polygons& polygons, std::uint32_t skip,
              const V3& from, const V3& direction, double& best, bool& met) {
    const std::uintptr_t cell = cells + static_cast<std::uintptr_t>(x + z * width) * grid.cellSize;
    const int count = Read<std::int16_t>(cell + grid.cellPolyCount);
    const std::uintptr_t polys = Read<std::uintptr_t>(cell + grid.cellPolys);
    for (int k = 0; k < count; ++k) {
        const std::uintptr_t poly = polys + static_cast<std::uintptr_t>(k) * polygons.size;
        const std::uint32_t type = Read<std::uint32_t>(poly + polygons.type);
        if (type & skip) continue;
        const V3 v0 = Corner(poly, polygons, 0), v1 = Corner(poly, polygons, 1), v2 = Corner(poly, polygons, 2);
        std::optional<double> t = MeetsTriangle(from, direction, v0, v1, v2);
        if (type & polygons.quad) {
            const std::optional<double> t2 = MeetsTriangle(from, direction, v1, Corner(poly, polygons, 3), v2);
            if (t2 && (!t || *t2 < *t)) t = t2;
        }
        if (t && *t <= best) {
            best = *t;
            met = true;
        }
    }
}

// The objects' faces, nearer than `best`.
void TestObjects(const Scene& scene, const V3& from, const V3& direction, Stops stops, double& best, bool& met, bool& object) {
    const found::ObjectLayout& o = scene.layout;
    for (int i = 0; i < scene.objectCount; ++i) {
        const std::uintptr_t entry = scene.objects + static_cast<std::uintptr_t>(i) * o.entrySize;
        if (Read<std::int32_t>(entry + o.entryShown) != kInScene || Read<std::int32_t>(entry + o.number) == 0) continue;
        const std::uintptr_t io = Read<std::uintptr_t>(entry + o.entryObject);
        if (!io) continue;
        const std::uintptr_t mesh = Read<std::uintptr_t>(io + o.mesh);
        if (!mesh) continue;
        const std::uint32_t flags = Read<std::uint32_t>(io + o.flags);
        if (stops == Stops::Body && ((flags & o.noCollisions) || !(flags & (o.character | o.fixed)))) continue;
        // An object not drawn since its bounds were reset has them inside out.
        const V3 lo = Point(io + o.boundsMin), hi = Point(io + o.boundsMax);
        if (lo.x > hi.x || lo.y > hi.y || lo.z > hi.z || !MeetsBox(from, direction, lo, hi, best)) continue;
        const int faces = Read<std::int32_t>(mesh + o.faceCount);
        const std::uintptr_t faceList = Read<std::uintptr_t>(mesh + o.faces);
        const std::uintptr_t vertices = Read<std::uintptr_t>(mesh + o.vertices);
        for (int f = 0; f < faces; ++f) {
            const std::uintptr_t face = faceList + static_cast<std::uintptr_t>(f) * o.faceSize;
            if (Read<std::uint32_t>(face + o.faceType) & o.hidden) continue;
            V3 corner[3];
            for (int k = 0; k < 3; ++k) {
                const std::uint16_t id = Read<std::uint16_t>(face + o.faceCorners + 2 * k);
                corner[k] = Point(vertices + static_cast<std::uintptr_t>(id) * o.vertexSize + o.vertexWorld);
            }
            const std::optional<double> t = MeetsTriangle(from, direction, corner[0], corner[1], corner[2]);
            if (t && *t <= best) {
                best = *t;
                met = true;
                object = true;
            }
        }
    }
}

}  // namespace

Scene SceneNow(const found::Level& level, const found::Objects* objects) {
    Scene s;
    s.background = Read<std::uintptr_t>(level.background);
    s.grid = level.grid;
    s.polygons = level.polygons;
    if (objects) {
        s.objects = Read<std::uintptr_t>(objects->list);
        s.objectCount = s.objects ? Read<std::int32_t>(objects->count) : 0;
        s.layout = objects->layout;
    }
    return s;
}

std::optional<double> MeetsTriangle(const V3& origin, const V3& direction, const V3& a, const V3& b, const V3& c) {
    const V3 e1 = b - a, e2 = c - a;
    const V3 p = Cross(direction, e2);
    const double det = Dot(e1, p);
    if (std::fabs(det) < 1e-12) return std::nullopt;
    const V3 s = origin - a;
    const double u = Dot(s, p) / det;
    if (u < 0 || u > 1) return std::nullopt;
    const V3 q = Cross(s, e1);
    const double v = Dot(direction, q) / det;
    if (v < 0 || u + v > 1) return std::nullopt;
    const double t = Dot(e2, q) / det;
    if (t < 0) return std::nullopt;
    return t;
}

Trace Distance(const Scene& scene, const V3& from, const V3& direction, double length, Stops stops) {
    if (!(length >= 0) || !std::isfinite(length)) throw std::invalid_argument("a level trace was asked for a length of " + std::to_string(length));
    Trace out;
    const std::uintptr_t background = scene.background;
    if (!background) {
        out.why = "no level is loaded";
        return out;
    }
    const found::Grid& grid = scene.grid;
    const int width = Read<std::int16_t>(background + grid.width);
    const int depth = Read<std::int16_t>(background + grid.depth);
    const double xScale = Read<float>(background + grid.xScale);
    const double zScale = Read<float>(background + grid.zScale);
    const std::uintptr_t cells = Read<std::uintptr_t>(background + grid.cells);
    if (width <= 0 || depth <= 0 || !(xScale > 0) || !(zScale > 0) || !cells) {
        out.why = "the level's grid reads as " + std::to_string(width) + " by " + std::to_string(depth) + " cells at " +
                  std::to_string(xScale) + " and " + std::to_string(zScale) + " cells a unit, not as a level this backend can read";
        return out;
    }
    out.level = true;
    const std::uint32_t skip = stops == Stops::Sight ? scene.polygons.seeThrough : scene.polygons.passable;

    double best = length;
    bool met = false;

    // A polygon is kept in one cell, the one its first three corners centre
    // on, and is taken to reach no further than the cells around that one;
    // the engine's own list of the polygons reaching a cell takes their
    // centres within 120 units of it, about the same bound. The line is followed in half cells, which can clip the
    // corner of a cell no sample lands in, so the 24 cells around each sample
    // are tested. Once the line is two cells past a polygon it has met,
    // nothing nearer is left to find.
    // The line runs one way in x and one way in z, so the sample's cell does
    // too, and a cell that has left the cells around the sample never comes
    // back: one the previous sample's ring held has been tested, and no other
    // has.
    const double cell = 1.0 / std::max(xScale, zScale);
    const double step = 0.5 * cell;
    bool sampled = false;
    int lastX = 0, lastZ = 0;
    for (double t = 0;; t = std::min(length, t + step)) {
        if (met && t > best + 2 * std::max(1.0 / xScale, 1.0 / zScale)) break;
        const V3 p = from + direction * t;
        const int px = static_cast<int>(std::floor(p.x * xScale));
        const int pz = static_cast<int>(std::floor(p.z * zScale));
        for (int dz = -2; dz <= 2; ++dz)
            for (int dx = -2; dx <= 2; ++dx) {
                const int x = px + dx, z = pz + dz;
                if (x < 0 || z < 0 || x >= width || z >= depth) continue;
                if (sampled && std::abs(x - lastX) <= 2 && std::abs(z - lastZ) <= 2) continue;
                TestCell(cells, width, x, z, grid, scene.polygons, skip, from, direction, best, met);
            }
        sampled = true;
        lastX = px;
        lastZ = pz;
        if (t >= length) break;
    }
    bool object = false;
    TestObjects(scene, from, direction, stops, best, met, object);
    if (met) out.hit = best;
    out.object = object;
    return out;
}

}  // namespace uht::arx::world
