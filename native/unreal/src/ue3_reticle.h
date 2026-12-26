// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

#include <cameraunlock/memory/memory_view.h>
#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/rendering/hud_frame.h>

#include "view_types.h"

// The arithmetic that puts a UE3 game's own crosshair where the clean aim
// lands in the tracked view: the frame's projection found in the FSceneView,
// the aim point projected from the render eye, and the move of a Scaleform
// display object that lands it there. A crosshair kept as a point on the
// screen is put where the shot through that point lands instead. Engine calls are in ue3_view_hook.cpp.
namespace uht::ue3reticle {

// UE3's FRotationMatrix rows, the world axes of a view: forward, right, up.
struct Basis {
    Vec3 forward, right, up;
};

inline Basis RotatorBasis(const Rot& r) {
    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    const double sp = std::sin(r.pitch * kDegToRad), cp = std::cos(r.pitch * kDegToRad);
    const double sy = std::sin(r.yaw * kDegToRad), cy = std::cos(r.yaw * kDegToRad);
    const double sr = std::sin(r.roll * kDegToRad), cr = std::cos(r.roll * kDegToRad);
    return {{cp * cy, cp * sy, sp},
            {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp},
            {-(cr * sp * cy + sr * sy), sr * cy - cr * sp * sy, cr * cp}};
}

// Reads the start of an object of unknown size into `out`, no more than a page, and answers how much was there. The rest is
// zeros. An object smaller than `out` that lies last in its memory has nothing after it to read.
inline std::size_t ReadStart(const cameraunlock::memory::Memory& mem, std::uintptr_t at, std::span<std::uint8_t> out) {
    constexpr std::size_t kPage = 0x1000;
    if (mem.Read(at, out.data(), out.size())) return out.size();
    std::memset(out.data(), 0, out.size());
    const std::size_t rest = kPage - at % kPage;
    return rest < out.size() && mem.Read(at, out.data(), rest) ? rest : 0;
}

inline double Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// A UE3 perspective projection in row-vector form, as the FSceneView keeps it:
//   [ 1/tanH  0      0  0 ]
//   [ 0       1/tanV 0  0 ]
//   [ j       k      c  1 ]
//   [ 0       0      d  0 ]
// j and k are left free for a temporal jitter. Tangents from a scope's field,
// half a degree high, to a display three 16:9 panels wide at the widest
// setting. The floor is far under any hip view, because a view that keeps its
// width loses height on a wider screen: Colonial Marines' pulse rifle sights
// are 50 degrees wide and only 15 high at 32:9.
// After bioshock-infinite-headtracking src/scene_view.cpp:57-89.
inline bool LooksLikeProjection(const float* m) {
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(m[i])) return false;
    if (m[1] != 0 || m[2] != 0 || m[3] != 0 || m[4] != 0 || m[6] != 0 || m[7] != 0) return false;
    if (m[11] != 1.0f || m[12] != 0 || m[13] != 0 || m[15] != 0) return false;
    if (!(m[0] > 0) || !(m[5] > 0)) return false;
    const float tanH = 1.0f / m[0], tanV = 1.0f / m[5];
    constexpr float kMinTan = 0.004f, kMaxTan = 12.0f;
    return tanH >= kMinTan && tanH <= kMaxTan && tanV >= kMinTan && tanV <= kMaxTan;
}

// A point on screen in normalised device coordinates, -1 to 1 across, y up.
struct Ndc {
    double x = 0, y = 0;
};

// A point of a `width` by `height` screen, x right and y down from its top
// left, and back.
inline Ndc NdcOf(double px, double py, double width, double height) { return {2 * px / width - 1, 1 - 2 * py / height}; }
inline void PixelsOf(const Ndc& n, double width, double height, double& px, double& py) {
    px = (n.x + 1) * width / 2;
    py = (1 - n.y) * height / 2;
}

// Where on a Scaleform stage, x right and y down, a clip resting at `base`
// goes for the pixel (px, py) of a `width` by `height` window, at `scale`
// stage units a pixel: moved by the pixel's offset from the window's middle.
inline void StageOf(const double (&base)[2], double px, double py, double width, double height,
                    const double (&scale)[2], double (&out)[2]) {
    out[0] = base[0] + (px - width / 2) * scale[0];
    out[1] = base[1] + (py - height / 2) * scale[1];
}

