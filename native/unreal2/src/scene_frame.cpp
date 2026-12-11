// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "scene_frame.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include <cameraunlock/camera/viewmodel_fov.h>
#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/rendering/hud_frame.h>
#include <cameraunlock/rendering/weapon_pass_axes.h>

namespace uht::ue2::scene {
namespace {

namespace rendering = ::cameraunlock::rendering;

constexpr double kDegreesPerRadian = 57.29577951308232;
// Two scales this close are one projection stored twice.
constexpr double kSameScale = 1e-5;
// Width over height this close is one shape.
constexpr double kSameAspect = 1e-3;
// How far apart, of their scale, two projections are too close to tell the world's from the weapon's.
constexpr double kNearScale = 1e-3;
// A SWF stage pixel is 20 twips, the unit a movie reports its display in (SWF file format).
constexpr double kTwipsPerPixel = 20;
// The FOVs handed to the node this close draw the weapon as the world.
constexpr float kSameFov = 0.01f;
// A stored matrix this close to an inverse worked out here, element by element
// (relative, plus as much absolute), is that inverse: the game inverts in floats.
constexpr double kSameInverse = 1e-4;

double Dot3(const double* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

struct Perspective {
    std::size_t at;
    Mat4 m;
};

std::vector<Perspective> Perspectives(const std::uint8_t* node, std::size_t size) {
    std::vector<Perspective> out;
    for (std::size_t at = 0; at + 64 <= size; at += 4) {
        const Mat4 m = ReadMat(node + at);
        if (PerspectiveShaped(m)) out.push_back({at, m});
    }
    return out;
}

bool SameAspect(double a, double b) { return std::abs(a - b) <= kSameAspect * b; }

bool Boxed(const MovieDisplay& m) { return m.viewportX != 0 || m.viewportY != 0; }

// The back buffer a boxed movie is centred in.
double ScreenWidth(const MovieDisplay& m) { return m.viewportWidth + 2 * m.viewportX; }
double ScreenHeight(const MovieDisplay& m) { return m.viewportHeight + 2 * m.viewportY; }

// The box's offset is in whole pixels, so an odd number left over puts the back buffer's size one out.
bool ScreenAspect(double picture, const MovieDisplay& m) {
    const double rounding = (m.viewportX != 0 ? 1 / ScreenWidth(m) : 0) + (m.viewportY != 0 ? 1 / ScreenHeight(m) : 0);
    const double screen = ScreenWidth(m) / ScreenHeight(m);
    return std::abs(picture - screen) <= (kSameAspect + rounding) * screen;
}

bool SameScale(const Mat4& a, const Mat4& b) { return std::abs(a.m[0][0] - b.m[0][0]) <= kSameScale * a.m[0][0]; }

}  // namespace

Mat4 Mul(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}

std::optional<Mat4> Inverse(const Mat4& a) {
    double w[4][8];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 8; ++j) w[i][j] = j < 4 ? a.m[i][j] : (j - 4 == i ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c) {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::abs(w[r][c]) > std::abs(w[pivot][c])) pivot = r;
        if (!(std::abs(w[pivot][c]) > 1e-12)) return std::nullopt;
        if (pivot != c)
            for (int j = 0; j < 8; ++j) std::swap(w[c][j], w[pivot][j]);
        const double p = w[c][c];
        for (int j = 0; j < 8; ++j) w[c][j] /= p;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = w[r][c];
            for (int j = 0; j < 8; ++j) w[r][j] -= f * w[c][j];
        }
    }
    Mat4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r.m[i][j] = w[i][j + 4];
    return r;
}

Mat4 ReadMat(const std::uint8_t* at) {
    float f[16];
    std::memcpy(f, at, sizeof(f));
    Mat4 r;
    for (int i = 0; i < 16; ++i) r.m[i / 4][i % 4] = f[i];
    return r;
}

void WriteMat(const Mat4& m, std::uint8_t* at) {
    float f[16];
    for (int i = 0; i < 16; ++i) f[i] = static_cast<float>(m.m[i / 4][i % 4]);
    std::memcpy(at, f, sizeof(f));
}

bool PerspectiveShaped(const Mat4& m) {
    for (int i = 0; i < 16; ++i) {
        const double v = m.m[i / 4][i % 4];
        if (!std::isfinite(v)) return false;
    }
    const int zeros[][2] = {{0, 1}, {0, 2}, {0, 3}, {1, 0}, {1, 2}, {1, 3}, {2, 0}, {2, 1}, {3, 0}, {3, 1}, {3, 3}};
    for (const auto& z : zeros)
        if (m.m[z[0]][z[1]] != 0) return false;
    return m.m[2][3] == 1 && m.m[0][0] > 0 && m.m[1][1] > 0 && m.m[2][2] != 0 && m.m[3][2] != 0;
}

