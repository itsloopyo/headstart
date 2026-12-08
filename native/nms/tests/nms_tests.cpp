// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The No Man's Sky backend's checks: the camera frame against the shared one,
// the aim projection, the torch turn, the cull hand-over, the crosshair
// layout, the code shapes discovery matches, profiles, and, for every exe named in NMS_GAME_EXES
// (semicolon separated), discovery over the real thing, with the values the
// fleet mod pinned for the builds it pinned. A failed check is counted and the
// run goes on.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "cull.h"
#include "discovery.h"
#include "discovery_match.h"
#include "frame.h"
#include "pose.h"
#include "profile.h"
#include "reticle_layout.h"
#include "torch.h"
#include "view_hook.h"

namespace {

using namespace uht::nms;

int g_checks = 0, g_failures = 0;

bool Check(bool cond, const std::string& what) {
    ++g_checks;
    std::printf("  %s %s\n", cond ? "ok:  " : "FAIL:", what.c_str());
    if (!cond) ++g_failures;
    return cond;
}

bool Near(double a, double b, double tol = 1e-4) { return std::fabs(a - b) <= tol; }

// A camera facing `forward` (unit) with world +y up and no roll.
void Facing(const float f[3], const float p[3], float* rows) {
    std::memset(rows, 0, kRowFloats * sizeof(float));
    // back = -forward; right = up x back for a right-handed frame (x right, y up, z back).
    const float back[3] = {-f[0], -f[1], -f[2]};
    const float wu[3] = {0, 1, 0};
    float right[3] = {wu[1] * back[2] - wu[2] * back[1], wu[2] * back[0] - wu[0] * back[2], wu[0] * back[1] - wu[1] * back[0]};
    const float rl = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
    for (float& v : right) v /= rl;
    const float up[3] = {back[1] * right[2] - back[2] * right[1], back[2] * right[0] - back[0] * right[2], back[0] * right[1] - back[1] * right[0]};
    for (int i = 0; i < 3; ++i) rows[i] = right[i], rows[4 + i] = up[i], rows[8 + i] = back[i], rows[12 + i] = p[i];
    rows[15] = 1;
    rows[16] = 7;  // the fifth row is the engine's own and survives
}

void Frame() {
    std::printf("Frame\n");
    const float f[3] = {0, 0, -1}, p[3] = {2, 3, 4};
    float rows[kRowFloats];
    Facing(f, p, rows);
    Check(IsCameraRows(rows), "a camera looking down -z with +y up is a camera");
    const SharedView v = ToShared(rows);
    Check(Near(v.rotation.pitch, 0) && Near(v.rotation.yaw, 0) && Near(v.rotation.roll, 0), "and faces the shared frame's zero");
    Check(Near(v.location.x, -400) && Near(v.location.y, 200) && Near(v.location.z, 300), "the position comes across as (-z, x, y) in centimetres");

    SharedView turned = v;
    turned.rotation.yaw = 30;
    float out[kRowFloats];
    ToEngine(turned, rows, out);
    // A yaw to the right turns the forward (-back) toward +x, the camera's right.
    Check(Near(-out[8], 0.5) && Near(-out[10], -std::sqrt(3.0) / 2), "a yaw of +30 turns the view toward the camera's right");
    Check(out[16] == 7 && out[15] == 1, "and keeps the rows' own fourth floats and fifth row");
    turned.rotation = {20, 0, 0};
    ToEngine(turned, rows, out);
    Check(-out[9] > 0.3, "a pitch of +20 raises the forward");
    turned.rotation = {0, 0, 15};
    ToEngine(turned, rows, out);
    Check(out[1] < -0.2 || out[1] > 0.2, "a roll tips the right axis out of the horizon");

    const uht::Rot cases[] = {{10, 20, 5}, {-35, 170, -20}, {60, -90, 30}, {-5, -179, 0}};
    for (const uht::Rot& rot : cases) {
        ToEngine({{100, -50, 25}, rot}, rows, out);
        const SharedView back = ToShared(out);
        char what[160];
        std::snprintf(what, sizeof(what), "pitch %.0f yaw %.0f roll %.0f survives the engine frame and comes back", rot.pitch, rot.yaw, rot.roll);
        double dyaw = std::fmod(back.rotation.yaw - rot.yaw + 540.0, 360.0) - 180.0;
        Check(IsCameraRows(out) && Near(back.rotation.pitch, rot.pitch, 1e-3) && Near(dyaw, 0, 1e-3) && Near(back.rotation.roll, rot.roll, 1e-3) &&
                  Near(back.location.x, 100, 1e-2) && Near(back.location.y, -50, 1e-2) && Near(back.location.z, 25, 1e-2),
              what);
    }
    float bad[kRowFloats];
    std::memcpy(bad, rows, sizeof(bad));
    bad[8] = 2;
    Check(!IsCameraRows(bad), "a back axis of length 2 is not a camera");
    float mirrored[kRowFloats];
    std::memcpy(mirrored, rows, sizeof(mirrored));
    for (int i = 0; i < 3; ++i) mirrored[i] = -mirrored[i];
    Check(!IsCameraRows(mirrored), "a mirrored block (right x up = -back) is not a camera");
}

double Dot3(const float* a, const float* b) { return double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2]; }

void Unit(float* v) {
    const double n = std::sqrt(Dot3(v, v));
    for (int i = 0; i < 3; ++i) v[i] = static_cast<float>(v[i] / n);
}

void Cross(const float* a, const float* b, float* out) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

// A camera standing on `up` (unit), its level heading `heading` (unit, across
// `up`), pitched up `pitchDeg` with its horizon level, at `p`.
void Standing(const float* up, const float* heading, double pitchDeg, const float* p, float* rows) {
    const double c = std::cos(pitchDeg / kRadToDeg), s = std::sin(pitchDeg / kRadToDeg);
    float forward[3], right[3], camUp[3];
    for (int i = 0; i < 3; ++i) forward[i] = static_cast<float>(c * heading[i] + s * up[i]);
    Cross(forward, up, right);
    Unit(right);
    Cross(right, forward, camUp);
    std::memset(rows, 0, kRowFloats * sizeof(float));
    for (int i = 0; i < 3; ++i) rows[i] = right[i], rows[4 + i] = camUp[i], rows[8 + i] = -forward[i], rows[12 + i] = p[i];
    rows[15] = 1;
    rows[16] = 7;
}

// The view hook's pose step (PoseOnLevel) with the shared pose put on directly.
void Posed(const float* clean, const Level& level, const uht::pose::HeadPose& head, bool worldYaw, float* drawn) {
    std::memcpy(drawn, clean, kRowFloats * sizeof(float));
    PoseOnLevel(level, clean,
                [&](SharedView& v) {
                    const uht::Rot start = v.rotation;
                    v.rotation = uht::pose::ApplyRotation(start, head, worldYaw);
                    const uht::Vec3 offset = uht::pose::PositionOffset(start, head, false);
                    v.location = {v.location.x + offset.x, v.location.y + offset.y, v.location.z + offset.z};
                },
                drawn);
}

bool IsRotation(const Level& l) {
    bool orthonormal = true;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) orthonormal = orthonormal && Near(l.m[i][0] * l.m[j][0] + l.m[i][1] * l.m[j][1] + l.m[i][2] * l.m[j][2], i == j ? 1 : 0, 1e-9);
    const double det = l.m[0][0] * (l.m[1][1] * l.m[2][2] - l.m[1][2] * l.m[2][1]) - l.m[0][1] * (l.m[1][0] * l.m[2][2] - l.m[1][2] * l.m[2][0]) +
                       l.m[0][2] * (l.m[1][0] * l.m[2][1] - l.m[1][1] * l.m[2][0]);
    return orthonormal && Near(det, 1, 1e-9);
}

// On foot the head's yaw turns about the body's up, so the horizon stays level
// with the view pitched (no-mans-sky-headtracking src/camera/camera_math.h:117-139).
void WalkingYaw() {
    std::printf("Yaw about the walking up\n");
    float up[3] = {0.3f, 0.8f, -0.52f};
    Unit(up);
    const Level l = LevelFor(up);
    double turned[3] = {};
    for (int i = 0; i < 3; ++i) turned[i] = l.m[i][0] * up[0] + l.m[i][1] * up[1] + l.m[i][2] * up[2];
    Check(Near(turned[0], 0, 1e-6) && Near(turned[1], 1, 1e-6) && Near(turned[2], 0, 1e-6), "the level turn takes the body's up to the game's +y");
    Check(IsRotation(l), "and is a turn, not a stretch or a mirror");
    const float down[3] = {0, -1, 0};
    const Level flip = LevelFor(down);
    Check(flip.m[0][0] == 1 && flip.m[1][1] == -1 && flip.m[2][2] == -1, "standing on the game's -y it is a half turn about x");
    // Within a few hundredths of a degree of -y, as floats: the float's
    // rounding of the length must not leave the turn off a rotation.
    for (const float across : {0.01f, 3e-4f, 1e-4f}) {
        float nearDown[3] = {across, -1, 0.3f * across};
        Unit(nearDown);
        const Level nd = LevelFor(nearDown);
        char what[120];
        std::snprintf(what, sizeof what, "%.4f off -y the shortest turn still lands on +y and is a rotation", double(across));
        Check(Near(nd.m[1][0] * nearDown[0] + nd.m[1][1] * nearDown[1] + nd.m[1][2] * nearDown[2], 1, 1e-6) && IsRotation(nd), what);
    }

    float heading[3] = {0.4f, 0, 0.9f};
    const double along = Dot3(heading, up);
    for (int i = 0; i < 3; ++i) heading[i] -= static_cast<float>(along * up[i]);
    Unit(heading);
    const float p[3] = {1200.5f, -340.25f, 98.0f};
    float clean[kRowFloats], drawn[kRowFloats];
    Standing(up, heading, 45, p, clean);
    Check(IsCameraRows(clean), "a camera pitched up 45 degrees on a tilted surface is a camera");

    Posed(clean, l, {}, true, drawn);
    bool same = true;
    for (int i = 0; i < 16; ++i) same = same && Near(drawn[i], clean[i], 1e-4);
    Check(same && drawn[16] == 7, "with no head pose the levelled path draws the clean view");

    uht::pose::HeadPose yaw;
    yaw.yaw = 30;
    Posed(clean, l, yaw, true, drawn);
    const float drawnForward[3] = {-drawn[8], -drawn[9], -drawn[10]};
    Check(IsCameraRows(drawn), "the posed view is a camera");
    Check(Near(Dot3(drawn, up), 0, 1e-5), "a head yaw of 30 with the view pitched up 45 keeps the horizon level (right across the body's up)");
    Check(Near(Dot3(drawnForward, up), std::sin(45 / kRadToDeg), 1e-5), "and keeps the view pitched up 45 from the walking horizon");
    Check(Dot3(drawnForward, clean) > 0.1, "and turns the view toward the camera's right");

    float local[kRowFloats];
    Posed(clean, Level{}, yaw, false, local);
    Check(std::fabs(Dot3(local, up)) > 0.1, "the same yaw about the camera's own up tips the horizon, as in a ship");

    float g[kRowFloats];
    Posed(clean, Level{}, yaw, true, g);
    Check(std::fabs(Dot3(g, up)) > 0.1, "and so does a world yaw about the game's +y, which is not the body's up");

    uht::pose::HeadPose lean;
    lean.x = 0.1f;
    lean.y = -0.05f;
    lean.z = 0.2f;
    float leanLevelled[kRowFloats], leanPlain[kRowFloats];
    Posed(clean, l, lean, true, leanLevelled);
    Posed(clean, Level{}, lean, true, leanPlain);
    Check(Near(leanLevelled[12], leanPlain[12], 2e-3) && Near(leanLevelled[13], leanPlain[13], 2e-3) && Near(leanLevelled[14], leanPlain[14], 2e-3),
          "a lean moves the eye the same way on the view's axes whichever way the view is levelled");
    Check(std::fabs(leanLevelled[12] - clean[12]) + std::fabs(leanLevelled[13] - clean[13]) + std::fabs(leanLevelled[14] - clean[14]) > 0.1,
          "and does move it");
}

