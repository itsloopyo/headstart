// SPDX-License-Identifier: LicenseRef-Headstart AND Zlib
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

// RenderWare 2D draws cut to a band of the screen: a HUD pulled in to the
// middle 4:3 of a wider screen draws only inside it, as it drew only inside
// the 4:3 screen it was made for.
namespace uht::rw::clip2d {

// RwIm2DVertex in RenderWare's Direct3D drivers: screen x and y in pixels,
// then z, 1/w, the colour (ARGB) and the texture coordinates. This layout and
// the primitive types follow plugin-sdk's shared/RenderWare.h (zlib licence).
struct Vertex {
    float x, y, z, rhw;
    std::uint32_t colour;
    float u, v;
};
static_assert(sizeof(Vertex) == 0x1C);

// RwPrimitiveType.
enum Primitive : int { kLineList = 1, kPolyLine = 2, kTriList = 3, kTriStrip = 4, kTriFan = 5, kPointList = 6 };

// The point a fraction `t` of the way from `a` to `b`, every field between.
Vertex Between(const Vertex& a, const Vertex& b, float t);

// The draw's triangles cut to lo <= x <= hi, as a triangle list on `out`.
// `indices` (RwImVertexIndex) may be null for a draw of the vertices in
// order. The triangles keep their winding.
void Triangles(int type, const Vertex* v, const std::uint16_t* indices, int count, float lo, float hi, std::vector<Vertex>& out);

// The draw's lines cut to lo <= x <= hi, as a line list on `out`.
void Lines(int type, const Vertex* v, const std::uint16_t* indices, int count, float lo, float hi, std::vector<Vertex>& out);

// The draw's points inside lo <= x <= hi, on `out`.
void Points(const Vertex* v, const std::uint16_t* indices, int count, float lo, float hi, std::vector<Vertex>& out);

}  // namespace uht::rw::clip2d