bool IsViewFrom(const Mat4& view, const FVector& eye, const FRotator& drawn) {
    float axes[3][4];
    Axes(drawn, axes);
    bool used[3] = {};
    for (int c = 0; c < 3; ++c) {
        const double column[3] = {view.m[0][c], view.m[1][c], view.m[2][c]};
        int match = -1;
        for (int a = 0; a < 3; ++a)
            if (!used[a] && std::abs(std::abs(Dot3(column, axes[a])) - 1) < 1e-4 &&
                std::abs(column[0] * column[0] + column[1] * column[1] + column[2] * column[2] - 1) < 2e-4)
                match = a;
        if (match < 0 || std::abs(view.m[c][3]) > 1e-4) return false;
        used[match] = true;
    }
    // Read back through a projection's inverse, the last column carries the
    // float rounding of the view's translation, which grows with the eye's distance.
    const double reach = std::abs(eye.x) + std::abs(eye.y) + std::abs(eye.z);
    if (std::abs(view.m[3][3] - 1) > 1e-4 + 1e-6 * reach) return false;
    for (int c = 0; c < 3; ++c) {
        const double toOrigin = eye.x * view.m[0][c] + eye.y * view.m[1][c] + eye.z * view.m[2][c] + view.m[3][c];
        if (std::abs(toOrigin) > 0.05 + 1e-5 * reach) return false;
    }
    return true;
}

Found Find(const std::uint8_t* node, std::size_t size, const FVector& eye, const FRotator& drawn, float fov, float weaponFov, bool weaponApart) {
    std::vector<Perspective> groups;
    std::vector<int> counts;
    for (const Perspective& p : Perspectives(node, size)) {
        bool joined = false;
        for (std::size_t g = 0; g < groups.size() && !joined; ++g)
            if (SameScale(groups[g].m, p.m)) {
                ++counts[g];
                joined = true;
            }
        if (!joined) {
            groups.push_back(p);
            counts.push_back(1);
        }
    }
    Found out;
    for (const Perspective& g : groups) out.projections.push_back(TangentsOf(g.m));
    // A zoom crosses the weapon's FOV: for a frame the two projections are a
    // hair apart, both match the one kept inverted, and either is the world's.
    const auto near = [](double a, double b) { return std::abs(a - b) <= kNearScale * b; };
    if (groups.size() == 2 && near(groups[0].m.m[0][0], groups[1].m.m[0][0]) && near(groups[0].m.m[1][1], groups[1].m.m[1][1])) {
        out.world = TangentsOf(groups[0].m);
        out.weaponWhy = "the weapon is drawn at the world's FOV";
        return out;
    }
    // At 32:9 BioShock 2 draws the world twice as wide as the weapon where the
    // two FOVs it was handed are the same number, so two projections are two FOVs.
    const bool ownFov = groups.size() == 2 || std::abs(fov - weaponFov) > kSameFov;
    out.weaponOwnFov = ownFov;
    if (!ownFov) out.weaponWhy = "the weapon is drawn at the world's FOV";
    if (groups.empty() || groups.size() > 2) {
        out.worldWhy = "the scene node holds " + std::to_string(groups.size()) + " distinct perspective projections, not the world's and the weapon's";
        if (ownFov) out.weaponWhy = out.worldWhy;
        return out;
    }
    if (groups.size() == 1) {
        if (ownFov) {
            out.worldWhy = "the weapon is drawn at a FOV of its own and the scene node holds one perspective projection, so the two are not told apart";
            out.weaponWhy = out.worldWhy;
        } else {
            out.world = TangentsOf(groups[0].m);
        }
        return out;
    }
    // Which of the two is wider says nothing: BioShock Remastered draws the
    // world 1.1918 across at every shape the rig saw (4:3 to 32:9), while its
    // weapon's pass widens with the screen and is the wider of the two at 32:9
    // (rig run bs1-compass d2). The world's is the one the node also keeps
    // inverted, the engine's ScreenToCamera beside its CameraToScreen (+0x210
    // and +0x1d0 there, at 16:9 and 32:9 alike); the weapon's is not.
    const auto invertedToo = [&](const Mat4& m) {
        const std::optional<Mat4> inverse = Inverse(m);
        if (!inverse) return false;
        for (std::size_t at = 0; at + 64 <= size; at += 4) {
            const Mat4 stored = ReadMat(node + at);
            bool same = true;
            for (int i = 0; i < 4 && same; ++i)
                for (int j = 0; j < 4 && same; ++j)
                    same = std::abs(stored.m[i][j] - inverse->m[i][j]) <= kSameInverse * (1 + std::abs(inverse->m[i][j]));
            if (same) return true;
        }
        return false;
    };
    const bool first = invertedToo(groups[0].m), second = invertedToo(groups[1].m);
    if (first == second) {
        out.worldWhy = std::string(first ? "both" : "neither") + " of the scene node's two perspective projections " + (first ? "are" : "is") +
                       " kept inverted beside it, so the world's is not told from the weapon's";
        out.weaponWhy = out.worldWhy;
        return out;
    }
    const std::size_t world = first ? 0 : 1, weapon = 1 - world;
    const Mat4& w = groups[weapon].m;
    const Mat4& p = groups[world].m;
    out.world = TangentsOf(p);
    if (counts[weapon] != 1) {
        out.weaponWhy = "the weapon's projection is stored " + std::to_string(counts[weapon]) + " times in the scene node, not once";
        return out;
    }
    if (std::abs(w.m[1][1] / w.m[0][0] - p.m[1][1] / p.m[0][0]) > kSameAspect * p.m[1][1] / p.m[0][0]) {
        out.weaponWhy = "the weapon's projection is not the world's shape";
        return out;
    }
    const Mat4 unproject = *Inverse(w);
    std::optional<std::size_t> product, view;
    int products = 0;
    for (std::size_t at = 0; at + 64 <= size; at += 4) {
        const Mat4 stored = ReadMat(node + at);
        if (weaponApart && IsViewFrom(stored, eye, drawn)) view = at;
        if (IsViewFrom(Mul(stored, unproject), eye, drawn)) {
            product = at;
            ++products;
        }
    }
    if (weaponApart && products == 0 && !view) {
        out.weaponWhy = "the view the weapon is drawn from is not found in the scene node";
        return out;
    }
    if (products != (weaponApart ? 0 : 1)) {
        out.weaponWhy = "the weapon's view times its projection is found " + std::to_string(products) + " times in the scene node, not " +
                        (weaponApart ? "never, as the profile says" : "once");
        return out;
    }
    out.weaponProjection = groups[weapon].at;
    out.weaponViewProjection = product;
    out.weaponView = product ? Mul(ReadMat(node + *product), unproject) : ReadMat(node + *view);
    return out;
}

