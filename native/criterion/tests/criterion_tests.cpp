// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Criterion backend's projection math (each axis's sign as the screen
// shows it) and its profiles.

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "constant_pose.h"
#include "constant_shadow.h"
#include "ctab.h"
#include "cull_recipes.h"
#include "frustum.h"
#include "gate_recipes.h"
#include "profile.h"
#include "projection.h"
#include "render_thread.h"
#include "rigid.h"

namespace {

using namespace uht::criterion;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

// A left-handed perspective looking along +Z, as Direct3D lays it out, with
// each of its axes' signs given.
void Perspective(float p[16], float xs, float ys, float w) {
    std::memset(p, 0, 16 * sizeof(float));
    p[0] = xs;
    p[5] = ys;
    p[10] = w * 1.0f;
    p[11] = w;
    p[14] = -0.1f;
}

struct Ndc {
    double x, y, depth, z;
};

// Where the view-space point lands on the screen through `head` then `p`.
Ndc Screen(const Vec3& location, const Rot& rotation, const float p[16], double vx, double vy, double vz) {
    float h[16], hp[16];
    projection::Head(location, rotation, 1.0, p, h);
    projection::Mul(h, p, hp);
    const double v[4] = {vx, vy, vz, 1};
    double clip[4] = {};
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) clip[c] += v[r] * hp[r * 4 + c];
    return {clip[0] / clip[3], clip[1] / clip[3], clip[3], clip[2] / clip[3]};
}

void TestNeutralIsIdentity() {
    float p[16], h[16];
    Perspective(p, 1.2f, 1.6f, 1.0f);
    projection::Head({}, {}, 1.0, p, h);
    for (int i = 0; i < 16; ++i) CHECK(Near(h[i], (i % 5 == 0) ? 1.0 : 0.0));
}

// Each turn and lean shows on the screen as the driver would see it, for
// every sign the projection's axes may have.
void TestSigns() {
    const float shapes[][3] = {{1.2f, 1.6f, 1.0f}, {-1.2f, 1.6f, 1.0f}, {1.2f, -1.6f, 1.0f}, {1.2f, 1.6f, -1.0f}};
    for (const auto& s : shapes) {
        float p[16];
        Perspective(p, s[0], s[1], s[2]);
        // A point 10 m straight ahead, wherever the projection's axes point.
        const double ahead = 10.0 * s[2];
        // Where the screen's right and up are in the view's space.
        const double right = s[0] > 0 ? 1.0 : -1.0, up = s[1] > 0 ? 1.0 : -1.0;
        const Ndc still = Screen({}, {}, p, 0, 0, ahead);
        CHECK(Near(still.x, 0) && Near(still.y, 0));
        // Depth is kept: a point ahead stays in front of the turned eye, and
        // the point the turned head faces, as far off as the one ahead, is at
        // the screen's centre at the depth that one had.
        const Ndc turned = Screen({}, {0, 25, 0}, p, 0, 0, ahead);
        const double turn = 25.0 * 3.14159265358979323846 / 180.0;
        const Ndc faced = Screen({}, {0, 25, 0}, p, 10.0 * std::sin(turn) * right, 0, ahead * std::cos(turn));
        CHECK(turned.depth > 0 && std::fabs(turned.z) < 1.5 && Near(faced.x, 0) && Near(faced.y, 0) && Near(faced.z, still.z));
        // The head turned right: what was ahead is now on the left.
        CHECK(Screen({}, {0, 25, 0}, p, 0, 0, ahead).x < -0.1);
        // The head looking up: what was ahead is now low.
        CHECK(Screen({}, {15, 0, 0}, p, 0, 0, ahead).y < -0.1);
        // The head rolled right (clockwise): a point to the right goes up the screen.
        CHECK(Screen({}, {0, 0, 15}, p, 3.0 * right, 0, ahead).y > 0.05);
        // Leaned 10 cm right: what was ahead is 10 cm to the left of the eye.
        const Ndc leaned = Screen({0, 10, 0}, {}, p, 0, 0, ahead);
        CHECK(Near(leaned.x, -0.1 * std::fabs(s[0]) / 10.0, 1e-4));
        // Up 10 cm: it is 10 cm lower.
        CHECK(Near(Screen({0, 0, 10}, {}, p, 0, 0, ahead).y, -0.1 * std::fabs(s[1]) / 10.0, 1e-4));
        // Forward 10 cm: it is 10 cm nearer.
        CHECK(Near(Screen({10, 0, 0}, {}, p, 0, 0, ahead).depth, 9.9, 1e-4));
        // Turned right and leaned right together: the lean is the head's own,
        // taken before the turn, so a point ahead lands where the turn alone
        // puts it, shifted by the lean, never the other way round.
        const Ndc both = Screen({0, 10, 0}, {0, 25, 0}, p, 0, 0, ahead);
        CHECK(both.x < Screen({}, {0, 25, 0}, p, 0, 0, ahead).x);
        // A point up and right of centre stays up and right of centre neutral.
        const Ndc corner = Screen({}, {}, p, 2.0 * right, 1.0 * up, ahead);
        CHECK(corner.x > 0 && corner.y > 0);
    }
}

void TestShapes() {
    float p[16];
    Perspective(p, 1.0f, 1.0f, 1.0f);
    CHECK(projection::IsPerspective(p) && projection::IsSquare(p));
    CHECK(Near(projection::FovXDeg(p), 90.0, 1e-4));
    Perspective(p, 1.2f, 1.6f, 1.0f);
    CHECK(projection::IsPerspective(p) && !projection::IsSquare(p));
    float ortho[16] = {};
    ortho[0] = ortho[5] = ortho[10] = ortho[15] = 1.0f;
    CHECK(!projection::IsPerspective(ortho));
    // A packed transform as the game sends it in the city (c0, 2026-11-05)
    // is not one, though its [3][3] is 0 and its [2][3] large.
    const float packed[16] = {0.798021f, 0, -1.63016f, -5662.57f, 0, 2.42001f, 0, -2.44277f, -0.898155f, 0, -0.439679f, 1798.35f, 1.00002f,
                              -0.200002f, 1, 0};
    CHECK(!projection::IsPerspective(packed) && projection::LooksPerspective(packed) && projection::IsPacked(packed));
    // A matrix with a perspective's divide that also rotates, shears or moves is not one.
    for (const int i : {1, 2, 4, 6, 12, 13}) {
        Perspective(p, 1.2f, 1.6f, 1.0f);
        p[i] = 0.3f;
        CHECK(!projection::IsPerspective(p));
    }
    // The menus' main projection (title, 2026-11-05) is one.
    const float title[16] = {-1.33333f, 0, 0, 0, 0, 1.77778f, 0, 0, 0, 0, 1.00003f, 1, 0, 0, -0.300005f, 0};
    CHECK(projection::IsPerspective(title) && !projection::IsSquare(title));
    // A divide by w of its own is not one, nor a matrix with a NaN.
    Perspective(p, 1.2f, 1.6f, 1.0f);
    p[15] = 1.0f;
    CHECK(!projection::IsPerspective(p));
    Perspective(p, 1.2f, 1.6f, 1.0f);
    p[6] = std::nanf("");
    CHECK(!projection::IsPerspective(p));
    // An off-centre one is.
    Perspective(p, 1.2f, 1.6f, 1.0f);
    p[8] = 0.1f;
    CHECK(projection::IsPerspective(p));
}

// Where an object-space point lands through a packed transform, as the
// game's shaders read it: x and y from rows 0 and 1, w from the depth row by
// row 3's sign.
Ndc PackedScreen(const float m[16], double x, double y, double z) {
    const double v[4] = {x, y, z, 1};
    double r[3] = {};
    for (int i = 0; i < 3; ++i)
        for (int c = 0; c < 4; ++c) r[i] += m[i * 4 + c] * v[c];
    const double w = m[14] * r[2];
    return {r[0] / w, r[1] / w, w, (m[12] * r[2] + m[13]) / w};
}

// A packed transform for an object at `scale` and `at` (world), seen by a
// camera turned `yawDeg` about world up at `eye`, with scales sx and sy.
void Packed(float m[16], double yawDeg, const double eye[3], double scale, const double at[3], double sx, double sy) {
    const double a = yawDeg * 3.14159265358979323846 / 180.0;
    const double right[3] = {std::cos(a), 0, -std::sin(a)}, up[3] = {0, 1, 0}, fwd[3] = {std::sin(a), 0, std::cos(a)};
    const double* rows[3] = {right, up, fwd};
    const double d[3] = {sx, sy, 1};
    for (int r = 0; r < 3; ++r) {
        double t = 0;
        for (int c = 0; c < 3; ++c) {
            m[r * 4 + c] = static_cast<float>(d[r] * rows[r][c] * scale);
            t += rows[r][c] * (at[c] - eye[c]);
        }
        m[r * 4 + 3] = static_cast<float>(d[r] * t);
    }
    m[12] = 1.00002f;
    m[13] = -0.200002f;
    m[14] = 1.0f;
    m[15] = 0.0f;
}

void TestPacked() {
    // A city sample (c140, 2026-11-05) is packed, with the 4:3 frame's scales.
    const float city[16] = {0.798021f, 3.09596e-08f, -1.63016f, -5662.57f, -0.000624957f, 2.42001f, -0.000305893f, 8.09433f,
                            -0.898155f, -0.000287521f, -0.439679f, 1798.35f, 1.00002f, -0.200002f, 1, 0};
    double sx = 0, sy = 0;
    CHECK(projection::IsPacked(city) && !projection::IsPerspective(city));
    CHECK(projection::PackedScales(city, sx, sy) && Near(sx, 1.815, 1e-3) && Near(sy, 2.420, 1e-3) && Near(sy / sx, 4.0 / 3.0, 1e-3));
    // The menus' projection is not packed.
    const float title[16] = {-1.33333f, 0, 0, 0, 0, 1.77778f, 0, 0, 0, 0, 1.00003f, 1, 0, 0, -0.300005f, 0};
    CHECK(!projection::IsPacked(title));

    // A camera turned 30 degrees at (3, 1.5, -7) looking at an object scaled
    // 2.5 at (5, 0, 4): every pose puts each of the object's points where the
    // same pose on the matching projection puts the same view-space point.
    const double eye[3] = {3, 1.5, -7}, at[3] = {5, 0, 4};
    float m[16];
    Packed(m, 30.0, eye, 2.5, at, 1.815, 2.42);
    CHECK(projection::PackedScales(m, sx, sy) && Near(sx, 1.815, 1e-5) && Near(sy, 2.42, 1e-5));
    float p[16];
    Perspective(p, 1.815f, 2.42f, 1.0f);
    struct Pose {
        Vec3 location;
        Rot rotation;
    };
    const Pose poses[] = {{{}, {0, 25, 0}}, {{}, {15, 0, 0}}, {{}, {0, 0, 15}}, {{0, 15, 0}, {}}, {{0, 0, 10}, {}}, {{40, 0, 0}, {}},
                          {{-10, 12, 5}, {-8, 20, 6}}};
    const double points[][3] = {{0, 0, 0}, {1, 0.5, -0.2}, {-0.7, 1.1, 0.3}};
    for (const Pose& pose : poses) {
        float h[16], posed[16];
        projection::PackedHead(pose.location, pose.rotation, 1.0, h);
        projection::PosePacked(h, m, sx, sy, posed);
        for (const auto& q : points) {
            // The point in the clean view, as the packed rows put it.
            const Ndc packed = PackedScreen(posed, q[0], q[1], q[2]);
            double view[3] = {};
            for (int r = 0; r < 3; ++r) {
                const double d = r == 0 ? sx : r == 1 ? sy : 1.0;
                view[r] = (m[r * 4] * q[0] + m[r * 4 + 1] * q[1] + m[r * 4 + 2] * q[2] + m[r * 4 + 3]) / d;
            }
            const Ndc expected = Screen(pose.location, pose.rotation, p, view[0], view[1], view[2]);
            CHECK(Near(packed.x, expected.x, 1e-4) && Near(packed.y, expected.y, 1e-4) && Near(packed.depth, expected.depth, 1e-3));
        }
    }
    // Neutral leaves it as it came.
    float h[16], same[16];
    projection::PackedHead({}, {}, 1.0, h);
    projection::PosePacked(h, m, sx, sy, same);
    for (int i = 0; i < 16; ++i) CHECK(Near(same[i], m[i], 1e-3 * (1.0 + std::fabs(m[i]))));
    // The head turned right: what was ahead is now on the left.
    projection::PackedHead({}, {0, 25, 0}, 1.0, h);
    float turned[16];
    float ahead[16];
    const double origin[3] = {0, 0, 0}, front[3] = {0, 0, 10};
    Packed(ahead, 0.0, origin, 1.0, front, 1.815, 2.42);
    projection::PosePacked(h, ahead, 1.815, 2.42, turned);
    CHECK(PackedScreen(turned, 0, 0, 0).x < -0.1);
    // An object scaled unevenly cannot be read.
    float uneven[16];
    std::memcpy(uneven, m, sizeof uneven);
    uneven[0] *= 1.5f;
    CHECK(!projection::PackedScales(uneven, sx, sy));
}

