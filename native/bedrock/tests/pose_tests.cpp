// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The pose composition, crosshair projection and matrix helpers, ported with
// their tests from the fleet Bedrock mod (minecraft-bedrock-edition-headtracking
// tests/mcht_tests.cpp).

#include <functional>
#include <exception>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>

#include "aim_projection.h"
#include "hit_result.h"
#include "lean_geometry.h"
#include "matrix4.h"
#include "pose_composition.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* name) {
    ++g_checks;
    if (condition) {
        std::cout << "  ok:   " << name << "\n";
    } else {
        std::cout << "  FAIL: " << name << "\n";
        ++g_failures;
    }
}

bool NearEqual(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

bool MatrixNearEqual(const float* a, const float* b, float eps = 1e-4f) {
    for (int i = 0; i < 16; ++i) {
        if (!NearEqual(a[i], b[i], eps)) {
            return false;
        }
    }
    return true;
}

void TestPoseComposition() {
    using namespace uht::bedrock::camera;
    using namespace uht::bedrock::math;
    using cameraunlock::math::Vec3;

    Pose pose = {};
    BuildPose(20.0f, -10.0f, 5.0f, Vec3(0.1f, 0.2f, 0.3f), false, pose);

    Check(!pose.WorldSpaceYaw && NearEqual(pose.WorldYawDegrees, 0.0f),
          "pose: camera-local mode carries no world yaw angle");

    // The tracker-to-camera axis mapping, and the negation that makes the
    // offset translate the VIEW rather than the camera. A sign flip here sends
    // leaning the wrong way and is invisible in any single-axis check.
    Check(NearEqual(pose.Offset[12], 0.1f) && NearEqual(pose.Offset[13], -0.2f) &&
              NearEqual(pose.Offset[14], -0.3f),
          "pose: the position offset maps X inverted, Y and Z negated, into the last row");

    float yawM[16];
    float pitchM[16];
    float rollM[16];
    float rollPitch[16];
    float expected[16];
    AxisRotation(kAxisYaw, 20.0f, yawM);
    AxisRotation(kAxisPitch, -10.0f, pitchM);
    AxisRotation(kAxisRoll, 5.0f, rollM);
    Multiply(rollM, pitchM, rollPitch);
    Multiply(rollPitch, yawM, expected);
    Check(MatrixNearEqual(pose.Rotation, expected),
          "pose: rotation composes roll then pitch then yaw, so yaw applies last");

    // The same claim stated as an observable: in the correct order a pure
    // yaw+pitch leaves view right in the horizontal plane. The reversed order
    // picks up about 16 degrees of parasitic roll at 30/30.
    Pose combined = {};
    BuildPose(30.0f, 30.0f, 0.0f, Vec3(), false, combined);
    Check(NearEqual(combined.Rotation[1], 0.0f),
          "pose: a combined yaw and pitch introduces no parasitic roll");

    // World-space mode hands the yaw over as an angle instead, because the axis
    // it turns about is only knowable inside the hook.
    Pose world = {};
    BuildPose(40.0f, 0.0f, 0.0f, Vec3(), true, world);
    float identity[16];
    Identity(identity);
    Check(world.WorldSpaceYaw && NearEqual(world.WorldYawDegrees, 40.0f) &&
              MatrixNearEqual(world.Rotation, identity),
          "pose: world-space mode leaves yaw out of the rotation and carries it as an angle");
}

// transformOut is what the camera receives; deltaOut is what the crosshair
// projects through. The two are different matrices, and confusing them unglues
// the crosshair from the aim point.
void TestViewComposition() {
    using namespace uht::bedrock::camera;
    using namespace uht::bedrock::math;
    using cameraunlock::math::Vec3;

    float identity[16];
    Identity(identity);

    Pose pose = {};
    BuildPose(15.0f, 8.0f, 0.0f, Vec3(0.1f, 0.0f, 0.0f), false, pose);

    float head[16];
    Multiply(pose.Offset, pose.Rotation, head);

    float transform[16];
    float delta[16];
    ComposeCameraLocal(pose, identity, transform, delta);
    Check(MatrixNearEqual(transform, head) && MatrixNearEqual(delta, head),
          "compose: against an untouched camera the transform and the delta are the same");

    // The delta must NOT carry the game's own post-view transform: it is the
    // clean-to-tracked step, and folding the camera's shake into it would move
    // the crosshair off the aim point every time the game shook the view.
    float saved[16];
    AxisRotation(kAxisPitch, 22.0f, saved);
    float withSaved[16];
    float deltaWithSaved[16];
    ComposeCameraLocal(pose, saved, withSaved, deltaWithSaved);
    float expected[16];
    Multiply(saved, head, expected);
    Check(MatrixNearEqual(withSaved, expected),
          "compose: camera-local applies the head movement outermost, saved * head");
    Check(MatrixNearEqual(deltaWithSaved, head),
          "compose: the crosshair delta ignores the camera's own transform");

    // The 6DOF offset has to survive into the delta, or leaning moves the view
    // and leaves the crosshair behind. Isolated from rotation, because the
    // offset composes ahead of it and so arrives at the delta rotated.
    Pose leanOnly = {};
    BuildPose(0.0f, 0.0f, 0.0f, Vec3(0.1f, 0.0f, 0.0f), false, leanOnly);
    float leanTransform[16];
    float leanDelta[16];
    ComposeCameraLocal(leanOnly, saved, leanTransform, leanDelta);
    Check(NearEqual(leanDelta[12], 0.1f) && NearEqual(leanDelta[13], 0.0f) &&
              NearEqual(leanDelta[14], 0.0f),
          "compose: a lean reaches the crosshair delta through the translation row");

    // World-space yaw goes AHEAD of the game's view transform, which is what
    // makes it a turn about the world's up axis rather than the camera's.
    const float up[3] = {0.0f, 1.0f, 0.0f};
    Pose worldPose = {};
    BuildPose(15.0f, 0.0f, 0.0f, Vec3(), true, worldPose);

    float worldTransform[16];
    float worldDelta[16];
    ComposeWorldYaw(worldPose, up, saved, worldTransform, worldDelta);

    float worldYaw[16];
    AxisAngleRotation(up, 15.0f, worldYaw);
    float ahead[16];
    float expectedWorld[16];
    Multiply(worldYaw, saved, ahead);
    Multiply(ahead, worldPose.Rotation, expectedWorld);
    Check(MatrixNearEqual(worldTransform, expectedWorld),
          "compose: world yaw multiplies in ahead of the camera's own view transform");

    float expectedWorldDelta[16];
    Multiply(worldYaw, worldPose.Rotation, expectedWorldDelta);
    Check(MatrixNearEqual(worldDelta, expectedWorldDelta),
          "compose: the world-yaw crosshair delta also drops the camera's own transform");

    // On a level camera the two yaw modes must agree exactly, or toggling yaw
    // mode while looking at the horizon would visibly jump the view.
    Pose localYaw = {};
    BuildPose(15.0f, 0.0f, 0.0f, Vec3(), false, localYaw);
    float localTransform[16];
    float localDelta[16];
    ComposeCameraLocal(localYaw, identity, localTransform, localDelta);

    float worldLevel[16];
    float worldLevelDelta[16];
    ComposeWorldYaw(worldPose, up, identity, worldLevel, worldLevelDelta);
    Check(MatrixNearEqual(localTransform, worldLevel),
          "compose: on a level camera world-space yaw and camera-local yaw agree");
}

// Deliberately not the values the shipped ini defaults to - the projection
// must not depend on them.
constexpr float kTestFovRadians = 1.2f;
constexpr float kTestAspect = 16.0f / 9.0f;
constexpr float kTestDistance = 5.0f;

void TestAimProjection() {
    using namespace uht::bedrock::camera;
    using namespace uht::bedrock::math;

    const float tanV = std::tan(kTestFovRadians * 0.5f);
    const float tanH = tanV * kTestAspect;

    AimNdc ndc{};

    float identity[16];
    Identity(identity);
    Check(ProjectAimPoint(identity, kTestDistance, kTestFovRadians, kTestAspect, ndc) &&
              NearEqual(ndc.x, 0.0f) && NearEqual(ndc.y, 0.0f),
          "aim: an untracked frame leaves the crosshair at screen centre");

    // Litmus: pure yaw moves the crosshair horizontally only, by the tangent
    // of the angle over the half-FOV tangent.
    float yawM[16];
    AxisRotation(kAxisYaw, 15.0f, yawM);
    Check(ProjectAimPoint(yawM, kTestDistance, kTestFovRadians, kTestAspect, ndc) &&
              NearEqual(ndc.x, -std::tan(15.0f * kPi / 180.0f) / tanH) && NearEqual(ndc.y, 0.0f),
          "aim: pure yaw moves the crosshair horizontally by tan(yaw)/tan(fovH/2)");

    // Litmus: pure pitch moves it vertically only.
    float pitchM[16];
    AxisRotation(kAxisPitch, 12.0f, pitchM);
    Check(ProjectAimPoint(pitchM, kTestDistance, kTestFovRadians, kTestAspect, ndc) &&
              NearEqual(ndc.x, 0.0f) && NearEqual(ndc.y, std::tan(12.0f * kPi / 180.0f) / tanV),
          "aim: pure pitch moves the crosshair vertically by tan(pitch)/tan(fovV/2)");

    // Litmus: pure roll spins the view about the aim ray, so the aim point does
    // not move and the crosshair must stay at centre.
    float rollM[16];
    AxisRotation(kAxisRoll, 25.0f, rollM);
    Check(ProjectAimPoint(rollM, kTestDistance, kTestFovRadians, kTestAspect, ndc) &&
              NearEqual(ndc.x, 0.0f) && NearEqual(ndc.y, 0.0f),
          "aim: pure roll leaves the crosshair at centre");

    // The 6DOF offset rides in the matrix's last row. Projecting the aim
    // direction alone rather than a point would drop it, and leaning would move
    // the view while leaving the crosshair behind.
    float lean[16];
    Translation(0.1f, 0.0f, 0.0f, lean);
    Check(ProjectAimPoint(lean, kTestDistance, kTestFovRadians, kTestAspect, ndc) &&
              NearEqual(ndc.x, (0.1f / kTestDistance) / tanH) && NearEqual(ndc.y, 0.0f),
          "aim: a lateral lean reaches the crosshair through the translation row");

    // A wider frustum makes the same world offset a smaller fraction of the
    // screen, and aspect reaches the horizontal axis only.
    AimNdc wide{};
    Check(ProjectAimPoint(pitchM, kTestDistance, kTestFovRadians, kTestAspect * 2.0f, wide) &&
              NearEqual(wide.y, std::tan(12.0f * kPi / 180.0f) / tanV),
          "aim: aspect leaves the vertical offset alone");
    Check(ProjectAimPoint(yawM, kTestDistance, kTestFovRadians, kTestAspect * 2.0f, wide) &&
              NearEqual(wide.x, -std::tan(15.0f * kPi / 180.0f) / (tanH * 2.0f)),
          "aim: doubling the aspect halves the horizontal offset");

    // Behind the camera. Pushing it through the divide would mirror the
    // crosshair to the opposite side, which is worse than leaving it put.
    float behind[16];
    Translation(0.0f, 0.0f, kTestDistance * 2.0f, behind);
    Check(!ProjectAimPoint(behind, kTestDistance, kTestFovRadians, kTestAspect, ndc),
          "aim: an aim point behind the camera is refused rather than mirrored");

    float onCamera[16];
    Translation(0.0f, 0.0f, kTestDistance, onCamera);
    Check(!ProjectAimPoint(onCamera, kTestDistance, kTestFovRadians, kTestAspect, ndc),
          "aim: an aim point on the camera plane is refused rather than divided by zero");
}

// The frustum the crosshair divides by is read out of game memory every frame,
// and nothing upstream sanitizes it. These are the values that must never reach
// ProjectAimPoint, because the offset it returns for them is non-finite or
// enormous and the caller converts it to int.
void TestProjectionInputs() {
    using namespace uht::bedrock::camera;

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    Check(PlausibleProjection(1.15f, 16.0f / 9.0f), "camera fields: a real frustum is accepted");
    Check(PlausibleProjection(0.5f, 1.0f) && PlausibleProjection(2.0f, 3.5f),
          "camera fields: the range covers narrow and very wide fields of view");

    Check(!PlausibleProjection(0.0f, 16.0f / 9.0f),
          "camera fields: a zero field of view is refused, not divided by");
    Check(!PlausibleProjection(nan, 16.0f / 9.0f),
          "camera fields: a NaN field of view is refused");
    Check(!PlausibleProjection(inf, 16.0f / 9.0f),
          "camera fields: an infinite field of view is refused");
    Check(!PlausibleProjection(-1.0f, 16.0f / 9.0f),
          "camera fields: a negative field of view is refused");
    Check(!PlausibleProjection(uht::bedrock::math::kPi, 16.0f / 9.0f) && kMaxFovRadians < uht::bedrock::math::kPi,
          "camera fields: a field of view at pi, where tan diverges, is refused");

    Check(!PlausibleProjection(1.15f, 0.0f), "camera fields: a zero aspect ratio is refused");
    Check(!PlausibleProjection(1.15f, nan), "camera fields: a NaN aspect ratio is refused");
    Check(!PlausibleProjection(1.15f, 1e9f), "camera fields: an absurd aspect ratio is refused");

    // Why the guard is not decorative: pushed through anyway, a zero field of
    // view divides by tan(0) and the crosshair offset the caller casts to int
    // is not a number.
    AimNdc ndc{};
    float yawM[16];
    uht::bedrock::math::AxisRotation(uht::bedrock::math::kAxisYaw, 15.0f, yawM);
    const bool projected = ProjectAimPoint(yawM, kTestDistance, 0.0f, kTestAspect, ndc);
    Check(projected && !std::isfinite(ndc.x),
          "camera fields: an unguarded zero field of view really does yield a non-finite offset");
}

void TestMatrixComposition() {
    using namespace uht::bedrock::math;

    float identity[16];
    Identity(identity);
    Check(NearEqual(identity[0], 1.0f) && NearEqual(identity[5], 1.0f) &&
              NearEqual(identity[10], 1.0f) && NearEqual(identity[15], 1.0f) &&
              NearEqual(identity[1], 0.0f) && NearEqual(identity[12], 0.0f),
          "matrix: Identity sets the diagonal and nothing else");

    float rotated[16];
    AxisRotation(kAxisYaw, 30.0f, rotated);
    float product[16];
    Multiply(rotated, identity, product);
    Check(MatrixNearEqual(product, rotated), "matrix: multiplying by identity is a no-op");

    // The 6DOF offset rides in the last row. If it ever moved to the projective
    // column it would warp perspective instead of producing parallax.
    float translation[16];
    Translation(0.1f, -0.2f, 0.3f, translation);
    Check(NearEqual(translation[12], 0.1f) && NearEqual(translation[13], -0.2f) &&
              NearEqual(translation[14], 0.3f) && NearEqual(translation[15], 1.0f),
          "matrix: translation lands in the last row");

    // AxisAngleRotation about world up must collapse exactly onto AxisRotation's
    // yaw. World-space yaw takes the first path and camera-local yaw the second,
    // so a divergence here is the two yaw modes disagreeing on a level camera.
    const float up[3] = {0.0f, 1.0f, 0.0f};
    float aboutUp[16];
    float aboutYaw[16];
    AxisAngleRotation(up, 37.0f, aboutUp);
    AxisRotation(kAxisYaw, 37.0f, aboutYaw);
    Check(MatrixNearEqual(aboutUp, aboutYaw),
          "matrix: axis-angle about world up equals the yaw rotation");

    // Rotations stay orthonormal, so nothing composed from them can shear or
    // scale the frame.
    for (int axis = 0; axis < 3; ++axis) {
        float m[16];
        AxisRotation(axis, 47.0f, m);
        bool orthonormal = true;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                float dot = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    dot += m[r * 4 + k] * m[c * 4 + k];
                }
                orthonormal = orthonormal && NearEqual(dot, r == c ? 1.0f : 0.0f);
            }
        }
        Check(orthonormal, axis == 0   ? "matrix: yaw rotation is orthonormal"
                           : axis == 1 ? "matrix: pitch rotation is orthonormal"
                                       : "matrix: roll rotation is orthonormal");
    }

    // Row-vector convention: BuildPose composes roll*pitch*yaw so that yaw is
    // applied last. Written in the column order instead it becomes yaw*pitch*
    // roll, which is identical on any single axis and wrong on every combined
    // pose, so it is worth pinning that the two really do differ.
    float yawM[16];
    float pitchM[16];
    float rollM[16];
    AxisRotation(kAxisYaw, 30.0f, yawM);
    AxisRotation(kAxisPitch, 30.0f, pitchM);
    AxisRotation(kAxisRoll, 20.0f, rollM);
    float rp[16];
    float ypr[16];
    Multiply(rollM, pitchM, rp);
    Multiply(rp, yawM, ypr);
    float yp[16];
    float reversed[16];
    Multiply(yawM, pitchM, yp);
    Multiply(yp, rollM, reversed);
    Check(!MatrixNearEqual(ypr, reversed, 1e-3f),
          "matrix: the YXZ order and its reverse differ on a combined pose");

    // A pure yaw+pitch must leave no roll: in the correct order view right
    // (row 0) stays in the horizontal plane, so its y component is zero. The
    // reversed order picks up about 16 degrees of parasitic roll at 30/30.
    float noRoll[16];
    float flatRoll[16];
    float rpFlat[16];
    AxisRotation(kAxisRoll, 0.0f, flatRoll);
    Multiply(flatRoll, pitchM, rpFlat);
    Multiply(rpFlat, yawM, noRoll);
    Check(NearEqual(noRoll[1], 0.0f), "matrix: yaw+pitch introduces no roll");

    float ypOnly[16];
    Multiply(yawM, pitchM, ypOnly);
    Check(!NearEqual(ypOnly[1], 0.0f, 1e-2f),
          "matrix: the reversed order does introduce parasitic roll");
}

