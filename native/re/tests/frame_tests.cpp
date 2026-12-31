// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/unreal/ue_math.h>

#include "check.h"
#include "re_frame.h"
#include "shot_hold.h"

namespace {

void Check(bool ok, const std::string& what) {
    ++uht::test::g_checks;
    if (!ok) {
        ++uht::test::g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

bool Near(double a, double b, double tol = 1e-3) { return std::fabs(a - b) <= tol; }

using uht::Rot;
using uht::Vec3;
using uht::re::Mat4;

// A camera at the origin with no turn looks down -Z, Y up, X right.
Mat4 Identity() {
    Mat4 m{};
    for (int i = 0; i < 4; ++i) m.m[i][i] = 1.f;
    return m;
}

void TestIdentity() {
    const auto v = uht::re::ToNeutral(Identity());
    Check(Near(v.rotation.pitch, 0) && Near(v.rotation.yaw, 0) && Near(v.rotation.roll, 0), "looking down -Z is no turn");
    Check(v.rowZeroSign == 1.f, "row 0 of an unturned engine camera is its right");
}

void TestTurns() {
    // Looking along +X with Y up and right along +Z.
    Mat4 m{};
    m.m[0][2] = 1.f;  // right +Z
    m.m[1][1] = 1.f;  // up +Y
    m.m[2][0] = -1.f; // back -X
    m.m[3][3] = 1.f;
    const auto v = uht::re::ToNeutral(m);
    Check(Near(v.rotation.yaw, 90) && Near(v.rotation.pitch, 0), "looking along +X is a turn of 90 to the right, got yaw " +
                                                                     std::to_string(v.rotation.yaw));
    Mat4 at = Identity();
    at.m[3][0] = 1.f, at.m[3][1] = 2.f, at.m[3][2] = -3.f;
    const auto p = uht::re::ToNeutral(at).location;
    Check(Near(p.x, 300) && Near(p.y, 100) && Near(p.z, 200), "position goes across in centimetres as (-z, x, y)");
}

void TestRoundTrip() {
    const Rot rots[] = {{10, 20, 30}, {-40, 170, -15}, {80, -95, 5}, {0, 0, 45}, {-5, 359, -60}};
    for (const Rot& r : rots) {
        const Mat4 m = uht::re::ToEngine({120, -40, 300}, r, uht::re::ToNeutral(Identity()), Identity());
        const auto v = uht::re::ToNeutral(m);
        const double yawDiff = std::remainder(v.rotation.yaw - r.yaw, 360.0);
        Check(Near(v.rotation.pitch, r.pitch) && Near(yawDiff, 0) && Near(v.rotation.roll, r.roll),
              "rotation " + std::to_string(r.pitch) + "," + std::to_string(r.yaw) + "," + std::to_string(r.roll) + " came back as " +
                  std::to_string(v.rotation.pitch) + "," + std::to_string(v.rotation.yaw) + "," + std::to_string(v.rotation.roll));
        Check(Near(v.location.x, 120) && Near(v.location.y, -40) && Near(v.location.z, 300), "location comes back");
        const Mat4 again = uht::re::ToEngine(v.location, v.rotation, v, m);
        bool same = true;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) same = same && Near(again.m[i][j], m.m[i][j], 1e-4);
        Check(same, "a matrix written back from its own view is unchanged");
    }
}

void TestLeftRow() {
    // An engine camera whose row 0 points left keeps it pointing left.
    Mat4 m = Identity();
    m.m[0][0] = -1.f;
    const auto v = uht::re::ToNeutral(m);
    Check(v.rowZeroSign == -1.f, "row 0 pointing left is read as such");
    const Mat4 back = uht::re::ToEngine(v.location, v.rotation, v, m);
    Check(Near(back.m[0][0], -1.f), "and written back pointing left");
}

bool SameBasis(const Mat4& a, const Mat4& b) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (!Near(a.m[i][j], b.m[i][j])) return false;
    return true;
}

Mat4 Turned(const Rot& r, const Mat4& base = Identity()) {
    return uht::re::ToEngine({0, 0, 0}, r, uht::re::ToNeutral(base), base);
}

void TestCarryTurn() {
    const Mat4 clean = Turned({5, 30, 0});
    const Mat4 drawn = Turned({5, 50, 0});
    Mat4 light = clean;
    light.m[3][0] = 7.f;
    ::cameraunlock::effects::CarryTurn(light.m, clean.m, drawn.m, 1.0);
    Check(SameBasis(light, drawn) && light.m[3][0] == 7.f, "a light lined up with the camera takes the camera's turn and keeps its place");

    // A pure yaw of 20 led by 1.5 is a yaw of 30.
    const Mat4 level = Identity();
    Mat4 led = level;
    ::cameraunlock::effects::CarryTurn(led.m, level.m, Turned({0, 20, 0}).m, 1.5);
    Check(SameBasis(led, Turned({0, 30, 0})), "a yaw of 20 times 1.5 is a yaw of 30");

    Mat4 still = Turned({-10, 100, 20});
    const Mat4 before = still;
    ::cameraunlock::effects::CarryTurn(still.m, clean.m, drawn.m, 0.0);
    Check(SameBasis(still, before), "a multiplier of 0 leaves the light alone");
    ::cameraunlock::effects::CarryTurn(still.m, clean.m, clean.m, 1.5);
    Check(SameBasis(still, before), "no turn leaves the light alone");

    // A light held off the view's axis keeps its offset from the view.
    Mat4 held = Turned({0, 10, 0});
    ::cameraunlock::effects::CarryTurn(held.m, level.m, Turned({0, 25, 0}).m, 1.0);
    Check(SameBasis(held, Turned({0, 35, 0})), "a light 10 off the view stays 10 off it");

    Mat4 scaled = level;
    for (int j = 0; j < 3; ++j) scaled.m[0][j] *= 2.f;
    ::cameraunlock::effects::CarryTurn(scaled.m, level.m, Turned({0, 20, 0}).m, 1.0);
    const double len = std::sqrt(double(scaled.m[0][0]) * scaled.m[0][0] + double(scaled.m[0][1]) * scaled.m[0][1] +
                                 double(scaled.m[0][2]) * scaled.m[0][2]);
    Check(Near(len, 2.0), "a scaled row keeps its length");
}

}  // namespace

