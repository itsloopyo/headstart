// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "game_math.h"
#include "view_types.h"

// The arithmetic of Stormworks' camera as its shaders receive it, with no game
// in it. Ported from stormworks-headtracking src/StormworksHeadTracking/mat4.h,
// view_rewrite.cpp and hud_reticle.cpp, whose shapes were measured in a running
// game (that repo's notes, "How the camera is reached" and "World-space
// yaw").
//
// Matrices are column-major 4x4 doubles, element (row r, column c) at c*4 + r,
// the layout glUniformMatrix4fv takes with transpose GL_FALSE. Double because
// the game uploads world-space matrices and a camera kilometres from the origin
// loses visible precision in a float decompose.
//
// The view matrix rows are the camera's right, up and back in world space, so
// it looks down eye -Z (OpenGL eye space). The world is +Y up, and the
// camera's right x up is its forward (determinant -1 against GL eye space):
// stormworks-headtracking's notes "Culling follows the head", measured
// from a menu camera. The shared frame (view_types.h, X forward, Y right, Z up)
// is the world with its axes taken (z, x, y), a cyclic permutation, so no
// mirror: a camera with the world's identity axes looks down the shared +X.
namespace uht::stormworks {

constexpr double kDeg = kPi / 180.0;

namespace mat4 {

inline void Mul(double* out, const double* a, const double* b) {
    double t[16];
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            t[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
    for (int i = 0; i < 16; ++i) out[i] = t[i];
}

inline void Copy(double* out, const double* m) {
    for (int i = 0; i < 16; ++i) out[i] = m[i];
}

inline void Identity(double* m) {
    for (int i = 0; i < 16; ++i) m[i] = 0.0;
    m[0] = m[5] = m[10] = m[15] = 1.0;
}

// General inverse; false for a singular matrix. `out` may be `m`.
bool Invert(double* out, const double* m);

}  // namespace mat4

// A view-projection M = P * V split back into its projection and its rigid
// view. P is an OpenGL perspective whose w row is (0, 0, -1, 0), with optional
// sub-pixel jitter in P[8] / P[9]; V is an orthonormal 3x3 of either
// handedness plus a translation.
struct PerspectiveSplit {
    double P[16];
    double V[16];
    double aspect;  // P[5] / P[0]
};

// False when m is not of that shape: an orthographic shadow cascade, a full
// screen quad's identity, anything whose view is not orthonormal, or a
// projection with no depth offset, which is singular.
bool SplitViewProj(const double* m, PerspectiveSplit& out);

// True when v is an orthonormal rotation of either sign plus a translation,
// bottom row 0 0 0 1.
bool IsRigid(const double* v);

// Eye position in world space of a rigid view matrix: -R^T t.
void EyeOf(const double* v, double eye[3]);

// True when every component of v is within tolerance of ref, widened with
// distance: float uniforms of a camera kilometres out carry that much error.
bool Near3(const double* v, const double* ref, double tolerance);

// The camera a view matrix describes, in world space.
struct Basis {
    double right[3], up[3], forward[3], eye[3];
};
Basis BasisOfView(const double* v);
// The view matrix of a camera; BasisOfView's inverse.
void ViewOfBasis(const Basis& b, double* v);

// The camera in the shared frame: eye in centimetres and the rotator whose
// axes are its forward, right and up (Unreal's FRotationMatrix convention).
void ToShared(const Basis& b, Vec3& eye, Rot& view);

// The camera fields the game's frustum builder reads (cull.cpp), its world
// right, up and forward and its eye, moved to H * their view.
void TurnCameraFields(const double* h, float right[3], float up[3], float forward[3], double eye[3]);

// A shared-frame camera's eye and forward in the world.
void Drawn(const Vec3& eye, const Rot& view, double worldEye[3], double worldForward[3]);

// H, the eye-space change from the clean camera to the drawn one, so that the
// drawn view is H * the clean view: the turn from `cleanView` to `drawnView`
// and the eye's move between them, all in the shared frame. Built from the two
// rotators alone, never from the game's float view, whose rotation is
// orthonormal only to float precision: a pose of nothing is the identity to
// double precision however far out the camera is, so the uploads it corrects
// round back to the game's own bits.
void EyeDelta(const Rot& cleanView, const Vec3& cleanEye, const Rot& drawnView, const Vec3& drawnEye, double* h);

// The game's vertical FOV in degrees from a projection's P[5] = 1/tan(v/2).
inline double VerticalFovDeg(double p5) { return 2.0 * std::atan(1.0 / p5) / kDeg; }

// P drawn at another FOV: x and y scale by tan(game/2) / tan(drawn/2), the
// aspect and depth terms kept and the sub-pixel jitter left where it was.
void Refov(const double* p, double gameVerticalDeg, double drawnVerticalDeg, double* out);

// `drawnP` * delta * `gameP`^-1: put in front of M = gameP * V it gives
// drawnP * delta * V without rebuilding M from its parts. A rebuild, and above
// all re-inverting the game's own mat_view_proj_inverse, perturbs the low bits
// of every upload, which the lighting pass shows as flickering shadows
// (stormworks-headtracking's notes "Precision trap"). With delta the
// identity and both projections the same it is exactly the identity.
void Correction(const double* drawnP, const double* delta, const double* gameP, double* out);

// True for the vertical FOV Stormworks draws its menus at, 1 radian exactly.
// No gameplay FOV can collide with it: the three FOV sliders are whole degrees
// from 60 to 110 and every zoom is its own radian constant (0.4 for the Zoom
// action, 0.1 for binoculars), stormworks-headtracking's notes "FOV and
// zoom" and src/StormworksHeadTracking/view_rewrite.cpp IsMenuFov.
bool IsMenuFov(double verticalDeg);

// The game's un-zoomed vertical FOV, read off the main camera's projection:
// a projection that holds still at a whole degree in the settings' 60 to 110 is
// the setting for whichever camera mode is live, and stays the reference while
// a zoom narrows the view below it (view_rewrite.cpp UnzoomedFov).
class UnzoomedFov {
public:
    // Feed P[5] of the frame's main camera once per frame; true when that
    // changed the reference.
    bool Observe(double p5);
    bool Known() const { return degrees_ > 0.0; }
    double Degrees() const { return degrees_; }

private:
    double lastP5_ = 0.0;
    int steadyFrames_ = 0;
    double degrees_ = 0.0;
};

// The HUD's orthographic mat_view_proj: x = 1/aspect, y = 1, no translation.
// Its scales, or false with both 0 for any other projection.
bool HudProjectionScale(const double* m, double& sx, double& sy);

// The crosshair is a HUD quad: the unit square scaled by s and translated by
// -s/2 so it sits centred on screen (hud_reticle.cpp, verified by shifting it
// in a probe build). True when the mat_world `v` is that quad.
bool IsCentredReticleQuad(const float* v);

// Where the clean camera's forward lands in the drawn view, as NDC: P * H *
// (0, 0, -1, 0). False when that direction points out of the drawn view.
bool ProjectCleanForward(const double* p, const double* delta, double& ndcX, double& ndcY);

// True when x is the map from clip space to pixels a screen-space pass
// multiplies a projection by: x and y scaled and offset on their own, z and w
// read from neither.
bool IsViewportMap(const double* x);

}  // namespace uht::stormworks
