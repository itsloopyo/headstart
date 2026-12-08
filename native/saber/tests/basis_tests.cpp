// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "basis.h"
#include "test_support.h"

using saber_test::Check;
using namespace uht::saber::basis;

namespace {

void Set(float out[3], float x, float y, float z) { out[0] = x, out[1] = y, out[2] = z; }
float Dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

bool Near(const float a[3], const float b[3], float eps = 1e-4f) {
    return std::fabs(a[0] - b[0]) < eps && std::fabs(a[1] - b[1]) < eps && std::fabs(a[2] - b[2]) < eps;
}

// A camera turned by yaw about world up, then pitch, then roll, in either
// handedness: `rightSign` -1 gives RoadCraft's right x up = -forward.
Basis Camera(float yawDeg, float pitchDeg, float rollDeg, float rightSign) {
    const float y = yawDeg * 0.0174532925f, p = pitchDeg * 0.0174532925f, r = rollDeg * 0.0174532925f;
    // Forward and up of a yaw-then-pitch camera in a Y-up world, X to the right when rightSign is +1.
    float f[3] = {rightSign * std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};
    float u0[3] = {-rightSign * std::sin(y) * std::sin(p), std::cos(p), -std::cos(y) * std::sin(p)};
    float r0[3] = {rightSign * std::cos(y), 0, -std::sin(y)};
    Basis b{};
    for (int k = 0; k < 3; ++k) {
        b.forward[k] = f[k];
        b.right[k] = r0[k] * std::cos(r) + u0[k] * std::sin(r);
        b.up[k] = u0[k] * std::cos(r) - r0[k] * std::sin(r);
    }
    Set(b.eye, 12.5f, 3.25f, -40.0f);
    return b;
}

void RoundTrip(float rightSign, const char* name) {
    bool ok = true;
    for (float yaw : {0.f, 35.f, -120.f, 179.f})
        for (float pitch : {0.f, 25.f, -60.f})
            for (float roll : {0.f, 10.f, -30.f}) {
                const Basis b = Camera(yaw, pitch, roll, rightSign);
                const Neutral n = ToNeutral(b);
                const Basis back = FromNeutral(n.location, n.rotation, n.mirror);
                ok = ok && Near(back.forward, b.forward) && Near(back.right, b.right) && Near(back.up, b.up) &&
                     Near(back.eye, b.eye);
            }
    Check(ok, name);
}

// The head's yaw right and pitch up, applied in the neutral frame, turn the
// forward row toward the game's own right and up rows.
void Turns(float rightSign, const char* name) {
    const Basis b = Camera(20, -10, 5, rightSign);
    Neutral n = ToNeutral(b);
    n.rotation.yaw += 30;
    const Basis yawed = FromNeutral(n.location, n.rotation, n.mirror);
    n = ToNeutral(b);
    n.rotation.pitch += 20;
    const Basis pitched = FromNeutral(n.location, n.rotation, n.mirror);
    Check(Dot3(yawed.forward, b.right) > 0.45f && Dot3(pitched.forward, b.up) > 0.3f, name);
}

}  // namespace

int main() {
    saber_test::Run("basis", [&] {
        const Basis straight = Camera(0, 0, 0, 1);
        const Neutral n = ToNeutral(straight);
        Check(n.mirror == 1 && std::fabs(n.rotation.pitch) < 1e-4 && std::fabs(n.rotation.yaw) < 1e-4 &&
                  std::fabs(n.rotation.roll) < 1e-4,
              "a camera on world forward with right x up = forward is the neutral identity");
        Check(std::fabs(n.location.x - -4000) < 1e-3 && std::fabs(n.location.y - 1250) < 1e-3 &&
                  std::fabs(n.location.z - 325) < 1e-3,
              "the eye goes from metres with Y up to centimetres with Z up");
        Check(ToNeutral(Camera(0, 0, 0, -1)).mirror == -1, "right x up = -forward (RoadCraft) mirrors the world");
        const Neutral up = ToNeutral(Camera(0, 30, 0, 1));
        Check(std::fabs(up.rotation.pitch - 30) < 1e-3, "a camera pitched toward world up reads as pitch up");
        const Neutral rolled = ToNeutral(Camera(0, 0, 15, 1));
        const Basis rolledBack = FromNeutral(rolled.location, {0, 0, rolled.rotation.roll}, rolled.mirror);
        Check(std::fabs(rolled.rotation.roll) > 14.9 && Near(rolledBack.right, Camera(0, 0, 15, 1).right),
              "roll survives on its own, with its sign");
        saber_test::Run("RoundTrip", [&] { RoundTrip(1, "every SnowRunner-handed basis comes back as it went in"); });
        saber_test::Run("RoundTrip", [&] { RoundTrip(-1, "every RoadCraft-handed basis comes back as it went in"); });
        saber_test::Run("Turns", [&] { Turns(1, "yaw right and pitch up turn toward the game's right and up rows (SnowRunner handedness)"); });
        saber_test::Run("Turns", [&] { Turns(-1, "yaw right and pitch up turn toward the game's right and up rows (RoadCraft handedness)"); });
    });
    return saber_test::Summary("basis");
}