// The packed transform `m` as the row-vector matrix into its clip space that
// a shader taking the camera whole is given (clip z = a depth + b, w = depth).
void IntoClip(const float m[16], double out[16]) {
    const double a = m[12], b = m[13];
    for (int k = 0; k < 4; ++k) {
        out[k * 4 + 0] = m[k];
        out[k * 4 + 1] = m[4 + k];
        out[k * 4 + 3] = m[8 + k];
        out[k * 4 + 2] = a * m[8 + k] + (k == 3 ? b : 0.0);
    }
}

// The point (x, y, z, 1) times the row-vector matrix m.
void Times(const double v[4], const double m[16], double out[4]) {
    for (int c = 0; c < 4; ++c) {
        out[c] = 0;
        for (int k = 0; k < 4; ++k) out[c] += v[k] * m[k * 4 + c];
    }
}

void TestCameraConstants() {
    // A camera turned 30 degrees at (3, 1.5, -7), an object scaled 2.5 at (5, 0, 4).
    const double eye[3] = {3, 1.5, -7}, at[3] = {5, 0, 4};
    float packed[16];
    Packed(packed, 30.0, eye, 2.5, at, 1.815, 2.42);
    double m[16];
    IntoClip(packed, m);
    double sx = 0, sy = 0, a = 0, b = 0;
    CHECK(projection::IntoClipShape(m, sx, sy, a, b));
    CHECK(Near(sx, 1.815, 1e-5) && Near(sy, 2.42, 1e-5) && Near(a, 1.00002, 1e-5) && Near(b, -0.200002, 1e-5));

    struct Pose {
        Vec3 location;
        Rot rotation;
    };
    const Pose poses[] = {{{}, {0, 25, 0}}, {{}, {15, 0, 0}}, {{}, {0, 0, 15}}, {{0, 15, 0}, {}}, {{40, 0, 0}, {}}, {{-10, 12, 5}, {-8, 20, 6}}};
    const double points[][4] = {{0, 0, 0, 1}, {1, 0.5, -0.2, 1}, {-0.7, 1.1, 0.3, 1}};
    for (const Pose& pose : poses) {
        float h[16], posedPacked[16];
        projection::PackedHead(pose.location, pose.rotation, 1.0, h);
        projection::PosePacked(h, packed, sx, sy, posedPacked);
        double q[16], qinv[16], into[16], back[16], clean[16];
        CHECK(projection::ClipPose(h, sx, sy, a, b, q));
        CHECK(projection::Invert(q, qinv));
        // Into clip: M * Q draws each point where the posed packed transform does.
        projection::MulD(m, q, into);
        // Out of clip: Q^-1 * M^-1 takes the posed clip back to the point.
        CHECK(projection::Invert(m, clean));
        projection::MulD(qinv, clean, back);
        for (const auto& v : points) {
            double c[4], world[4];
            Times(v, into, c);
            const Ndc expected = PackedScreen(posedPacked, v[0], v[1], v[2]);
            CHECK(Near(c[0] / c[3], expected.x, 1e-4) && Near(c[1] / c[3], expected.y, 1e-4) && Near(c[3], expected.depth, 1e-3));
            CHECK(Near(c[2] / c[3], expected.z, 1e-4));
            const double ndc[4] = {c[0] / c[3], c[1] / c[3], c[2] / c[3], 1.0};
            Times(ndc, back, world);
            for (int i = 0; i < 3; ++i) CHECK(Near(world[i] / world[3], v[i], 1e-3));
        }
    }
    // Neutral: Q is the identity.
    {
        float h[16];
        double q[16];
        projection::PackedHead({}, {}, 1.0, h);
        CHECK(projection::ClipPose(h, sx, sy, a, b, q));
        for (int i = 0; i < 16; ++i) CHECK(Near(q[i], i % 5 == 0 ? 1.0 : 0.0, 1e-9));
    }
    // A matrix read as columns round-trips.
    float asColumns[16];
    double read[16];
    projection::FromRows(m, projection::Layout::kColumns, asColumns);
    CHECK(Near(asColumns[1], m[4], 1e-3) && Near(asColumns[4], m[1], 1e-3));
    projection::AsRows(asColumns, projection::Layout::kColumns, read);
    for (int i = 0; i < 16; ++i) CHECK(Near(read[i], m[i], 1e-3 * (1.0 + std::fabs(m[i]))));
    // Not cameras: an orthographic light (no w column), a world matrix, a
    // camera whose z column does not follow its w.
    double ortho[16] = {0.01, 0, 0, 0, 0, 0.01, 0, 0, 0, 0, 0.001, 0, 0, 0, 0.5, 1};
    CHECK(!projection::IntoClipShape(ortho, sx, sy, a, b));
    double world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 6, 7, 1};
    CHECK(!projection::IntoClipShape(world, sx, sy, a, b));
    double skewed[16];
    std::memcpy(skewed, m, sizeof skewed);
    skewed[2] += 0.5;
    CHECK(!projection::IntoClipShape(skewed, sx, sy, a, b));
    // An out-of-clip constant is checked through its inverse: the camera's
    // inverse inverts back to the camera's shape, the ortho light's does not.
    {
        double inverse[16], again[16];
        CHECK(projection::Invert(m, inverse) && projection::Invert(inverse, again));
        double sx2 = 0, sy2 = 0, a2 = 0, b2 = 0;
        CHECK(projection::IntoClipShape(again, sx2, sy2, a2, b2) && Near(sx2, 1.815, 1e-5) && Near(sy2, 2.42, 1e-5) && Near(a2, 1.00002, 1e-5) && Near(b2, -0.200002, 1e-4));
    }
    // The reflection cubemap's square camera reads square.
    float cube[16];
    Packed(cube, 0.0, eye, 1.0, at, 1.0, 1.0);
    IntoClip(cube, m);
    CHECK(projection::IntoClipShape(m, sx, sy, a, b) && Near(sx, 1.0, 1e-5) && Near(sy, 1.0, 1e-5));
}

// constant_pose::Pose against the formulas it carries (projection.h): M * Q
// into clip, Q^-1 * M out of it, on the main view's camera only.
void TestConstantPose() {
    using constant_pose::Result;
    using Maps = profile::CameraConstant::Maps;
    const double eye[3] = {3, 1.5, -7}, at[3] = {5, 0, 4};
    float packed[16];
    Packed(packed, 30.0, eye, 2.5, at, 1.815, 2.42);
    double camera[16];
    IntoClip(packed, camera);
    double sx = 0, sy = 0, a = 0, b = 0;
    CHECK(projection::IntoClipShape(camera, sx, sy, a, b));
    const constant_pose::MainView main{sx, sy, a, b, false, 0, 0};
    float h[16];
    projection::PackedHead({-10, 12, 5}, {-8, 20, 6}, 1.0, h);
    double q[16], qinv[16];
    CHECK(projection::ClipPose(h, sx, sy, a, b, q) && projection::Invert(q, qinv));
    const auto same = [](const double x[16], const double y[16]) {
        for (int i = 0; i < 16; ++i)
            if (!Near(x[i], y[i], 1e-9 * (1.0 + std::fabs(y[i])))) return false;
        return true;
    };
    const auto constant = [](Maps maps, projection::Layout layout) {
        profile::CameraConstant cc;
        cc.name = "c";
        cc.maps = maps;
        cc.layout = layout;
        return cc;
    };
    for (const projection::Layout layout : {projection::Layout::kRows, projection::Layout::kColumns}) {
        float raw[16];
        projection::FromRows(camera, layout, raw);
        double read[16];
        projection::AsRows(raw, layout, read);
        double out[16], want[16];
        // Into clip: the camera's own matrix times Q.
        CHECK(constant_pose::Pose(raw, constant(Maps::kIntoClip, layout), h, main, out) == Result::kPosed);
        double ra = 0, rb = 0, rsx = 0, rsy = 0, readQ[16];
        CHECK(projection::IntoClipShape(read, rsx, rsy, ra, rb) && projection::ClipPose(h, rsx, rsy, ra, rb, readQ));
        projection::MulD(read, readQ, want);
        CHECK(same(out, want));
        // Out of clip: the camera's inverse, posed as Q^-1 * M.
        double inverse[16];
        CHECK(projection::Invert(read, inverse));
        float rawInverse[16];
        projection::FromRows(inverse, layout, rawInverse);
        double readInverse[16], camInverse[16], iq[16], iqinv[16], isx = 0, isy = 0, ia = 0, ib = 0;
        projection::AsRows(rawInverse, layout, readInverse);
        CHECK(projection::Invert(readInverse, camInverse) && projection::IntoClipShape(camInverse, isx, isy, ia, ib));
        CHECK(projection::ClipPose(h, isx, isy, ia, ib, iq) && projection::Invert(iq, iqinv));
        projection::MulD(iqinv, readInverse, want);
        CHECK(constant_pose::Pose(rawInverse, constant(Maps::kFromClip, layout), h, main, out) == Result::kPosed);
        CHECK(same(out, want));
    }
    // from_main_clip takes the main view's clip space, at this frame's scales
    // where they were read and the voted camera's where not, unchecked.
    {
        const double light[16] = {0.5, 0, 0, 0, 0, 0.5, 0, 0, 0, 0, 1, 0, 0.5, 0.5, 0, 1};
        float raw[16];
        projection::FromRows(light, projection::Layout::kRows, raw);
        double out[16], want[16];
        CHECK(constant_pose::Pose(raw, constant(Maps::kFromMainClip, projection::Layout::kRows), h, main, out) == Result::kPosed);
        projection::MulD(qinv, light, want);
        CHECK(same(out, want));
        const constant_pose::MainView faster{sx, sy, a, b, true, sx * 0.97, sy * 0.97};
        double fq[16], fqinv[16];
        CHECK(projection::ClipPose(h, sx * 0.97, sy * 0.97, a, b, fq) && projection::Invert(fq, fqinv));
        CHECK(constant_pose::Pose(raw, constant(Maps::kFromMainClip, projection::Layout::kRows), h, faster, out) == Result::kPosed);
        projection::MulD(fqinv, light, want);
        CHECK(same(out, want));
        // With b 0 the main view's projection cannot be inverted.
        const constant_pose::MainView flat{sx, sy, a, 0, false, 0, 0};
        CHECK(constant_pose::Pose(raw, constant(Maps::kFromMainClip, projection::Layout::kRows), h, flat, out) == Result::kUnposable);
        // As read, untouched.
        CHECK(same(out, light));
    }
    // Refused: a camera of other scales, and matrices that are no camera's.
    {
        float other[16], raw[16];
        Packed(other, 30.0, eye, 2.5, at, 3.0, 4.0);
        double otherCamera[16], out[16];
        IntoClip(other, otherCamera);
        projection::FromRows(otherCamera, projection::Layout::kRows, raw);
        CHECK(constant_pose::Pose(raw, constant(Maps::kIntoClip, projection::Layout::kRows), h, main, out) == Result::kOtherCamera);
        // As read from the float constant, untouched.
        double read[16];
        projection::AsRows(raw, projection::Layout::kRows, read);
        CHECK(same(out, read));
        const double ortho[16] = {0.01, 0, 0, 0, 0, 0.01, 0, 0, 0, 0, 0.001, 0, 0, 0, 0.5, 1};
        projection::FromRows(ortho, projection::Layout::kRows, raw);
        CHECK(constant_pose::Pose(raw, constant(Maps::kIntoClip, projection::Layout::kRows), h, main, out) == Result::kNotCamera);
        CHECK(constant_pose::Pose(raw, constant(Maps::kFromClip, projection::Layout::kRows), h, main, out) == Result::kNotCamera);
        const float singular[16] = {};
        CHECK(constant_pose::Pose(singular, constant(Maps::kFromClip, projection::Layout::kRows), h, main, out) == Result::kNotCamera);
        // Scales within kScaleTolerance of the main view's are its own.
        const constant_pose::MainView close{sx * 1.015, sy * 0.985, a, b, false, 0, 0};
        projection::FromRows(camera, projection::Layout::kRows, raw);
        CHECK(constant_pose::Pose(raw, constant(Maps::kIntoClip, projection::Layout::kRows), h, close, out) == Result::kPosed);
        const constant_pose::MainView distant{sx * 1.03, sy, a, b, false, 0, 0};
        CHECK(constant_pose::Pose(raw, constant(Maps::kIntoClip, projection::Layout::kRows), h, distant, out) == Result::kOtherCamera);
    }
}

// Which thread draws the main view (render_thread.h).
void TestRenderThreadHandover() {
    using render_thread::Decide;
    using render_thread::Handover;
    // The holder presented 500 ms ago and drew the city: it keeps the view.
    CHECK(Decide(10000, 9500, 1000, true) == Handover::kKeep);
    // It has not presented for over kUnpresentedMs.
    CHECK(Decide(10000, 8999, 1000, true) == Handover::kQuiet);
    CHECK(Decide(10000, 9000, 1000, true) == Handover::kKeep);
    // Never presented (0) is not quiet.
    CHECK(Decide(10000, 0, 9000, true) == Handover::kKeep);
    // Drew no camera since it took the view over kNoCameraHandoverMs ago.
    CHECK(Decide(10000, 9900, 7999, false) == Handover::kNoCamera);
    CHECK(Decide(10000, 9900, 8000, false) == Handover::kKeep);
    // Quiet is named first when both hold.
    CHECK(Decide(10000, 1000, 1000, false) == Handover::kQuiet);
    // A clock read before the holder's times hands nothing over.
    CHECK(Decide(500, 9000, 9000, false) == Handover::kKeep);
}