void Projection() {
    std::printf("Aim projection\n");
    const float f[3] = {0, 0, -1}, p[3] = {0, 0, 0};
    float clean[kRowFloats], drawn[kRowFloats];
    Facing(f, p, clean);
    SharedView v = ToShared(clean);
    Ndc n = ProjectAim(clean, clean, 60, 16.0 / 9.0);
    Check(n.valid && Near(n.x, 0) && Near(n.y, 0), "the clean view puts the aim at the centre");
    v.rotation.yaw = 20;
    ToEngine(v, clean, drawn);
    n = ProjectAim(clean, drawn, 60, 16.0 / 9.0);
    const double expect = -std::tan(20.0 / 57.29577951308232) / (std::tan(30.0 / 57.29577951308232) * 16.0 / 9.0);
    Check(n.valid && Near(n.x, expect, 1e-4) && Near(n.y, 0), "a head turned right puts the aim left of centre by tan(20)/(tan(30) aspect)");
    v.rotation = {0, 0, 25};
    ToEngine(v, clean, drawn);
    n = ProjectAim(clean, drawn, 60, 16.0 / 9.0);
    Check(n.valid && Near(n.x, 0) && Near(n.y, 0), "a pure roll keeps it at the centre");
    v.rotation = {15, 0, 0};
    ToEngine(v, clean, drawn);
    n = ProjectAim(clean, drawn, 60, 16.0 / 9.0);
    Check(n.valid && Near(n.x, 0) && n.y < -0.2, "a pitch up moves it only down");
    v.rotation = {15, 0, 20};
    ToEngine(v, clean, drawn);
    const Ndc pr = ProjectAim(clean, drawn, 60, 16.0 / 9.0);
    v.rotation = {15, 0, 0};
    ToEngine(v, clean, drawn);
    const Ndc po = ProjectAim(clean, drawn, 60, 16.0 / 9.0);
    Check(pr.valid && std::fabs(std::hypot(pr.x * 16.0 / 9.0, pr.y) - std::hypot(po.x * 16.0 / 9.0, po.y)) < 1e-3,
          "pitch plus roll keeps the aim the same distance from the centre");
    v.location = {0, 30, 0};  // a lean to the right, no turn
    v.rotation = {0, 0, 0};
    ToEngine(v, clean, drawn);
    n = ProjectAim(clean, drawn, 60, 16.0 / 9.0);
    Check(n.valid && Near(n.x, 0) && Near(n.y, 0), "a lean alone leaves the aim at infinity at the centre");
    v.rotation.yaw = 120;
    ToEngine(v, clean, drawn);
    Check(!ProjectAim(clean, drawn, 60, 16.0 / 9.0).valid, "an aim behind the drawn view does not project");
}

// A camera turned off `clean` by `yaw` right and `pitch` up about the clean
// camera's own up and right, with no roll, at the same place.
void Turned(const float* clean, double yawDeg, double pitchDeg, float* drawn) {
    const double k = 3.14159265358979323846 / 180;
    float f[3];
    for (int i = 0; i < 3; ++i)
        f[i] = static_cast<float>(std::cos(pitchDeg * k) * (-std::cos(yawDeg * k) * clean[8 + i] + std::sin(yawDeg * k) * clean[i]) +
                                  std::sin(pitchDeg * k) * clean[4 + i]);
    // Facing keeps world +y up, so the clean camera here must have no roll either.
    Facing(f, clean + 12, drawn);
}

// Where the drawn camera's pinhole draws the direction the clean one draws at (sx, sy),
// worked out by angles rather than by Reproject's rows.
Ndc Pinhole(const float* clean, const float* drawn, double vfov, double aspect, double sx, double sy) {
    const double tanV = std::tan(0.5 * vfov / 57.29577951308232);
    double d[3];
    for (int i = 0; i < 3; ++i) d[i] = sx * tanV * aspect * clean[i] + sy * tanV * clean[4 + i] - clean[8 + i];
    const auto along = [&](const float* axis) { return d[0] * axis[0] + d[1] * axis[1] + d[2] * axis[2]; };
    const double fwd = -along(drawn + 8);
    Ndc out;
    out.valid = fwd > 0;
    out.x = static_cast<float>(along(drawn) / fwd / (tanV * aspect));
    out.y = static_cast<float>(along(drawn + 4) / fwd / tanV);
    return out;
}

// A ship's sight is wherever the game laid it out through the clean camera, off the
// centre with the stick's lead; the drawn view must draw it on that same direction.
// Pure yaw has a closed form: a point at clean x = s, drawn by a camera turned t to
// the right, lands at tan(atan(s tanV aspect) - t) / (tanV aspect).
void Reprojection() {
    std::printf("Reprojection of a ship's sight\n");
    const double kDeg = 3.14159265358979323846 / 180;
    // Level, so a yaw about its up is a yaw about the world up Facing builds from.
    float f[3] = {0.3f, 0.0f, -1.0f};
    const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (float& v : f) v /= fl;
    const float pos[3] = {5, 6, 7};
    float clean[kRowFloats], drawn[kRowFloats];
    Facing(f, pos, clean);
    const double vfov = 47.5;
    const double tanV = std::tan(0.5 * vfov * kDeg);
    const std::pair<double, double> sights[] = {{0, 0}, {0.12, -0.08}, {-0.3, 0.2}, {0.6, 0.4}};
    for (const double aspect : {16.0 / 9.0, 3440.0 / 1440.0, 5120.0 / 1440.0}) {
        char what[200];
        bool still = true, same = true, closed = true, matched = true;
        for (const auto& [sx, sy] : sights) {
            const Ndc at = Reproject(clean, clean, vfov, aspect, sx, sy);
            still = still && at.valid && Near(at.x, sx, 1e-5) && Near(at.y, sy, 1e-5);
            for (const double yaw : {15.0, -15.0, 30.0, -30.0}) {
                Turned(clean, yaw, 0, drawn);
                const Ndc r = Reproject(clean, drawn, vfov, aspect, sx, sy);
                const double want = std::tan(std::atan(sx * tanV * aspect) - yaw * kDeg) / (tanV * aspect);
                const Ndc ph = Pinhole(clean, drawn, vfov, aspect, sx, sy);
                // Height under a yaw scales with the change in depth, so only x has the closed form.
                closed = closed && r.valid && Near(r.x, want, 1e-4) && Near(r.y, ph.y, 1e-4);
            }
            for (const auto& [yaw, pitch] : {std::pair{20.0, 10.0}, std::pair{-20.0, -10.0}, std::pair{25.0, -8.0}, std::pair{0.0, 15.0}}) {
                Turned(clean, yaw, pitch, drawn);
                const Ndc r = Reproject(clean, drawn, vfov, aspect, sx, sy);
                const Ndc ph = Pinhole(clean, drawn, vfov, aspect, sx, sy);
                matched = matched && r.valid && ph.valid && Near(r.x, ph.x, 1e-4) && Near(r.y, ph.y, 1e-4);
            }
        }
        // Pure pitch has a closed form in y for a sight on the vertical centre line.
        bool pitched = true;
        for (const double sy : {0.0, 0.2, -0.35}) {
            for (const double pitch : {10.0, -10.0, 20.0, -20.0}) {
                Turned(clean, 0, pitch, drawn);
                const Ndc r = Reproject(clean, drawn, vfov, aspect, 0, sy);
                const double want = std::tan(std::atan(sy * tanV) - pitch * kDeg) / tanV;
                pitched = pitched && r.valid && Near(r.x, 0, 1e-5) && Near(r.y, want, 1e-4);
            }
        }
        // A world direction, projected forward only (no inverse): through the clean
        // rows for where the game lays it, through the drawn rows for where it must go.
        bool world = true;
        const auto project = [&](const double* d, const float* rows) {
            const double fwd = -(d[0] * rows[8] + d[1] * rows[9] + d[2] * rows[10]);
            Ndc o;
            o.valid = fwd > 0;
            o.x = static_cast<float>((d[0] * rows[0] + d[1] * rows[1] + d[2] * rows[2]) / fwd / (tanV * aspect));
            o.y = static_cast<float>((d[0] * rows[4] + d[1] * rows[5] + d[2] * rows[6]) / fwd / tanV);
            return o;
        };
        const double dirs[][3] = {{0.35, 0.05, -1.0}, {0.1, -0.3, -1.0}, {0.6, 0.25, -0.9}};
        for (const auto& d : dirs) {
            for (const auto& [yaw, pitch] : {std::pair{20.0, 10.0}, std::pair{-20.0, -10.0}, std::pair{25.0, -8.0}}) {
                Turned(clean, yaw, pitch, drawn);
                const Ndc laid = project(d, clean), want = project(d, drawn);
                const Ndc r = Reproject(clean, drawn, vfov, aspect, laid.x, laid.y);
                world = world && laid.valid && want.valid && r.valid && Near(r.x, want.x, 1e-4) && Near(r.y, want.y, 1e-4);
            }
        }
        std::snprintf(what, sizeof what, "aspect %.3f: a head pitch of +-10 and +-20 moves a sight by the closed form in y and not at all in x", aspect);
        Check(pitched, what);
        std::snprintf(what, sizeof what, "aspect %.3f: a sight the game laid on a world direction lands on the drawn view's projection of that direction", aspect);
        Check(world, what);
        Turned(clean, 20, 10, drawn);
        const Ndc centre = Reproject(clean, drawn, vfov, aspect, 0, 0), aim = ProjectAim(clean, drawn, vfov, aspect);
        same = centre.valid && aim.valid && centre.x == aim.x && centre.y == aim.y;
        std::snprintf(what, sizeof what, "aspect %.3f: with the head still every sight stays where the game put it", aspect);
        Check(still, what);
        std::snprintf(what, sizeof what, "aspect %.3f: a head yaw of +-15 and +-30 moves each sight by the closed form, no more and no less", aspect);
        Check(closed, what);
        std::snprintf(what, sizeof what, "aspect %.3f: a turn with a tilt puts each sight on the drawn camera's pinhole of its direction", aspect);
        Check(matched, what);
        std::snprintf(what, sizeof what, "aspect %.3f: a sight at the centre goes where the on-foot aim goes", aspect);
        Check(same, what);
    }
    SharedView v = ToShared(clean);
    v.location.y += 30;  // a lean to the right, no turn
    ToEngine(v, clean, drawn);
    const Ndc lean = Reproject(clean, drawn, vfov, 16.0 / 9.0, 0.12, -0.08);
    Check(lean.valid && Near(lean.x, 0.12, 1e-4) && Near(lean.y, -0.08, 1e-4), "a lean alone leaves a sight at infinity where it was");
    Turned(clean, 120, 0, drawn);
    Check(!Reproject(clean, drawn, vfov, 16.0 / 9.0, 0.12, -0.08).valid, "a sight behind the drawn view does not project");
}