namespace cu = ::cameraunlock::unreal;

bool SameQuat(const cu::FQuat4d& a, const cu::FQuat4d& b) {
    const double d = a.X * b.X + a.Y * b.Y + a.Z * b.Z + a.W * b.W;
    return Near(std::fabs(d), 1.0, 1e-6);
}

void TestEngineTurn() {
    // A head turn put on the engine camera's rows is the camera ToEngine draws for that turn.
    const Rot turns[] = {{0, 30, 0}, {20, 0, 0}, {0, 0, 25}, {15, -40, 10}};
    for (const Rot& r : turns) {
        const cu::FQuat4d t = uht::re::EngineTurn(cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll));
        Mat4 turned = Identity();
        for (int i = 0; i < 3; ++i) {
            const cu::FVector v = cu::QuatRotateVec(t, {turned.m[i][0], turned.m[i][1], turned.m[i][2]});
            turned.m[i][0] = static_cast<float>(v.X), turned.m[i][1] = static_cast<float>(v.Y), turned.m[i][2] = static_cast<float>(v.Z);
        }
        Check(SameBasis(turned, Turned(r)), "a shared-frame turn in the engine's frame turns the camera as the view does, for " +
                                                std::to_string(r.pitch) + " " + std::to_string(r.yaw) + " " + std::to_string(r.roll));
    }
    // A body with no turn faces +Z, which is behind an unturned camera: yaw 180.
    Check(Near(std::fabs(uht::re::FacingYaw({0, 0, 0, 1})), 180), "a body facing +Z faces yaw 180");
    const cu::FQuat4d quarter = uht::re::EngineTurn(cu::QuatFromEulerDeg(0, 90, 0));
    Check(Near(uht::re::FacingYaw(cu::QuatMul(quarter, {0, 0, 0, 1})), -90), "and turned 90 to the right faces yaw -90");
}