// Laid out unlike the game's, so a read that ignored the layout would miss.
uht::bedrock::discovery::HitLayout ShuffledHit() {
    uht::bedrock::discovery::HitLayout layout;
    layout.Start = 0x20;
    layout.Ray = 0x08;
    layout.Kind = 0x40;
    layout.Block = 0x2C;
    layout.Position = 0x50;
    layout.Nothing = 3;
    return layout;
}

void WriteHit(unsigned char* bytes, const float start[3], const float direction[3], int kind,
              const float position[3]) {
    using namespace uht::bedrock::camera;
    const auto layout = ShuffledHit();
    std::memset(bytes, 0, kHitBytesMax);
    std::memcpy(bytes + layout.Start, start, 3 * sizeof(float));
    std::memcpy(bytes + layout.Ray, direction, 3 * sizeof(float));
    std::memcpy(bytes + layout.Kind, &kind, sizeof(kind));
    std::memcpy(bytes + layout.Position, position, 3 * sizeof(float));
}

void TestAimHit() {
    using namespace uht::bedrock::camera;
    const auto layout = ShuffledHit();
    unsigned char bytes[kHitBytesMax];
    const float eye[3] = {10.0f, 70.62f, -4.0f};
    const float down[3] = {0.0f, -0.6f, 0.8f};
    const float onBlock[3] = {10.0f, 70.62f - 1.8f, -4.0f + 2.4f};
    float metres = -1.0f;

    WriteHit(bytes, eye, down, 0, onBlock);
    Check(ReadAimHit(bytes, layout, metres) == AimHit::Something && NearEqual(metres, 3.0f),
          "aim hit: a block 3 m down the ray reads as 3 m");

    WriteHit(bytes, eye, down, 2, onBlock);
    Check(ReadAimHit(bytes, layout, metres) == AimHit::Something,
          "aim hit: an entity out of reach still places the crosshair on it");

    metres = -1.0f;
    WriteHit(bytes, eye, down, 3, eye);
    Check(ReadAimHit(bytes, layout, metres) == AimHit::Nothing && metres == -1.0f,
          "aim hit: nothing in reach leaves the distance to the caller");

    const float reach[3] = {0.0f, -0.6f * 5.0f, 0.8f * 5.0f};
    metres = -1.0f;
    WriteHit(bytes, eye, reach, 0, onBlock);
    Check(ReadAimHit(bytes, layout, metres) == AimHit::Something && NearEqual(metres, 3.0f),
          "aim hit: a ray scaled by the pick's reach still reads the block as 3 m out");

    const float none[3] = {0.0f, 0.0f, 0.0f};
    WriteHit(bytes, eye, none, 0, onBlock);
    Check(ReadAimHit(bytes, layout, metres) == AimHit::Unreadable, "aim hit: no ray is not a hit result");

    const float aside[3] = {10.0f + 1.0f, 70.62f - 1.8f, -4.0f + 2.4f};
    WriteHit(bytes, eye, down, 0, aside);
    Check(ReadAimHit(bytes, layout, metres) == AimHit::Unreadable, "aim hit: a hit off the ray is not a hit result");

    WriteHit(bytes, eye, down, 7, onBlock);
    Check(ReadAimHit(bytes, layout, metres) == AimHit::Something,
          "aim hit: any kind but the miss kind is a hit, whatever the game numbers it");

    const float behind[3] = {10.0f, 70.62f + 1.8f, -4.0f - 2.4f};
    WriteHit(bytes, eye, down, 0, behind);
    Check(ReadAimHit(bytes, layout, metres) == AimHit::Unreadable,
          "aim hit: a hit behind the eye is not a hit result");
}