std::string ReadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

bool Refused(const std::string& text, const std::string& expect) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::exception& e) {
        const bool has = std::string(e.what()).find(expect) != std::string::npos;
        if (!has) std::printf("    refused with: %s\n", e.what());
        return has;
    }
    return false;
}

void Profiles() {
    std::printf("Profiles\n");
    const std::string path = std::string(UHT_NMS_PROFILES_DIR) + "/NMS.toml";
    const profile::Profile p = profile::Parse(ReadFile(path), path);
    Check(p.exes.size() == 1 && p.exes[0] == "NMS.exe", "the shipped profile is for NMS.exe");
    Check(p.anticheat && p.anticheat->empty(), "it records no anti-cheat");
    Check(p.gates.size() == 2 && p.pvpGatesLifted == 1, "its play and menu gates hold, and the other-explorer gate is lifted since the game has no anti-cheat");
    Check(std::none_of(p.gates.begin(), p.gates.end(), [](const profile::Gate& g) { return g.path == "other_players"; }),
          "the lifted gate is the other-explorer one");
    Check(p.worldSpaceYaw == std::optional<bool>(true) && !p.position.horizon,
          "the yaw is pinned to world, which the backend lays on the body's up on foot, and the lean follows the view's own axes");
    const std::string head = "schema = 1\n[game]\nexe = \"NMS.exe\"\nengine = \"nms\"\n[collision]\nenabled = false\n";
    Check(Refused(head + "[[gate]]\nkind = \"while_true\"\npath = \"paused\"\n", "no value the No Man's Sky backend reads"),
          "a gate on a value the backend does not read is refused");
    Check(Refused("schema = 1\n[game]\nexe = \"NMS.exe\"\nengine = \"nms\"\n", "no lean collision yet"),
          "a profile that leaves lean collision on is refused");
    Check(p.follows.size() == 1 && p.follows[0].component == "torch" && !p.lightMultiplier, "the torch follows the head at the player's LightMultiplier");
    Check(Refused(head + "[[follow]]\ncomponent = \"in_play\"\n", "is the \"torch\""), "a [[follow]] on anything but the torch is refused");
    Check(Refused(head + "[[follow]]\ncomponent = \"torch\"\n[[follow]]\ncomponent = \"torch\"\n", "carries one [[follow]]"), "and a second [[follow]]");
    Check(Refused(head + "[[gate]]\nkind = \"while_true\"\npath = \"torch\"\n", "a gate reads a value"), "and a gate on the torch");
    Check(Refused(head + "[ads]\naiming = [\"in_play\"]\n", "reads no aim state"), "and an [ads]");
    Check(Refused(head + "[[gate]]\nkind = \"class\"\npath = \"pawn\"\nforbid = [\"x\"]\n", "read values"), "and a class gate");
}

// The torch's direction is turned by the multiplier times the turn the head
// gave the drawn rows, whatever way round the engine keeps it.
void TorchTurn() {
    std::printf("Torch\n");
    const float p[3] = {0, 0, 0};
    float clean[kRowFloats], drawn[kRowFloats], expect[kRowFloats];
    const float ahead[3] = {0, 0, -1};
    const float worldUp[4] = {0, 1, 0, 0};
    Facing(ahead, p, clean);
    const auto turned = [&](double pitch, double yaw, float* out) {
        SharedView v = ToShared(clean);
        v.rotation.pitch = pitch;
        v.rotation.yaw = yaw;
        ToEngine(v, clean, out);
    };
    turned(0, 20, drawn);
    turned(0, 30, expect);
    float d[4] = {clean[8], clean[9], clean[10], 0.25f};
    torch::Turn(d, worldUp, clean, drawn, 1.5);
    Check(Near(d[0], expect[8]) && Near(d[1], expect[9]) && Near(d[2], expect[10]) && d[3] == 0.25f,
          "a head turned 20 degrees turns the torch's back axis 30 at x1.5, and keeps its fourth float");
    float f[4] = {-clean[8], -clean[9], -clean[10], 0};
    torch::Turn(f, worldUp, clean, drawn, 1.0);
    Check(Near(f[0], -drawn[8]) && Near(f[1], -drawn[9]) && Near(f[2], -drawn[10]), "at x1 a forward direction lands on the drawn forward");
    float z[4] = {clean[8], clean[9], clean[10], 0};
    torch::Turn(z, worldUp, clean, drawn, 0.0);
    Check(Near(z[0], clean[8]) && Near(z[1], clean[9]) && Near(z[2], clean[10]), "at x0 the torch stays on the aim");
    turned(-15, 25, drawn);
    turned(-22.5, 37.5, expect);
    float c[4] = {-clean[8], -clean[9], -clean[10], 0};
    torch::Turn(c, worldUp, clean, drawn, 1.5);
    const double dot = c[0] * -expect[8] + c[1] * -expect[9] + c[2] * -expect[10];
    Check(dot > std::cos(3.0 / 57.29577951308232), "a turn and a tilt together, taken about the view's own axis, land within a few degrees of the per-axis x1.5");
    Check(Near(std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]), 1.0), "and the direction stays unit length");

    // Looking 70 degrees up with the head tipped 20 further: x1.5 would carry
    // the beam over the pole and swing it round behind.
    const float steep[3] = {0, static_cast<float>(std::sin(70 / 57.29577951308232)), static_cast<float>(-std::cos(70 / 57.29577951308232))};
    Facing(steep, p, clean);
    SharedView v = ToShared(clean);
    v.rotation.pitch += 20;
    ToEngine(v, clean, drawn);
    float s[4] = {-clean[8], -clean[9], -clean[10], 0};
    torch::Turn(s, worldUp, clean, drawn, 1.5);
    Check(s[1] <= std::sin(80 / 57.29577951308232) + 1e-4 && s[1] > std::sin(70 / 57.29577951308232) && s[2] < 0,
          "a turn that would carry the beam over the pole stops it 80 degrees up, still ahead");
    float m[4] = {-clean[8], -clean[9], -clean[10], 0};
    torch::Turn(m, worldUp, clean, drawn, 0.25);
    Check(m[1] > std::sin(74 / 57.29577951308232) && m[1] < std::sin(76 / 57.29577951308232), "and one that stays short of it is left whole");
}

// The renderer's cull camera is handed the drawn view only when it holds the
// clean camera of the frame the state drew.
void CullHandOver() {
    std::printf("Cull camera\n");
    const float ahead[3] = {0, 0, -1}, p[3] = {1, 2, 3};
    float clean[kRowFloats], drawn[kRowFloats];
    Facing(ahead, p, clean);
    SharedView v = ToShared(clean);
    v.rotation.yaw = 60;
    v.location.y += 20;
    ToEngine(v, clean, drawn);

    float stateCull[kRowFloats];
    std::memcpy(stateCull, clean, sizeof(stateCull));
    Check(cull::HandOver(drawn, stateCull, clean) && std::memcmp(stateCull, drawn, sizeof(stateCull)) == 0,
          "a state holding its frame's clean camera culls with the drawn view, fifth row included");

    float frozen[kRowFloats];
    std::memcpy(frozen, clean, sizeof(frozen));
    frozen[12] += 5;  // the camera's own rows left where they were frames ago
    float held[kRowFloats];
    std::memcpy(held, frozen, sizeof(held));
    Check(!cull::HandOver(drawn, held, clean) && std::memcmp(held, frozen, sizeof(held)) == 0,
          "a cull camera that is not the frame's clean one (FreezeCulling) is left alone");

    // The commit writes the first 16 floats of the drawn rows over the
    // camera's drawn block and leaves its fifth row, which the state copies
    // with the rest: the pair must still find that frame bit for bit.
    float camera[kRowFloats];
    std::memcpy(camera, clean, sizeof(camera));
    std::memcpy(camera, drawn, 16 * sizeof(float));
    view::RecentPairs<2> committed;
    view::Pair posed{};
    std::memcpy(posed.clean, clean, sizeof(posed.clean));
    std::memcpy(posed.drawn, drawn, sizeof(posed.drawn));
    committed.Add(posed);
    Check(committed.DrawnAs(camera) != nullptr, "the drawn block the commit leaves finds its frame's pair");

    view::RecentPairs<3> recent;
    view::Pair a{}, b{}, c{}, d{};
    a.drawn[0] = 1, b.drawn[0] = 2, c.drawn[0] = 3, d.drawn[0] = 4;
    a.clean[0] = 10, b.clean[0] = 20, c.clean[0] = 30, d.clean[0] = 40;
    recent.Add(a);
    recent.Add(b);
    const auto cleanOf = [&](const view::Pair& frame) { const view::Pair* hit = recent.DrawnAs(frame.drawn); return hit ? hit->clean[0] : -1.0f; };
    Check(cleanOf(a) == 10, "an older frame's drawn rows find that frame's clean rows");
    recent.Add(c);
    recent.Add(d);
    Check(cleanOf(a) == -1 && cleanOf(b) == 20 && cleanOf(d) == 40,
          "and the oldest drops out once newer ones fill the ring");
    view::Pair again = b;
    again.clean[0] = 21;
    recent.Add(again);
    Check(cleanOf(b) == 21, "the newest of two frames drawn alike wins");
}