// A shader's code: version, one CTAB comment naming `names` at the registers
// given, and an end token.
std::vector<std::uint32_t> Shader(const std::vector<std::pair<std::string, int>>& names) {
    std::vector<unsigned char> table(28, 0);
    const auto put32 = [&](std::size_t at, std::uint32_t v) { std::memcpy(table.data() + at, &v, 4); };
    put32(0, 28);
    put32(12, static_cast<std::uint32_t>(names.size()));
    put32(16, 28);
    table.resize(28 + names.size() * 20, 0);
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::size_t c = 28 + i * 20;
        put32(c, static_cast<std::uint32_t>(table.size()));
        const std::uint16_t info[4] = {ctab::kFloat4, static_cast<std::uint16_t>(names[i].second), 4, 0};
        std::memcpy(table.data() + c + 4, info, sizeof info);
        table.insert(table.end(), names[i].first.begin(), names[i].first.end());
        table.push_back(0);
    }
    while (table.size() % 4) table.push_back(0);
    std::vector<std::uint32_t> code = {0xFFFE0300u};
    code.push_back(0xFFFEu | static_cast<std::uint32_t>((table.size() + 4) / 4) << 16);
    code.push_back(0x42415443u);  // "CTAB"
    for (std::size_t i = 0; i < table.size(); i += 4) {
        std::uint32_t v;
        std::memcpy(&v, table.data() + i, 4);
        code.push_back(v);
    }
    code.push_back(0x0000FFFFu);
    return code;
}

void TestConstantTable() {
    const std::vector<std::uint32_t> code = Shader({{"worldViewProj", 0}, {"gViewProjection", 128}});
    const auto constants = ctab::Read(code.data(), code.size() * 4);
    CHECK(constants.size() == 2);
    if (constants.size() == 2) {
        CHECK(constants[0].name == "worldViewProj" && constants[0].reg == 0 && constants[0].count == 4 && constants[0].set == ctab::kFloat4);
        CHECK(constants[1].name == "gViewProjection" && constants[1].reg == 128);
    }
    // Cut short, the table is not read past the code.
    CHECK(ctab::Read(code.data(), 12).empty());
    // No table: an instruction straight after the version.
    const std::uint32_t bare[] = {0xFFFE0300u, 0x02000001u, 0x0000FFFFu};
    CHECK(ctab::Read(bare, sizeof bare).empty());
    // A table claiming more entries than it holds, or entries past its end, is not read.
    std::vector<std::uint32_t> lying = code;
    lying[2 + 1 + 3] = 0x0CCCCCCDu;  // the entry count, 12 bytes into the table
    CHECK(ctab::Read(lying.data(), lying.size() * 4).empty());
    lying = code;
    lying[2 + 1 + 4] = 0xFFFFFFF0u;  // where the entries start
    CHECK(ctab::Read(lying.data(), lying.size() * 4).empty());
}

// The constants the device holds: what the game set and sent, and the blocks
// posed since.
void TestConstantShadow() {
    ConstantShadow shadow(16);
    float raw[8], sent[8];
    for (int i = 0; i < 8; ++i) {
        raw[i] = static_cast<float>(i);
        sent[i] = static_cast<float>(100 + i);
    }
    std::vector<std::pair<unsigned, float>> uploads;
    const auto upload = [&](unsigned reg, const float* block) { uploads.push_back({reg, block[0]}); };
    const auto pose = [](unsigned reg, float* out) {
        for (int i = 0; i < 16; ++i) out[i] = static_cast<float>(1000 + reg);
        return true;
    };
    const auto refuse = [](unsigned, float*) { return false; };
    // Not known yet: nothing is posed.
    shadow.BeforeDraw({4}, 1, pose, upload);
    CHECK(uploads.empty() && shadow.HeldCount() == 0);
    // Four registers from c4; one from c2 (short uploads count too).
    float block[16];
    for (int i = 0; i < 16; ++i) block[i] = static_cast<float>(i);
    float sentBlock[16];
    for (int i = 0; i < 16; ++i) sentBlock[i] = static_cast<float>(50 + i);
    shadow.Record(4, block, sentBlock, 4);
    CHECK(shadow.Known(4) && !shadow.Known(3) && !shadow.Known(5));
    CHECK(shadow.Raw(4)[0] == 0.0f && shadow.Raw(4)[5] == 5.0f);
    shadow.BeforeDraw({4}, 1, pose, upload);
    CHECK(uploads.size() == 1 && uploads[0].first == 4 && uploads[0].second == 1004.0f && shadow.HeldCount() == 1);
    // Once a frame: the next draw in the same frame sends nothing.
    shadow.BeforeDraw({4}, 1, pose, upload);
    CHECK(uploads.size() == 1);
    // The next frame poses again.
    shadow.BeforeDraw({4}, 2, pose, upload);
    CHECK(uploads.size() == 2 && shadow.HeldCount() == 1);
    // A shader that does not take c4: it is put back as it was sent, not as set.
    shadow.BeforeDraw({}, 2, pose, upload);
    CHECK(uploads.size() == 3 && uploads[2].first == 4 && uploads[2].second == 50.0f && shadow.HeldCount() == 0);
    // A short upload into a held block leaves its other registers posed: the
    // block stays held and is posed again even within the frame...
    shadow.BeforeDraw({4}, 3, pose, upload);
    CHECK(shadow.HeldCount() == 1);
    shadow.Record(6, raw, sent, 1);
    CHECK(shadow.HeldCount() == 1 && shadow.Raw(6)[0] == 0.0f && shadow.Raw(6)[1] == 1.0f);
    uploads.clear();
    shadow.BeforeDraw({4}, 3, pose, upload);
    CHECK(uploads.size() == 1 && uploads[0].second == 1004.0f);
    // ...or put back whole as sent for a shader that does not take it.
    shadow.Record(6, raw, sent, 1);
    shadow.BeforeDraw({}, 3, pose, upload);
    CHECK(uploads.size() == 2 && uploads[1].first == 4 && uploads[1].second == 50.0f && shadow.HeldCount() == 0);
    // An upload covering the whole block makes it the game's again: nothing to put back.
    shadow.BeforeDraw({4}, 3, pose, upload);
    CHECK(shadow.HeldCount() == 1);
    shadow.Record(4, block, sentBlock, 4);
    CHECK(shadow.HeldCount() == 0);
    uploads.clear();
    shadow.BeforeDraw({}, 3, pose, upload);
    CHECK(uploads.empty());
    // The pose refused on a held block: put back as sent.
    shadow.BeforeDraw({4}, 4, pose, upload);
    shadow.BeforeDraw({4}, 5, refuse, upload);
    CHECK(uploads.size() == 2 && uploads[1].second == 50.0f && shadow.HeldCount() == 0);
    // An upload past the end is cut at the last register; a reset forgets everything.
    shadow.Record(14, block, block, 4);
    CHECK(!shadow.Known(12) && shadow.Raw(14)[0] == 0.0f && shadow.Raw(15)[3] == 7.0f);
    // Its two registers that fit were recorded: the two before them complete the block.
    shadow.Record(12, sentBlock, sentBlock, 2);
    CHECK(shadow.Known(12) && shadow.Raw(13)[3] == 57.0f && shadow.Raw(14)[0] == 0.0f);
    shadow.BeforeDraw({12}, 6, pose, upload);
    CHECK(shadow.HeldCount() == 1);
    shadow.Forget();
    CHECK(!shadow.Known(4) && !shadow.Known(12) && shadow.HeldCount() == 0);
}