void TestNeckAndHead() {
    const cu::FQuat4d spine = cu::QuatFromEulerDeg(10, 70, -5);
    const cu::FQuat4d neckLocal = cu::QuatFromEulerDeg(-20, 5, 3);
    const cu::FQuat4d upper = cu::QuatFromEulerDeg(4, -3, 1);  // Neck_1, below the neck
    const cu::FQuat4d headLocal = cu::QuatFromEulerDeg(12, 8, -6);
    const cu::FQuat4d neckWorld = cu::QuatMul(spine, neckLocal);
    const cu::FQuat4d headParent = cu::QuatMul(neckWorld, upper);
    const cu::FQuat4d headWorld = cu::QuatMul(headParent, headLocal);
    const cu::FQuat4d turn = cu::QuatFromEulerDeg(15, 40, 10);
    cu::FQuat4d neck, head;
    uht::re::TurnNeckAndHead({spine, neckLocal, headParent, headLocal}, turn, 0.4, neck, head);
    const cu::FQuat4d neckAfter = cu::QuatMul(spine, neck);
    const cu::FQuat4d headAfter = cu::QuatMul(cu::QuatMul(neckAfter, upper), head);
    Check(SameQuat(headAfter, cu::QuatMul(turn, headWorld)), "the head ends turned by the whole turn");
    Check(SameQuat(neckAfter, cu::QuatMul(cu::QuatScaleTurn(turn, 0.4), neckWorld)), "the neck by its share of it");
}

void TestArmChain() {
    // Shoulder to hand, with a twist joint between the forearm and the hand.
    const cu::FQuat4d clavicle = cu::QuatFromEulerDeg(5, -60, 20);
    const cu::FQuat4d upperLocal = cu::QuatFromEulerDeg(-30, 10, 40);
    const cu::FQuat4d foreLocal = cu::QuatFromEulerDeg(0, 70, 0);
    const cu::FQuat4d twist = cu::QuatFromEulerDeg(0, 0, 15);
    const cu::FQuat4d handLocal = cu::QuatFromEulerDeg(10, -5, 30);
    const cu::FQuat4d upperWorld = cu::QuatMul(clavicle, upperLocal);
    const cu::FQuat4d foreWorld = cu::QuatMul(upperWorld, foreLocal);
    const cu::FQuat4d handParent = cu::QuatMul(foreWorld, twist);
    const cu::FQuat4d handWorld = cu::QuatMul(handParent, handLocal);
    const cu::FQuat4d turn = cu::QuatFromEulerDeg(-20, 60, 5);
    std::vector<cu::FQuat4d> out;
    uht::re::TurnChain({clavicle, upperWorld, handParent}, {upperLocal, foreLocal, handLocal}, {1.0 / 3, 1.0 / 3, 1.0 / 3}, turn, out);
    Check(out.size() == 3, "every joint gets a local rotation");
    const cu::FQuat4d upperAfter = cu::QuatMul(clavicle, out[0]);
    const cu::FQuat4d foreAfter = cu::QuatMul(upperAfter, out[1]);
    const cu::FQuat4d handAfter = cu::QuatMul(cu::QuatMul(foreAfter, twist), out[2]);
    Check(SameQuat(handAfter, cu::QuatMul(turn, handWorld)), "the hand ends turned by the whole turn, through a twist joint between");
    Check(SameQuat(upperAfter, cu::QuatMul(cu::QuatScaleTurn(turn, 1.0 / 3), upperWorld)), "the upper arm by its share");
    Check(SameQuat(foreAfter, cu::QuatMul(cu::QuatScaleTurn(turn, 2.0 / 3), foreWorld)), "the forearm by its share and the upper arm's");

    std::vector<cu::FQuat4d> one;
    uht::re::TurnChain({clavicle}, {upperLocal}, {1.0}, turn, one);
    Check(SameQuat(cu::QuatMul(clavicle, one[0]), cu::QuatMul(turn, upperWorld)), "a chain of one joint takes the whole turn");
}