// The NGui layout discovery finds on the Steam builds of 2026-09-10, 09-17,
// 09-21, 09-30 and 11-04, which the fleet mod read out of the toolkit
// (no-mans-sky-headtracking src/camera/reticle.cpp).
// The canvas the crosshair gui is laid out on at a 1920 x 1080 render size.
const reticle::Canvas k1080{1920, 1080};
const NGuiLayout kNGui{0x40, 0x48, 0x5c, 0x60, 0x48, 0x61, 0x2c, 0x30, 0x34, 0x24, 0x3b, 0x41, 0x3e};
// A layout of the test's own, y not just after x, so Place shows it reads
// each field where the layout says.
const NGuiLayout kMovedNGui{0x08, 0x20, 0x10, 0x30, 0x00, 0x10, 0x40, 0x14, 0x50, 0x18, 0x11, 0x12, 0x13};

// An NGui element and its data block, laid out at `l`.
struct FakeElement {
    const NGuiLayout& l;
    alignas(8) unsigned char element[0x70]{};
    alignas(8) unsigned char layout[0x70]{};
    std::vector<std::uintptr_t> children;

    FakeElement(const NGuiLayout& at, const char* name, float x, float y, float w, float h, bool positionRelative) : l(at) {
        Put<unsigned char*>(element, l.data, layout);
        Put<float>(layout, l.x, x);
        Put<float>(layout, l.y, y);
        Put<float>(layout, l.width, w);
        Put<float>(layout, l.height, h);
        layout[l.positionRelative] = static_cast<unsigned char>(positionRelative ? 1 : 0);
        std::strncpy(reinterpret_cast<char*>(layout + l.name), name, 16);
    }
    template <class T>
    static void Put(unsigned char* block, std::size_t at, T v) {
        std::memcpy(block + at, &v, sizeof(T));
    }
    void Adopt(FakeElement& child) {
        Put<std::uintptr_t>(child.element, l.parent, Address());
        children.push_back(child.Address());
        Put<int>(element, l.childCount, static_cast<int>(children.size()));
        Put<const std::uintptr_t*>(element, l.children, children.data());
    }
    std::uintptr_t Address() const { return reinterpret_cast<std::uintptr_t>(element); }
    float X() const { float v; std::memcpy(&v, layout + l.x, 4); return v; }
    float Y() const { float v; std::memcpy(&v, layout + l.y, 4); return v; }
    void SetX(float v) { Put<float>(layout, l.x, v); }
    char& Hidden() { return reinterpret_cast<char&>(layout[l.hidden]); }
};

// The crosshair gui's weapon group is moved so its visible anchor lands on the
// aim on the 1920 x 1080 canvas, and put back after the draw.
void CrosshairLayout(const NGuiLayout& l) {
    std::printf("Crosshair layout (parent +0x%X, x +0x%X, y +0x%X)\n", l.parent, l.x, l.y);
    // gui centred on the canvas; RETICLE an 800 x 600 layer at its centre; a
    // 100 x 100 group at 50% / 50% of it; its DOT 10 right and 5 up of the
    // group's corner. The DOT sits at canvas (920, 485).
    FakeElement gui(l, "HUDCROSSHAIR", 960, 540, 1920, 1080, false);
    FakeElement layer(l, "RETICLE", 960, 540, 800, 600, false);
    FakeElement group(l, "GROUP", 50, 50, 100, 100, true);
    FakeElement dot(l, "DOT", 10, -5, 4, 4, false);
    FakeElement normal(l, "NORMAL", 20, 20, 4, 4, false);
    gui.Adopt(layer);
    layer.Adopt(group);
    group.Adopt(dot);
    group.Adopt(normal);

    reticle::Saved saved[reticle::kMaxSaved];
    int n = 0;
    Ndc aim;
    aim.valid = true, aim.x = 0.25f, aim.y = 0.5f;  // canvas (1200, 270)
    const reticle::Target toAim = [&](const Ndc&) { return aim; };
    Check(reticle::Place(l, gui.Address(), k1080, toAim, saved, n) && n == 1, "one visible group is moved");
    Check(Near(group.X(), 85, 1e-3) && Near(group.Y(), 50 - 215.0 / 6.0, 1e-3),
          "by what puts its DOT on the aim, as a percentage of the layer");
    reticle::Restore(saved, n);
    Check(group.X() == 50 && group.Y() == 50, "and put back after the draw");

    n = 0;
    reticle::Place(l, gui.Address(), k1080, toAim, saved, n);
    group.SetX(99.0f);  // the game moves it during the draw
    reticle::Restore(saved, n);
    Check(group.X() == 99 && group.Y() == 50, "a position the game wrote during the draw is left as the game wrote it");
    group.SetX(50.0f);

    dot.Hidden() = 1;
    n = 0;
    reticle::Place(l, gui.Address(), k1080, toAim, saved, n);
    Check(n == 1 && Near(group.X(), 50 + (1200 - (560 + 400 - 50 + 20)) / 8.0, 1e-3), "with its DOT hidden the NORMAL anchor is put on the aim");
    reticle::Restore(saved, n);
    dot.Hidden() = 0;

    n = 0;
    Check(reticle::Place(l, gui.Address(), k1080, [](const Ndc&) { return Ndc{}; }, saved, n) && n == 1 && group.Hidden() == 1 && group.X() == 50,
          "an aim that does not project hides the group where it is");
    reticle::Restore(saved, n);
    Check(group.Hidden() == 0, "and shows it again after the draw");

    layer.Hidden() = 1;
    n = 0;
    Check(reticle::Place(l, gui.Address(), k1080, toAim, saved, n) && n == 0, "a hidden RETICLE layer moves nothing");
    bool hasLayer = false;
    Check(!reticle::ReticleShown(l, gui.Address(), hasLayer) && hasLayer, "a hidden RETICLE layer is not shown, so it holds nothing");
    layer.Hidden() = 0;
    Check(reticle::ReticleShown(l, gui.Address(), hasLayer) && hasLayer, "a RETICLE layer that is not hidden is shown");

    FakeElement bare(l, "HUDCROSSHAIR", 960, 540, 1920, 1080, false);
    FakeElement other(l, "OTHER", 0, 0, 10, 10, false);
    bare.Adopt(other);
    n = 0;
    Check(!reticle::Place(l, bare.Address(), k1080, toAim, saved, n) && n == 0, "a gui with no RETICLE layer says so");
    Check(!reticle::ReticleShown(l, bare.Address(), hasLayer) && !hasLayer, "and is not shown");
}

// In a ship the game has already laid each sight out (SHIPGUN's NORMAL child off the
// centre with the stick's lead) and more than one group can show (LASER beside
// SHIPGUN). Each is moved from its own place to where the drawn view draws it,
// once: no group is moved twice and nothing moves with the head still.
void ShipSights(const NGuiLayout& l) {
    std::printf("Ship sights (parent +0x%X, x +0x%X, y +0x%X)\n", l.parent, l.x, l.y);
    FakeElement gui(l, "HUDCROSSHAIR", 960, 540, 1920, 1080, false);
    FakeElement layer(l, "RETICLE", 960, 540, 1920, 1080, false);
    // Two 100 x 100 groups at 50% / 50% of the layer; the game wrote SHIPGUN's
    // NORMAL 115 px right and 43.2 px down of the canvas centre, LASER's DOT sits
    // at the centre.
    FakeElement shipgun(l, "SHIPGUN", 50, 50, 100, 100, true);
    FakeElement normal(l, "NORMAL", 50 + 115, 50 + 43.2f, 4, 4, false);
    FakeElement laser(l, "LASER", 50, 50, 100, 100, true);
    FakeElement dot(l, "DOT", 50, 50, 4, 4, false);
    gui.Adopt(layer);
    layer.Adopt(shipgun);
    layer.Adopt(laser);
    shipgun.Adopt(normal);
    laser.Adopt(dot);

    float f[3] = {0.0f, 0.0f, -1.0f};
    const float pos[3] = {0, 0, 0};
    float clean[kRowFloats], drawn[kRowFloats];
    Facing(f, pos, clean);
    const double vfov = 47.5, aspect = 16.0 / 9.0;
    const auto carry = [&](const float* to) {
        return reticle::Target([&clean, to, vfov, aspect](const Ndc& at) { return Reproject(clean, to, vfov, aspect, at.x, at.y); });
    };
    reticle::Saved saved[reticle::kMaxSaved];
    int n = 0;
    Check(reticle::Place(l, gui.Address(), k1080, carry(clean), saved, n) && n == 2 && Near(shipgun.X(), 50, 1e-3) && Near(shipgun.Y(), 50, 1e-3) &&
              Near(laser.X(), 50, 1e-3) && Near(laser.Y(), 50, 1e-3),
          "with the head still neither sight moves");
    reticle::Restore(saved, n);

    Turned(clean, 15, 0, drawn);
    const Ndc shipFrom = reticle::CanvasNdc(960 + 115, 540 + 43.2, k1080);
    const ::cameraunlock::rendering::HudPoint shipTo = reticle::CanvasPoint(Reproject(clean, drawn, vfov, aspect, shipFrom.x, shipFrom.y), k1080);
    const ::cameraunlock::rendering::HudPoint laserTo = reticle::CanvasPoint(ProjectAim(clean, drawn, vfov, aspect), k1080);
    n = 0;
    Check(reticle::Place(l, gui.Address(), k1080, carry(drawn), saved, n) && n == 2, "a head yaw of +15 moves both visible sights");
    // A group in the 1920 x 1080 layer moves 19.2 px across and 10.8 down for each percent.
    const double shipX = 960 + 115 + (shipgun.X() - 50) * 19.2, shipY = 540 + 43.2 + (shipgun.Y() - 50) * 10.8;
    const double laserX = 960 + (laser.X() - 50) * 19.2, laserY = 540 + (laser.Y() - 50) * 10.8;
    Check(Near(shipX, shipTo.x, 1e-2) && Near(shipY, shipTo.y, 1e-2), "SHIPGUN's NORMAL lands where the drawn view draws the direction the game laid it on");
    Check(shipX < 960 + 115 - 200, "which is left of where the game laid it, as the world moves left under a head turned right");
    Check(Near(laserX, laserTo.x, 1e-2) && Near(laserY, laserTo.y, 1e-2), "LASER's DOT, laid at the centre, lands on the on-foot aim");
    reticle::Restore(saved, n);
    Check(shipgun.X() == 50 && shipgun.Y() == 50 && laser.X() == 50 && laser.Y() == 50, "both are put back after the draw");

    Turned(clean, 120, 0, drawn);
    n = 0;
    reticle::Place(l, gui.Address(), k1080, carry(drawn), saved, n);
    Check(n == 2 && shipgun.Hidden() == 1 && laser.Hidden() == 1, "sights behind the drawn view are hidden");
    reticle::Restore(saved, n);
    Check(shipgun.Hidden() == 0 && laser.Hidden() == 0, "and shown again after the draw");
}