// The direction, unit length, of the shot a view facing `clean` takes through
// `at` on its screen: forward + x tanH right + y tanV up. Blue Estate turns
// its cursor into a shot this way (ComputeDirFromScreenPos, forward + x
// tan(fov/2) right - y tan(fov/2) 0.5625 up with y down; blue-estate-headtracking
// its notes, "Field of view").
inline Vec3 Direction(const Rot& clean, const Ndc& at, double tanH, double tanV) {
    const Basis b = RotatorBasis(clean);
    const Vec3 d{b.forward.x + at.x * tanH * b.right.x + at.y * tanV * b.up.x,
                 b.forward.y + at.x * tanH * b.right.y + at.y * tanV * b.up.y,
                 b.forward.z + at.x * tanH * b.right.z + at.y * tanV * b.up.z};
    const double n = std::sqrt(Dot(d, d));
    return {d.x / n, d.y / n, d.z / n};
}

// What a view drawn from `renderEye` has to show the aim at: the point
// `distance` down `dir` from the clean eye, or with nothing in reach the
// direction itself, a point at infinity.
inline Vec3 AimFromEye(const Vec3& cleanEye, const Vec3& dir, std::optional<double> distance, const Vec3& renderEye) {
    if (!distance) return dir;
    return {cleanEye.x + dir.x * *distance - renderEye.x, cleanEye.y + dir.y * *distance - renderEye.y,
            cleanEye.z + dir.z * *distance - renderEye.z};
}

// Where `v`, an offset from the render eye or a direction, lands in a view
// facing `render`. Empty when it is behind the view or nearly beside it,
// where the projection runs away.
inline std::optional<Ndc> ProjectPoint(const Vec3& v, const Rot& render, double tanH, double tanV) {
    namespace rendering = ::cameraunlock::rendering;
    const auto vec = [](const Vec3& u) { return ::cameraunlock::unreal::FVector{u.x, u.y, u.z}; };
    const Basis b = RotatorBasis(render);
    // Within about 84 degrees of the view.
    const std::optional<rendering::NdcPoint> n =
        rendering::ProjectOffsetToNdc(vec(v), {vec(b.forward), vec(b.right), vec(b.up)}, tanH, tanV, {0, 0.1});
    if (!n) return std::nullopt;
    return Ndc{n->x, n->y};
}

// Where the clean aim, straight down the clean view, lands in a view drawn
// from `renderEye` along `render`, so a lean moves the mark across the frame
// to stay on what the shot would hit.
inline std::optional<Ndc> ProjectAim(const Vec3& cleanEye, const Rot& clean, const Vec3& renderEye, const Rot& render,
                                     std::optional<double> distance, double tanH, double tanV) {
    return ProjectPoint(AimFromEye(cleanEye, RotatorBasis(clean).forward, distance, renderEye), render, tanH, tanV);
}

// Where a mark the game projected onto the clean view at `at` lands in the
// view drawn from `drawnEye` along `drawn`: the point down the clean view's
// ray through `at` as deep along the clean view as `anchor` (the actor it
// marks), or with no anchor in front of the clean eye the ray's direction, a
// point at infinity. Empty where ProjectPoint is. The depth is the anchor's,
// not the marked point's, so a lean is off by the lean times the difference
// of their inverse depths; a turn alone is exact.
inline std::optional<Ndc> Reproject(const Vec3& cleanEye, const Rot& clean, const Vec3& drawnEye, const Rot& drawn,
                                    const Ndc& at, const std::optional<Vec3>& anchor, double tanH, double tanV) {
    const Vec3 dir = Direction(clean, at, tanH, tanV);
    std::optional<double> distance;
    if (anchor) {
        const Vec3 forward = RotatorBasis(clean).forward;
        const double depth = Dot({anchor->x - cleanEye.x, anchor->y - cleanEye.y, anchor->z - cleanEye.z}, forward);
        const double along = Dot(dir, forward);
        if (depth > 0 && along > 0) distance = depth / along;
    }
    return ProjectPoint(AimFromEye(cleanEye, dir, distance, drawnEye), drawn, tanH, tanV);
}