// A store after the push of a string, the shape PushedStringStore reads: the
// push, a store from another register, then the store from ebx. The bases, the stored-to
// addresses and what lies between are this test's own.
void TestGateRecipes() {
    using namespace scan;
    using namespace gate_recipes;
    using namespace cull_recipes;
    std::vector<std::uint8_t> data(64, 0xCC), code(64, 0x90);
    const char text[] = "mbHitable";
    std::memcpy(data.data() + 16, text, sizeof text);
    const std::uintptr_t dataBase = 0x20000000, codeBase = 0x10000000;
    const std::uintptr_t stringAt = dataBase + 16;
    const std::uint8_t push[] = {
        0x68, static_cast<std::uint8_t>(stringAt), static_cast<std::uint8_t>(stringAt >> 8), static_cast<std::uint8_t>(stringAt >> 16),
        static_cast<std::uint8_t>(stringAt >> 24),  // push "mbHitable"
        0x90, 0x90,                                 // nop x2
        0x89, 0x35, 0x30, 0x00, 0x00, 0x20,         // mov [0x20000030], esi
        0x90,                                       // nop
        0x89, 0x1D, 0x34, 0x00, 0x00, 0x20};        // mov [0x20000034], ebx
    std::memcpy(code.data() + 0x15, push, sizeof push);
    const std::vector<Run> runs = {{code.data(), code.size(), codeBase, false}, {data.data(), data.size(), dataBase, false}};
    CHECK(PushedStringStore(runs, "mbHitable", Parse("89 1D"), 32) == 0x20000034u);
    // The first store of another kind (89 35) is passed over.
    CHECK(PushedStringStore(runs, "mbHitable", Parse("89 35"), 32) == 0x20000030u);
    // Out of the window, no store is found.
    CHECK(uht::test::Throws([&] { PushedStringStore(runs, "mbHitable", Parse("89 1D"), 8); }));
    // A string not in the image, or pushed nowhere.
    CHECK(uht::test::Throws([&] { PushedStringStore(runs, "mbMissing", Parse("89 1D"), 32); }));
    std::vector<std::uint8_t> noPush = code;
    noPush[0x15] = 0x90;
    const std::vector<Run> unpushed = {{noPush.data(), noPush.size(), codeBase, false}, {data.data(), data.size(), dataBase, false}};
    CHECK(uht::test::Throws([&] { PushedStringStore(unpushed, "mbHitable", Parse("89 1D"), 32); }));
    // Twice in the image is refused.
    std::vector<std::uint8_t> twice = data;
    std::memcpy(twice.data() + 40, text, sizeof text);
    const std::vector<Run> doubled = {{code.data(), code.size(), codeBase, false}, {twice.data(), twice.size(), dataBase, false}};
    CHECK(uht::test::Throws([&] { PushedStringStore(doubled, "mbHitable", Parse("89 1D"), 32); }));
    // The same second copy in a section the game writes is passed over.
    const std::vector<Run> written = {{code.data(), code.size(), codeBase, false}, {data.data(), data.size(), dataBase, false},
                                      {twice.data(), twice.size(), dataBase + 0x1000, true}};
    CHECK(StringOnce(written, "mbHitable") == stringAt);
    CHECK(PushedStringStore(written, "mbHitable", Parse("89 1D"), 32) == 0x20000034u);

    CHECK(FindAll(runs, Parse("89 ??")).size() == 2);

    // The render list's camera constants function, from its slot's name: the
    // registration, a function filling the slot that returns with ret 0x1C
    // and copies its second argument (found), one that pops 0x18 (passed over).
    {
        const std::uintptr_t slotCodeBase = 0x10000000, slotDataBase = 0x20000000;
        std::vector<std::uint8_t> slotCode(0x200, 0x90), slotData(64, 0);
        const char slotName[] = "viewProjection";
        std::memcpy(slotData.data() + 4, slotName, sizeof slotName);
        const std::uintptr_t nameAt = slotDataBase + 4, reserve = slotCodeBase + 0x180;
        const auto put = [&](std::vector<std::uint8_t>& c, std::size_t at, std::initializer_list<int> bytes) {
            for (const int v : bytes) c[at++] = static_cast<std::uint8_t>(v);
        };
        const auto call = [&](std::vector<std::uint8_t>& c, std::size_t at, std::uintptr_t to) {
            const std::uint32_t rel = static_cast<std::uint32_t>(to - (slotCodeBase + at + 5));
            put(c, at, {0xE8, static_cast<int>(rel & 0xFF), static_cast<int>((rel >> 8) & 0xFF), static_cast<int>((rel >> 16) & 0xFF),
                        static_cast<int>(rel >> 24)});  // call to
        };
        put(slotCode, 0x180, {0xC3,   // ret
                              0xCC});  // int3
        put(slotCode, 0x0A, {0x6A, 0x03});  // push 3
        put(slotCode, 0x0C, {0xBF, static_cast<int>(nameAt & 0xFF), static_cast<int>((nameAt >> 8) & 0xFF),
                             static_cast<int>((nameAt >> 16) & 0xFF), static_cast<int>(nameAt >> 24)});  // mov edi, name
        call(slotCode, 0x11, reserve);  // call reserve
        // A function: int3; push ebp; mov ebp, esp; then push 3, four nops, call
        // reserve, five nops, movaps [eax], xmm0. The nops stand for whatever
        // sits between the push, the call and the store.
        const auto function = [&](std::vector<std::uint8_t>& c, std::size_t at, int pops, bool copies) {
            put(c, at - 1, {0xCC,          // int3
                            0x55,          // push ebp
                            0x8B, 0xEC});  // mov ebp, esp
            put(c, at + 0x10, {0x6A, 0x03,               // push 3
                               0x90, 0x90, 0x90, 0x90});  // nop x4
            call(c, at + 0x16, reserve);  // call reserve
            put(c, at + 0x1B, {0x90, 0x90, 0x90, 0x90, 0x90,  // nop x5
                               0x0F, 0x29, 0x00});            // movaps [eax], xmm0
            if (copies)
                put(c, at + 0x30, {0x8B, 0x45, 0x0C,   // mov eax, [ebp + 0xC]
                                   0x0F, 0x28, 0x00});  // movaps xmm0, [eax]
            put(c, at + 0x50, {0xC2, pops, 0x00,  // ret pops
                               0xCC});            // int3
        };
        std::vector<std::uint8_t> one = slotCode;
        function(one, 0x40, 0x1C, true);
        function(one, 0xC0, 0x18, true);
        const auto Refused = [](const std::function<void()>& f, const char* needle) {
            try {
                f();
            } catch (const std::runtime_error& e) {
                if (std::string(e.what()).find(needle) != std::string::npos) return true;
                std::printf("  threw: %s\n", e.what());
            }
            return false;
        };
        const auto runsWith = [&](const std::vector<std::uint8_t>& c, const std::vector<std::uint8_t>& d) {
            return std::vector<Run>{{c.data(), c.size(), slotCodeBase, false}, {d.data(), d.size(), slotDataBase, false}};
        };
        const auto runsOf = [&](const std::vector<std::uint8_t>& c) { return runsWith(c, slotData); };
        CHECK(RenderViewFunction(runsOf(one), "viewProjection") == slotCodeBase + 0x40);
        CHECK(Refused([&] { RenderViewFunction(runsOf(one), "worldViewProj"); }, "0 times"));
        // The name twice in the game is refused.
        std::vector<std::uint8_t> named = slotData;
        std::memcpy(named.data() + 36, slotName, sizeof slotName);
        CHECK(Refused([&] { RenderViewFunction(runsWith(one, named), "viewProjection"); }, "2 times"));
        // A second fill in the same function counts it once.
        std::vector<std::uint8_t> refilled = one;
        put(refilled, 0x40 + 0x38, {0x6A, 0x03});        // push 3
        call(refilled, 0x40 + 0x3A, reserve);            // call reserve
        put(refilled, 0x40 + 0x3F, {0x0F, 0x29, 0x00});  // movaps [eax], xmm0
        CHECK(RenderViewFunction(runsOf(refilled), "viewProjection") == slotCodeBase + 0x40);
        // A fill-like call that leaves the run is not a fill.
        std::vector<std::uint8_t> outside = one;
        put(outside, 0x130, {0x6A, 0x03});        // push 3
        call(outside, 0x132, slotDataBase);       // call into data
        put(outside, 0x137, {0x0F, 0x29, 0x00});  // movaps [eax], xmm0
        CHECK(RenderViewFunction(runsOf(outside), "viewProjection") == slotCodeBase + 0x40);
        // A fill with no function start before it, or one past its function's
        // ret, is refused rather than passed over.
        std::vector<std::uint8_t> headless = one;
        put(headless, 0x3F, {0x90, 0x90, 0x90, 0x90});  // nop x4
        CHECK(Refused([&] { RenderViewFunction(runsOf(headless), "viewProjection"); }, "no function start"));
        std::vector<std::uint8_t> cut = one;
        put(cut, 0x45, {0xC3,   // ret
                        0xCC});  // int3
        CHECK(Refused([&] { RenderViewFunction(runsOf(cut), "viewProjection"); }, "lies in no function"));
        // Two such functions, or none that copies its second argument, are refused.
        std::vector<std::uint8_t> two = slotCode;
        function(two, 0x40, 0x1C, true);
        function(two, 0xC0, 0x1C, true);
        CHECK(Refused([&] { RenderViewFunction(runsOf(two), "viewProjection"); }, "2 functions"));
        std::vector<std::uint8_t> none = slotCode;
        function(none, 0x40, 0x1C, false);
        CHECK(Refused([&] { RenderViewFunction(runsOf(none), "viewProjection"); }, "0 functions"));
        // A fill that reserves through another function is refused.
        std::vector<std::uint8_t> split = one;
        put(split, 0x170, {0xC3,   // ret
                           0xCC});  // int3
        call(split, 0xC0 + 0x16, slotCodeBase + 0x170);  // call the ret
        CHECK(Refused([&] { RenderViewFunction(runsOf(split), "viewProjection"); }, "two functions"));
        {
            // A fill shape the game has written into its data is not a fill.
            std::vector<std::uint8_t> live(0x40, 0x90);
            put(live, 0x10, {0x6A, 0x03,                     // push 3
                             0xE8, 0x10, 0x00, 0x00, 0x00,   // call +0x10, in the same run
                             0x0F, 0x29, 0x00});             // movaps [eax], xmm0
            const std::vector<Run> withLive = {{one.data(), one.size(), slotCodeBase, false},
                                               {slotData.data(), slotData.size(), slotDataBase, false},
                                               {live.data(), live.size(), 0x30000000, true}};
            CHECK(RenderViewFunction(withLive, "viewProjection") == slotCodeBase + 0x40);
        }
        // A registration nowhere is refused.
        std::vector<std::uint8_t> unregistered = one;
        put(unregistered, 0x0C, {0x90});  // nop
        CHECK(Refused([&] { RenderViewFunction(runsOf(unregistered), "viewProjection"); }, "registers"));
    }

    CHECK(Parse("89 1d ?? 01") == Pattern({0x89, 0x1D, -1, 0x01}));
    CHECK(uht::test::Throws([] { Parse("89 1"); }));
    CHECK(uht::test::Throws([] { Parse("891D"); }));
    CHECK(uht::test::Throws([] { Parse("zz"); }));
    CHECK(uht::test::Throws([] { Parse(""); }));
}

// Code-shape recipes over a synthetic image: code at 0x10000000, read-only
// data at 0x20000000, data the game writes at 0x30000000, none from any game.
struct ShapeImage {
    static constexpr std::uintptr_t kCode = 0x10000000, kData = 0x20000000, kLive = 0x30000000;
    std::vector<std::uint8_t> code = std::vector<std::uint8_t>(0x400, 0x90), data = std::vector<std::uint8_t>(0x100, 0),
                              live = std::vector<std::uint8_t>(0x100, 0);
    std::vector<scan::Run> Runs() const {
        return {{code.data(), code.size(), kCode, false}, {data.data(), data.size(), kData, false}, {live.data(), live.size(), kLive, true}};
    }
    void Put(std::size_t at, std::initializer_list<int> bytes) {
        for (const int v : bytes) code[at++] = static_cast<std::uint8_t>(v);
    }
    void Put32(std::size_t at, std::uint32_t v) {
        for (int k = 0; k < 4; ++k) code[at + k] = static_cast<std::uint8_t>(v >> (8 * k));
    }
    void Pad(std::size_t from, std::size_t to) {
        for (std::size_t k = from; k < to; ++k) code[k] = 0xCC;
    }
    std::uint32_t String(std::size_t at, const char* text) {
        std::memcpy(data.data() + at, text, std::strlen(text) + 1);
        return static_cast<std::uint32_t>(kData + at);
    }
};

bool Refuses(const std::function<void()>& f, const char* needle) {
    try {
        f();
    } catch (const std::runtime_error& e) {
        if (std::string(e.what()).find(needle) != std::string::npos) return true;
        std::printf("  threw: %s\n", e.what());
    }
    return false;
}