void TestLeanGeometry() {
    using namespace uht::bedrock::lean;
    float right[3], up[3];
    const float south[3] = {0.0f, 0.0f, 1.0f};
    Check(ViewBasis(south, right, up) && NearEqual(right[0], -1.0f) && NearEqual(right[2], 0.0f) &&
              NearEqual(up[1], 1.0f),
          "lean: facing south (+Z), right is west (-X) and up is +Y");
    const float east[3] = {1.0f, 0.0f, 0.0f};
    ViewBasis(east, right, up);
    const float leanRight[3] = {0.0f, 1.0f, 0.0f};
    float world[3];
    ToWorld(leanRight, east, right, up, world);
    Check(NearEqual(world[0], 0.0f) && NearEqual(world[2], 1.0f), "lean: facing east, a lean right goes south");
    const float down[3] = {0.0f, -1.0f, 0.0f};
    Check(!ViewBasis(down, right, up), "lean: straight down has no right to lean along");

    const Box wall{{2.0f, 60.0f, -5.0f}, {3.0f, 70.0f, 5.0f}};
    const float eye[3] = {1.5f, 65.62f, 0.5f};
    const float dir[3] = {1.0f, 0.0f, 0.0f};
    Check(NearEqual(Entry(eye, dir, 1.0f, wall, 0.15f), 0.35f), "lean: the eye stops the standoff short of a wall face");
    Check(Entry(eye, dir, 0.3f, wall, 0.15f) < 0.0f, "lean: a wall beyond the lean does not stop it");
    const float back[3] = {-1.0f, 0.0f, 0.0f};
    Check(Entry(eye, back, 1.0f, wall, 0.15f) < 0.0f, "lean: a wall behind the lean does not stop it");
    const float close[3] = {1.9f, 65.62f, 0.5f};
    Check(Entry(close, dir, 1.0f, wall, 0.15f) < 0.0f,
          "lean: a box the eye already stands within the standoff of does not pin it");
    const float diagonal[3] = {0.70710678f, 0.0f, 0.70710678f};
    const Box post{{2.0f, 60.0f, 2.0f}, {3.0f, 70.0f, 3.0f}};
    const float corner[3] = {1.0f, 65.62f, 1.0f};
    Check(NearEqual(Entry(corner, diagonal, 3.0f, post, 0.1f), 0.9f * 1.41421356f, 1e-3f),
          "lean: a diagonal lean stops where it enters the grown box");

    Check(!Solid(Box{{0, 0, 0}, {0, 0, 0}}), "lean: the empty shape of air or a plant stops nothing");
    Check(!Solid(Box{{4, 64, 4}, {5, 64, 5}}), "lean: a flat shape stops nothing");
    Check(Solid(Box{{4, 64, 4}, {5, 64.125f, 5}}), "lean: a thin slab of a shape does");

    int lo[3], hi[3];
    const float centre[3] = {0.5f, 65.6f, 0.5f};
    Cells(centre, dir, 0.3f, 0.15f, lo, hi);
    Check(lo[0] == 0 && hi[0] == 0 && lo[1] == 64 && hi[1] == 65 && lo[2] == 0 && hi[2] == 0,
          "lean: the cells round a short lean, and the one under them for a fence's reach");
}

}  // namespace

// A test that throws counts as one check that failed, and the run goes on to the next.
void Run(const char* name, const std::function<void()>& test) {
    try {
        test();
    } catch (const std::exception& e) {
        ++g_checks;
        ++g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

int main() {
    Run("TestPoseComposition", [] { TestPoseComposition(); });
    Run("TestViewComposition", [] { TestViewComposition(); });
    Run("TestAimProjection", [] { TestAimProjection(); });
    Run("TestAimHit", [] { TestAimHit(); });
    Run("TestLeanGeometry", [] { TestLeanGeometry(); });
    Run("TestProjectionInputs", [] { TestProjectionInputs(); });
    Run("TestMatrixComposition", [] { TestMatrixComposition(); });
    std::cout << "pose: " << g_checks - g_failures << " of " << g_checks << " checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
