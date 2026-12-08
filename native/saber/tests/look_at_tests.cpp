// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The combine camera hooks' views, checked against the matrix
// D3DXMatrixLookAtLH builds (mirror_math's LookAtLH, checked in its own tests).

#include <cmath>

#include "combine/look_at.h"
#include "combine/mirror/mirror_math.h"
#include "test_support.h"

using saber_test::Check;
using uht::saber::basis::Basis;
namespace look_at = uht::saber::combine::look_at;
namespace m = uht::saber::combine::mirror;

namespace {

bool Near(const float a[3], m::Vec3 b) {
    return std::fabs(a[0] - b.x) < 1e-5f && std::fabs(a[1] - b.y) < 1e-5f && std::fabs(a[2] - b.z) < 1e-5f;
}

// Whether `b` is the camera of D3DX's look-at view of (eye, at, up).
bool IsLookAt(const Basis& b, m::Vec3 eye, m::Vec3 at, m::Vec3 up) {
    const m::Mat4 view = m::LookAtLH(eye, at, up);
    return Near(b.right, m::ViewRight(view)) && Near(b.up, m::ViewUp(view)) && Near(b.forward, m::ViewForward(view)) &&
           Near(b.eye, eye);
}

}  // namespace

int main() {
    saber_test::Run("look_at", [&] {
        const m::Vec3 eye{3.0f, 1.5f, -7.0f}, at{4.0f, 1.0f, -2.0f}, up{0.0f, 1.0f, 0.0f};
        const float e[3] = {eye.x, eye.y, eye.z}, a[3] = {at.x, at.y, at.z}, u[3] = {up.x, up.y, up.z};

        const m::Mat4 view = m::LookAtLH(eye, at, up);
        const Basis read = look_at::FromView(&view.m[0][0], e);
        Check(IsLookAt(read, eye, at, up), "a look-at matrix's first three columns are the camera's right, up and forward");
        float written[16];
        look_at::ToView(read, written);
        bool same = true;
        for (int k = 0; k < 16; ++k) same &= std::fabs(written[k] - (&view.m[0][0])[k]) < 1e-5f;
        Check(same, "a camera read from a look-at matrix writes the same matrix back");

        Basis set{};
        float distance = 0;
        Check(look_at::FromSetter(e, a, u, set, distance) && IsLookAt(set, eye, at, up),
              "the setter's camera is the look-at camera of its eye, target and up");
        Check(std::fabs(distance - m::Length(m::Sub(at, eye))) < 1e-5f, "the setter's distance is from the eye to the target");

        const float origin[3] = {0, 0, 0}, above[3] = {0, 5, 0}, ahead[3] = {0, 0, 5}, upY[3] = {0, 1, 0}, upZ[3] = {0, 0, 1};
        Check(look_at::FromSetter(origin, above, upY, set, distance) && IsLookAt(set, {0, 0, 0}, {0, 5, 0}, {0, 0, 1}),
              "a view along the up it is given is built with world Z for up");
        Check(look_at::FromSetter(origin, ahead, upZ, set, distance) && IsLookAt(set, {0, 0, 0}, {0, 0, 5}, {0, 1, 0}),
              "a view along both the given up and world Z is built with world Y for up");
        Check(!look_at::FromSetter(e, e, u, set, distance), "a target on the eye gives no camera");
    });
    return saber_test::Summary("look_at");
}