void TestCodeShapeRecipes() {
    using namespace scan;
    using namespace gate_recipes;
    using namespace cull_recipes;
    constexpr std::uint32_t kFlag = 0x00012345;
    // The frustum record function: framed at 0x40, reads EDI and ECX, sets
    // the view flag from AL, ret 12. The launcher at 0x100 follows its ret and
    // padding, tests the flag, names the job, clears the flag.
    ShapeImage frustum;
    const std::uint32_t job = frustum.String(0x10, "FrustumTestJob");
    frustum.Pad(0x3C, 0x40);
    frustum.Put(0x40, {0x55});                // push ebp
    frustum.Put(0x41, {0x8B, 0xEC});          // mov ebp, esp
    frustum.Put(0x46, {0x0F, 0x28, 0x07});    // movaps xmm0, [edi]
    frustum.Put(0x60, {0x0F, 0x28, 0x01});    // movaps xmm0, [ecx]
    frustum.Put(0x80, {0x88, 0x84, 0x0B});    // mov [ebx + ecx + flag], al
    frustum.Put32(0x83, kFlag);
    frustum.Put(0x88, {0xC2, 0x0C, 0x00});    // ret 12
    frustum.Pad(0x8B, 0x100);
    frustum.Put(0x110, {0x80, 0xBC, 0x03});   // cmp byte ptr [ebx + eax + flag], 0
    frustum.Put32(0x113, kFlag);
    frustum.Put(0x117, {0x00});
    frustum.Put(0x130, {0xB9});               // mov ecx, job
    frustum.Put32(0x131, job);
    frustum.Put(0x140, {0xC6, 0x84, 0x03});   // mov byte ptr [ebx + eax + flag], 0
    frustum.Put32(0x143, kFlag);
    frustum.Put(0x147, {0x00});
    frustum.Put(0x160, {0xC2, 0x04, 0x00});   // ret 4
    frustum.Pad(0x163, 0x170);
    CHECK(FrustumRecordFunction(frustum.Runs(), "FrustumTestJob") == ShapeImage::kCode + 0x40);
    CHECK(Refuses([&] { FrustumRecordFunction(frustum.Runs(), "FrustumJob"); }, "0 times"));
    {
        ShapeImage twice = frustum;
        twice.String(0x40, "FrustumTestJob");
        CHECK(Refuses([&] { FrustumRecordFunction(twice.Runs(), "FrustumTestJob"); }, "2 times"));
    }
    {
        // What a game attached to late has written into its data: copies of
        // the job's name, a mov ecx naming the string, a store to the view
        // flag. None of it counts.
        ShapeImage late = frustum;
        const char name[] = "FrustumTestJob";
        for (const std::size_t at : {0x00, 0x20, 0x40}) std::memcpy(late.live.data() + at, name, sizeof name);
        const std::uint8_t named[] = {0xB9, static_cast<std::uint8_t>(job), static_cast<std::uint8_t>(job >> 8),
                                      static_cast<std::uint8_t>(job >> 16), static_cast<std::uint8_t>(job >> 24)};
        std::memcpy(late.live.data() + 0x80, named, sizeof named);
        const std::uint8_t store[] = {0x88, 0x84, 0x0B, static_cast<std::uint8_t>(kFlag), static_cast<std::uint8_t>(kFlag >> 8),
                                      static_cast<std::uint8_t>(kFlag >> 16), static_cast<std::uint8_t>(kFlag >> 24)};
        std::memcpy(late.live.data() + 0xA0, store, sizeof store);
        CHECK(StringOnce(late.Runs(), "FrustumTestJob") == job);
        CHECK(FrustumRecordFunction(late.Runs(), "FrustumTestJob") == ShapeImage::kCode + 0x40);
        const char written[] = "WrittenJob";
        std::memcpy(late.live.data() + 0xC0, written, sizeof written);
        CHECK(Refuses([&] { StringOnce(late.Runs(), "WrittenJob"); }, "0 times"));
    }
    {
        ShapeImage uncleared = frustum;
        uncleared.Put(0x140, {0x90, 0x90});  // nop x2
        CHECK(Refuses([&] { FrustumRecordFunction(uncleared.Runs(), "FrustumTestJob"); }, "0 view flags"));
    }
    {
        ShapeImage resets = frustum;
        resets.Put(0x200, {0x88, 0x84, 0x1E});  // mov [esi + ebx + flag], al
        resets.Put32(0x203, kFlag);
        CHECK(Refuses([&] { FrustumRecordFunction(resets.Runs(), "FrustumTestJob"); }, "2 stores"));
    }
    {
        ShapeImage pops = frustum;
        pops.Put(0x89, {0x08});
        CHECK(Refuses([&] { FrustumRecordFunction(pops.Runs(), "FrustumTestJob"); }, "not 12"));
    }
    {
        ShapeImage noEdi = frustum;
        noEdi.Put(0x46, {0x90, 0x90, 0x90});  // nop x3
        CHECK(Refuses([&] { FrustumRecordFunction(noEdi.Runs(), "FrustumTestJob"); }, "through EDI"));
        ShapeImage noEcx = frustum;
        noEcx.Put(0x60, {0x90, 0x90, 0x90});  // nop x3
        CHECK(Refuses([&] { FrustumRecordFunction(noEcx.Runs(), "FrustumTestJob"); }, "planes through ECX"));
    }
    {
        ShapeImage unframed = frustum;
        unframed.Put(0x40, {0x90});  // nop
        CHECK(Refuses([&] { FrustumRecordFunction(unframed.Runs(), "FrustumTestJob"); }, "no function start"));
    }
    {
        ShapeImage unpadded = frustum;
        unpadded.Put(0x88, {0x90, 0x90, 0x90});  // nop x3
        CHECK(Refuses([&] { FrustumRecordFunction(unpadded.Runs(), "FrustumTestJob"); }, "follows no function's end"));
    }
    {
        ShapeImage cut = frustum;
        cut.Put(0x70, {0xC3});  // ret
        cut.Put(0x71, {0xCC});  // int3
        CHECK(Refuses([&] { FrustumRecordFunction(cut.Runs(), "FrustumTestJob"); }, "lies in no function"));
    }

    // The flag word: bits 1 and 2 of one dword are set and cleared; another
    // is only set, a third takes two bits at once, a fourth lies outside the image.
    ShapeImage flags;
    const std::uint32_t word = ShapeImage::kData + 0x80, setOnly = ShapeImage::kData + 0x84, pair = ShapeImage::kData + 0x88;
    const auto orAnd = [&](ShapeImage& img, std::size_t at, std::uint32_t address, int bits) {
        img.Put(at, {0x83, 0x0D});  // or dword ptr [address], bits
        img.Put32(at + 2, address);
        img.Put(at + 6, {bits});
        img.Put(at + 7, {0x83, 0x25});  // and dword ptr [address], ~bits
        img.Put32(at + 9, address);
        img.Put(at + 13, {~bits & 0xFF});
    };
    orAnd(flags, 0x10, word, 1);
    orAnd(flags, 0x20, word, 2);
    flags.Put(0x30, {0x83, 0x0D});  // or dword ptr [setOnly], 4
    flags.Put32(0x32, setOnly);
    flags.Put(0x36, {0x04});
    orAnd(flags, 0x40, pair, 3);
    orAnd(flags, 0x50, 0x40000000, 1);
    const FlagWord found = SetAndClearedBits(flags.Runs(), 1);
    CHECK(found.address == word && found.bits == 3);
    CHECK(SetAndClearedBits(flags.Runs(), 3).address == word);
    // A mask naming a bit the code does not both set and clear is refused.
    CHECK(Refuses([&] { SetAndClearedBits(flags.Runs(), 4); }, "the mask 0x4"));
    {
        // or [x], 0x80 and and [x], 0x7F name the top 25 bits (the imm8 is
        // sign-extended), not bit 7.
        ShapeImage signExtended = flags;
        orAnd(signExtended, 0x60, setOnly, 0x80);
        CHECK(SetAndClearedBits(signExtended.Runs(), 1).address == word);
    }
    {
        ShapeImage two = flags;
        orAnd(two, 0x60, setOnly, 4);
        CHECK(Refuses([&] { SetAndClearedBits(two.Runs(), 1); }, "2 dwords"));
    }
    {
        ShapeImage none;
        CHECK(Refuses([&] { SetAndClearedBits(none.Runs(), 1); }, "0 dwords"));
    }
    {
        // An or and an and the game has written into its data are not code.
        ShapeImage written = flags;
        const std::uint32_t other = static_cast<std::uint32_t>(setOnly);
        const std::uint8_t bytes[] = {0x83, 0x0D, static_cast<std::uint8_t>(other), static_cast<std::uint8_t>(other >> 8),
                                      static_cast<std::uint8_t>(other >> 16), static_cast<std::uint8_t>(other >> 24), 0x04,
                                      0x83, 0x25, static_cast<std::uint8_t>(other), static_cast<std::uint8_t>(other >> 8),
                                      static_cast<std::uint8_t>(other >> 16), static_cast<std::uint8_t>(other >> 24), 0xFB};
        std::memcpy(written.live.data() + 0x10, bytes, sizeof bytes);
        CHECK(SetAndClearedBits(written.Runs(), 1).address == word);
    }

    // The value a function naming a string stores to: one absolute store to
    // data; a load of it and a store into the code's own run pass.
    ShapeImage store;
    const std::uint32_t event = store.String(0x10, "Event_Test"), value = ShapeImage::kData + 0x80;
    store.Pad(0x3C, 0x40);
    store.Put(0x40, {0x55});        // push ebp
    store.Put(0x41, {0x8B, 0xEC});  // mov ebp, esp
    store.Put(0x50, {0xBF});        // mov edi, event
    store.Put32(0x51, event);
    store.Put(0x60, {0x89, 0x0D});  // mov [value], ecx
    store.Put32(0x62, value);
    store.Put(0x70, {0x8B, 0x15});  // mov edx, [value]
    store.Put32(0x72, value);
    store.Put(0x80, {0x89, 0x1D});  // mov [code + 0x300], ebx
    store.Put32(0x82, ShapeImage::kCode + 0x300);
    store.Put(0x90, {0xC3});        // ret
    store.Put(0x91, {0xCC});        // int3
    CHECK(FunctionStore(store.Runs(), "Event_Test") == value);
    {
        ShapeImage two = store;
        two.Put(0x86, {0xA3});  // mov [value + 4], eax
        two.Put32(0x87, value + 4);
        CHECK(Refuses([&] { FunctionStore(two.Runs(), "Event_Test"); }, "2 values"));
    }
    {
        // mov [x], eax (A3, five bytes) right before the ret counts.
        ShapeImage last = store;
        last.Put(0x8B, {0xA3});  // mov [value + 4], eax
        last.Put32(0x8C, value + 4);
        CHECK(Refuses([&] { FunctionStore(last.Runs(), "Event_Test"); }, "2 values"));
    }
    {
        ShapeImage none = store;
        none.Put(0x60, {0x90});  // nop
        CHECK(Refuses([&] { FunctionStore(none.Runs(), "Event_Test"); }, "0 values"));
    }
    {
        // A store after the function's ret is another function's.
        ShapeImage after = store;
        after.Put(0x98, {0x89, 0x0D});  // mov [value + 8], ecx
        after.Put32(0x9A, value + 8);
        CHECK(FunctionStore(after.Runs(), "Event_Test") == value);
        after.Put(0x90, {0x90, 0x90});  // nop x2
        after.Put(0xA0, {0xC3});        // ret
        after.Put(0xA1, {0xCC});        // int3
        CHECK(Refuses([&] { FunctionStore(after.Runs(), "Event_Test"); }, "2 values"));
    }
    {
        ShapeImage named = store;
        named.Put(0x100, {0x68});  // push event
        named.Put32(0x101, event);
        CHECK(Refuses([&] { FunctionStore(named.Runs(), "Event_Test"); }, "name \"Event_Test\""));
    }

    // The class the function naming a string makes at the most places: it
    // calls the maker at 0x100 twice and the one at 0x140 once; each maker
    // calls one constructor, which sets one vtable (a table in the data whose
    // first entry is code).
    ShapeImage made;
    const std::uint32_t show = made.String(0x10, "Show_Event"), shown = ShapeImage::kData + 0x40, other = ShapeImage::kData + 0x60;
    const auto entry = [](ShapeImage& image, std::uint32_t table, std::uint32_t code) {
        for (int k = 0; k < 4; ++k) image.data[table - ShapeImage::kData + k] = static_cast<std::uint8_t>(code >> (8 * k));
    };
    entry(made, shown, ShapeImage::kCode + 0x380);
    entry(made, other, ShapeImage::kCode + 0x390);
    const auto call = [](ShapeImage& image, std::size_t at, std::size_t target) {
        image.Put(at, {0xE8});
        image.Put32(at + 1, static_cast<std::uint32_t>(target - (at + 5)));
    };
    const auto ends = [](ShapeImage& image, std::size_t at) { image.Put(at, {0xC3, 0xCC}); };  // ret; int3
    made.Pad(0x3C, 0x40);
    made.Put(0x40, {0x55, 0x8B, 0xEC});  // push ebp; mov ebp, esp
    made.Put(0x48, {0xBF});              // mov edi, show
    made.Put32(0x49, show);
    call(made, 0x50, 0x100);
    call(made, 0x58, 0x100);
    call(made, 0x60, 0x140);
    ends(made, 0x70);
    call(made, 0x100, 0x180);
    ends(made, 0x105);
    call(made, 0x140, 0x1C0);
    ends(made, 0x145);
    made.Put(0x180, {0xC7, 0x01});  // mov dword ptr [ecx], shown
    made.Put32(0x182, shown);
    ends(made, 0x186);
    made.Put(0x1C0, {0xC7, 0x06});  // mov dword ptr [esi], other
    made.Put32(0x1C2, other);
    ends(made, 0x1C6);
    const MadeClass showcase = MostMadeClass(made.Runs(), "Show_Event");
    CHECK(showcase.vtable == shown);
    CHECK(showcase.counted.find("0x20000040 2x, 0x20000060 1x") != std::string::npos);
    {
        ShapeImage tie = made;
        tie.Put(0x58, {0x90, 0x90, 0x90, 0x90, 0x90});
        CHECK(Refuses([&] { MostMadeClass(tie.Runs(), "Show_Event"); }, "at more places than every other"));
    }
    {
        // Two makers of one class count together.
        ShapeImage twoMakers = made;
        twoMakers.Put(0x58, {0x90, 0x90, 0x90, 0x90, 0x90});
        call(twoMakers, 0x68, 0x1E0);
        call(twoMakers, 0x1E0, 0x180);
        ends(twoMakers, 0x1E5);
        CHECK(MostMadeClass(twoMakers.Runs(), "Show_Event").vtable == shown);
    }
    {
        // A maker that calls two constructors makes no one class.
        ShapeImage two = made;
        call(two, 0x105, 0x1C0);
        ends(two, 0x10A);
        CHECK(MostMadeClass(two.Runs(), "Show_Event").vtable == other);
    }
    {
        // A function that sets two vtables is no constructor.
        ShapeImage twoTables = made;
        twoTables.Put(0x186, {0xC7, 0x03});  // mov dword ptr [ebx], other
        twoTables.Put32(0x188, other);
        ends(twoTables, 0x18C);
        CHECK(MostMadeClass(twoTables.Runs(), "Show_Event").vtable == other);
    }
    {
        // A helper called three times that stores a pointer to data, not to a
        // table of code, makes nothing.
        ShapeImage helper = made;
        call(helper, 0x78, 0x200);
        ends(helper, 0x70 + 0x20);
        helper.Put(0x70, {0x90, 0x90});
        call(helper, 0x7D, 0x200);
        call(helper, 0x82, 0x200);
        call(helper, 0x200, 0x240);
        ends(helper, 0x205);
        helper.Put(0x240, {0xC7, 0x07});  // mov dword ptr [edi], data + 0x80
        helper.Put32(0x242, ShapeImage::kData + 0x80);
        ends(helper, 0x246);
        CHECK(MostMadeClass(helper.Runs(), "Show_Event").vtable == shown);
    }
    {
        // A switch's jump table after the ret ends the function: the calls
        // of the unframed function after its padding do not count.
        ShapeImage table = made;
        table.Put(0x70, {0xC2, 0x04, 0x00});  // ret 4
        table.Put32(0x73, ShapeImage::kCode + 0x50);
        table.Put32(0x77, ShapeImage::kCode + 0x58);
        table.Pad(0x7B, 0x80);
        call(table, 0x80, 0x140);
        call(table, 0x85, 0x140);
        call(table, 0x8A, 0x140);
        ends(table, 0x8F);
        CHECK(MostMadeClass(table.Runs(), "Show_Event").vtable == shown);
    }
    {
        // A vtable in the code's own section is none.
        ShapeImage inCode = made;
        inCode.Put32(0x182, ShapeImage::kCode + 0x300);
        inCode.Put32(0x1C2, ShapeImage::kCode + 0x304);
        CHECK(Refuses([&] { MostMadeClass(inCode.Runs(), "Show_Event"); }, "classes made: none"));
    }
    {
        ShapeImage outside = made;
        outside.Put(0x300, {0x68});  // push show
        outside.Put32(0x301, show);
        CHECK(Refuses([&] { MostMadeClass(outside.Runs(), "Show_Event"); }, "outside the function"));
    }
    CHECK(Refuses([&] { MostMadeClass(made.Runs(), "No_Event"); }, "0 times"));
}