void TestViewTurn() {
    const Mat4 clean = Turned({-8, 30, 0});
    const Mat4 drawn = Turned({4, 55, 3});
    const cu::FQuat4d q = uht::re::ViewTurn(clean, drawn, 1.0);
    bool same = true;
    for (int i = 0; i < 3; ++i) {
        const cu::FVector v = cu::QuatRotateVec(q, {clean.m[i][0], clean.m[i][1], clean.m[i][2]});
        same = same && Near(v.X, drawn.m[i][0]) && Near(v.Y, drawn.m[i][1]) && Near(v.Z, drawn.m[i][2]);
    }
    Check(same, "the view turn takes the clean camera's axes onto the drawn camera's");
    Check(SameQuat(uht::re::ViewTurn(clean, drawn, 1.5), cu::QuatScaleTurn(q, 1.5)), "and led by 1.5 is 1.5 of it about the same axis");

    // The same turn the light takes.
    Mat4 light = Turned({0, 10, 0});
    ::cameraunlock::effects::CarryTurn(light.m, clean.m, drawn.m, 1.5);
    const Mat4 held = Turned({0, 10, 0});
    const cu::FQuat4d led = uht::re::ViewTurn(clean, drawn, 1.5);
    bool carried = true;
    for (int i = 0; i < 3; ++i) {
        const cu::FVector v = cu::QuatRotateVec(led, {held.m[i][0], held.m[i][1], held.m[i][2]});
        carried = carried && Near(v.X, light.m[i][0]) && Near(v.Y, light.m[i][1]) && Near(v.Z, light.m[i][2]);
    }
    Check(carried, "it turns a light as CarryTurn does");
    Check(SameQuat(uht::re::ViewTurn(clean, clean, 1.5), {0, 0, 0, 1}), "no view turn is no turn");
}

// A camera turned by `r` in the shared frame and moved to `at`, in metres.
Mat4 Placed(const Rot& r, float x, float y, float z) {
    Mat4 m = Turned(r);
    m.m[3][0] = x, m.m[3][1] = y, m.m[3][2] = z;
    return m;
}


void TestSameCamera() {
    const Mat4 camera = Placed({-10, 40, 0}, 12.f, 1.5f, -30.f);
    Check(uht::re::SameCamera(camera, camera), "a camera is the same as itself");
    Mat4 drift = camera;
    drift.m[0][0] += 1e-6f, drift.m[3][2] += 5e-5f;
    Check(uht::re::SameCamera(camera, drift), "rebuilt with float drift it is the same");
    Mat4 moved = camera;
    moved.m[3][0] += 0.001f;
    Check(!uht::re::SameCamera(camera, moved), "moved a millimetre it is not");
    Check(!uht::re::SameCamera(camera, Placed({-10, 40.1, 0}, 12.f, 1.5f, -30.f)), "turned a tenth of a degree it is not");
}