// The canvas the game lays the crosshair gui out on for a render size, as RVA
// 0x2E013D0 works it out on the 2026-12-03 Steam build when it reads the graphics
// manager's render size: scaled up to at least 1080 high. The backend asks the game
// for it; this is the tests' model of the answer.
reticle::Canvas GameCanvas(double w, double h) {
    const double s = std::max(1.0, 1080.0 / h);
    return {static_cast<float>(w * s), static_cast<float>(h * s)};
}

// The crosshair at 16:9, 21:9 and 32:9 and with a 16:9 picture between bars on a 32:9
// screen, head yaw +-20 and pitch +-10, on the canvas the game lays the gui out on at
// that render size: where the canvas, the picture and the window are one shape every
// centred way of laying the canvas over the screen puts the crosshair, and a ship's
// sight, within 0.5 px of the pinhole; at any other shape it is left where the game
// draws it.
void CrosshairAtEveryShape() {
    std::printf("Crosshair at every screen shape\n");
    namespace rendering = ::cameraunlock::rendering;
    struct Shape {
        const char* name;
        double w, h;
        rendering::PixelRect picture;
    };
    const Shape shapes[] = {{"1920x1080", 1920, 1080, {0, 0, 1920, 1080}},
                            {"1280x720", 1280, 720, {0, 0, 1280, 720}},
                            {"2560x1440", 2560, 1440, {0, 0, 2560, 1440}},
                            {"3440x1440", 3440, 1440, {0, 0, 3440, 1440}},
                            {"2560x1080", 2560, 1080, {0, 0, 2560, 1080}},
                            {"5120x1440", 5120, 1440, {0, 0, 5120, 1440}},
                            {"3840x1080", 3840, 1080, {0, 0, 3840, 1080}},
                            {"5120x1440 with a 16:9 picture", 5120, 1440, {1280, 0, 2560, 1440}}};
    const std::pair<double, double> turns[] = {{20, 0}, {-20, 0}, {0, 10}, {0, -10}, {20, 10}, {-20, -10}, {20, -10}, {-20, 10}};
    const double vfov = 70;
    const float pos[3] = {5, 6, 7};
    float f[3] = {0.3f, -0.2f, -1.0f};
    const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (float& v : f) v /= fl;
    float clean[kRowFloats];
    Facing(f, pos, clean);
    for (const Shape& s : shapes) {
        const double shape = s.picture.width / s.picture.height;
        const reticle::Canvas canvas = GameCanvas(s.picture.width, s.picture.height);
        const std::string why = reticle::CanvasUnsettled(canvas, shape, s.w, s.h);
        const bool accepted = s.picture.width == s.w;
        Check(why.empty() == accepted, std::string(s.name) + (accepted ? ": the canvas is placed" : ": the crosshair is left where the game draws it: " + why));
        if (!accepted) continue;
        for (const auto& [yaw, pitch] : turns) {
            float drawn[kRowFloats];
            Turned(clean, yaw, pitch, drawn);
            const Ndc pin = Pinhole(clean, drawn, vfov, shape, 0, 0);
            const double wantX = s.picture.x + s.picture.width * 0.5 * (1 + pin.x), wantY = s.picture.y + s.picture.height * 0.5 * (1 - pin.y);
            const Ndc aim = ProjectAim(clean, drawn, vfov, shape);
            Check(aim.valid, "the aim projects");
            const rendering::HudPoint at = reticle::CanvasPoint(aim, canvas);
            // A ship's sight the game laid on the canvas at clean (0.12, -0.08), carried
            // by the same CanvasNdc and CanvasPoint the backend uses.
            const rendering::HudPoint laidAt = reticle::CanvasPoint(Ndc{true, 0.12f, -0.08f}, canvas);
            const Ndc laid = reticle::CanvasNdc(laidAt.x, laidAt.y, canvas);
            const rendering::HudPoint sightAt = reticle::CanvasPoint(Reproject(clean, drawn, vfov, shape, laid.x, laid.y), canvas);
            const Ndc sightPin = Pinhole(clean, drawn, vfov, shape, 0.12, -0.08);
            const double sightX = s.picture.x + s.picture.width * 0.5 * (1 + sightPin.x), sightY = s.picture.y + s.picture.height * 0.5 * (1 - sightPin.y);
            const auto off = [&](const rendering::HudPoint& p, double x, double y, rendering::HudScaleMode mode) {
                const rendering::HudSpace space{canvas.width, canvas.height, 0, 0, false, mode};
                const rendering::PixelPoint px = rendering::HudToBackBuffer(p, s.w, s.h, space);
                return std::hypot(px.x - x, px.y - y);
            };
            char what[200];
            for (const rendering::HudScaleMode mode : {rendering::HudScaleMode::Stretch, rendering::HudScaleMode::FitHeight,
                                                       rendering::HudScaleMode::FitWidth, rendering::HudScaleMode::ShowAll,
                                                       rendering::HudScaleMode::NoBorder}) {
                std::snprintf(what, sizeof what, "%s (canvas %.0fx%.0f) yaw %+.0f pitch %+.0f: on the pinhole within 0.5 px, laid on by mode %d (%.3f px)",
                              s.name, canvas.width, canvas.height, yaw, pitch, static_cast<int>(mode), off(at, wantX, wantY, mode));
                Check(off(at, wantX, wantY, mode) < 0.5, what);
                std::snprintf(what, sizeof what, "%s yaw %+.0f pitch %+.0f: a ship's sight on its pinhole within 0.5 px, laid on by mode %d (%.3f px)",
                              s.name, yaw, pitch, static_cast<int>(mode), off(sightAt, sightX, sightY, mode));
                Check(off(sightAt, sightX, sightY, mode) < 0.5, what);
            }
        }
    }
    Check(!reticle::CanvasUnsettled(k1080, 16.0 / 9.0, 0, 0).empty(), "a window whose size does not read leaves the crosshair where the game draws it");
    Check(!reticle::CanvasUnsettled(k1080, 3440.0 / 1440, 3440, 1440).empty(),
          "a 1920 x 1080 canvas over a 21:9 picture is not one shape, so the crosshair is left where the game draws it");

    // The render's choice, in its own order: the gui's own size, then the size
    // function's, then the fixed size.
    const CanvasRule rule{0x47C, 0x474, 0x470, 0x3400, 0x930E00, 1920.0f, 1080.0f};
    const float own[2] = {128, 128};
    int asked = 0;
    const auto ultrawide = [&](float* size) { ++asked, size[0] = 5120, size[1] = 1440; };
    const reticle::Canvas a = reticle::ChooseCanvas(rule, true, own, true, ultrawide);
    const reticle::Canvas b = reticle::ChooseCanvas(rule, false, own, true, ultrawide);
    const reticle::Canvas c = reticle::ChooseCanvas(rule, false, own, false, ultrawide);
    Check(a.width == 128 && a.height == 128, "a gui with its own size set is laid out on that size, whatever else is set");
    Check(b.width == 5120 && b.height == 1440, "a screen-shaped gui is laid out on the size the game's size function writes");
    Check(c.width == 1920 && c.height == 1080, "and any other on the fixed 1920 x 1080");
    Check(asked == 1, "the size function is asked only for the screen-shaped gui");
}

// The gui laid out the way the HUD's is, all in shares of its parent: the gui fills the
// canvas and the RETICLE layer fills the gui; a 200 x 200 group sits at its centre
// with its DOT 80 canvas units left of the group's centre, an offset in the canvas's
// own units, which only the right canvas size turns into the right share. Placed on
// the canvas the game uses at each render size, the DOT lands on the pinhole of the
// clean aim on the screen; placed on a 1920 x 1080 canvas, as the backend once
// assumed, it misses at 21:9 and 32:9.
void CrosshairOnEveryCanvas(const NGuiLayout& l) {
    std::printf("Crosshair on every canvas (parent +0x%X, x +0x%X, y +0x%X)\n", l.parent, l.x, l.y);
    const auto shares = [&](FakeElement& e) {
        e.layout[l.widthRelative] = 1;
        e.layout[l.heightRelative] = 1;
    };
    FakeElement gui(l, "HUDCROSSHAIR", 50, 50, 100, 100, true);
    FakeElement layer(l, "RETICLE", 50, 50, 100, 100, true);
    FakeElement group(l, "GROUP", 50, 50, 200, 200, true);
    FakeElement dot(l, "DOT", 20, 100, 4, 4, false);
    shares(gui);
    shares(layer);
    gui.Adopt(layer);
    layer.Adopt(group);
    group.Adopt(dot);
    float f[3] = {0.0f, 0.0f, -1.0f};
    const float pos[3] = {0, 0, 0};
    float clean[kRowFloats], drawn[kRowFloats];
    Facing(f, pos, clean);
    Turned(clean, 20, -8, drawn);
    const double vfov = 47.5;
    for (const auto& [w, h] : {std::pair{1920.0, 1080.0}, std::pair{2560.0, 1440.0}, std::pair{3440.0, 1440.0}, std::pair{5120.0, 1440.0}}) {
        const double shape = w / h;
        const Ndc aim = ProjectAim(clean, drawn, vfov, shape);
        const double wantX = w * 0.5 * (1 + aim.x), wantY = h * 0.5 * (1 - aim.y);
        const reticle::Target toAim = [&](const Ndc&) { return aim; };
        const auto placedAt = [&](const reticle::Canvas& c) {
            reticle::Saved saved[reticle::kMaxSaved];
            int n = 0;
            reticle::Place(l, gui.Address(), c, toAim, saved, n);
            // The game lays the gui out on the canvas it chose and draws that canvas over the screen.
            const reticle::Canvas game = GameCanvas(w, h);
            const double x = (group.X() * game.width / 100.0 - 80) * w / game.width;
            const double y = (group.Y() * game.height / 100.0) * h / game.height;
            reticle::Restore(saved, n);
            return std::hypot(x - wantX, y - wantY);
        };
        char what[160];
        const double right = placedAt(GameCanvas(w, h)), assumed = placedAt(k1080);
        std::snprintf(what, sizeof what, "%.0fx%.0f: on the game's canvas the DOT is on the pinhole (%.3f px off)", w, h, right);
        Check(right < 0.5, what);
        if (w / h > 2) {
            std::snprintf(what, sizeof what, "%.0fx%.0f: on a 1920 x 1080 canvas it would miss by %.0f px", w, h, assumed);
            Check(assumed > 50, what);
        }
    }
}

