// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

// Where a CCamera keeps the field of view it is drawn at, so GameFov can go into
// the camera the frame is drawn through. CCamera::SetFrustum stores the vertical
// FOV in radians, the projection ratio (width / pixel aspect / height), and
// three frustum edges worked out from them: the left-top corner of the near
// plane (x, near, z), of the projection plane in pixels (-width / pixelAspect /
// 2, (height / 2) / tan(fov / 2), height / 2) and of the far plane (x, far, z),
// each (right, forward, up) in the camera's own axes
// (found in kingdom-come-deliverance-headtracking). The renderer
// builds its projection from the FOV, and UpdateFrustum the culling planes from
// the edges, so a FOV of our own goes into both, or the edges of a wider picture
// are culled away.
//
// Discovery reads where the FOV and the ratio are off SetFrustum
// (cry_discovery.h fovField, ratioField); the edges are not at one place in
// every game (from +0x50 in Kingdom Come, from +0x48 in Prey, as
// prey-headtracking found). So they are found on the live camera by what they are:
// three forward-positive Vec3s past the ratio whose up over forward is
// tan(fov / 2) and whose left over forward is the ratio times that, the one
// whose up is a whole number of half pixels being the projection plane's.
namespace uht::cry::lens {

// How far into the camera the edges are looked for: past Kingdom Come's, short
// of most of what UpdateFrustum caches.
inline constexpr std::size_t kWindow = 0x100 / 4;
// A camera turned less than this from the world's own orientation leaves the
// frustum corners UpdateFrustum caches in world axes (its matrix turning the
// edges) looking like the edges themselves.
inline constexpr double kMinTurnDeg = 10.0;

// Float indexes into the camera: the FOV, the ratio, each edge (its x) in the
// camera's order, and which of the three is the projection plane's.
struct Layout {
    std::size_t fov = 0, ratio = 0;
    std::size_t edges[3]{};
    int pixels = -1;
    bool operator==(const Layout&) const = default;
};

// The game's own FOV and edges, to put back what was written.
struct Saved {
    float fov = 0;
    float edges[9]{};
};

namespace detail {

inline bool LensReads(const float* camera, std::size_t fov, std::size_t ratio) {
    const float f = camera[fov], r = camera[ratio];
    return std::isfinite(f) && std::isfinite(r) && f > 0.05f && f < 3.0f && r > 0.1f && r < 10.0f;
}

// Relative, so it holds from the near plane's centimetres to the far plane's kilometres.
inline bool Close(double a, double b) { return std::fabs(a - b) <= 1e-3 * std::fabs(b); }

inline bool IsEdge(const float* e, double tanHalf, double ratio) {
    const double x = e[0], y = e[1], z = e[2];
    if (!std::isfinite(x) || !std::isfinite(z) || !std::isfinite(y) || !(y > 0)) return false;
    return Close(z / y, tanHalf) && Close(-x / y, ratio * tanHalf);
}

// Half the picture's width and height in pixels: whole numbers of halves, the
// height at least a small window's. Both, as a near or far edge can come out
// whole on one axis at a FOV whose tangent is exact.
inline bool IsPixels(const float* e) {
    const double x = -2.0 * e[0], z = 2.0 * e[2];
    return z >= 64.0 && z == std::floor(z) && x >= 64.0 && x == std::floor(x);
}

inline std::string Hex(std::size_t index) {
    static const char* digits = "0123456789ABCDEF";
    std::string out;
    for (std::size_t v = index * 4; v || out.empty(); v >>= 4) out.insert(out.begin(), digits[v & 0xF]);
    return "+0x" + out;
}

}  // namespace detail

// The edges in the first `floats` floats of `camera`, past the ratio at float
// `ratio`, with the FOV at float `fov`; or nothing with `why` saying what was in
// the way. A camera that does not show them now may next frame.
inline std::optional<Layout> Find(const float* camera, std::size_t floats, std::size_t fov, std::size_t ratio,
                                  std::string& why) {
    if (floats < ratio + 1 + 9 || floats <= fov) {
        why = "the camera is too small to hold a lens";
        return std::nullopt;
    }
    if (!detail::LensReads(camera, fov, ratio)) {
        why = "the camera's FOV (" + std::to_string(camera[fov]) + " rad) or ratio (" + std::to_string(camera[ratio]) +
              ") is not a frustum's";
        return std::nullopt;
    }
    const double cosTurn = std::cos(kMinTurnDeg * 3.14159265358979323846 / 180.0);
    if (camera[0] + camera[5] + camera[10] > 1.0 + 2.0 * cosTurn) {
        why = "the camera faces within 10 degrees of the world's own orientation, where the frustum corners it caches "
              "look like its edges";
        return std::nullopt;
    }
    const double tanHalf = std::tan(static_cast<double>(camera[fov]) * 0.5), r = camera[ratio];
    std::vector<std::size_t> found;
    for (std::size_t i = ratio + 1; i + 3 <= floats; ++i)
        if (detail::IsEdge(camera + i, tanHalf, r)) {
            found.push_back(i);
            i += 2;
        }
    std::string at;
    for (const std::size_t i : found) at += " " + detail::Hex(i);
    if (found.size() != 3) {
        why = std::to_string(found.size()) + " frustum edges where SetFrustum stores three (at" + (at.empty() ? " none" : at) +
              ")";
        return std::nullopt;
    }
    Layout out;
    out.fov = fov;
    out.ratio = ratio;
    for (int k = 0; k < 3; ++k) {
        out.edges[k] = found[k];
        if (!detail::IsPixels(camera + found[k])) continue;
        if (out.pixels >= 0) {
            why = "more than one of the frustum edges (at" + at + ") is in pixels";
            return std::nullopt;
        }
        out.pixels = k;
    }
    if (out.pixels < 0) {
        why = "none of the frustum edges (at" + at + ") is the projection plane's, in pixels";
        return std::nullopt;
    }
    return out;
}

// Whether `camera` still has its lens where `layout` found it.
inline bool Matches(const float* camera, const Layout& layout) {
    if (!detail::LensReads(camera, layout.fov, layout.ratio)) return false;
    const double tanHalf = std::tan(static_cast<double>(camera[layout.fov]) * 0.5), ratio = camera[layout.ratio];
    for (int k = 0; k < 3; ++k)
        if (!detail::IsEdge(camera + layout.edges[k], tanHalf, ratio)) return false;
    return detail::IsPixels(camera + layout.edges[layout.pixels]);
}

inline Saved Save(const float* camera, const Layout& layout) {
    Saved s;
    s.fov = camera[layout.fov];
    for (int k = 0; k < 3; ++k)
        for (int c = 0; c < 3; ++c) s.edges[3 * k + c] = camera[layout.edges[k] + c];
    return s;
}

inline void Put(float* camera, const Layout& layout, const Saved& s) {
    camera[layout.fov] = s.fov;
    for (int k = 0; k < 3; ++k)
        for (int c = 0; c < 3; ++c) camera[layout.edges[k] + c] = s.edges[3 * k + c];
}

// The camera's lens redrawn at `fovRadians` vertical, as SetFrustum would lay it
// out for that FOV: the near and far planes keep their distance and spread by
// the tangent's ratio, and the projection plane keeps its pixels and comes
// nearer. UpdateFrustum has to run after it, as after the matrix.
inline void Draw(float* camera, const Layout& layout, float fovRadians) {
    const double scale = std::tan(static_cast<double>(fovRadians) * 0.5) / std::tan(static_cast<double>(camera[layout.fov]) * 0.5);
    for (int k = 0; k < 3; ++k) {
        float* e = camera + layout.edges[k];
        if (k == layout.pixels) {
            e[1] = static_cast<float>(e[1] / scale);
        } else {
            e[0] = static_cast<float>(e[0] * scale);
            e[2] = static_cast<float>(e[2] * scale);
        }
    }
    camera[layout.fov] = fovRadians;
}

}  // namespace uht::cry::lens