void TestRepin() {
    const Mat4 clean = Placed({-10, 40, 0}, 12.f, 1.5f, -30.f);
    // First person: the eye 1.8 m ahead of, 0.4 m beside and 0.1 m above the game's camera, the head turned and leaning.
    Mat4 drawn = Placed({5, 65, 8}, 0, 0, 0);
    float eye[3];
    const float ahead[3] = {0.4f, 0.1f, -1.8f};
    uht::re::MovePoint(clean, ahead, eye);
    drawn.m[3][0] = eye[0], drawn.m[3][1] = eye[1], drawn.m[3][2] = eye[2];
    const Mat4 repin = uht::re::Repin(clean, drawn);
    const float seen[][3] = {{0, 0, -5}, {2, -1, -12}, {-3, 2, -0.5f}, {0.3f, 0.2f, 4}};
    for (const auto& q : seen) {
        float world[3], moved[3], fromClean[3];
        uht::re::MovePoint(drawn, q, world);
        uht::re::MovePoint(repin, world, moved);
        uht::re::MovePoint(clean, q, fromClean);
        Check(Near(moved[0], fromClean[0]) && Near(moved[1], fromClean[1]) && Near(moved[2], fromClean[2]),
              "a point the drawn view sees at " + std::to_string(q[0]) + " " + std::to_string(q[1]) + " " + std::to_string(q[2]) +
                  " is moved to where the game's camera sees it there");
    }
    float same[3];
    const float at[3] = {3, 4, 5};
    uht::re::MovePoint(uht::re::Repin(clean, clean), at, same);
    Check(Near(same[0], 3) && Near(same[1], 4) && Near(same[2], 5), "with no pose a point stays where it is");
    // A camera with a scaled row, as some engine cameras are built.
    Mat4 scaled = clean;
    for (int c = 0; c < 3; ++c) scaled.m[0][c] *= -1.f;
    float back[3], world[3];
    uht::re::MovePoint(scaled, at, world);
    uht::re::MovePoint(uht::re::Repin(clean, scaled), world, back);
    float expect[3];
    uht::re::MovePoint(clean, at, expect);
    Check(Near(back[0], expect[0]) && Near(back[1], expect[1]) && Near(back[2], expect[2]), "a mirrored row inverts as well");

    // The HUD projects from the camera as it is now, which has turned and moved
    // since the pose was taken: a point that camera with the head pose on it sees
    // at q goes where the camera itself sees q.
    const Mat4 moved = Placed({-4, 52, 0}, 13.f, 1.5f, -29.5f);
    const Mat4 fromMoved = uht::re::RepinAt(moved, clean, drawn);
    for (const auto& q : seen) {
        float inDrawn[3], asClean[3], inWorld[3], got[3], want[3];
        uht::re::MovePoint(drawn, q, inDrawn);
        uht::re::MovePoint(uht::re::Repin(Identity(), clean), inDrawn, asClean);
        uht::re::MovePoint(moved, asClean, inWorld);
        uht::re::MovePoint(fromMoved, inWorld, got);
        uht::re::MovePoint(moved, q, want);
        Check(Near(got[0], want[0]) && Near(got[1], want[1]) && Near(got[2], want[2]),
              "a point is moved to where a camera that moved on sees it with the head pose on it");
    }
    const Mat4 fromClean = uht::re::RepinAt(clean, clean, drawn);
    bool equal = true;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) equal = equal && Near(fromClean.m[r][c], repin.m[r][c]);
    Check(equal, "from the camera the pose was taken on it is Repin");
    Check(uht::re::WithinAFrame(clean, Placed({-10, 55, 0}, 14.f, 1.5f, -30.f)), "a turn of 15 degrees and a 2 m move is within a frame");
    Check(!uht::re::WithinAFrame(clean, Placed({-10, 70, 0}, 12.f, 1.5f, -30.f)), "a turn of 30 degrees is not");
}

// Where `m` (a view-projection) puts the world point `w`, after the divide.
void Project(const Mat4& m, const float w[3], float out[2]) {
    float clip[4];
    for (int c = 0; c < 4; ++c) clip[c] = w[0] * m.m[0][c] + w[1] * m.m[1][c] + w[2] * m.m[2][c] + m.m[3][c];
    out[0] = clip[0] / clip[3];
    out[1] = clip[1] / clip[3];
}

Mat4 Product(const Mat4& a, const Mat4& b) {
    Mat4 out{};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 4; ++k) out.m[r][c] += a.m[r][k] * b.m[k][c];
    return out;
}