void TestMainCamera() {
    const double eye[3] = {3, 1.5, -7}, at[3] = {5, 0, 4}, closeBy[3] = {3, 1.5, -5};
    float world[16], car[16], cube[16], other[16], stretched[16];
    Packed(world, 30.0, eye, 1.0, at, 1.815, 2.42);
    Packed(car, 30.0, eye, 1.0, closeBy, 1.815, 2.42);
    // The reflection cubemap's camera: square, w -1.
    Packed(cube, 0.0, eye, 1.0, at, 1.0, 1.0);
    cube[12] = -1.00267f, cube[13] = -0.200267f, cube[14] = -1.0f;
    // Another camera with the same depth constants and other scales.
    Packed(other, 0.0, eye, 1.0, at, 3.0, 4.0);
    // An object scaled 2 along the view's up while the camera is level: its
    // rows stay orthogonal and read a y scale twice the camera's.
    Packed(stretched, 0.0, eye, 1.0, at, 1.815, 2.42);
    for (int c = 0; c < 3; ++c) stretched[4 + c] *= 2.0f;
    projection::MainCamera m;
    CHECK(!m.Valid() && !m.Draws(world, true, 1.815, 2.42));
    // A frame where the other camera and the cubemap are drawn first: the main
    // view's many uploads still win.
    double sx = 0, sy = 0;
    for (const float* u : {cube, other, other, world, car, world, car, stretched})
        if (projection::PackedScales(u, sx, sy)) m.Tally(u, sx, sy);
    m.EndFrame();
    CHECK(m.Valid() && Near(m.Sx(), 1.815, 1e-4) && Near(m.Sy(), 2.42, 1e-4));
    CHECK(projection::PackedScales(world, sx, sy) && m.Draws(world, true, sx, sy));
    CHECK(projection::PackedScales(other, sx, sy) && !m.Draws(other, true, sx, sy));
    CHECK(!m.Draws(cube, true, 1.0, 1.0));
    // An unreadable object with the main view's depth constants is drawn by it.
    CHECK(m.Draws(world, false, 0, 0));
    // A frame with no packed upload (a menu) leaves no main camera.
    m.EndFrame();
    CHECK(!m.Valid());
    // A w -1 camera is never the main one, however many uploads it has.
    float flipped[16];
    std::memcpy(flipped, world, sizeof flipped);
    flipped[14] = -1.0f;
    for (int i = 0; i < 5; ++i) m.Tally(flipped, 1.815, 2.42);
    m.EndFrame();
    CHECK(!m.Valid());
}

std::string ReadAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(needle) != std::string::npos) return true;
        std::printf("  threw: %s\n", e.what());
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"criterion\"\nanticheat = []\n";

void TestProfiles() {
    CHECK(profile::Parse(kGame, "test.toml").name == "X");
    CHECK(ThrowsWith(kGame + "[collision]\nenabled = true\n", "no world query"));
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "path into the game"));
    CHECK(ThrowsWith(kGame + "[view]\nmodes = [\"x\"]\n", "modes"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "criterion"));
    const std::string path = std::string(UHT_CRITERION_PROFILES) + "/BurnoutParadise.toml";
    const profile::Profile p = profile::Parse(ReadAll(path), path);
    CHECK(p.name == "Burnout Paradise: The Ultimate Box");
    CHECK(p.exes.size() == 1 && p.exes[0] == "BurnoutParadise.exe");
    CHECK(p.worldSpaceYaw && !*p.worldSpaceYaw);
    CHECK(!p.position.horizon);
    CHECK(p.anticheat && p.anticheat->empty());
    CHECK(p.cameraConstants.size() == 8);
    const auto named = [&](const char* name) {
        for (const profile::CameraConstant& c : p.cameraConstants)
            if (c.name == name) return &c;
        return static_cast<const profile::CameraConstant*>(nullptr);
    };
    const profile::CameraConstant* inverse = named("g_invVPNoTranslation");
    CHECK(inverse && inverse->shader == profile::CameraConstant::Shader::kPixel && inverse->layout == projection::Layout::kColumns &&
          inverse->maps == profile::CameraConstant::Maps::kFromClip);
    const profile::CameraConstant* sky = named("worldViewProj");
    CHECK(sky && sky->shader == profile::CameraConstant::Shader::kVertex && sky->layout == projection::Layout::kRows &&
          sky->maps == profile::CameraConstant::Maps::kIntoClip);
    const profile::CameraConstant* headlight = named("g_clipToHeadlight");
    CHECK(headlight && headlight->maps == profile::CameraConstant::Maps::kFromMainClip);
    // No first person of the backend's: the profile says why the game goes without it.
    const auto fpAbsent = p.absent.find("first-person");
    CHECK(fpAbsent != p.absent.end() && fpAbsent->second.find("owner's ruling 2026-11-07") != std::string::npos);
    CHECK(profile::Parse(kGame + "[absent]\nfirst-person = \"why\"\n", "test.toml").absent.at("first-person") == "why");
    CHECK(ThrowsWith(kGame + "[absent]\nfirst-person = \"\"\n", "must say why"));
    CHECK(ThrowsWith(kGame + "[absent]\nhead = \"no body\"\n", "not a feature [absent] can name"));
    CHECK(profile::Parse(kGame + "[absent]\nads = \"a car has no sights\"\n", "test.toml").adsAbsent == "a car has no sights");
    CHECK(ThrowsWith(kGame + "[first_person]\ncar_eye = [0.0, 0.62, 0.1]\n", "first_person"));

    const std::string entry = "[[camera_constant]]\nname = \"m\"\nshader = \"vertex\"\nlayout = \"rows\"\nmaps = \"into_clip\"\n";
    CHECK(profile::Parse(kGame + entry, "test.toml").cameraConstants.size() == 1);
    CHECK(ThrowsWith(kGame + entry + entry, "named twice"));
    CHECK(ThrowsWith(kGame + "[[camera_constant]]\nshader = \"vertex\"\nlayout = \"rows\"\nmaps = \"into_clip\"\n", "needs a name"));
    CHECK(ThrowsWith(kGame + "[[camera_constant]]\nname = \"m\"\nshader = \"hull\"\nlayout = \"rows\"\nmaps = \"into_clip\"\n", "shader"));
    CHECK(ThrowsWith(kGame + "[[camera_constant]]\nname = \"m\"\nshader = \"pixel\"\nmaps = \"into_clip\"\n", "layout"));
    CHECK(ThrowsWith(kGame + "[[camera_constant]]\nname = \"m\"\nshader = \"pixel\"\nlayout = \"rows\"\nmaps = \"sideways\"\n", "maps"));
    CHECK(ThrowsWith(kGame + entry + "colour = 1\n", "colour"));

    // The Burnout profile's gates.
    CHECK(p.gateValues.size() == 3);
    for (const profile::GateValue& v : p.gateValues) CHECK(v.gates && !v.why.empty());
    // In the order of their names.
    if (p.gateValues.size() == 3) {
        CHECK(p.gateValues[0].name == "idle_camera" && p.gateValues[0].recipe == profile::GateValue::Recipe::kFunctionStore &&
              p.gateValues[0].text == "Event_Win(50)" && p.gateValues[0].objectMadeBy == "Picture_Effect");
        CHECK(p.gateValues[1].name == "menu" && p.gateValues[1].recipe == profile::GateValue::Recipe::kPushedStringStore &&
              p.gateValues[1].text == "mbHitable" && p.gateValues[1].window == 32 && p.gateValues[1].mask == 0xFFFFFFFFu &&
              p.gateValues[1].objectMadeBy.empty());
        CHECK(p.gateValues[2].name == "menu_blur" && p.gateValues[2].recipe == profile::GateValue::Recipe::kFlagWord &&
              p.gateValues[2].mask == 1 && p.gateValues[2].objectMadeBy.empty());
    }
    const std::string value = "[values.m]\nrecipe = \"function_store\"\nwhy = \"w\"\nstring = \"s\"\n";
    const profile::Profile logged = profile::Parse(kGame + "[gates]\nm = false\n" + value, "test.toml");
    CHECK(logged.gateValues.size() == 1 && !logged.gateValues[0].gates);
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n", "no [values.m]"));
    CHECK(ThrowsWith(kGame + value, "named in no [gates]"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = 1\n" + value, "true or false"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n" + value + "colour = 1\n", "colour"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n[values.m]\nrecipe = \"function_store\"\nwhy = \"w\"\n", "needs string"));
    const profile::Profile objectNamed = profile::Parse(kGame + "[gates]\nm = true\n" + value + "object_made_by = \"e\"\n", "test.toml");
    CHECK(objectNamed.gateValues.size() == 1 && objectNamed.gateValues[0].objectMadeBy == "e");
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n" + value + "object_made_by = \"e\"\nmask = 1\n", "takes no mask"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n" + value + "object_made_by = \"\"\n", "object_made_by"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n" + value + "object_made_by = 0x2D0\n", "object_made_by"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n" + value + "object_tag = 0x2D0\n", "object_tag"));
    const std::string flagWord = "[values.m]\nrecipe = \"flag_word\"\nwhy = \"w\"\n";
    const profile::Profile flagged = profile::Parse(kGame + "[gates]\nm = true\n" + flagWord + "mask = 4\n", "test.toml");
    CHECK(flagged.gateValues.size() == 1 && flagged.gateValues[0].recipe == profile::GateValue::Recipe::kFlagWord &&
          flagged.gateValues[0].mask == 4);
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n" + flagWord, "needs mask"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n" + flagWord + "mask = 1\nstring = \"s\"\n", "string"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n[values.m]\nrecipe = \"code\"\nwhy = \"w\"\n",
                     "pushed_string_store, flag_word and function_store"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n[values.m]\nrecipe = \"function_store\"\nstring = \"s\"\n", "needs why"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n[values.m]\nrecipe = \"pushed_string_store\"\nwhy = \"w\"\nstring = \"s\"\nstore = \"89 1D\"\n",
                     "needs window"));
    CHECK(ThrowsWith(kGame + "[gates]\nm = true\n[values.m]\nrecipe = \"pushed_string_store\"\nwhy = \"w\"\nstring = \"s\"\nstore = \"891D\"\nwindow = 32\n",
                     "store"));
}

// A rotation by yaw, pitch and roll (degrees) about y, x and z, then a reflection of x when `mirrored`
// (a left-handed view frame in a right-handed world: its right is the world's left).
rigid::Rigid Pose(double yaw, double pitch, double roll, double x, double y, double z, bool mirrored = false) {
    const double a = yaw * 3.14159265358979323846 / 180, b = pitch * 3.14159265358979323846 / 180, c = roll * 3.14159265358979323846 / 180;
    rigid::Rigid ry, rx, rz;
    const double ryv[9] = {std::cos(a), 0, std::sin(a), 0, 1, 0, -std::sin(a), 0, std::cos(a)};
    const double rxv[9] = {1, 0, 0, 0, std::cos(b), -std::sin(b), 0, std::sin(b), std::cos(b)};
    const double rzv[9] = {std::cos(c), -std::sin(c), 0, std::sin(c), std::cos(c), 0, 0, 0, 1};
    std::memcpy(ry.r, ryv, sizeof ryv);
    std::memcpy(rx.r, rxv, sizeof rxv);
    std::memcpy(rz.r, rzv, sizeof rzv);
    rigid::Rigid out = rigid::Compose(ry, rigid::Compose(rx, rz));
    if (mirrored)
        for (int i = 0; i < 3; ++i) out.r[i * 3] = -out.r[i * 3];
    out.t[0] = x;
    out.t[1] = y;
    out.t[2] = z;
    return out;
}

bool Same(const rigid::Rigid& a, const rigid::Rigid& b, double tol = 1e-6) {
    for (int i = 0; i < 9; ++i)
        if (!Near(a.r[i], b.r[i], tol)) return false;
    for (int i = 0; i < 3; ++i)
        if (!Near(a.t[i], b.t[i], tol)) return false;
    return true;
}

// The game's packed ViewProjectionModified of `view` (world to view), scales sx, sy.
void Packed(const rigid::Rigid& view, double sx, double sy, float p[16]) {
    const double d[3] = {sx, sy, 1};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) p[r * 4 + c] = static_cast<float>(view.r[r * 3 + c] * d[r]);
        p[r * 4 + 3] = static_cast<float>(view.t[r] * d[r]);
    }
    p[12] = 1.00002f;
    p[13] = -0.200002f;
    p[14] = 1.0f;
    p[15] = 0.0f;
}

void TestRigidMath() {
    // A world packed and moved by a rigid transform t (view to a new view),
    // both handednesses: posing the packed camera with t's row matrix gives
    // the new view, and the camera reads back from the packed constant.
    for (const bool mirrored : {false, true}) {
        const rigid::Rigid view = rigid::Inverse(Pose(70, 3, -12, 120.0, 4.0, -300.0, mirrored));
        const rigid::Rigid t = Pose(25, -8, 4, 0.3, -0.1, 0.2);
        CHECK(Same(rigid::Compose(rigid::Inverse(t), t), rigid::Rigid{}, 1e-9));
        float packed[16], h[16], posed[16], expected[16];
        Packed(view, 1.815, 2.420, packed);
        rigid::ToRowMatrix(t, h);
        CHECK(Same(rigid::FromRowMatrix(h), t, 1e-6));
        projection::PosePacked(h, packed, 1.815, 2.420, posed);
        Packed(rigid::Compose(t, view), 1.815, 2.420, expected);
        bool equal = true;
        for (int i = 0; i < 16; ++i) equal = equal && Near(posed[i], expected[i], 2e-3);
        CHECK(equal);
        rigid::Rigid read;
        CHECK(rigid::FromPacked(packed, 1.815, 2.420, read) && Same(read, view, 1e-3));
    }
    float broken[16];
    Packed(Pose(0, 0, 0, 0, 0, 0), 1.0, 1.0, broken);
    broken[0] = std::nanf("");
    rigid::Rigid read;
    CHECK(!rigid::FromPacked(broken, 1.0, 1.0, read));
}

// A frustum record as the game hands its frustum test (frustum.h): a camera at
// `eye` turned `yawDeg` about world up, scales sx, sy, depth a, b, near and
// far, planes laid out by component with n . p - d <= 0 inside.
struct Record {
    float vp[16];
    float planes[32];
};