// Hand-written instructions, laid out from kAt and decoded the way discovery
// decodes the game's: rip(...) writes the displacement that points the
// instruction, `tail` immediate bytes after it, at `target`.
constexpr std::uint32_t kAt = 0x1000;
struct Asm {
    std::vector<std::uint8_t> b;
    std::uint32_t Here() const { return kAt + static_cast<std::uint32_t>(b.size()); }
    Asm& op(std::initializer_list<std::uint8_t> bytes) {
        b.insert(b.end(), bytes);
        return *this;
    }
    Asm& rip(std::initializer_list<std::uint8_t> bytes, std::uint32_t target, int tail = 0) {
        b.insert(b.end(), bytes);
        const std::int64_t end = static_cast<std::int64_t>(Here()) + 4 + tail;
        const std::int32_t disp = static_cast<std::int32_t>(static_cast<std::int64_t>(target) - end);
        const auto* p = reinterpret_cast<const std::uint8_t*>(&disp);
        b.insert(b.end(), p, p + 4);
        return *this;
    }
    Asm& call(std::uint32_t target) { return rip({0xE8}, target); }
    std::vector<discover::Insn> Code() const {
        std::vector<discover::Insn> out;
        for (std::size_t at = 0; at < b.size();) {
            discover::Insn in;
            if (!cameraunlock::memory::DecodeX64(b.data() + at, b.size() - at, kAt + static_cast<std::uint32_t>(at), in))
                throw std::runtime_error("a hand-written instruction does not decode at +" + std::to_string(at));
            out.push_back(in);
            at += in.len;
        }
        return out;
    }
};