WeaponPass TurnWeapon(const Tangents& world, const Mat4& weaponProjection, const Mat4& view, const FVector& cleanEye,
                      const FRotator& clean, const FVector& eye, const FRotator& drawn) {
    const Tangents own = TangentsOf(weaponProjection);
    const double weaponFovDeg = 2 * std::atan(own.x) * kDegreesPerRadian;
    const double ratio = ::cameraunlock::camera::viewmodel::WeaponFovRatio(weaponFovDeg, world.x, 0, false);
    float c[3][4], d[3][4], turned[3][4];
    Axes(clean, c);
    Axes(drawn, d);
    rendering::WeaponPassAxes(c, d, 1 / ratio, turned);
    // The game's view axes are a signed reordering of the rotator's rows: view
    // coordinates are rotator coordinates times S = A_d * M_d. The turned view
    // is A_w^T * S, so the turn in view space is S^T * A_d * A_w^T * S.
    double s[3][3] = {}, r[3][3] = {}, rs[3][3] = {}, q[3][3] = {};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) s[i][j] += d[i][k] * view.m[k][j];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) r[i][j] += d[i][k] * turned[j][k];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) rs[i][j] += r[i][k] * s[k][j];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) q[i][j] += s[k][i] * rs[k][j];
    // The gun hangs off the clean eye and is drawn from the leaned one: in the
    // turned view the clean eye's sideways offset is set to the ratio times what
    // the world's projection draws, core WeaponLeanShift's rule.
    const double offset[3] = {double(cleanEye.x) - eye.x, double(cleanEye.y) - eye.y, double(cleanEye.z) - eye.z};
    double before[3], after[3];
    for (int a = 0; a < 3; ++a) {
        before[a] = offset[0] * d[a][0] + offset[1] * d[a][1] + offset[2] * d[a][2];
        after[a] = offset[0] * turned[a][0] + offset[1] * turned[a][1] + offset[2] * turned[a][2];
    }
    const double shift[3] = {before[0] - after[0], ratio * before[1] - after[1], ratio * before[2] - after[2]};
    Mat4 turn;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            turn.m[i][j] = q[i][j];
            turn.m[3][j] += shift[i] * s[i][j];
        }
    turn.m[3][3] = 1;
    const Mat4 projection = Mul(turn, weaponProjection);
    const Mat4 unview = *Inverse(view);
    return {projection, Mul(view, projection), Mul(Mul(view, *Inverse(turn)), unview)};
}