Record MakeRecord(double yawDeg, const double eye[3], double sx, double sy, double a, double b, double nearM, double farM) {
    const double r = yawDeg * 3.14159265358979323846 / 180.0;
    const double right[3] = {std::cos(r), 0, -std::sin(r)}, up[3] = {0, 1, 0}, depth[3] = {std::sin(r), 0, std::cos(r)};
    Record rec{};
    const auto dot = [](const double* u, const double* v) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]; };
    for (int k = 0; k < 3; ++k) {
        rec.vp[k * 4 + 0] = static_cast<float>(sx * right[k]);
        rec.vp[k * 4 + 1] = static_cast<float>(sy * up[k]);
        rec.vp[k * 4 + 2] = static_cast<float>(a * depth[k]);
        rec.vp[k * 4 + 3] = static_cast<float>(depth[k]);
    }
    rec.vp[12] = static_cast<float>(-sx * dot(right, eye));
    rec.vp[13] = static_cast<float>(-sy * dot(up, eye));
    rec.vp[15] = static_cast<float>(-dot(depth, eye));
    rec.vp[14] = static_cast<float>(a * -dot(depth, eye) + b);
    const auto side = [&](int i, const double* axis, double scale, double sign) {
        double n[3];
        for (int k = 0; k < 3; ++k) n[k] = sign * scale * axis[k] - depth[k];
        const double length = std::sqrt(dot(n, n));
        for (double& v : n) v /= length;
        frustum::SetPlane(rec.planes, 0, i, n, dot(n, eye));
    };
    side(0, right, sx, -1);
    side(1, right, sx, 1);
    side(2, up, sy, 1);
    side(3, up, sy, -1);
    double away[3];
    for (int k = 0; k < 3; ++k) away[k] = -depth[k];
    for (int i = 0; i < 4; i += 2) {
        frustum::SetPlane(rec.planes, 4, i, depth, dot(depth, eye) + farM);
        frustum::SetPlane(rec.planes, 4, i + 1, away, -dot(depth, eye) - nearM);
    }
    return rec;
}

// Whether world point p is inside all of a record's planes.
bool Inside(const float planes[32], const double p[3]) {
    for (int row = 0; row < 8; row += 4)
        for (int i = 0; i < 4; ++i) {
            double n[3], d;
            frustum::PlaneAt(planes, row, i, n, d);
            if (n[0] * p[0] + n[1] * p[1] + n[2] * p[2] - d > 1e-3) return false;
        }
    return true;
}

constexpr double kDeg = 3.14159265358979323846 / 180.0;

// A point `metres` from `from`, `yawDeg` about world up (0 along +z) and `pitchDeg` up.
void Toward(const double from[3], double yawDeg, double pitchDeg, double metres, double p[3]) {
    p[0] = from[0] + metres * std::sin(yawDeg * kDeg) * std::cos(pitchDeg * kDeg);
    p[1] = from[1] + metres * std::sin(pitchDeg * kDeg);
    p[2] = from[2] + metres * std::cos(yawDeg * kDeg) * std::cos(pitchDeg * kDeg);
}

// The game widens its view as the car gathers speed (about 90 to 95 degrees,
// measured 2026-11-07). The head posed on a camera with last frame's scales
// is off by that share of the camera's distance from the world's origin,
// metres in the city; posed with the camera's own scales it is where it is.
void TestSpeedWidening() {
    const auto scales = [](double fovDeg, double& sx, double& sy) {
        sx = 1.0 / std::tan(fovDeg * kDeg / 2.0);
        sy = sx * 16.0 / 9.0;
    };
    double sx = 0, sy = 0, fx = 0, fy = 0;
    scales(90.4, sx, sy);
    scales(91.0, fx, fy);
    const rigid::Rigid view = Pose(0, 0, 0, -3008.0, 2.5, 2003.0);
    float fast[16], h[16], expected[16], own[16], stale[16];
    Packed(view, fx, fy, fast);
    projection::PackedHead({}, Rot{0, 30, 0}, 1.0, h);
    Packed(rigid::Compose(rigid::FromRowMatrix(h), view), fx, fy, expected);
    projection::PosePacked(h, fast, fx, fy, own);
    projection::PosePacked(h, fast, sx, sy, stale);
    double ownOff = 0, staleOff = 0;
    for (int i = 0; i < 12; ++i) {
        ownOff = std::max(ownOff, std::fabs(static_cast<double>(own[i]) - expected[i]));
        staleOff = std::max(staleOff, std::fabs(static_cast<double>(stale[i]) - expected[i]));
    }
    CHECK(ownOff < 0.05);
    CHECK(staleOff > 1.0);
}

void TestCull() {
    // The main view's record as the game handed it (Steam build 3645,
    // 2026-11-07, frame 8400): a 39 degree camera of the intro's.
    const float vp[16] = {0.603186f, -2.79631f, -0.799291f, -0.799267f, 0.516451f, 4.12157f, -0.531064f, -0.531048f,
                          -2.6883f,  0.164377f, -0.281363f, -0.281355f, -7206.36f, 8699.1f,  1826.12f,  1826.36f};
    const float planes[32] = {0.0658837f, -0.392911f, 0.471229f, 0.707416f, 0.00490436f, 0.915385f, 0.351963f, -0.706422f,
                              0.997815f,  0.087696f,  -0.808743f, 0.0230151f, -1807.7f,   -1352.19f, 3035.03f,  2070.85f,
                              -0.799267f, 0.799267f,  -0.799267f, 0.799267f,  -0.531048f, 0.531048f, -0.531048f, 0.531048f,
                              -0.281355f, 0.281355f,  -0.281355f, 0.281355f,  8173.64f,   1826.21f,  8173.64f,  1826.21f};
    double sx = 0, sy = 0;
    CHECK(frustum::IsMainView(vp, 1.00003, -0.300005, sx, sy) && Near(sx, 2.80, 0.01) && Near(sy / sx, 16.0 / 9.0, 1e-3));
    // Another camera's depth constants, or a square face, is not the main view.
    double ox = 0, oy = 0;
    CHECK(!frustum::IsMainView(vp, 1.00267, -0.200267, ox, oy));
    const float face[16] = {0, 0, -1.00267f, -1, 0, 1, 0, 0, -1, 0, 0, 0, -2011.46f, 2.8f, 2994.66f, 2986.89f};
    CHECK(!frustum::IsMainView(face, 1.00267, -0.200267, ox, oy));
    const float shadow[16] = {0.01f, 0, 0, 0, 0, 0.0178f, 0, 0, 0, 0, 0.0005f, 0, -30.0f, 20.0f, 0.5f, 1};
    CHECK(!frustum::IsMainView(shadow, 1.00003, -0.300005, ox, oy));
    // Its side planes pass through its eye, as read from its matrix.
    rigid::Rigid view;
    CHECK(frustum::ViewOf(vp, sx, sy, view));
    const rigid::Rigid camera = rigid::Inverse(view);
    for (int i = 0; i < 4; ++i) {
        double n[3], d;
        frustum::PlaneAt(planes, 0, i, n, d);
        CHECK(Near(rigid::Dot3(n, camera.t) - d, 0.0, 0.05));
    }
    // With no pose and no margin the record comes back as it went.
    float identity[16] = {};
    for (int i = 0; i < 16; i += 5) identity[i] = 1.0f;
    float vpOut[16], planesOut[32];
    CHECK(frustum::OntoDrawnView(vp, planes, sx, sy, identity, 0.0, vpOut, planesOut));
    for (int i = 0; i < 16; ++i) CHECK(Near(vpOut[i], vp[i], 2e-3 * (1.0 + std::fabs(vp[i]))));
    for (int i = 0; i < 32; ++i) CHECK(Near(planesOut[i], planes[i], 2e-3 * (1.0 + std::fabs(planes[i]))));

    // A 90 degree camera far out in the world, as in the city.
    const double eye[3] = {3008.0, -2.5, -2003.0};
    const Record rec = MakeRecord(20.0, eye, 1.0, 16.0 / 9.0, 1.00003, -0.300005, 0.15, 10000.0);
    CHECK(frustum::IsMainView(rec.vp, 1.00003, -0.300005, sx, sy) && Near(sx, 1.0, 1e-4));
    double p[3];
    Toward(eye, 20.0 + 30.0, 0, 50.0, p);
    CHECK(Inside(rec.planes, p));
    Toward(eye, 20.0 + 60.0, 0, 50.0, p);
    CHECK(!Inside(rec.planes, p));

    // The head turned 40 degrees right: what lies 60 degrees right of the
    // game's view is drawn, so it is kept; what lies 30 degrees left of the
    // game's view is out of the drawn one.
    float head[16];
    projection::PackedHead({}, Rot{0, 40, 0}, 1.0, head);
    CHECK(frustum::OntoDrawnView(rec.vp, rec.planes, sx, sy, head, 0.0, vpOut, planesOut));
    Toward(eye, 20.0 + 60.0, 0, 50.0, p);
    CHECK(Inside(planesOut, p));
    Toward(eye, 20.0 - 30.0, 0, 50.0, p);
    CHECK(!Inside(planesOut, p));
    // The drawn view's middle is the middle of the moved matrix's clip.
    Toward(eye, 20.0 + 40.0, 0, 50.0, p);
    double clip[4] = {};
    for (int c = 0; c < 4; ++c) clip[c] = p[0] * vpOut[c] + p[1] * vpOut[4 + c] + p[2] * vpOut[8 + c] + vpOut[12 + c];
    CHECK(clip[3] > 0 && Near(clip[0] / clip[3], 0.0, 1e-3) && Near(clip[1] / clip[3], 0.0, 1e-3));

    // The margin opens the sides: 3 degrees past the drawn view's edge is
    // culled without it and kept with 8.
    Toward(eye, 20.0 + 40.0 + 45.0 + 3.0, 0, 50.0, p);
    CHECK(!Inside(planesOut, p));
    CHECK(frustum::OntoDrawnView(rec.vp, rec.planes, sx, sy, head, 8.0, vpOut, planesOut));
    CHECK(Inside(planesOut, p));
    // Up and down too, by the vertical half angle.
    const double halfY = std::atan(9.0 / 16.0) / kDeg;
    Toward(eye, 20.0 + 40.0, halfY + 3.0, 50.0, p);
    CHECK(Inside(planesOut, p));
    Toward(eye, 20.0 + 40.0, halfY + 12.0, 50.0, p);
    CHECK(!Inside(planesOut, p));

    // A lean moves the planes with the eye: leaned 2 m right, a point half a
    // metre ahead of the game's eye and 1 m to its left is in the game's view
    // and out of the drawn one.
    float lean[16];
    projection::PackedHead({0, 200, 0}, Rot{}, 1.0, lean);
    CHECK(frustum::OntoDrawnView(rec.vp, rec.planes, sx, sy, lean, 0.0, vpOut, planesOut));
    Toward(eye, 20.0, 0, 0.5, p);
    double left[3];
    Toward(p, 20.0 - 90.0, 0, 0.4, left);
    CHECK(Inside(rec.planes, left));
    CHECK(!Inside(planesOut, left));
    // The render list's matrix moved alone: with no margin it is the moved
    // record's matrix; with one, a point just past the drawn view's edge
    // projects inside clip and the drawn view's middle stays in the middle.
    float head40[16], recordVp[16], recordPlanes[32], alone[16];
    projection::PackedHead({}, Rot{0, 40, 0}, 1.0, head40);
    CHECK(frustum::OntoDrawnView(rec.vp, rec.planes, sx, sy, head40, 0.0, recordVp, recordPlanes));
    CHECK(frustum::DrawnWidenedMatrix(rec.vp, sx, sy, head40, 0.0, alone));
    for (int i = 0; i < 16; ++i) CHECK(Near(alone[i], recordVp[i], 1e-3 * (1.0 + std::fabs(recordVp[i]))));
    const auto ndc = [](const float m[16], const double q[3], double& x, double& y) {
        double c[4];
        for (int k = 0; k < 4; ++k) c[k] = q[0] * m[k] + q[1] * m[4 + k] + q[2] * m[8 + k] + m[12 + k];
        x = c[0] / c[3];
        y = c[1] / c[3];
        return c[3] > 0;
    };
    double x = 0, y = 0;
    Toward(eye, 20.0 + 40.0 + 45.0 + 3.0, 0, 50.0, p);
    CHECK(ndc(alone, p, x, y) && x > 1.0);
    CHECK(frustum::DrawnWidenedMatrix(rec.vp, sx, sy, head40, 8.0, alone));
    CHECK(ndc(alone, p, x, y) && x < 1.0 && x > 0.8);
    Toward(eye, 20.0 + 40.0 + 45.0 + 12.0, 0, 50.0, p);
    CHECK(ndc(alone, p, x, y) && x > 1.0);
    Toward(eye, 20.0 + 40.0, 0, 50.0, p);
    CHECK(ndc(alone, p, x, y) && Near(x, 0.0, 1e-3) && Near(y, 0.0, 1e-3));
    // Its depth is the game's, and its x scale is the 8 degree wider view's.
    double md[16], ax = 0, ay = 0, aa = 0, ab = 0;
    for (int i = 0; i < 16; ++i) md[i] = alone[i];
    CHECK(projection::IntoClipShape(md, ax, ay, aa, ab) && Near(aa, 1.00003, 1e-4) && Near(ab, -0.300005, 1e-3));
    CHECK(Near(ax, std::tan(45.0 * kDeg) / std::tan(53.0 * kDeg), 1e-3));
    CHECK(Near(ay, (16.0 / 9.0) * std::tan(halfY * kDeg) / std::tan((halfY + 8.0) * kDeg), 1e-3));
    // A lean moves its eye as it moves the record's.
    float leaned[16];
    CHECK(frustum::OntoDrawnView(rec.vp, rec.planes, sx, sy, lean, 0.0, recordVp, recordPlanes));
    CHECK(frustum::DrawnWidenedMatrix(rec.vp, sx, sy, lean, 0.0, leaned));
    for (int i = 0; i < 16; ++i) CHECK(Near(leaned[i], recordVp[i], 1e-3 * (1.0 + std::fabs(recordVp[i]))));
    float unreadable[16];
    std::copy(rec.vp, rec.vp + 16, unreadable);
    unreadable[5] = std::nanf("");
    float untouched[16] = {};
    CHECK(!frustum::DrawnWidenedMatrix(unreadable, sx, sy, head40, 8.0, untouched) && untouched[0] == 0.0f);
    // An unreadable record is not taken for the main view.
    float broken[16];
    std::copy(rec.vp, rec.vp + 16, broken);
    broken[0] = std::nanf("");
    CHECK(!frustum::IsMainView(broken, 1.00003, -0.300005, ox, oy));

    // The profile's [cull].
    const std::string path = std::string(UHT_CRITERION_PROFILES) + "/BurnoutParadise.toml";
    const profile::Profile bp = profile::Parse(ReadAll(path), path);
    CHECK(bp.cull && bp.cull->frustumJob == "FrustumTestJob" && bp.cull->renderView == "viewProjection" && Near(bp.cull->widenDeg, 8.0));
    CHECK(!profile::Parse(kGame, "test.toml").cull);
    const std::string renderView = "render_view = \"viewProjection\"\n", frustumJob = "frustum_job = \"FrustumTestJob\"\n";
    CHECK(ThrowsWith(kGame + "[cull]\n" + renderView + "widen_deg = 8\n", "frustum_job"));
    CHECK(ThrowsWith(kGame + "[cull]\nfrustum_job = \"\"\n" + renderView + "widen_deg = 8\n", "frustum_job"));
    CHECK(ThrowsWith(kGame + "[cull]\n" + frustumJob + "widen_deg = 8\n", "render_view"));
    CHECK(ThrowsWith(kGame + "[cull]\n" + frustumJob + "render_view = \"\"\nwiden_deg = 8\n", "render_view"));
    CHECK(ThrowsWith(kGame + "[cull]\n" + frustumJob + renderView + "widen_deg = 40\n", "widen_deg"));
    CHECK(ThrowsWith(kGame + "[cull]\nfrustum_record = \"55 8B\"\n" + frustumJob + renderView + "widen_deg = 8\n", "frustum_record"));
    CHECK(ThrowsWith(kGame + "[cull]\n" + frustumJob + renderView + "widen_deg = 8\nmore = 1\n", "more"));
}