void TestRepinViewProj() {
    // A lens as Resident Evil 4 keeps it beside its camera status: x and y
    // scaled, the camera's -z put in w, an infinite far plane.
    Mat4 lens{};
    lens.m[0][0] = 1.356f;
    lens.m[1][1] = 2.411f;
    lens.m[2][2] = -1.f;
    lens.m[2][3] = -1.f;
    lens.m[3][2] = -0.01f;
    // The camera the HUD projects from stands 1.75 m behind the eye the view
    // is drawn from, as Resident Evil 4's status does in first person.
    const Mat4 status = Placed({-10, 40, 0}, 12.f, 1.5f, -28.25f);
    const Mat4 drawn = Placed({5, 65, 8}, 12.4f, 1.6f, -30.f);
    const Mat4 viewProj = Product(uht::re::Repin(Identity(), status), lens);
    const Mat4 handed = uht::re::RepinViewProj(viewProj, status, status, drawn);
    const Mat4 drawnViewProj = Product(uht::re::Repin(Identity(), drawn), lens);
    // Points 6 m ahead of the drawn camera, across and up.
    float points[3][3];
    for (int i = 0; i < 3; ++i)
        for (int c = 0; c < 3; ++c) points[i][c] = drawn.m[3][c] - 6.f * drawn.m[2][c] + (i - 1) * 1.5f * drawn.m[0][c] + 0.5f * i * drawn.m[1][c];
    for (const auto& w : points) {
        float got[2], want[2];
        Project(handed, w, got);
        Project(drawnViewProj, w, want);
        Check(Near(got[0], want[0]) && Near(got[1], want[1]), "the handed view-projection puts a point where the drawn view does");
    }
    // The status read has turned and moved on since the pose was taken: it is
    // handed its own view with the head pose on it, through its own lens.
    const Mat4 moved = Placed({-4, 52, 0}, 13.f, 1.5f, -27.75f);
    const Mat4 handedMoved = uht::re::RepinViewProj(Product(uht::re::Repin(Identity(), moved), lens), moved, status, drawn);
    const Mat4 movedPosed = Product(uht::re::RepinView(uht::re::Repin(Identity(), moved), status, drawn), lens);
    for (const auto& w : points) {
        float got[2], want[2];
        Project(handedMoved, w, got);
        Project(movedPosed, w, want);
        Check(Near(got[0], want[0]) && Near(got[1], want[1]), "a status that moved on is handed its own view with the head pose on it");
    }
}

