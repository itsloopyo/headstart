// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_clip2d.h"

#include <cmath>
#include <utility>

namespace uht::rw::clip2d {
namespace {

std::uint32_t Channel(std::uint32_t a, std::uint32_t b, int shift, float t) {
    const float from = static_cast<float>((a >> shift) & 0xFF), to = static_cast<float>((b >> shift) & 0xFF);
    return static_cast<std::uint32_t>(std::lround(from + (to - from) * t)) << shift;
}

// Keeps the part of `poly` at or above x = edge, or at or below it.
void CutAt(std::vector<Vertex>& poly, float edge, bool keepAbove, std::vector<Vertex>& scratch) {
    scratch.clear();
    const auto in = [edge, keepAbove](const Vertex& p) { return keepAbove ? p.x >= edge : p.x <= edge; };
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vertex& a = poly[i];
        const Vertex& b = poly[(i + 1) % poly.size()];
        if (in(a)) scratch.push_back(a);
        if (in(a) != in(b)) scratch.push_back(Between(a, b, (edge - a.x) / (b.x - a.x)));
    }
    poly.swap(scratch);
}

void Triangle(const Vertex& a, const Vertex& b, const Vertex& c, float lo, float hi, std::vector<Vertex>& out) {
    const auto inside = [lo, hi](const Vertex& p) { return p.x >= lo && p.x <= hi; };
    if (inside(a) && inside(b) && inside(c)) {
        out.push_back(a), out.push_back(b), out.push_back(c);
        return;
    }
    std::vector<Vertex> poly{a, b, c}, scratch;
    CutAt(poly, lo, true, scratch);
    CutAt(poly, hi, false, scratch);
    for (std::size_t i = 1; i + 1 < poly.size(); ++i) out.push_back(poly[0]), out.push_back(poly[i]), out.push_back(poly[i + 1]);
}

void Line(Vertex a, Vertex b, float lo, float hi, std::vector<Vertex>& out) {
    if (a.x > b.x) std::swap(a, b);
    if (b.x < lo || a.x > hi) return;
    const Vertex from = a.x < lo ? Between(a, b, (lo - a.x) / (b.x - a.x)) : a;
    const Vertex to = b.x > hi ? Between(a, b, (hi - a.x) / (b.x - a.x)) : b;
    out.push_back(from), out.push_back(to);
}

}  // namespace

Vertex Between(const Vertex& a, const Vertex& b, float t) {
    const auto mix = [t](float x, float y) { return x + (y - x) * t; };
    Vertex p;
    p.x = mix(a.x, b.x), p.y = mix(a.y, b.y), p.z = mix(a.z, b.z), p.rhw = mix(a.rhw, b.rhw);
    p.u = mix(a.u, b.u), p.v = mix(a.v, b.v);
    p.colour = Channel(a.colour, b.colour, 24, t) | Channel(a.colour, b.colour, 16, t) | Channel(a.colour, b.colour, 8, t) |
               Channel(a.colour, b.colour, 0, t);
    return p;
}

void Triangles(int type, const Vertex* v, const std::uint16_t* indices, int count, float lo, float hi, std::vector<Vertex>& out) {
    const auto at = [v, indices](int i) -> const Vertex& { return v[indices ? indices[i] : i]; };
    if (type == kTriList)
        for (int i = 0; i + 2 < count; i += 3) Triangle(at(i), at(i + 1), at(i + 2), lo, hi, out);
    else if (type == kTriStrip)
        for (int i = 0; i + 2 < count; ++i)
            if (i % 2 == 0) Triangle(at(i), at(i + 1), at(i + 2), lo, hi, out);
            else Triangle(at(i + 1), at(i), at(i + 2), lo, hi, out);
    else if (type == kTriFan)
        for (int i = 1; i + 1 < count; ++i) Triangle(at(0), at(i), at(i + 1), lo, hi, out);
}

void Lines(int type, const Vertex* v, const std::uint16_t* indices, int count, float lo, float hi, std::vector<Vertex>& out) {
    const auto at = [v, indices](int i) -> const Vertex& { return v[indices ? indices[i] : i]; };
    if (type == kLineList)
        for (int i = 0; i + 1 < count; i += 2) Line(at(i), at(i + 1), lo, hi, out);
    else if (type == kPolyLine)
        for (int i = 0; i + 1 < count; ++i) Line(at(i), at(i + 1), lo, hi, out);
}

void Points(const Vertex* v, const std::uint16_t* indices, int count, float lo, float hi, std::vector<Vertex>& out) {
    for (int i = 0; i < count; ++i) {
        const Vertex& p = v[indices ? indices[i] : i];
        if (p.x >= lo && p.x <= hi) out.push_back(p);
    }
}

}  // namespace uht::rw::clip2d