// The rectangle an FSceneView is drawn into, X, Y, SizeX and SizeY in back
// buffer pixels, not always whole ones. CalcSceneView centres a constrained
// aspect between bars and builds the projection from SizeX and SizeY
// (FPerspectiveMatrix), so the rectangle has the projection's shape, tanH
// over tanV.
inline bool LooksLikeViewRect(const float* r, double tanH, double tanV) {
    for (int i = 0; i < 4; ++i)
        if (!std::isfinite(r[i])) return false;
    constexpr float kMin = 64, kMax = 16384;
    if (!(r[0] >= 0 && r[1] >= 0 && r[0] <= kMax && r[1] <= kMax)) return false;
    if (!(r[2] >= kMin && r[3] >= kMin && r[2] <= kMax && r[3] <= kMax)) return false;
    if (!(tanH > 0 && tanV > 0)) return false;
    const double shape = tanH / tanV;
    return std::fabs(double(r[2]) / r[3] - shape) <= shape * 1e-3;
}

// Where in the first `size` bytes of an FSceneView its view rectangle sits,
// searched four bytes at a time; none when no four floats there look like one.
inline std::optional<std::size_t> FindViewRect(const std::uint8_t* bytes, std::size_t size, double tanH, double tanV) {
    for (std::size_t offset = 0; offset + 4 * sizeof(float) <= size; offset += 4) {
        float r[4];
        std::memcpy(r, bytes + offset, sizeof r);
        if (LooksLikeViewRect(r, tanH, tanV)) return offset;
    }
    return std::nullopt;
}

// The back buffer and the picture in it from the view rectangle of the one
// local player's view, which fills the back buffer but for the bars that
// centre it.
inline ::cameraunlock::rendering::DrawnPicture PictureOf(const float* r) {
    return {2.0 * r[0] + r[2], 2.0 * r[1] + r[3], {r[0], r[1], r[2], r[3]}};
}

// A HUD canvas `width` by `height` laid over the drawn picture alone: UE3's
// HUD canvas is the view's rectangle (UGameViewportClient::Draw sizes it to
// the view and offsets it to the view's corner), so its units are the
// picture's whatever bars are round it.
inline ::cameraunlock::rendering::DrawnPicture CanvasPicture(double width, double height) {
    return ::cameraunlock::rendering::FullPicture(width, height);
}
inline ::cameraunlock::rendering::HudSpace CanvasSpace(double width, double height) {
    return {width, height, 0, 0, false, ::cameraunlock::rendering::HudScaleMode::Stretch};
}

// Fractions of the whole back buffer from its centre, x right and y down.
inline ::cameraunlock::rendering::HudSpace ScreenFractions() {
    return {1, 1, -0.5, -0.5, false, ::cameraunlock::rendering::HudScaleMode::Stretch};
}

inline Ndc NdcOfHud(double x, double y, const ::cameraunlock::rendering::DrawnPicture& picture,
                    const ::cameraunlock::rendering::HudSpace& hud) {
    const ::cameraunlock::rendering::NdcPoint n = ::cameraunlock::rendering::HudToNdc({x, y}, picture, hud);
    return {n.x, n.y};
}
inline void HudOfNdc(const Ndc& n, const ::cameraunlock::rendering::DrawnPicture& picture,
                     const ::cameraunlock::rendering::HudSpace& hud, double& x, double& y) {
    const ::cameraunlock::rendering::HudPoint p = ::cameraunlock::rendering::NdcToHud({n.x, n.y}, picture, hud);
    x = p.x;
    y = p.y;
}

// A point of the drawn picture, -1 to 1 across it, as -1 to 1 across the
// whole back buffer.
inline Ndc BackBufferNdc(const Ndc& n, const ::cameraunlock::rendering::DrawnPicture& picture) {
    namespace rendering = ::cameraunlock::rendering;
    const rendering::NdcPoint b = rendering::BackBufferToNdc(
        rendering::NdcToBackBuffer({n.x, n.y}, picture),
        rendering::FullPicture(picture.backBufferWidth, picture.backBufferHeight));
    return {b.x, b.y};
}

