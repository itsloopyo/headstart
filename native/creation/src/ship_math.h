// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "node_math.h"

// Starfield carries a camera into its ship's exterior space as its stored
// rows (the camera's axes, AxesInRows) times the parent rotation the
// conversion writes out, and a world vector as a row times the same rotation
// (starfield-headtracking src/game/ship_aim.h MakeShipCameraFrame,
// src/game/camera_frame.h RebaseCameraFrame).
namespace uht::creation::ship {

inline void MulRows(const double a[3][3], const double b[3][3], double out[3][3]) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
}

inline void MulRow(const double v[3], const double m[3][3], double out[3]) {
    for (int j = 0; j < 3; ++j) out[j] = v[0] * m[0][j] + v[1] * m[1][j] + v[2] * m[2][j];
}

inline double RotationDifference(const double a[3][3], const double b[3][3]) {
    double e = 0;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) e += (a[r][c] - b[r][c]) * (a[r][c] - b[r][c]);
    return e;
}

// A conversion of a head-turned view into the exterior space: the rotation
// the exterior camera holds after it, and the clean camera's rotation and its
// eye's offset from the view's eye, in that space.
struct Converted {
    double view[3][3];
    double clean[3][3];
    double eye[3];
};

// `source` is what the player's NiCamera held when it was converted, `view`
// and `clean` the frame that drew it. The source may differ from that view
// by float rounding; the clean camera and the lean are carried by the
// difference.
inline Converted Convert(const Transform& source, const Transform& view, const Transform& clean, const double parent[3][3]) {
    double viewInverse[3][3], moved[3][3], cleanNow[3][3];
    Transpose(view.rot, viewInverse);
    MulRows(viewInverse, source.rot, moved);
    MulRows(clean.rot, moved, cleanNow);
    const double lean[3] = {clean.t[0] - view.t[0], clean.t[1] - view.t[1], clean.t[2] - view.t[2]};
    double leanNow[3];
    MulRow(lean, moved, leanNow);
    Converted c;
    MulRows(source.rot, parent, c.view);
    MulRows(cleanNow, parent, c.clean);
    MulRow(leanNow, parent, c.eye);
    return c;
}

// The exterior camera `held`, matched to the conversion `c`, standing at the
// clean camera instead.
inline Transform CleanOf(const Transform& held, const Converted& c) {
    double inverse[3][3], moved[3][3];
    Transform out = held;
    Transpose(c.view, inverse);
    MulRows(inverse, held.rot, moved);
    MulRows(c.clean, moved, out.rot);
    for (int k = 0; k < 3; ++k) out.t[k] = held.t[k] + c.eye[k];
    return out;
}

// Whether `m`, a parent rotation as the conversion wrote it out in floats, is
// a rotation: its rows unit length and square to each other, to `tolerance`,
// and right-handed.
inline bool IsRotation(const double m[3][3], double tolerance) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            const double d = m[i][0] * m[j][0] + m[i][1] * m[j][1] + m[i][2] * m[j][2];
            if (!std::isfinite(d) || std::fabs(d - (i == j ? 1.0 : 0.0)) > tolerance) return false;
        }
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    return det > 0;
}

// The view a frame was drawn with and the clean camera it was turned from.
struct Pair {
    Transform view{};
    Transform clean{};
};

// The recent frame whose view or clean camera is nearest a rotation.
struct Match {
    bool any = false;      // false when no frame was kept since the history was last emptied
    Pair pair{};
    double error = INFINITY;  // summed squared difference of the rotation entries
    bool clean = false;    // the nearest was the frame's clean camera, not its view
};

// The last N frames' views beside their clean cameras. Emptied by a frame
// that drew no view: the camera may then hold the game's own view, which an
// earlier pair would wrongly take back by that pair's head angle.
template <std::size_t N>
class FramePairs {
public:
    void Add(const Pair& p) {
        pairs_[count_ % N] = p;
        ++count_;
    }
    void Clear() { count_ = 0; }
    Match Nearest(const double rot[3][3]) const {
        Match m;
        const std::size_t n = count_ < N ? count_ : N;
        for (std::size_t i = 1; i <= n; ++i) {
            const Pair& p = pairs_[(count_ - i) % N];
            m.any = true;
            const double ev = RotationDifference(p.view.rot, rot), ec = RotationDifference(p.clean.rot, rot);
            if (ev < m.error) {
                m.error = ev;
                m.pair = p;
                m.clean = false;
            }
            if (ec < m.error) {
                m.error = ec;
                m.pair = p;
                m.clean = true;
            }
        }
        return m;
    }

private:
    Pair pairs_[N];
    std::size_t count_ = 0;
};

// A conversion kept for the shots. `turn` when the camera converted carried a
// head turn the shots are taken back by; false when it held the clean view
// already, and the shots go as they are. `aimClean` when the shots then go
// along the clean camera of `frame`, the drawn frame it was paired with, which
// the aim circle is placed by; false when no frame drew the head, so the view
// and the aim are one. `at` is when it was kept, in milliseconds.
struct Kept {
    Converted c{};
    Pair frame{};
    bool turn = false;
    bool aimClean = false;
    std::uint64_t at = 0;
};

// The last N conversions, newest first when looked through.
template <std::size_t N>
class Conversions {
public:
    void Keep(const Kept& k) {
        kept_[count_ % N] = k;
        ++count_;
    }
    // The newest conversion whose exterior rotation lies within `bound` of
    // `rot`; `error` the nearest one's difference.
    bool Find(const double rot[3][3], double bound, Kept& out, double& error) const {
        const std::size_t n = count_ < N ? count_ : N;
        error = INFINITY;
        for (std::size_t i = 1; i <= n; ++i) {
            const Kept& k = kept_[(count_ - i) % N];
            const double e = RotationDifference(k.c.view, rot);
            if (e < error) error = e;
            if (e < bound) {
                out = k;
                return true;
            }
        }
        return false;
    }
    bool Newest(Kept& out) const {
        if (!count_) return false;
        out = kept_[(count_ - 1) % N];
        return true;
    }

private:
    Kept kept_[N];
    std::size_t count_ = 0;
};

// The offset, in the clip's parent's units, that moves a clip drawn at the
// centre of a frame `width` by `height` to the view's normalised (ndcX, ndcY),
// Y up, under the scales `sx` and `sy` between the frame and the clip's
// parent; an aim behind the view (`onView` false) puts it `offscreenWidths`
// frame widths to the right, out of sight.
inline void CircleOffset(bool onView, double ndcX, double ndcY, double width, double height, double sx, double sy,
                         double offscreenWidths, double& dx, double& dy) {
    if (onView) {
        dx = ndcX * width * 0.5 / sx;
        dy = -ndcY * height * 0.5 / sy;
    } else {
        dx = offscreenWidths * width / sx;
        dy = 0;
    }
}

}  // namespace uht::creation::ship
