// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Picking the glass out of a mirror head's triangles.

#include "combine/mirror/mirror_glass.h"

#include "test_support.h"

#include <cstdio>
#include <vector>

using namespace uht::saber::combine::mirror;
using saber_test::Check;
using saber_test::CheckClose;

namespace {

// Two triangles covering the rectangle, wound clockwise seen from the side
// `front` points to.
void AddQuad(std::vector<Triangle>& out, Vec3 centre, Vec3 u, Vec3 v, Vec3 front) {
    const Vec3 p00 = Sub(Sub(centre, u), v);
    const Vec3 p10 = Sub(Add(centre, u), v);
    const Vec3 p11 = Add(Add(centre, u), v);
    const Vec3 p01 = Add(Sub(centre, u), v);
    Triangle t1{p00, p01, p11};
    Triangle t2{p00, p11, p10};
    if (Dot(Cross(Sub(t1.b, t1.a), Sub(t1.c, t1.a)), front) < 0.0f) {
        t1 = {p00, p11, p01};
        t2 = {p00, p10, p11};
    }
    out.push_back(t1);
    out.push_back(t2);
}

// A mirror head 0.06 m deep, 0.30 m long and 0.40 m tall, glass on its -x face,
// on an arm 0.02 m square running out along +y.
std::vector<Triangle> MirrorHead() {
    std::vector<Triangle> t;
    const Vec3 c = {0.0f, 0.35f, 0.0f};
    AddQuad(t, Add(c, {-0.03f, 0, 0}), {0, 0.15f, 0}, {0, 0, 0.20f}, {-1, 0, 0});  // glass
    AddQuad(t, Add(c, {0.03f, 0, 0}), {0, 0.15f, 0}, {0, 0, 0.20f}, {1, 0, 0});    // back
    AddQuad(t, Add(c, {0, 0.15f, 0}), {0.03f, 0, 0}, {0, 0, 0.20f}, {0, 1, 0});
    AddQuad(t, Add(c, {0, -0.15f, 0}), {0.03f, 0, 0}, {0, 0, 0.20f}, {0, -1, 0});
    AddQuad(t, Add(c, {0, 0, 0.20f}), {0.03f, 0, 0}, {0, 0.15f, 0}, {0, 0, 1});
    AddQuad(t, Add(c, {0, 0, -0.20f}), {0.03f, 0, 0}, {0, 0.15f, 0}, {0, 0, -1});
    AddQuad(t, {-0.01f, 0.1f, 0}, {0, 0.1f, 0}, {0, 0, 0.01f}, {-1, 0, 0});  // arm, rear side
    return t;
}

void PicksTheRearFace() {
    std::printf("FindGlass\n");
    Glass g;
    const bool found = FindGlass(MirrorHead(), {-1, 0, 0}, 0.01f, g);
    if (!Check(found, "a mirror head has glass")) return;
    Check(g.triangles.size() == 2, "the glass is the two triangles of the rear face");
    CheckClose(g.area, 0.3f * 0.4f, "and covers the whole face");
    Check(g.plane.n.x < -0.999f, "its face looks back along the truck");
    CheckClose(g.centre.x, -0.03f, "its centre is on the rear face: x");
    CheckClose(g.centre.y, 0.35f, "y");
    CheckClose(g.centre.z, 0.0f, "z");
    const std::vector<Triangle> head = MirrorHead();
    bool same = g.sources.size() == g.triangles.size();
    for (size_t i = 0; same && i < g.sources.size(); ++i) {
        const Triangle& a = head[g.sources[i]];
        const Triangle& b = g.triangles[i];
        same = a.a.x == b.a.x && a.a.y == b.a.y && a.a.z == b.a.z && a.c.x == b.c.x && a.c.y == b.c.y
               && a.c.z == b.c.z;
    }
    Check(same, "each glass triangle names where it was in the list handed in");
}

void IgnoresFacesLookingForward() {
    Glass g;
    std::vector<Triangle> front_only;
    AddQuad(front_only, {0.03f, 0.35f, 0}, {0, 0.15f, 0}, {0, 0, 0.2f}, {1, 0, 0});
    Check(!FindGlass(front_only, {-1, 0, 0}, 0.01f, g),
          "the back of the mirror, facing forward, is never the glass");
}

void JoinsCoplanarPiecesOnly() {
    std::vector<Triangle> t;
    // The glass split in two halves, and a smaller step 1 cm proud of it.
    AddQuad(t, {-0.03f, 0.30f, 0}, {0, 0.05f, 0}, {0, 0, 0.2f}, {-1, 0, 0});
    AddQuad(t, {-0.03f, 0.40f, 0}, {0, 0.05f, 0}, {0, 0, 0.2f}, {-1, 0, 0});
    AddQuad(t, {-0.04f, 0.50f, 0}, {0, 0.04f, 0}, {0, 0, 0.2f}, {-1, 0, 0});
    Glass g;
    if (!Check(FindGlass(t, {-1, 0, 0}, 0.01f, g), "a split glass is found")) return;
    Check(g.triangles.size() == 4, "both halves of one plane are one glass");
    CheckClose(g.centre.y, 0.35f, "and the step in another plane is not part of it");
}

void TooSmallIsNoGlass() {
    std::vector<Triangle> t;
    AddQuad(t, {-0.03f, 0.3f, 0}, {0, 0.02f, 0}, {0, 0, 0.02f}, {-1, 0, 0});
    Glass g;
    Check(!FindGlass(t, {-1, 0, 0}, 0.01f, g), "a 4 cm square is a reflector, not a mirror");
}

}  // namespace

int main() {
    std::printf("MudRunner head tracking - mirror glass tests\n");
    std::printf("=====================================================\n");
    saber_test::Run("PicksTheRearFace", [] { PicksTheRearFace(); });
    saber_test::Run("IgnoresFacesLookingForward", [] { IgnoresFacesLookingForward(); });
    saber_test::Run("JoinsCoplanarPiecesOnly", [] { JoinsCoplanarPiecesOnly(); });
    saber_test::Run("TooSmallIsNoGlass", [] { TooSmallIsNoGlass(); });
    return saber_test::Summary("mirror glass");
}