void TestRepinView() {
    const Mat4 clean = Placed({-10, 40, 0}, 12.f, 1.5f, -30.f);
    const Mat4 drawn = Placed({5, 65, 8}, 12.4f, 1.6f, -29.f);
    const Mat4 repin = uht::re::Repin(clean, drawn);
    // The game's view matrix: the inverse of its camera's world matrix.
    const Mat4 view = uht::re::Repin(Identity(), clean);
    Check(uht::re::ViewOf(clean, view, 1e-4f, 1e-3f), "the inverse of a camera's world matrix is its view");
    const Mat4 handed = uht::re::RepinView(view, clean, drawn);
    const float points[][3] = {{14, 0, -30}, {10, 3, -25}, {12, 1.5f, -40}};
    for (const auto& w : points) {
        float moved[3], expect[3], got[3];
        uht::re::MovePoint(repin, w, moved);
        uht::re::MovePoint(view, moved, expect);
        uht::re::MovePoint(handed, w, got);
        Check(Near(got[0], expect[0]) && Near(got[1], expect[1]) && Near(got[2], expect[2]),
              "the handed view sees a point where the game's view sees it repinned");
        float fromDrawn[3];
        uht::re::MovePoint(uht::re::Repin(Identity(), drawn), w, fromDrawn);
        Check(Near(got[0], fromDrawn[0]) && Near(got[1], fromDrawn[1]) && Near(got[2], fromDrawn[2]),
              "the handed view sees a point where the drawn view sees it");
    }
    // The camera the HUD reads has turned and moved on since the pose was
    // taken: it is handed that camera with the same head pose on it.
    const Mat4 moved = Placed({-4, 52, 0}, 13.f, 1.5f, -29.5f);
    const Mat4 handedMoved = uht::re::RepinView(uht::re::Repin(Identity(), moved), clean, drawn);
    for (const auto& w : points) {
        // Seen from `moved` with the head pose on it: into `moved`'s frame,
        // read there as `clean`'s, and seen from `drawn`.
        float got[3], inMoved[3], asClean[3], expect[3];
        uht::re::MovePoint(handedMoved, w, got);
        uht::re::MovePoint(uht::re::Repin(Identity(), moved), w, inMoved);
        uht::re::MovePoint(clean, inMoved, asClean);
        uht::re::MovePoint(uht::re::Repin(Identity(), drawn), asClean, expect);
        Check(Near(got[0], expect[0]) && Near(got[1], expect[1]) && Near(got[2], expect[2]),
              "a camera that moved on is handed its own view with the head pose on it");
    }
    Check(!uht::re::ViewOf(Placed({-10, 70, 0}, 12.f, 1.5f, -30.f), view, 0.35f, 3.f), "a camera turned 30 degrees away is not the view's");
    Check(!uht::re::ViewOf(Placed({-10, 40, 0}, 16.f, 1.5f, -30.f), view, 0.35f, 3.f), "a camera 4 m away is not the view's");
    Check(uht::re::ViewOf(Placed({-10, 55, 0}, 14.f, 1.5f, -30.f), view, 0.35f, 3.f), "a camera turned 15 degrees and moved 2 m in a frame is still the view's");
}


// A shot's start and turn as a via.Quaternion, laid out as a world matrix: the
// turned +Z in row 2 is the way a [reticle.fire] transform's shot goes.
void TestTransformMatrix() {
    const float at[3] = {1.f, 2.f, -3.f};
    const Mat4 still = uht::re::TransformMatrix(at, {0.f, 0.f, 0.f, 1.f});
    Check(Near(still.m[0][0], 1) && Near(still.m[1][1], 1) && Near(still.m[2][2], 1) && Near(still.m[2][0], 0) && Near(still.m[3][0], 1) &&
              Near(still.m[3][1], 2) && Near(still.m[3][2], -3) && Near(still.m[3][3], 1),
          "no turn keeps the axes in their rows and the start in row 3");
    const float s = static_cast<float>(std::sqrt(0.5));
    const Mat4 right = uht::re::TransformMatrix(at, {0.f, s, 0.f, s});
    Check(Near(right.m[2][0], 1) && Near(right.m[2][1], 0) && Near(right.m[2][2], 0) && Near(right.m[0][2], -1) && Near(right.m[1][1], 1),
          "a quarter turn about +Y takes +Z to +X and +X to -Z");
}

// A shot along the camera that starts beside it, as Resident Evil 2 and 3 start
// one: moved onto the line through the eye it goes the same way and starts as
// far along it, so what the eye sees under the mark is what the shot meets.
void TestShotOntoTheView() {
    const float at[3] = {4.f, 1.5f, -9.f};
    const Mat4 eye = uht::re::TransformMatrix(at, {0.1f, 0.35f, 0.f, static_cast<float>(std::sqrt(1 - 0.01 - 0.1225))});
    Mat4 shot = eye;
    for (int i = 0; i < 3; ++i) shot.m[3][i] += 0.36f * eye.m[0][i] - 0.12f * eye.m[1][i] + 0.05f * eye.m[2][i];
    const uht::re::Aside aside = uht::re::AsideOf(shot, eye);
    Check(Near(aside.across, 0.36) && Near(aside.up, -0.12), "how far across and up from the eye's line the shot starts");
    uht::re::MoveBack(shot, aside);
    for (int i = 0; i < 3; ++i) {
        Check(Near(shot.m[3][i], eye.m[3][i] + 0.05 * eye.m[2][i]), "the shot starts on the eye's line, as far along it as the game starts it");
        Check(shot.m[2][i] == eye.m[2][i], "the shot goes the way the game sends it");
    }
}