// The shot through the point (x, y) of a HUD laid over the picture as `hud`
// says: its direction from the clean eye.
inline Vec3 ShotThrough(double x, double y, const Rot& clean, const ::cameraunlock::rendering::DrawnPicture& picture,
                        const ::cameraunlock::rendering::HudSpace& hud, double tanH, double tanV) {
    return Direction(clean, NdcOfHud(x, y, picture, hud), tanH, tanV);
}

// Where on that HUD the shot down `dir` from the clean eye shows in the view
// drawn from `drawnEye` along `drawn`: on the point `distance` down it, or
// with no distance its direction. Empty where ProjectPoint is.
inline std::optional<Ndc> ShotOnPicture(const Vec3& cleanEye, const Vec3& dir, std::optional<double> distance,
                                        const Vec3& drawnEye, const Rot& drawn, double tanH, double tanV) {
    return ProjectPoint(AimFromEye(cleanEye, dir, distance, drawnEye), drawn, tanH, tanV);
}

// The point `distance` down that shot as the drawn view has it: its place on
// the picture, 0 to 1 from the top left, and how far ahead it is. Empty where
// ProjectPoint is.
struct Seen {
    double x = 0, y = 0, ahead = 0;
};
inline std::optional<Seen> SeenOnPicture(const Vec3& cleanEye, const Vec3& dir, double distance, const Vec3& drawnEye,
                                         const Rot& drawn, double tanH, double tanV) {
    const Vec3 at = AimFromEye(cleanEye, dir, distance, drawnEye);
    const std::optional<Ndc> ndc = ProjectPoint(at, drawn, tanH, tanV);
    if (!ndc) return std::nullopt;
    return Seen{(ndc->x + 1) / 2, (1 - ndc->y) / 2, Dot(at, RotatorBasis(drawn).forward)};
}

// A Scaleform stage laid over the screen: the stage point at the screen's
// centre, and the stage units from there to its right and bottom edges.
struct StageFrame {
    double centre[2] = {0, 0}, half[2] = {0, 0};
};
inline Ndc NdcOfStage(const StageFrame& f, double x, double y) {
    return {(x - f.centre[0]) / f.half[0], -(y - f.centre[1]) / f.half[1]};
}
inline void StageOfNdc(const StageFrame& f, const Ndc& n, double& x, double& y) {
    x = f.centre[0] + n.x * f.half[0];
    y = f.centre[1] - n.y * f.half[1];
}

// A `width` by `height` stage shown whole and centred on a view of tangents
// tanH by tanV: its height fills the view when the view is wider than it, its
// width when narrower, and the view shows past its other two edges. Mass
// Effect 1 puts a point it projected onto its 1280 by 720 HUD movie so (the
// reticule handler's selection and line of sight markers, MassEffect1.exe RVA
// 0xb13e33 to 0xb13eb4 and 0xb131f5 to 0xb13279).
inline StageFrame FittedStage(double width, double height, double tanH, double tanV) {
    const double view = tanH / tanV;
    StageFrame f{{width / 2, height / 2}, {width / 2, height / 2}};
    if (view > width / height) f.half[0] = height / 2 * view;
    else f.half[1] = width / 2 / view;
    return f;
}

// The same stage as hud_frame sees it: a width by height movie shown whole on a
// picture of the view's shape.
struct StageOnView {
    ::cameraunlock::rendering::DrawnPicture picture;
    ::cameraunlock::rendering::HudSpace movie;
};
inline StageOnView FittedStageSpace(double width, double height, double tanH, double tanV) {
    return {::cameraunlock::rendering::FullPicture(tanH, tanV),
            {width, height, 0, 0, false, ::cameraunlock::rendering::HudScaleMode::ShowAll}};
}