Placement Keep(const Placement& placement, const Mat4& keep) {
    const double p[4] = {placement.location.x, placement.location.y, placement.location.z, 1};
    double moved[3] = {};
    for (int j = 0; j < 3; ++j)
        for (int k = 0; k < 4; ++k) moved[j] += p[k] * keep.m[k][j];
    float axes[3][4], turned[3][4] = {};
    Axes(placement.rotation, axes);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) turned[i][j] += static_cast<float>(axes[i][k] * keep.m[k][j]);
    return {{static_cast<float>(moved[0]), static_cast<float>(moved[1]), static_cast<float>(moved[2])}, FromAxes(turned, placement.rotation)};
}

std::string FlashDisplayWhy(const MovieDisplay& movie, const Tangents& drawn) {
    if (!(movie.viewportWidth > 0) || !(movie.viewportHeight > 0) || !(movie.frameX1 > movie.frameX0) || !(movie.frameY1 > movie.frameY0) ||
        !(drawn.x > 0) || !(drawn.y > 0))
        return "the movie's display or the drawn picture has no size";
    const double picture = drawn.x / drawn.y, viewport = movie.viewportWidth / movie.viewportHeight;
    if (Boxed(movie)) {
        const bool largest = movie.viewportX >= 0 && movie.viewportY >= 0 && (movie.viewportX == 0 || movie.viewportY == 0);
        if (!largest) return "the movie's viewport is not the largest box centred in the screen";
        if (SameAspect(picture, viewport) || ScreenAspect(picture, movie)) return {};
        return "the drawn picture is the shape of neither the movie's viewport nor the screen that viewport is centred in";
    }
    if (picture > viewport && !SameAspect(picture, viewport))
        return "the drawn picture is wider than the movie's viewport, a shape with no known place for the movie";
    return {};
}

std::optional<ClipPlace> FlashDisplayPlace(const PosedView& view, double reach, const Tangents& drawn, const MovieDisplay& movie, double restX,
                                           double restY, double unitsDown) {
    const double vw = movie.viewportWidth, vh = movie.viewportHeight, picture = drawn.x / drawn.y;
    rendering::HudSpace hud{movie.frameX1 - movie.frameX0, movie.frameY1 - movie.frameY0, movie.frameX0, movie.frameY0, false,
                            rendering::HudScaleMode::Stretch, 0};
    rendering::DrawnPicture shown = rendering::FullPicture(vw, vh);
    if (SameAspect(picture, vw / vh)) {
        // The picture fills the movie's viewport.
    } else if (Boxed(movie)) {
        // The picture fills a back buffer wider or taller than the movie's box.
        shown = rendering::FullPicture(ScreenWidth(movie), ScreenHeight(movie));
        hud.mode = rendering::HudScaleMode::SafeArea;
        hud.safeAspect = vw / vh;
    } else if (picture < vw / vh) {
        // A picture held narrower than the screen sits centred between bars, and the
        // movie is drawn into that box too: the render handler's begin_display and
        // the scene's viewport test the same ShockGameDriver flag against the same
        // 16:9 (Bioshock2HD.exe 0x11444203 and 0x10d39f9b).
        shown = rendering::CentredPicture(vw, vh, picture);
        hud.mode = rendering::HudScaleMode::SafeArea;
        hud.safeAspect = picture;
    }
    float axes[3][4];
    Axes(view.drawn, axes);
    const rendering::ViewBasis basis{{axes[0][0], axes[0][1], axes[0][2]}, {axes[1][0], axes[1][1], axes[1][2]}, {axes[2][0], axes[2][1], axes[2][2]}};
    const FVector aim = AimPoint(view.cleanEye, view.clean, reach);
    const std::optional<rendering::NdcPoint> ndc =
        rendering::ProjectPointToNdc({aim.x, aim.y, aim.z}, {view.eye.x, view.eye.y, view.eye.z}, basis, drawn.x, drawn.y, {});
    if (!ndc) return std::nullopt;
    const rendering::HudPoint at = rendering::NdcToHud(*ndc, shown, hud);
    const rendering::HudPoint centre = rendering::NdcToHud({0, 0}, shown, hud);
    const double perTwip = unitsDown > 0 ? unitsDown / (movie.frameY1 - movie.frameY0) : 1 / kTwipsPerPixel;
    return ClipPlace{restX + (at.x - centre.x) * perTwip, restY + (at.y - centre.y) * perTwip};
}

}  // namespace uht::ue2::scene