Mat4 ShotBeside(const Mat4& eye, float across) {
    Mat4 shot = eye;
    for (int i = 0; i < 3; ++i) shot.m[3][i] += across * eye.m[0][i];
    return shot;
}

bool Same(const Mat4& a, const Mat4& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

void TestOnlyThePlayersShotIsHeld() {
    const float at[3] = {4.f, 1.5f, -9.f};
    const Mat4 eye = uht::re::TransformMatrix(at, {0.f, 0.f, 0.f, 1.f});
    const int mine = 0, partners = 0;
    uht::re::ShotHold hold;
    hold.SetGun(&mine);

    Mat4 other = ShotBeside(eye, 2.f);
    hold.OnShot(&partners, other);
    Check(!hold.Hold(eye), "another gun's shot does not start the hold");

    Mat4 shot = ShotBeside(eye, 0.36f);
    hold.OnShot(&mine, shot);
    Check(Same(shot, ShotBeside(eye, 0.36f)), "the player's shot is as the game makes it until it is held");
    Mat4 between = ShotBeside(eye, 2.f);
    hold.OnShot(&partners, between);
    Check(hold.Hold(eye) && Near(hold.Moved().across, 0.36), "the hold is measured off the player's gun, not off one that answered after it");

    hold.OnShot(&partners, other);
    Check(Same(other, ShotBeside(eye, 2.f)), "another gun's shot is not moved while the player's is held");
    hold.OnShot(&mine, shot);
    Check(Near(shot.m[3][0], eye.m[3][0]), "the player's shot starts on the view's line while it is held");

    hold.SetGun(&partners);
    hold.OnShot(&partners, other);
    Check(Same(other, ShotBeside(eye, 2.f)), "a gun just taken out is not moved by the last gun's offset");
    hold.SetGun(nullptr);
    hold.OnShot(nullptr, other);
    Check(!hold.Hold(eye), "with no gun out nothing is held");
}

void TestShotIsReleasedWhenTheFrameThrows() {
    const float at[3] = {0.f, 1.5f, 0.f};
    const Mat4 eye = uht::re::TransformMatrix(at, {0.f, 0.f, 0.f, 1.f});
    const int gun = 0;
    uht::re::ShotHold hold;
    hold.SetGun(&gun);
    const auto frame = [&](bool fails) {
        Mat4 shot = ShotBeside(eye, 0.36f);
        hold.OnShot(&gun, shot);
        hold.Hold(eye);
        if (fails) throw std::runtime_error("the frame died");
    };
    uht::re::ReleasedOnThrow(hold, [&] { frame(false); });
    Mat4 shot = ShotBeside(eye, 0.36f);
    hold.OnShot(&gun, shot);
    Check(Near(shot.m[3][0], 0), "a frame that ran leaves the shot held");
    bool thrown = false;
    try {
        uht::re::ReleasedOnThrow(hold, [&] { frame(true); });
    } catch (const std::runtime_error&) {
        thrown = true;
    }
    Check(thrown, "the frame's own throw goes on");
    shot = ShotBeside(eye, 0.36f);
    hold.OnShot(&gun, shot);
    Check(Same(shot, ShotBeside(eye, 0.36f)), "a frame that threw leaves no offset on the shot");
}

void RunFrameTests() {
    TestShotOntoTheView();
    TestOnlyThePlayersShotIsHeld();
    TestShotIsReleasedWhenTheFrameThrows();
    TestIdentity();
    TestTurns();
    TestRoundTrip();
    TestLeftRow();
    TestCarryTurn();
    TestEngineTurn();
    TestNeckAndHead();
    TestArmChain();
    TestViewTurn();
    TestRepin();
    TestRepinView();
    TestRepinViewProj();
    TestSameCamera();
    TestTransformMatrix();
}