// [reticle] lens: where a point (u, v) of a HUD's stage, in fractions of its
// half size from its centre, shows on screen, as profile::Reticle::lens says.
using Lens = std::array<std::array<double, 3>, 2>;
inline Ndc LensForward(const Lens& l, double u, double v) {
    const double u2 = u * u, v2 = v * v;
    return {u * (l[0][0] + l[0][1] * u2 + l[0][2] * v2), v * (l[1][0] + l[1][1] * u2 + l[1][2] * v2)};
}
// The stage point that shows at (x, y), found by Newton steps from the
// scaled guess; empty when they do not settle (a bend no lens has).
inline std::optional<Ndc> LensInverse(const Lens& l, double x, double y) {
    Ndc p{x / l[0][0], y / l[1][0]};
    for (int i = 0; i < 50; ++i) {
        const Ndc f = LensForward(l, p.x, p.y);
        const double ex = f.x - x, ey = f.y - y;
        if (std::abs(ex) < 1e-12 && std::abs(ey) < 1e-12) break;
        const double u2 = p.x * p.x, v2 = p.y * p.y, uv = p.x * p.y;
        const double a = l[0][0] + 3 * l[0][1] * u2 + l[0][2] * v2, b = 2 * l[0][2] * uv;
        const double c = 2 * l[1][1] * uv, d = l[1][0] + l[1][1] * u2 + 3 * l[1][2] * v2;
        const double det = a * d - b * c;
        if (!(std::abs(det) > 1e-12)) return std::nullopt;
        p = {p.x - (d * ex - b * ey) / det, p.y - (a * ey - c * ex) / det};
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return std::nullopt;
    }
    const Ndc back = LensForward(l, p.x, p.y);
    if (!(std::abs(back.x - x) < 1e-6 && std::abs(back.y - y) < 1e-6)) return std::nullopt;
    return p;
}

// The move, in stage units x right and y down, that takes a clip at the
// middle of a Scaleform movie to the point `aim` of the drawn picture. The
// movie covers the back buffer, and its visible part is `width` by `height`
// stage units. Through `lens`, where the movie reaches the screen through
// one: the lens takes stage fractions of the visible half size from its
// middle to the back buffer's -1 to 1, y down. Empty where the lens has no
// stage point for it.
// With `fittedView`, the drawn view's width over its height, the movie covers
// only a box of the stage's own shape centred on the back buffer. The shape is
// taken from the view and not from the pixels, as the game's box is worked out
// from the display's aspect setting, which the view is drawn at too.
inline std::optional<Ndc> StageShift(const Ndc& aim, const ::cameraunlock::rendering::DrawnPicture& picture,
                                     double width, double height, const std::optional<Lens>& lens,
                                     const std::optional<double>& fittedView = std::nullopt) {
    namespace rendering = ::cameraunlock::rendering;
    if (fittedView) {
        const auto& p = picture.picture;
        const double screenShape = *fittedView * (picture.backBufferWidth / p.width) / (picture.backBufferHeight / p.height);
        const Ndc screen = BackBufferNdc(aim, picture);
        const rendering::HudSpace stage{width, height, -width / 2, -height / 2, false, rendering::HudScaleMode::ShowAll};
        const rendering::HudPoint at =
            rendering::NdcToHud({screen.x, screen.y}, rendering::FullPicture(screenShape, 1), stage);
        return Ndc{at.x, at.y};
    }
    if (!lens) {
        const rendering::HudSpace stage{width, height, -width / 2, -height / 2, false, rendering::HudScaleMode::Stretch};
        const rendering::HudPoint p = rendering::NdcToHud({aim.x, aim.y}, picture, stage);
        return Ndc{p.x, p.y};
    }
    const Ndc screen = BackBufferNdc(aim, picture);
    const std::optional<Ndc> fraction = LensInverse(*lens, screen.x, -screen.y);
    if (!fraction) return std::nullopt;
    return Ndc{fraction->x * width / 2, fraction->y * height / 2};
}