void Put16(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    b[at] = static_cast<std::uint8_t>(v);
    b[at + 1] = static_cast<std::uint8_t>(v >> 8);
}

void Put32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    for (int k = 0; k < 4; ++k) b[at + k] = static_cast<std::uint8_t>(v >> (8 * k));
}

// The sections the backend splits the game's image into, from PE32 headers
// made here.
void TestImageLayout() {
    using namespace scan;
    using namespace gate_recipes;
    using namespace cull_recipes;
    std::vector<std::uint8_t> h(0x400, 0);
    Put16(h, 0, 0x5A4D);
    Put32(h, 0x3C, 0x80);
    Put32(h, 0x80, 0x00004550);
    Put16(h, 0x86, 2);
    Put16(h, 0x94, 0xE0);
    Put16(h, 0x98, 0x10B);
    Put32(h, 0x98 + 28, 0x400000);
    const std::size_t table = 0x98 + 0xE0;
    // .text: 0x1234 bytes at 0x1000, 0x1400 in the file at 0x400.
    Put32(h, table + 8, 0x1234);
    Put32(h, table + 12, 0x1000);
    Put32(h, table + 16, 0x1400);
    Put32(h, table + 20, 0x400);
    Put32(h, table + 36, 0x60000020);
    // A section with no virtual size is as long as its file data.
    Put32(h, table + 40 + 12, 0x3000);
    Put32(h, table + 40 + 16, 0x200);
    Put32(h, table + 40 + 20, 0x1800);
    Put32(h, table + 40 + 36, 0xC0000040);
    const ImageLayout layout = Layout(h.data(), h.size());
    CHECK(layout.preferredBase == 0x400000);
    CHECK(layout.sections.size() == 2);
    CHECK(layout.sections[0].rva == 0x1000 && layout.sections[0].size == 0x1234 && layout.sections[0].raw == 0x400 &&
          layout.sections[0].rawSize == 0x1400 && !layout.sections[0].writable);
    CHECK(layout.sections[1].rva == 0x3000 && layout.sections[1].size == 0x200 && layout.sections[1].raw == 0x1800 &&
          layout.sections[1].rawSize == 0x200 && layout.sections[1].writable);
    CHECK(Refuses([&] { Layout(h.data(), table + 40); }, "headers end"));
    {
        // Code marked writable as well as executable is still read.
        std::vector<std::uint8_t> both = h;
        Put32(both, table + 36, 0xE0000020);
        CHECK(!Layout(both.data(), both.size()).sections[0].writable);
    }
    {
        std::vector<std::uint8_t> pe32plus = h;
        Put16(pe32plus, 0x98, 0x20B);
        CHECK(Refuses([&] { Layout(pe32plus.data(), pe32plus.size()); }, "not PE32"));
    }
    {
        std::vector<std::uint8_t> unsignedPe = h;
        unsignedPe[0x80] = 0;
        CHECK(Refuses([&] { Layout(unsignedPe.data(), unsignedPe.size()); }, "no PE signature"));
    }
    {
        std::vector<std::uint8_t> notMz = h;
        notMz[0] = 0;
        CHECK(Refuses([&] { Layout(notMz.data(), notMz.size()); }, "MZ"));
    }
}

// What each recipe of Burnout Paradise's profile finds in a build of the game,
// by the build's PE timestamp: the addresses read and hooked in the game
// in rig runs (2026-11-05 to 2026-11-08).
struct InstalledBuild {
    std::uint32_t timestamp;
    const char* name;
    std::vector<std::pair<std::string, std::uintptr_t>> found;
};

const std::vector<InstalledBuild>& InstalledBuilds() {
    static const std::vector<InstalledBuild> builds = {
        {0x49C13A28,
         "Steam build 3645",
         {{"menu", 0x010152E8},
          {"menu_blur", 0x011014F8},
          {"idle_camera", 0x00FC8FD4},
          {"idle_camera class", 0x00A7C4A4},
          {"frustum_job", 0x0081EA40},
          {"render_view", 0x00785340}}},
    };
    return builds;
}

// Every recipe of the exe's shipped profile run over the exe split as the
// backend splits the game, each section a run of its own (game_image.cpp
// Copy). The bytes are the file's: in the game .data holds live values
// instead, which the recipes do not count, as .data is writable.
void InstalledGame(const std::string& path) {
    using namespace scan;
    using namespace gate_recipes;
    using namespace cull_recipes;
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    const std::vector<std::uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const ImageLayout layout = Layout(file.data(), file.size());
    std::vector<std::vector<std::uint8_t>> copies;
    std::vector<Run> runs;
    for (const Section& s : layout.sections) {
        if (s.size == 0) continue;
        std::vector<std::uint8_t> bytes(s.size, 0);
        const std::size_t fromFile = std::min<std::size_t>(s.rawSize, s.size);
        if (s.raw + fromFile > file.size()) throw std::runtime_error(path + ": a section's file data lies past the file's end");
        std::copy(file.begin() + s.raw, file.begin() + s.raw + fromFile, bytes.begin());
        copies.push_back(std::move(bytes));
        runs.push_back({copies.back().data(), s.size, layout.preferredBase + s.rva, s.writable});
    }
    for (std::size_t i = 0; i < runs.size(); ++i) runs[i].bytes = copies[i].data();

    std::uint32_t pe = 0, timestamp = 0;
    std::memcpy(&pe, file.data() + 0x3C, 4);
    std::memcpy(&timestamp, file.data() + pe + 8, 4);
    const InstalledBuild* build = nullptr;
    for (const InstalledBuild& b : InstalledBuilds())
        if (b.timestamp == timestamp) build = &b;
    if (!build) {
        std::printf("InstalledGame %s: no values are recorded for its build (PE timestamp 0x%08X)\n", path.c_str(), timestamp);
        CHECK(!"the installed exe's build has recorded values");
        return;
    }
    const std::string exe = path.substr(path.find_last_of("\\/") + 1);
    const std::string profiles = UHT_CRITERION_PROFILES;
    const profile::Profile p = profile::Load(std::wstring(profiles.begin(), profiles.end()), std::wstring(exe.begin(), exe.end()));
    std::size_t checked = 0;
    const auto expect = [&](const std::string& what, const std::function<std::uintptr_t()>& find) {
        std::uintptr_t want = 0;
        bool recorded = false;
        for (const auto& [name, value] : build->found)
            if (name == what) {
                want = value;
                recorded = true;
            }
        try {
            const std::uintptr_t got = find();
            std::printf("  %s, %s: %s at 0x%08X\n", exe.c_str(), build->name, what.c_str(), static_cast<unsigned>(got));
            if (!recorded) std::printf("  %s is not recorded for %s\n", what.c_str(), build->name);
            else if (got != want) std::printf("  %s was recorded at 0x%08X\n", what.c_str(), static_cast<unsigned>(want));
            CHECK(recorded && got == want);
        } catch (const std::exception& e) {
            std::printf("InstalledGame %s, %s: %s threw: %s\n", exe.c_str(), build->name, what.c_str(), e.what());
            CHECK(!"the recipe finds its value in the installed exe");
        }
        ++checked;
    };
    for (const profile::GateValue& v : p.gateValues) {
        expect(v.name, [&]() -> std::uintptr_t {
            switch (v.recipe) {
                case profile::GateValue::Recipe::kPushedStringStore:
                    return PushedStringStore(runs, v.text, v.store, v.window);
                case profile::GateValue::Recipe::kFlagWord:
                    return SetAndClearedBits(runs, v.mask).address;
                case profile::GateValue::Recipe::kFunctionStore:
                    return FunctionStore(runs, v.text);
            }
            throw std::logic_error("a recipe this test does not run");
        });
        if (!v.objectMadeBy.empty()) expect(v.name + " class", [&] { return static_cast<std::uintptr_t>(MostMadeClass(runs, v.objectMadeBy).vtable); });
    }
    if (p.cull) {
        expect("frustum_job", [&] { return FrustumRecordFunction(runs, p.cull->frustumJob); });
        expect("render_view", [&] { return RenderViewFunction(runs, p.cull->renderView); });
    }
    // Every value recorded for the build is one the profile still names.
    CHECK(checked == build->found.size());
}

}  // namespace

int main() {
    uht::test::Run("TestNeutralIsIdentity", [] { TestNeutralIsIdentity(); });
    uht::test::Run("TestSigns", [] { TestSigns(); });
    uht::test::Run("TestShapes", [] { TestShapes(); });
    uht::test::Run("TestPacked", [] { TestPacked(); });
    uht::test::Run("TestMainCamera", [] { TestMainCamera(); });
    uht::test::Run("TestCameraConstants", [] { TestCameraConstants(); });
    uht::test::Run("TestConstantPose", [] { TestConstantPose(); });
    uht::test::Run("TestRenderThreadHandover", [] { TestRenderThreadHandover(); });
    uht::test::Run("TestConstantTable", [] { TestConstantTable(); });
    uht::test::Run("TestConstantShadow", [] { TestConstantShadow(); });
    uht::test::Run("TestGateRecipes", [] { TestGateRecipes(); });
    uht::test::Run("TestCodeShapeRecipes", [] { TestCodeShapeRecipes(); });
    uht::test::Run("TestProfiles", [] { TestProfiles(); });
    uht::test::Run("TestRigidMath", [] { TestRigidMath(); });
    uht::test::Run("TestCull", [] { TestCull(); });
    uht::test::Run("TestSpeedWidening", [] { TestSpeedWidening(); });
    uht::test::Run("TestImageLayout", [] { TestImageLayout(); });
    const char* exes = std::getenv("CRITERION_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No game executable named in CRITERION_GAME_EXES: the installed-game check did not run.\n");
    } else {
        const std::string list = exes;
        for (std::size_t start = 0; start <= list.size();) {
            const std::size_t end = list.find(';', start);
            const std::string one = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!one.empty()) {
                try {
                    InstalledGame(one);
                } catch (const std::exception& e) {
                    std::printf("InstalledGame %s threw: %s\n", one.c_str(), e.what());
                    CHECK(!"the installed exe can be read and mapped");
                }
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    return uht::test::Tally();
}
