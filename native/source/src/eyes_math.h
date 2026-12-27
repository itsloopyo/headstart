// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>

#include "eyes_discovery.h"
#include "view_types.h"
#include "vr/vr_view.h"

// What each eye's CViewSetup says. The engine culls by the field of view and the shape alone, so both eyes have the one
// symmetric view that holds all that either lens shows, and each is drawn through its own part of it.
namespace uht::source {

struct Symmetric {
    double across = 0, up = 0;  // half the width and height one unit ahead
    float Fov() const { return static_cast<float>(2 * std::atan(across) * 180 / 3.14159265358979323846); }
    float Aspect() const { return static_cast<float>(across / up); }
};

inline Symmetric Around(const vr::View& view) {
    Symmetric s;
    for (const vr::Eye& eye : view.eyes) {
        const vr::Edges e = vr::EdgesOf(eye.fov.left, eye.fov.right, eye.fov.up, eye.fov.down);
        s.across = std::max({s.across, static_cast<double>(std::fabs(e.left)), static_cast<double>(std::fabs(e.right))});
        s.up = std::max({s.up, static_cast<double>(std::fabs(e.up)), static_cast<double>(std::fabs(e.down))});
    }
    return s;
}

// The part of it, as EyeFields has them.
struct Part {
    float top = 1, bottom = 0, left = 0, right = 1;
};

inline Part PartOf(const vr::Fov& fov, const Symmetric& all) {
    const vr::Edges e = vr::EdgesOf(fov.left, fov.right, fov.up, fov.down);
    const auto share = [](double edge, double half) { return static_cast<float>(0.5 + edge / (2 * half)); };
    return {share(e.up, all.up), share(e.down, all.up), share(e.left, all.across), share(e.right, all.across)};
}

// A reflection in level water is drawn upside down.
inline Part UpsideDown(const Part& p) { return {1 - p.bottom, 1 - p.top, p.left, p.right}; }

template <class T>
void Put(std::uint8_t* setup, std::uint32_t at, T value) {
    std::memcpy(setup + at, &value, sizeof value);
}

inline bool IsCut(const std::uint8_t* setup, const EyeFields& f) { return (setup[f.flag] & f.flagMask) != 0; }

// Whether `aspect` holds the shape of a view of this size: 0 has the engine work it out, and a screen's own may be stretched.
inline bool IsShape(const std::uint8_t* setup, const EyeFields& f, int width, int height) {
    float is;
    std::memcpy(&is, setup + f.aspect, sizeof is);
    if (is == 0) return true;
    const float size = static_cast<float>(width) / static_cast<float>(height);
    return is > size / 2 && is < size * 2;
}

inline void PutPart(std::uint8_t* setup, const EyeFields& f, const Part& part, float aspect) {
    Put(setup, f.top, part.top);
    Put(setup, f.bottom, part.bottom);
    Put(setup, f.left, part.left);
    Put(setup, f.right, part.right);
    Put(setup, f.aspect, aspect);
    setup[f.flag] = static_cast<std::uint8_t>(setup[f.flag] | f.flagMask);
}

inline void PutWhole(std::uint8_t* setup, const EyeFields& f) { setup[f.flag] = static_cast<std::uint8_t>(setup[f.flag] & ~f.flagMask); }

// How many bytes of a CViewSetup PutPart writes in.
inline std::uint32_t SpanOf(const EyeFields& f) { return std::max({f.right + 4, f.flag + 1, f.aspect + 4}); }

struct Stood {
    Vec3 at;
    Rot angles;
};

// Whether `view` is the reflection in level water of the one from `eye`: as far below the water as the eye is above it, and
// looking up as far as the eye looks down. A portal in the floor under one in the ceiling shows the world from straight
// above as well, the right way up, and with a level eye the angles are the same.
inline bool Reflects(const Stood& view, const Stood& eye) {
    const auto same = [](double a, double b) { return std::fabs(std::remainder(a - b, 360)) < 0.01; };
    return std::fabs(view.at.x - eye.at.x) < 0.01 && std::fabs(view.at.y - eye.at.y) < 0.01 && view.at.z < eye.at.z - 0.01 &&
           same(view.angles.pitch, -eye.angles.pitch) && same(view.angles.yaw, eye.angles.yaw) && same(view.angles.roll, -eye.angles.roll);
}

// The part of a view that RenderView makes, `fov` degrees wide, out of one drawn for a lens at `eye`: a reflection is drawn
// upside down, and a picture within the picture, as a monitor's, is seen through no lens.
inline std::optional<Part> PartOfPushed(const Stood& view, double fov, const Stood& eye, double eyeFov, const Part& lens) {
    if (std::fabs(fov - eyeFov) > 0.01) return std::nullopt;
    return Reflects(view, eye) ? UpsideDown(lens) : lens;
}

// How far right of the left eye the right one is for the weapon's pass, so that what is drawn there stands as far off as
// the world shows it.
inline double WeaponSeparation(double separation, double worldFovDeg, double weaponFovDeg) {
    constexpr double kHalf = 3.14159265358979323846 / 360;
    return separation * std::tan(weaponFovDeg * kHalf) / std::tan(worldFovDeg * kHalf);
}

// The middle of an eye's picture `width` x `height`, which shows `shape` times as wide as high, as much of it as has the
// window's own shape. Its pixels are not square.
struct Cut {
    long left = 0, top = 0, right = 0, bottom = 0;
};
inline Cut CutForWindow(long width, long height, double shape) {
    const double window = static_cast<double>(width) / height;
    const long w = shape > window ? std::lround(width * window / shape) : width, h = shape > window ? height : std::lround(height * shape / window);
    const long x = (width - w) / 2, y = (height - h) / 2;
    return {x, y, x + w, y + h};
}

}  // namespace uht::source