// The shapes discovery reads its values off, each found where it is and
// refused where the code breaks it. Every offset is the test's own.
void Matchers() {
    std::printf("Matchers\n");
    using namespace discover;
    const std::uint32_t kName = 0x6000, kReader = 0x3000, kOther = 0x3100;

    Asm reader;
    reader.op({0x48, 0x8B, 0xF9})        // mov rdi, rcx
        .rip({0x4C, 0x8D, 0x05}, kName)  // lea r8, [rip + name]
        .op({0x48, 0x8D, 0x4F, 0x1C})    // lea rcx, [rdi + 0x1c]
        .call(kReader);                  // call reader
    const auto fields = ReaderFields(reader.Code());
    Check(fields.count(kName) && fields.at(kName) == std::set<Field>{{0x1c, kReader}}, "a reader's field is its place in the struct and the reader called for it");
    Asm returned;
    returned.op({0x48, 0x8B, 0xF9})      // mov rdi, rcx
        .op({0xC3})                      // ret
        .rip({0x4C, 0x8D, 0x05}, kName)  // lea r8, [rip + name]
        .op({0x48, 0x8D, 0x4F, 0x1C})    // lea rcx, [rdi + 0x1c]
        .call(kReader);                  // call reader
    Check(ReaderFields(returned.Code()).empty(), "past a ret nothing is known of the struct, so no field is read");

    Asm passes;
    passes.op({0x48, 0x8B, 0xF9})  // mov rdi, rcx
        .call(kOther)              // call other
        .op({0x48, 0x8B, 0xCF})    // mov rcx, rdi
        .call(kReader);            // call reader
    Check(PassesOn(passes.Code(), kReader), "a struct kept across a call and handed on in rcx is passed on");
    Asm shifted;
    shifted.op({0x48, 0x8B, 0xF9})    // mov rdi, rcx
        .op({0x48, 0x8D, 0x4F, 0x08})  // lea rcx, [rdi + 8]
        .call(kReader);                // call reader
    Check(!PassesOn(shifted.Code(), kReader), "a struct handed on 8 bytes in is not");
    Check(!PassesOn(passes.Code(), 0x3200), "nor is one never handed to that reader");

    const std::uint32_t kGui = 0x13A8, kLookup = 0x3300;
    const std::initializer_list<std::uint8_t> guiInRcx = {0x48, 0x8D, 0x8B, 0xA8, 0x13, 0x00, 0x00};  // lea rcx, [rbx + 0x13a8]
    const auto lookup = [&](std::initializer_list<std::uint8_t> between) {
        Asm a;
        a.rip({0x66, 0x0F, 0x6F, 0x0D}, kName)  // movdqa xmm1, [rip + name]
            .op({0x0F, 0x11, 0x4D, 0xB0})       // movups [rbp - 0x50], xmm1
            .op({0x48, 0x8D, 0x55, 0xB0})       // lea rdx, [rbp - 0x50]
            .op(between)
            .op(guiInRcx)                       // lea rcx, [rbx + gui]
            .call(kLookup);                     // call lookup
        return LookupCall(a.Code(), kName, kGui);
    };
    Check(lookup({}) == std::optional<std::uint32_t>(kLookup), "the lookup is the call with the gui in rcx and the stored name in rdx");
    Check(!lookup({0x48, 0x8B, 0xD0}),  // mov rdx, rax
          "not when rdx is written again before the call");
    Check(!lookup({0x0F, 0x11, 0x45, 0xB0}),  // movups [rbp - 0x50], xmm0
          "not when something else is stored over the name");
    Asm converted;
    converted.rip({0x66, 0x0F, 0x6F, 0x05}, kName)  // movdqa xmm0, [rip + name]
        .op({0x48, 0x8D, 0x55, 0xB0})               // lea rdx, [rbp - 0x50]
        .op({0x48, 0x8D, 0x4D, 0xE8})               // lea rcx, [rbp - 0x18]
        .op({0xF3, 0x0F, 0x7F, 0x45, 0xB0})         // movdqu [rbp - 0x50], xmm0
        .call(0x3600)                               // call toId
        .op({0x48, 0x8B, 0xD0})                     // mov rdx, rax
        .op(guiInRcx)                               // lea rcx, [rbx + gui]
        .call(kLookup);                             // call lookup
    Check(LookupCall(converted.Code(), kName, kGui) == std::optional<std::uint32_t>(kLookup), "or with what a call made of the stored name in rdx");
    Asm direct;
    direct.rip({0x48, 0x8D, 0x15}, kName)  // lea rdx, [rip + name]
        .op(guiInRcx)                      // lea rcx, [rbx + gui]
        .call(kLookup);                    // call lookup
    Check(LookupCall(direct.Code(), kName, kGui) == std::optional<std::uint32_t>(kLookup), "or with lea rdx, [rip + name] itself");
    Check(!LookupCall(direct.Code(), kName, kGui + 8), "and not for a call with another gui in rcx");

    const auto children = [&](std::initializer_list<std::uint8_t> step, std::string& why) {
        Asm a;
        a.op({0x8B, 0x71, 0x24})           // mov esi, [rcx + 0x24]
            .op({0x4C, 0x8B, 0x59, 0x28})  // mov r11, [rcx + 0x28]
            .op({0x33, 0xDB});             // xor ebx, ebx
        const std::size_t loop = a.b.size();
        a.op({0x49, 0x8B, 0x0C, 0xDB})     // loop: mov rcx, [r11 + rbx*8]
            .op({0x48, 0x8B, 0x51, 0x18})  // mov rdx, [rcx + 0x18]
            .op({0x48, 0x8B, 0x42, 0x38})  // mov rax, [rdx + 0x38]
            .op({0x48, 0x33, 0x42, 0x30})  // xor rax, [rdx + 0x30]
            .op(step)
            .op({0x48, 0x3B, 0xDE});       // cmp rbx, rsi
        const auto back = static_cast<std::int8_t>(static_cast<std::int64_t>(loop) - static_cast<std::int64_t>(a.b.size() + 2));
        a.op({0x72, static_cast<std::uint8_t>(back)});  // jb loop
        return ChildrenOf(a.Code(), 0x30, why);
    };
    std::string why;
    const std::optional<Children> walked = children({0x48, 0xFF, 0xC3}, why);  // inc rbx
    Check(walked && walked->count == 0x24 && walked->array == 0x28 && walked->data == 0x18,
          "the child loop gives the count, the array and the data block it reads each child's name in");
    why.clear();
    Check(!children({0x48, 0x8B, 0xD8}, why) && !why.empty(),  // mov rbx, rax
          "a loop whose index is overwritten before its bound is refused, and says why");

    const auto divided = [&](std::initializer_list<std::uint8_t> between) {
        Asm a;
        a.op({0xF3, 0x0F, 0x2A, 0x41, 0x1C})     // cvtsi2ss xmm0, dword [rcx + 0x1c]
            .op({0xF3, 0x0F, 0x2A, 0x49, 0x20})  // cvtsi2ss xmm1, dword [rcx + 0x20]
            .op(between)
            .op({0xF3, 0x0F, 0x5E, 0xC1});       // divss xmm0, xmm1
        std::set<std::pair<std::uint32_t, std::uint32_t>> sizes;
        DividedSizes(a.Code(), sizes, nullptr);
        return sizes;
    };
    Check(divided({}) == std::set<std::pair<std::uint32_t, std::uint32_t>>{{0x1c, 0x20}}, "the render size is the two ints divided, width by height");
    Check(divided({0xC5, 0xF0, 0x57, 0xC9}).empty(),  // vxorps xmm1, xmm1, xmm1
          "not when a VEX instruction writes one of them first");
    Asm hands;
    hands.call(0x3400)                 // call 0x3400
        .op({0x48, 0x8D, 0x4B, 0x08})  // lea rcx, [rbx + 8]
        .call(0x3500);                 // call 0x3500
    std::set<std::pair<std::uint32_t, std::uint32_t>> none;
    std::set<std::uint32_t> handed;
    DividedSizes(hands.Code(), none, &handed);
    Check(handed == std::set<std::uint32_t>{0x3400}, "only a call with the manager still in rcx is followed");

    // The state machine's slot, in .data at 0x8000.
    const Section data{"", 0x8000, 0x1000};
    const std::uint32_t kSlot = 0x8100, kNoState = 0x6100;
    Asm tested;
    tested.rip({0x48, 0x8B, 0x05}, kSlot)    // mov rax, [rip + slot]
        .op({0x48, 0x85, 0xC0})              // test rax, rax
        .op({0x75, 0x07})                    // jne +7
        .rip({0x0F, 0x10, 0x05}, kNoState);  // movups xmm0, [rip + "FSM_NOSTATE"]
    Check(StateSlotRead(tested.Code(), 3, data) == std::optional<std::uint32_t>(kSlot), "the slot loaded and tested before the fallback name");
    Asm leaf;
    leaf.rip({0x48, 0x8B, 0x05}, kSlot)     // mov rax, [rip + slot]
        .rip({0x48, 0x8B, 0x0D}, kNoState)  // mov rcx, [rip + "FSM_NOSTATE"]
        .op({0x48, 0x85, 0xC0})             // test rax, rax
        .op({0x75, 0x02})                   // jne +2
        .op({0x33, 0xC0});                  // xor eax, eax
    Check(StateSlotRead(leaf.Code(), 1, data) == std::optional<std::uint32_t>(kSlot), "or tested after it, as a leaf function does");
    Asm overwritten;
    overwritten.rip({0x48, 0x8B, 0x05}, kSlot)  // mov rax, [rip + slot]
        .op({0x48, 0x8B, 0xC3})                 // mov rax, rbx
        .op({0x48, 0x85, 0xC0})                 // test rax, rax
        .op({0x75, 0x07})                       // jne +7
        .rip({0x0F, 0x10, 0x05}, kNoState);     // movups xmm0, [rip + "FSM_NOSTATE"]
    Check(!StateSlotRead(overwritten.Code(), 4, data), "not when the register is overwritten before the test");
    Asm unbranched;
    unbranched.rip({0x48, 0x8B, 0x05}, kSlot)  // mov rax, [rip + slot]
        .op({0x48, 0x85, 0xC0})                // test rax, rax
        .rip({0x0F, 0x10, 0x05}, kNoState)     // movups xmm0, [rip + "FSM_NOSTATE"]
        .op({0xC3});                           // ret
    Check(!StateSlotRead(unbranched.Code(), 2, data), "not when nothing branches on the test");
    Check(!StateSlotRead(tested.Code(), 3, Section{"", 0x9000, 0x1000}), "not when the slot is outside the data");

    const std::map<std::int64_t, std::set<std::uint32_t>> votes{{0x84, {0x10, 0x20, 0x30}}, {0x90, {0x40}}, {0x40, {0x50, 0x60}}};
    const FieldVotes won = CountFieldVotes(votes, 0x84);
    Check(won.mine == 3 && won.others == 3, "the FOV field's functions are counted against every other field's together");
    const FieldVotes unvoted = CountFieldVotes({}, 0x84);
    Check(unvoted.mine == 0 && unvoted.others == 0, "and nothing counts for a field no function multiplies the scale by");

    const std::uint32_t kScale = 0x8200;
    Asm fov;
    fov.rip({0xF3, 0x0F, 0x10, 0x35}, kScale)                  // movss xmm6, [rip + scale]
        .op({0x48, 0x8D, 0x4B, 0x10})                          // lea rcx, [rbx + 0x10]
        .op({0xF3, 0x0F, 0x59, 0xB0, 0x84, 0x00, 0x00, 0x00});  // mulss xmm6, [rax + 0x84]
    Check(FovFieldBeside(fov.Code(), 0) == std::optional<std::int64_t>(0x84), "the FOV scale is multiplied by the camera's field");
    Asm global;
    global.rip({0xF3, 0x0F, 0x10, 0x35}, kScale)  // movss xmm6, [rip + scale]
        .rip({0xF3, 0x0F, 0x59, 0x35}, 0x8300);   // mulss xmm6, [rip + other]
    Check(!FovFieldBeside(global.Code(), 0), "not when it is multiplied by another global");
    Asm cleared;
    cleared.rip({0xF3, 0x0F, 0x10, 0x35}, kScale)              // movss xmm6, [rip + scale]
        .op({0x0F, 0x57, 0xF6})                                // xorps xmm6, xmm6
        .op({0xF3, 0x0F, 0x59, 0xB0, 0x84, 0x00, 0x00, 0x00});  // mulss xmm6, [rax + 0x84]
    Check(!FovFieldBeside(cleared.Code(), 0), "nor when its register is written before the multiply");

    // The toolkit's render as the 2026-12-03 Steam build has it (RVA 0x1DD6F0).
    const std::uint32_t kGlobals = 0x9000, kSizeFn = 0x3400, kDraw = 0x3500;
    struct RenderShape {
        std::uint32_t globals = 0x9000;
        bool zeroR15 = true, custom = true, testsFlag = true, rcxMoved = false;
        std::uint8_t storesAt = 0x60;
    };
    const auto render = [&](const RenderShape& r) {
        Asm a;
        a.op({0x48, 0x89, 0x5C, 0x24, 0x10})                    // mov [rsp + 0x10], rbx
            .op({0x48, 0x8B, 0xD9});                             // mov rbx, rcx
        if (r.zeroR15) a.op({0x45, 0x33, 0xFF});                 // xor r15d, r15d
        a.op({0x80, 0xB9, 0x68, 0x04, 0x00, 0x00, 0x00})         // cmp byte [rcx + 0x468], 0
            .rip({0x48, 0x8B, 0x0D}, r.globals)                  // mov rcx, [rip + globals]
            .op({0x0F, 0xB6, 0xAB, 0x70, 0x04, 0x00, 0x00});     // movzx ebp, byte [rbx + 0x470]
        if (r.custom)
            a.op({0x44, 0x38, 0xBB, 0x7C, 0x04, 0x00, 0x00})     // cmp byte [rbx + 0x47c], r15b
                .op({0x74, 0x0A})                                // je
                .op({0xF2, 0x0F, 0x10, 0x83, 0x74, 0x04, 0x00, 0x00});  // movsd xmm0, [rbx + 0x474]
        if (r.rcxMoved) a.op({0x48, 0x8B, 0x49, 0x08});          // mov rcx, [rcx + 8]
        a.op({0x40, 0x84, r.testsFlag ? std::uint8_t{0xED} : std::uint8_t{0xF6}})  // test bpl, bpl / test sil, sil
            .op({0x74, 0x0E})                                    // je
            .op({0x48, 0x81, 0xC1, 0x00, 0x0E, 0x93, 0x00})      // add rcx, 0x930e00
            .op({0x48, 0x8D, 0x54, 0x24, 0x60})                  // lea rdx, [rsp + 0x60]
            .call(kSizeFn)                                       // call size
            .op({0xC7, 0x44, 0x24, r.storesAt, 0x00, 0x00, 0xF0, 0x44})  // mov dword [rsp + at], 1920.0f
            .op({0xC7, 0x44, 0x24, static_cast<std::uint8_t>(r.storesAt + 4), 0x00, 0x00, 0x87, 0x44})  // 1080.0f
            .call(kDraw)
            .op({0xC3});
        return a;
    };
    std::string canvasWhy;
    const auto ruleOf = [&](const RenderShape& r) { return CanvasRuleOf(render(r).Code(), kGlobals, canvasWhy); };
    const std::optional<CanvasRule> rule = ruleOf({});
    Check(rule && *rule == CanvasRule{0x47C, 0x474, 0x470, kSizeFn, 0x930E00, 1920.0f, 1080.0f},
          "the render's canvas rule: the gui's own size by its byte, else the size function's by the screen byte, else 1920 x 1080");
    RenderShape other;
    other.globals = 0x9100;
    Check(!ruleOf(other), "not when the size function is handed another block than the globals");
    RenderShape moved;
    moved.rcxMoved = true;
    Check(!ruleOf(moved), "nor when rcx is loaded again between the globals and the size function");
    RenderShape noOwn;
    noOwn.custom = false;
    Check(!ruleOf(noOwn), "nor when the gui's own size is not tested and loaded");
    RenderShape notZero;
    notZero.zeroR15 = false;
    Check(!ruleOf(notZero), "nor when the own-size byte is compared with a register not known to be zero");
    RenderShape untested;
    untested.testsFlag = false;
    Check(!ruleOf(untested), "nor when the size function's call is taken on a register that holds no gui byte");
    RenderShape elsewhere;
    elsewhere.storesAt = 0x70;
    Check(!ruleOf(elsewhere), "nor when the fixed size is written somewhere other than where the size function writes");
}

struct Mapped {
    std::vector<std::uint8_t> bytes;
    std::uint64_t imageBase = 0;
};

// The exe laid out at its section RVAs, as the loader maps it.
bool MapFromFile(const std::string& path, Mapped& out) {
    const std::string file = ReadFile(path);
    const auto u16 = [&](std::size_t o) { std::uint16_t v; std::memcpy(&v, file.data() + o, 2); return v; };
    const auto u32 = [&](std::size_t o) { std::uint32_t v; std::memcpy(&v, file.data() + o, 4); return v; };
    if (file.size() < 0x400 || u16(0) != 0x5A4D) return false;
    const std::uint32_t nt = u32(0x3C), opt = nt + 0x18;
    const std::uint32_t sizeOfImage = u32(opt + 0x38), headers = u32(opt + 0x3C);
    std::memcpy(&out.imageBase, file.data() + opt + 0x18, 8);
    out.bytes.assign(sizeOfImage, 0);
    std::memcpy(out.bytes.data(), file.data(), headers);
    const std::uint16_t nsec = u16(nt + 6), optSize = u16(nt + 0x14);
    for (std::uint16_t i = 0; i < nsec; ++i) {
        const std::uint32_t s = opt + optSize + i * 40u;
        const std::uint32_t vsize = u32(s + 8), rva = u32(s + 12), rawSize = u32(s + 16), raw = u32(s + 20);
        const std::uint32_t n = rawSize < vsize ? rawSize : vsize;
        if (raw + n > file.size() || rva + n > sizeOfImage) return false;
        std::memcpy(out.bytes.data() + rva, file.data() + raw, n);
    }
    return true;
}