// The part of `whole`, a stage frame laid over the whole back buffer, that
// the drawn picture covers.
inline StageFrame PictureOnStage(const StageFrame& whole, const ::cameraunlock::rendering::DrawnPicture& picture) {
    const auto& p = picture.picture;
    const double bw = picture.backBufferWidth, bh = picture.backBufferHeight;
    return {{whole.centre[0] + (p.x + p.width / 2 - bw / 2) / (bw / 2) * whole.half[0],
             whole.centre[1] + (p.y + p.height / 2 - bh / 2) / (bh / 2) * whole.half[1]},
            {whole.half[0] * p.width / bw, whole.half[1] * p.height / bh}};
}

// A world ray, from `origin` along `direction`.
struct Ray {
    Vec3 origin, direction;
};

// `ray`, which a view drawn from `drawnEye` facing `drawn` gave for a point
// of its screen, carried rigidly onto the clean view: the ray the clean view
// gives for the same point of its screen. Canvas.DeProject runs through the
// view the frame is drawn from; a script that aims along what it returns
// (Dungeon Defenders' HUD) aims where the clean view does once it is carried.
inline Ray CleanRay(const Vec3& drawnEye, const Rot& drawn, const Vec3& cleanEye, const Rot& clean, const Ray& ray) {
    const Basis from = RotatorBasis(drawn), to = RotatorBasis(clean);
    const auto carry = [&](const Vec3& v) {
        const double f = Dot(v, from.forward), r = Dot(v, from.right), u = Dot(v, from.up);
        return Vec3{f * to.forward.x + r * to.right.x + u * to.up.x, f * to.forward.y + r * to.right.y + u * to.up.y,
                    f * to.forward.z + r * to.right.z + u * to.up.z};
    };
    const Vec3 off = carry({ray.origin.x - drawnEye.x, ray.origin.y - drawnEye.y, ray.origin.z - drawnEye.z});
    return {{cleanEye.x + off.x, cleanEye.y + off.y, cleanEye.z + off.z}, carry(ray.direction)};
}

// The move, in the pixels SetPosition takes, that puts a Scaleform display
// object `ndc` away from where it is drawn now. `world` is its world matrix,
// `parent` its parent's, and `view` and `projection` the 3D matrices it is
// drawn through, all column-major in twips (20 to a pixel). The object keeps
// its depth, so a perspective HUD (BioShock Infinite's crosshair sits 1000
// twips deep, where a flat move lands about 4.6% short) is solved through the
// matrices rather than scaled by a constant.
// After bioshock-infinite-headtracking src/hud_projection.h:20-48.
inline std::optional<Ndc> HudMove(const float* world, const float* parent, const float* view, const float* projection,
                                  double ndcX, double ndcY) {
    const auto transform = [](const float* m, const double v[4], double out[4]) {
        for (int row = 0; row < 4; ++row) {
            out[row] = 0;
            for (int col = 0; col < 4; ++col) out[row] += m[col * 4 + row] * v[col];
        }
    };
    const auto project = [&](const double v[4], double out[4]) {
        double viewed[4];
        transform(view, v, viewed);
        transform(projection, viewed, out);
    };
    const double at[4] = {world[12], world[13], world[14], world[15]};
    const double across[4] = {parent[0] * 20.0, parent[1] * 20.0, parent[2] * 20.0, parent[3] * 20.0};
    const double down[4] = {parent[4] * 20.0, parent[5] * 20.0, parent[6] * 20.0, parent[7] * 20.0};
    double origin[4], h[4], v[4];
    project(at, origin);
    project(across, h);
    project(down, v);
    if (!(origin[3] > 0)) return std::nullopt;
    const double targetX = origin[0] / origin[3] + ndcX, targetY = origin[1] / origin[3] + ndcY;
    const double a = h[0] - targetX * h[3], b = v[0] - targetX * v[3];
    const double c = h[1] - targetY * h[3], d = v[1] - targetY * v[3];
    const double det = a * d - b * c;
    if (det == 0) return std::nullopt;
    const Ndc move{origin[3] * (ndcX * d - ndcY * b) / det, origin[3] * (ndcY * a - ndcX * c) / det};
    if (!std::isfinite(move.x) || !std::isfinite(move.y)) return std::nullopt;
    return move;
}

}  // namespace uht::ue3reticle
