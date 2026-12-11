// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "frame.h"

// What BioShock's two-FOV scene node constructor (player_view.h) builds, read
// back from the node itself, and the held weapon's pass turned onto the aim.
//
// The node holds its matrices as 4x4 floats, row vectors (clip = point * M),
// in D3D's perspective shape: x scale at [0][0], y scale at [1][1], [2][3] = 1,
// [3][3] = 0, nothing else off the diagonal but [3][2]. It keeps the world's
// projection and the held weapon's, built from the same eye at the weapon's
// FOV, and the weapon's view times its projection, which the weapon is drawn
// with (BioshockHD.exe's matrix update at RVA 0x56dd90 writes the weapon's
// projection to +0x380; the fleet mod bioshock-remastered-headtracking
// src/engine_hook.rs:535,671-672 reads it there and writes the product at
// +0x290). None of that layout is assumed here: each is found by what it holds.
namespace uht::ue2::scene {

struct Mat4 {
    double m[4][4] = {};
};

Mat4 Mul(const Mat4& a, const Mat4& b);
// Nothing when the matrix has no inverse.
std::optional<Mat4> Inverse(const Mat4& a);
Mat4 ReadMat(const std::uint8_t* at);
void WriteMat(const Mat4& m, std::uint8_t* at);

// The perspective shape above, with positive x and y scales.
bool PerspectiveShaped(const Mat4& m);

// The half-field tangents a perspective draws with: tan(fovX / 2) and tan(fovY / 2).
struct Tangents {
    double x = 0, y = 0;
};
inline Tangents TangentsOf(const Mat4& perspective) { return {1 / perspective.m[0][0], 1 / perspective.m[1][1]}; }

// `view` is a view matrix from `eye` along `drawn`: rigid, taking the eye to
// the origin, its three axes the rotator's forward, right and up in some
// order and signs.
bool IsViewFrom(const Mat4& view, const FVector& eye, const FRotator& drawn);

// What a node's bytes say: the world's projection, and where the weapon's
// matrices are when it is drawn at a FOV of its own. The 2010 BioShock 2's
// node keeps no view times projection for the weapon, only the view and the
// projection apart ([view] weapon_matrices), so weaponViewProjection is empty
// there.
struct Found {
    std::optional<Tangents> world;
    std::optional<std::size_t> weaponProjection, weaponViewProjection;
    // The view the weapon is drawn from; read when weaponProjection is found.
    Mat4 weaponView;
    // Why each is missing, empty when it is found.
    std::string worldWhy, weaponWhy;
    // The weapon is drawn at a field of view of its own, so its pass needs turning.
    bool weaponOwnFov = false;
    // The half-field tangents of each distinct perspective projection the node holds.
    std::vector<Tangents> projections;
};
// Reads the node's `size` bytes, built from `eye` along `drawn` at `fov` and
// `weaponFov` degrees. The world's projection is the one perspective, or of
// two the one the node also keeps inverted; the weapon's matrices are each
// found exactly once or not at all. With `weaponApart` the weapon's view times
// its projection must be nowhere in the node, and the view itself is read in
// its place; without it a node that holds no such product is a miss.
Found Find(const std::uint8_t* node, std::size_t size, const FVector& eye, const FRotator& drawn, float fov, float weaponFov, bool weaponApart);

// The weapon's projection and view-projection for its pass to put the clean
// aim where the world's projection puts it (core WeaponFovRatio and
// WeaponPassAxes): the view is turned about the eye, and the turn folded into
// the projection, so a pass drawn with either the product or the view and the
// projection apart draws the same. `keep` (rows are points, as the node's
// matrices) moves a point in the world so that the turned pass draws it where
// the pass drew it before the turn: a thing worn in front of the eye in that
// pass (BioShock 2's helmet) stays where it was on screen.
struct WeaponPass {
    Mat4 projection, viewProjection, keep;
};
// `world` is the world's projection's half-field tangents; the gun hangs off
// `cleanEye` looking along `clean`, and the frame is drawn from `eye` along
// `drawn`.
WeaponPass TurnWeapon(const Tangents& world, const Mat4& weaponProjection, const Mat4& view, const FVector& cleanEye,
                      const FRotator& clean, const FVector& eye, const FRotator& drawn);

// A placement moved by a rigid `keep` (WeaponPass::keep): its location as a
// point and its rotation's axes as directions.
Placement Keep(const Placement& placement, const Mat4& keep);

// A gameswf movie's display as its movie_root reports it (swf_root.h,
// SwfDisplay): the viewport in back-buffer pixels and the rectangle of the
// movie's own units, twips, drawn across it.
struct MovieDisplay {
    double viewportWidth = 0, viewportHeight = 0;
    double frameX0 = 0, frameX1 = 0, frameY0 = 0, frameY1 = 0;
    double viewportX = 0, viewportY = 0;
};
// Why a clip cannot be placed by `movie` for a picture drawn at half-field
// tangents `drawn`: empty when it can. A picture the viewport's shape fills
// the viewport. Where the viewport is at 0, 0, a narrower picture sits centred
// between bars and the movie in the same box. Where the viewport is off 0, 0,
// it is the largest box of its shape centred in the back buffer, and a picture
// the back buffer's shape fills that. Anything else has no known place.
std::string FlashDisplayWhy(const MovieDisplay& movie, const Tangents& drawn);

struct ClipPlace {
    double x = 0, y = 0;
};
// Where a clip resting at (restX, restY) goes for it to sit on the clean aim
// `reach` units out in the picture drawn at `drawn`, laid on the screen as
// `movie` says. The clip's units are stage pixels, or with `unitsDown` above 0
// that many down the movie's displayed height. Nothing when the aim is not in
// front of the view.
std::optional<ClipPlace> FlashDisplayPlace(const PosedView& view, double reach, const Tangents& drawn, const MovieDisplay& movie, double restX,
                                           double restY, double unitsDown);

}  // namespace uht::ue2::scene