// What the fleet mod pinned for a Steam build (no-mans-sky-headtracking
// src/camera/build_profile.cpp), checked against what discovery finds.
struct Pinned {
    std::uint32_t timeDateStamp;
    std::uint32_t commit, thirdPerson, globals, menuPage, graphics, fovScale;
    std::uint32_t render, ret, player, ship;
};
const Pinned kPinned[] = {
    {0x6AB0FFC9u, 0x00651FD8u, 0x0067FBC6u, 0x06E7AAE8u, 0x00865418u, 0x05911B70u, 0x06E7CC6Cu, 0x001DA030u, 0x009910D7u, 0x0071C690u, 0x01479930u},
    {0x6ABB9CC5u, 0x00655CB8u, 0x006837C5u, 0x06E89688u, 0x00875498u, 0x059206F0u, 0x06E8B80Cu, 0x001DA030u, 0x0099651Eu, 0x0072C6F0u, 0x01482400u},
    // 20260917 pins no third-person commit; its own was found by the same rule.
    {0x6AAA83EEu, 0x006522A8u, 0, 0x06E723F8u, 0x00865418u, 0x05909440u, 0x06E7457Cu, 0x001DA020u, 0x00991697u, 0x0071C690u, 0x01476360u},
};

void InstalledGame(const std::string& path) {
    std::printf("The exe %s\n", path.c_str());
    Mapped img;
    if (!Check(MapFromFile(path, img), "the exe maps")) return;
    const auto t0 = std::chrono::steady_clock::now();
    const Resolution r = Resolve({img.bytes.data(), img.bytes.size(), img.imageBase});
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  resolved in %lld ms\n", static_cast<long long>(ms));
    if (!r.found) std::printf("  failed: %s\n", r.why.c_str());
    if (!Check(r.found.has_value(), "discovery finds the camera")) return;
    const Resolved& f = *r.found;
    std::printf("  globals 0x%X manager +0x%X cameras +0x%X/+0x%X sel +0x%X rows +0x%X fov +0x%X scale 0x%X gfx 0x%X\n", f.globals, f.manager,
                f.cameras.first, f.cameras.second, f.cameras.selector, f.renderRows, f.fovField.value_or(0), f.fovScale, f.graphics);
    for (const CommitSite& c : f.commits) std::printf("  commit 0x%X reg %d %s\n", c.rva, c.cameraReg, c.behaviour.c_str());
    if (f.menuPage) std::printf("  menu page +0x%X\n", *f.menuPage);
    if (f.players) std::printf("  players +0x%X..+0x%X byte +0x%X >= %u\n", f.players->begin, f.players->end, f.players->connected, f.players->atLeast);
    if (f.ship) std::printf("  player +0x%X ship 0x%X\n", f.ship->player, f.ship->getter);
    if (f.torch)
        std::printf("  torch update 0x%X at 0x%X direction +0x%X xmm%d xmm%d\n", f.torch->update, f.torch->at, f.torch->direction,
                    f.torch->registers[0], f.torch->registers[1]);
    if (f.walking)
        std::printf("  body up +0x%X, character [[player +0x%X] +0x%X], state +0x%X, %zu states with no horizon\n", f.walking->bodyUp, f.walking->holder,
                    f.walking->character, f.walking->state, f.walking->noHorizon.size());
    if (f.cullView)
        std::printf("  cull view at 0x%X reg %d drawn +0x%X cull +0x%X\n", f.cullView->at, f.cullView->stateReg, f.cullView->drawn, f.cullView->cull);
    if (f.crosshair) std::printf("  crosshair render 0x%X ret 0x%X gui +0x%X\n", f.crosshair->render, f.crosshair->ret, f.crosshair->gui);
    if (f.crosshair) {
        const CanvasRule& c = f.crosshair->canvas;
        std::printf("  crosshair canvas: own size +0x%X by byte +0x%X, else RVA 0x%X on globals +0x%X by byte +0x%X, else %.0f x %.0f\n", c.customSize,
                    c.customFlag, c.sizeFn, c.sizeArg, c.screenFlag, c.fixedWidth, c.fixedHeight);
        Check(c.fixedWidth == 1920 && c.fixedHeight == 1080, "the crosshair render's fixed canvas is 1920 x 1080");
    }
    if (f.renderSize) std::printf("  render size +0x%X / +0x%X\n", f.renderSize->width, f.renderSize->height);
    if (f.stateSlot) std::printf("  state slot 0x%X\n", *f.stateSlot);
    std::printf("  %zu application states\n", f.states.size());
    for (const std::string& n : f.notes) std::printf("  %s\n", n.c_str());

    Check(f.commits.size() == 2 && f.commits[0].behaviour == "cGcCameraBehaviourFirstPerson", "it finds the first- and third-person commits");
    Check(f.cameras.selector && f.cameras.first && f.cameras.second, "and the manager's two cameras");
    Check(f.renderRows == 0x50 && f.fovField == 0xF0u, "the drawn rows and the FOV sit where every September build has them");
    Check(f.menuPage.has_value(), "the menu page");
    Check(f.players.has_value(), "the player slots");
    Check(f.ship.has_value(), "the ship getter");
    Check(f.crosshair.has_value(), "the crosshair's draw");
    Check(f.crosshair && f.crosshair->layout == kNGui, "the NGui layout the crosshair is moved through is the one the fleet mod read");
    Check(f.renderSize && f.renderSize->width == 0x34 && f.renderSize->height == 0x38,
          "the render size is where the fleet mod read it in the graphics manager");
    // The fleet mod's notes, "Application FSM slot and the globals block":
    // 0x28 before the globals pointer on every build it pinned.
    Check(f.stateSlot == std::optional<std::uint32_t>(f.globals - 0x28), "the state machine's slot is 0x28 before the globals pointer");
    Check(f.torch.has_value() && f.torch->registers[0] >= 0 && f.torch->registers[1] >= 0 && f.torch->registers[0] != f.torch->registers[1],
          "the torch update, and the two registers it loads the torch's direction into");
    Check(f.states.size() >= 10 && f.states[0].first == kPlayState, "the application states, play first");
    // Where no-mans-sky-headtracking src/core/game_state.cpp:522-554 read them
    // on 2026-09-17; the Steam builds from then to 2026-11-04 keep them there.
    Check(f.walking && f.walking->bodyUp == 0x320 && f.walking->holder == 0x148 && f.walking->character == 0x10 && f.walking->state == 0x214 &&
              f.walking->noHorizon == std::vector<std::int32_t>{14, 15, 16, 17},
          "the body's up, the character's state and the states with no walking horizon are where the fleet mod read them");
    Check(f.cullView && f.cullView->drawn == 0x560 && f.cullView->cull == 0x5B0,
          "the play state's copies of the drawn view and the cull camera, where every build since September keeps them");

    std::uint32_t lfanew = 0, stamp = 0;
    std::memcpy(&lfanew, img.bytes.data() + 0x3C, 4);
    std::memcpy(&stamp, img.bytes.data() + lfanew + 8, 4);
    // The torch update on the 2026-11-04 Steam build, read off the code by hand
    // (the call that eases the direction over TorchFollowCameraTime).
    if (stamp == 0x6AE4E066u)
        Check(f.torch && f.torch->update == 0x14AE850 && f.torch->at == 0x14AED33 && f.torch->direction == 0x5840 && f.torch->registers[0] == 0 &&
                  f.torch->registers[1] == 12 && f.torch->up == 2,
              "the torch update is the one read off the 2026-11-04 build, its direction loaded into xmm0 and xmm12");
    // The play state's render (its vtable slot 11) tests its cull camera
    // against the drawn one from rdi, first at movups xmm1, [rdi+0x5F0],
    // just before it hands both to the graphics manager's view.
    if (stamp == 0x6AE4E066u)
        Check(f.cullView && f.cullView->at == 0x340DA3 && f.cullView->stateReg == 7,
              "the cull hand-over is the one read off the 2026-11-04 build, the state in rdi");
    for (const Pinned& pin : kPinned) {
        if (pin.timeDateStamp != stamp) continue;
        Check(f.commits.size() >= 1 && f.commits[0].rva == pin.commit, "the first-person commit is the pinned one");
        if (pin.thirdPerson) Check(f.commits.size() == 2 && f.commits[1].rva == pin.thirdPerson, "the third-person commit is the pinned one");
        Check(f.commits.size() >= 1 && f.commits[0].cameraReg == 6, "the camera is in rsi there, as the mod's commit hook reads it");
        Check(f.globals == pin.globals && f.graphics == pin.graphics && f.fovScale == pin.fovScale, "the globals, graphics and FOV scale are the pinned ones");
        Check(f.menuPage == std::optional<std::uint32_t>(pin.menuPage), "the menu page is the pinned one");
        Check(f.crosshair && f.crosshair->render == pin.render && f.crosshair->ret == pin.ret, "the crosshair draw is the pinned one");
        Check(f.ship && f.ship->player == pin.player && f.ship->getter == pin.ship, "the player and its ship getter are the pinned ones");
    }
}

// A test that throws is one failure, reported by name; the rest still run.
void Run(const std::string& name, const std::function<void()>& test) {
    try {
        test();
    } catch (const std::exception& e) {
        ++g_checks, ++g_failures;
        std::printf("FAIL %s threw: %s\n", name.c_str(), e.what());
    }
}

}  // namespace

int main() {
    Run("Frame", Frame);
    Run("WalkingYaw", WalkingYaw);
    Run("Projection", Projection);
    Run("Reprojection", Reprojection);
    Run("TorchTurn", TorchTurn);
    Run("CullHandOver", CullHandOver);
    Run("CrosshairLayout", [] { CrosshairLayout(kMovedNGui); });
    Run("ShipSights (fleet layout)", [] { ShipSights(kNGui); });
    Run("ShipSights (moved layout)", [] { ShipSights(kMovedNGui); });
    Run("CrosshairAtEveryShape", CrosshairAtEveryShape);
    Run("CrosshairOnEveryCanvas (fleet layout)", [] { CrosshairOnEveryCanvas(kNGui); });
    Run("CrosshairOnEveryCanvas (moved layout)", [] { CrosshairOnEveryCanvas(kMovedNGui); });
    Run("Matchers", Matchers);
    Run("Profiles", Profiles);
    if (const char* exes = std::getenv("NMS_GAME_EXES")) {
        std::string all = exes;
        for (std::size_t at = 0; at <= all.size();) {
            const std::size_t end = all.find(';', at);
            const std::string one = all.substr(at, end == std::string::npos ? std::string::npos : end - at);
            if (!one.empty()) Run("InstalledGame " + one, [&] { InstalledGame(one); });
            if (end == std::string::npos) break;
            at = end + 1;
        }
    }
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
