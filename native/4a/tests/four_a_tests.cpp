// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The 4A Engine backend's checks: the camera frame against the shared one, the
// carried object's turn, value chains, profiles, discovery over synthetic
// images, and, for every exe named in FOURA_GAME_EXES (semicolon separated),
// discovery over the real thing. A failed check is counted and the run goes on.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <intrin.h>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/effects/follow_turn.h>

#include "cast.h"
#include "discovery.h"
#include "frame.h"
#include "keep_registers.h"
#include "profile.h"
#include "values.h"
#include "../../common/tests/profile_dirs.h"
#include "view_shared.h"

// render_camera_hook_tests.cpp
void RenderCameraHooks(bool (*check)(bool, const std::string&));

namespace {

using namespace uht::four_a;

int g_checks = 0, g_failures = 0;

bool Check(bool cond, const std::string& what) {
    ++g_checks;
    std::printf("  %s %s\n", cond ? "ok:  " : "FAIL:", what.c_str());
    if (!cond) ++g_failures;
    return cond;
}

bool Near(double a, double b, double tol = 1e-4) { return std::fabs(a - b) <= tol; }

Camera Basis(const float f[3], const float u[3], const float r[3], const float p[3]) {
    Camera c{};
    for (int i = 0; i < 3; ++i) c.forward[i] = f[i], c.up[i] = u[i], c.right[i] = r[i], c.position[i] = p[i];
    return c;
}

void Frame() {
    std::printf("Frame\n");
    const float f[3] = {0, 0, 1}, u[3] = {0, 1, 0}, r[3] = {1, 0, 0}, p[3] = {2, 3, 4};
    const Camera level = Basis(f, u, r, p);
    Check(IsCameraBasis(level), "forward +z, up +y is a camera basis");
    const Camera handed = Handed(p, f, u);
    Check(handed.right[0] == 1 && handed.right[1] == 0 && handed.right[2] == 0, "and the right axis that goes with it is +x");
    Check(!IsCameraBasis(Handed(p, f, std::array<float, 3>{0, 0.7071068f, 0.7071068f}.data())), "an up 45 degrees off the forward is not");
    Check(!IsCameraBasis(Handed(p, std::array<float, 3>{0, 0, 2}.data(), u)), "nor is a forward of length 2");
    const SharedView v = ToShared(level);
    Check(Near(v.rotation.pitch, 0) && Near(v.rotation.yaw, 0) && Near(v.rotation.roll, 0), "it faces the shared frame's zero");
    Check(Near(v.location.x, 400) && Near(v.location.y, 200) && Near(v.location.z, 300),
          "the position comes across as (z, x, y) in centimetres");

    SharedView turned = v;
    turned.rotation.yaw = 30;
    const Camera yawed = ToEngine(turned, level);
    Check(Near(yawed.forward[0], 0.5) && Near(yawed.forward[2], std::sqrt(3.0) / 2), "a yaw of +30 turns the forward toward the right");
    turned.rotation = {20, 0, 0};
    const Camera pitched = ToEngine(turned, level);
    Check(pitched.forward[1] > 0.3, "a pitch of +20 raises the forward");

    const uht::Rot cases[] = {{10, 20, 5}, {-35, 170, -20}, {60, -90, 30}, {-5, -179, 0}};
    for (const uht::Rot& rot : cases) {
        const Camera c = ToEngine({{100, -50, 25}, rot}, level);
        const SharedView back = ToShared(c);
        char what[160];
        std::snprintf(what, sizeof(what), "pitch %.0f yaw %.0f roll %.0f survives the engine frame and comes back", rot.pitch, rot.yaw,
                      rot.roll);
        Check(IsCameraBasis(c) && Near(back.rotation.pitch, rot.pitch, 1e-3) && Near(back.rotation.yaw, rot.yaw, 1e-3) &&
                  Near(back.rotation.roll, rot.roll, 1e-3) && Near(back.location.x, 100, 1e-3) && Near(back.location.y, -50, 1e-3) &&
                  Near(back.location.z, 25, 1e-3),
              what);
        const Camera h = Handed(c.position, c.forward, c.up);
        std::snprintf(what, sizeof(what), "and at pitch %.0f yaw %.0f roll %.0f the right axis Handed derives is the engine frame's", rot.pitch,
                      rot.yaw, rot.roll);
        Check(Near(h.right[0], c.right[0], 1e-5) && Near(h.right[1], c.right[1], 1e-5) && Near(h.right[2], c.right[2], 1e-5), what);
    }
    Check(Near(VerticalFovDeg(1.7320508f), 60, 1e-3), "m11 of 1.732 is a 60 degree vertical FOV");
    Check(VerticalFovDeg(0) == 0 && VerticalFovDeg(std::nanf("")) == 0, "a projection with no m11 gives no FOV");

    // The eye the engine hands out from the drawn camera, with an effect's
    // turn and offset and a step back along it, put back on the clean camera.
    const Camera clean = ToEngine({{350, -120, 160}, {10, 40, 0}}, level);
    SharedView posed = ToShared(clean);
    posed.rotation = {posed.rotation.pitch + 8, posed.rotation.yaw + 25, 5};
    posed.location.y += 10;
    const Camera drawn = ToEngine(posed, clean);
    const auto eyeFrom = [](const Camera& c, float* position, float* direction) {
        double n = 0;
        for (int i = 0; i < 3; ++i) direction[i] = c.forward[i] + 0.05f * c.right[i] + 0.02f * c.up[i], n += double(direction[i]) * direction[i];
        for (int i = 0; i < 3; ++i) direction[i] = static_cast<float>(direction[i] / std::sqrt(n));
        for (int i = 0; i < 3; ++i) position[i] = c.position[i] + 0.03f * c.up[i] - 0.1f * direction[i];
    };
    float position[3], direction[3], expectedPosition[3], expectedDirection[3];
    eyeFrom(drawn, position, direction);
    eyeFrom(clean, expectedPosition, expectedDirection);
    OntoClean(drawn, clean, position, direction);
    bool same = true;
    for (int i = 0; i < 3; ++i) same = same && Near(position[i], expectedPosition[i], 1e-5) && Near(direction[i], expectedDirection[i], 1e-5);
    Check(same, "an eye read off the head-posed camera, effects and all, is carried onto the clean camera");
    float right[3] = {drawn.right[0], drawn.right[1], drawn.right[2]};
    OntoClean(drawn, clean, nullptr, right);
    Check(Near(right[0], clean.right[0], 1e-5) && Near(right[1], clean.right[1], 1e-5) && Near(right[2], clean.right[2], 1e-5),
          "and the drawn camera's right becomes the clean one's");
    eyeFrom(clean, position, direction);
    OntoClean(clean, clean, position, direction);
    same = true;
    for (int i = 0; i < 3; ++i) same = same && Near(position[i], expectedPosition[i], 1e-6) && Near(direction[i], expectedDirection[i], 1e-6);
    Check(same, "with no head pose the eye is left where it was");

    // A hud item placed off the drawn camera, pointing down its forward, drawn
    // at the hud's own focal length through the drawn view, lands where the
    // world draws the clean aim.
    const double worldM11 = 1.8, hudM11 = 2.9;
    const auto itemOn = [](const Camera& c, float (&m)[16]) {
        const float* const rows[4] = {c.right, c.up, c.forward, c.position};
        for (int row = 0; row < 4; ++row)
            for (int i = 0; i < 3; ++i) m[4 * row + i] = rows[row][i];
        m[3] = m[7] = m[11] = 0, m[15] = 1;
    };
    const auto screen = [&drawn](const float* dir, double f, double& x, double& y) {
        double along = 0, across = 0, upward = 0;
        for (int i = 0; i < 3; ++i) along += dir[i] * drawn.forward[i], across += dir[i] * drawn.right[i], upward += dir[i] * drawn.up[i];
        x = f * across / along, y = f * upward / along;
    };
    float item[16];
    itemOn(drawn, item);
    HudOnAim(clean, drawn, hudM11 / worldM11, item);
    double hx, hy, wx, wy;
    screen(item + 8, hudM11, hx, hy);
    screen(clean.forward, worldM11, wx, wy);
    Check(Near(hx, wx, 1e-4) && Near(hy, wy, 1e-4), "a hud item's forward drawn at the hud's FOV lands where the world draws the clean aim");
    Check(Near(item[12], drawn.position[0], 1e-5) && Near(item[13], drawn.position[1], 1e-5) && Near(item[14], drawn.position[2], 1e-5),
          "and the item stays at the drawn eye");

    SharedView leaned = ToShared(clean);
    leaned.location.y += 20;
    const Camera lean = ToEngine(leaned, clean);
    float expected[16];
    itemOn(lean, item);
    itemOn(lean, expected);
    HudOnAim(clean, lean, hudM11 / worldM11, item);
    same = true;
    for (int i = 0; i < 16; ++i) same = same && Near(item[i], expected[i], 1e-5);
    Check(same, "a lean with no turn leaves the hud item where the drawn camera put it");

    // The use pick's view-projection, built off a leaned and turned camera
    // with an effect's bob on it, made the clean camera's: every point lands
    // where the clean camera with the same bob would put it.
    SharedView posedFar = ToShared(clean);
    posedFar.location = {posedFar.location.x + 48000, posedFar.location.y - 31000, posedFar.location.z + 900};
    const Camera pickClean = ToEngine(posedFar, clean);
    posedFar.rotation = {posedFar.rotation.pitch - 14, posedFar.rotation.yaw + 35, 9};
    posedFar.location = {posedFar.location.x + 6, posedFar.location.y + 15, posedFar.location.z - 4};
    const Camera pickDrawn = ToEngine(posedFar, clean);
    const auto viewProjection = [](const Camera& c, float (&out)[16]) {
        const double e[3] = {c.position[0] + 0.02 * c.right[0] + 0.03 * c.up[0], c.position[1] + 0.02 * c.right[1] + 0.03 * c.up[1],
                             c.position[2] + 0.02 * c.right[2] + 0.03 * c.up[2]};
        const double f[4][4] = {{1.6, 0, 0, 0}, {0, 2.1, 0, 0}, {0, 0, 1.04, 1}, {0, 0, -0.1, 0}};
        const float* const axes[3] = {c.right, c.up, c.forward};
        double view[4][4] = {};
        view[3][3] = 1;
        for (int a = 0; a < 3; ++a)
            for (int i = 0; i < 3; ++i) view[i][a] = axes[a][i], view[3][a] -= e[i] * axes[a][i];
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col) {
                double sum = 0;
                for (int k = 0; k < 4; ++k) sum += view[row][k] * f[k][col];
                out[4 * row + col] = static_cast<float>(sum);
            }
    };
    float made[16], wanted[16];
    viewProjection(pickDrawn, made);
    viewProjection(pickClean, wanted);
    const auto apart = [&] {
        double worst = 0;
        for (const double ahead : {1.0, 3.0})
            for (const double side : {-1.0, 0.0, 1.0})
                for (int col = 0; col < 4; ++col) {
                    double a = made[12 + col], b = wanted[12 + col];
                    for (int i = 0; i < 3; ++i) {
                        const double at = pickClean.position[i] + ahead * pickClean.forward[i] + side * pickClean.right[i];
                        a += at * made[4 * i + col], b += at * wanted[4 * i + col];
                    }
                    worst = std::max(worst, std::fabs(a - b));
                }
        return worst;
    };
    Check(apart() > 0.5, "the head-posed camera's frustum is not the clean one's");
    ViewProjectionOntoClean(pickDrawn, pickClean, made);
    Check(apart() < 1e-3, "and carried onto the clean camera it is, effects and all");

    // The hud manager's sway, as FindHudSway reads it: the sine of the
    // turn is this frame's right dotted with the forward it kept, the step is
    // this frame's position less the one it kept, dotted with the right. Kept
    // off the game's own camera and handed in carried onto the head-posed one,
    // the record gives the game's own turn and step whatever the head does.
    SharedView before = ToShared(clean);
    before.rotation.yaw -= 3;
    before.location.y -= 4;
    const Camera last = ToEngine(before, clean);
    SharedView head = ToShared(clean);
    head.rotation.yaw += 25;
    head.rotation.pitch -= 8;
    head.location.y += 12;
    head.location.z += 5;
    const Camera headCam = ToEngine(head, clean);
    float record[9] = {};
    for (int i = 0; i < 3; ++i) record[i] = last.forward[i], record[3 + i] = last.forward[i], record[6 + i] = last.position[i];
    CarryHudRecord(clean, headCam, record);
    const auto turnAndStep = [](const Camera& now, const float* forward, const float* position, double& turn, double& step) {
        turn = step = 0;
        for (int i = 0; i < 3; ++i) turn += now.right[i] * forward[i], step += (now.position[i] - position[i]) * now.right[i];
    };
    double turn, step, cleanTurn, cleanStep;
    turnAndStep(headCam, record + 3, record + 6, turn, step);
    turnAndStep(clean, last.forward, last.position, cleanTurn, cleanStep);
    Check(Near(turn, cleanTurn, 1e-5) && Near(step, cleanStep, 1e-5) && std::fabs(cleanTurn) > 0.01 && std::fabs(cleanStep) > 0.01,
          "the hud manager's record handed in on the head-posed camera gives the game's own turn and step");
    double lagAlong = 0, cleanLagAlong = 0;
    for (int i = 0; i < 3; ++i) lagAlong += record[i] * headCam.forward[i], cleanLagAlong += last.forward[i] * clean.forward[i];
    Check(Near(lagAlong, cleanLagAlong, 1e-5), "and its lagged forward sits off the head-posed forward as it sat off the game's");
    CarryHudRecord(headCam, clean, record);
    same = true;
    for (int i = 0; i < 3; ++i)
        same = same && Near(record[3 + i], last.forward[i], 1e-5) && Near(record[6 + i], last.position[i], 1e-4);
    Check(same, "and carried back it is the record the game's own camera made");
}

// The Redux crosshair, its viewport moved by CrosshairShift and Moved, lands on
// the pixel where the drawn view's view-projection, built as the camera block
// keeps it (row vectors times view times projection), puts a point 10 km along
// the clean aim, on 4:3, 16:9, 21:9 and 32:9 screens, at the game's own FOV and a wider one, through turns and a roll.
// A lean's parallax on a near target is AimDepths'.
// Unmoved, as before (2026-12-06), it sat in the middle, hundreds of pixels off. Moved within the
// UI's viewport, as before 2026-12-15, it went a third of the way across at
// 32:9, where that viewport is the middle third of the screen. Held for a UI
// over the whole screen and in the middle third, and for a fullscreen mode the
// display stretches, whose pixels are not square.
void CrosshairOnAim() {
    std::printf("Crosshair on the aim\n");
    const float f[3] = {0, 0, 1}, u[3] = {0, 1, 0}, r[3] = {1, 0, 0}, p[3] = {2, 3, 4};
    const Camera clean = ToEngine({{350, -120, 160}, {-6, 40, 0}}, Basis(f, u, r, p));
    struct Head {
        double pitch, yaw, roll;
    };
    const Head heads[] = {{8, 25, 0}, {-12, -40, 0}, {5, 30, 12}, {20, -10, -8}, {0, 60, 0}};
    struct Screen {
        int w, h;
        double aspect;  // of the projection: the display's
    };
    const Screen screens[] = {{1024, 768, 4.0 / 3}, {1920, 1080, 16.0 / 9}, {2560, 1080, 64.0 / 27}, {3440, 1440, 43.0 / 18},
                              {5120, 1440, 32.0 / 9}, {1920, 1080, 32.0 / 9}, {1024, 768, 16.0 / 9}};
    const auto multiply = [](const double (&a)[16], const double (&b)[16], double (&out)[16]) {
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col) {
                out[row * 4 + col] = 0;
                for (int k = 0; k < 4; ++k) out[row * 4 + col] += a[row * 4 + k] * b[k * 4 + col];
            }
    };
    for (const auto& [w, h, aspect] : screens)
        for (const double vfov : {50.625, 65.0})
            for (const Head& head : heads) {
                const float m11 = static_cast<float>(1.0 / std::tan(vfov * 3.14159265358979323846 / 360.0));
                const float m00 = static_cast<float>(m11 / aspect);
                SharedView posed = ToShared(clean);
                posed.rotation = {posed.rotation.pitch + head.pitch, posed.rotation.yaw + head.yaw, head.roll};
                const Camera drawn = ToEngine(posed, clean);
                ScreenShift shift{};
                char what[200];
                std::snprintf(what, sizeof(what), "%dx%d on a %.2f display at %.1f degrees, head pitch %.0f yaw %.0f roll %.0f", w, h, aspect, vfov, head.pitch, head.yaw,
                              head.roll);
                if (!Check(CrosshairShift(clean, drawn, m00, m11, shift), std::string("the aim is ahead of the view at ") + what))
                    continue;
                // The view: the drawn axes as columns, the eye's offset along each below them.
                double view[16] = {}, projection[16] = {}, viewProjection[16];
                const float* const axes[3] = {drawn.right, drawn.up, drawn.forward};
                for (int a = 0; a < 3; ++a) {
                    for (int i = 0; i < 3; ++i) view[i * 4 + a] = axes[a][i], view[12 + a] -= double(drawn.position[i]) * axes[a][i];
                }
                view[15] = 1;
                const double nearZ = 0.1, farZ = 1e5;
                projection[0] = m00, projection[5] = m11, projection[10] = farZ / (farZ - nearZ), projection[11] = 1;
                projection[14] = -nearZ * farZ / (farZ - nearZ);
                multiply(view, projection, viewProjection);
                double point[4] = {0, 0, 0, 1}, clip[4] = {};
                for (int i = 0; i < 3; ++i) point[i] = clean.position[i] + 10000.0 * clean.forward[i];
                for (int col = 0; col < 4; ++col)
                    for (int k = 0; k < 4; ++k) clip[col] += point[k] * viewProjection[k * 4 + col];
                const double aimX = (clip[0] / clip[3] + 1) / 2 * w, aimY = (1 - clip[1] / clip[3]) / 2 * h;
                // A third cut to whole pixels is up to a pixel off the middle already.
                for (const Viewport ui : {Viewport{0, 0, w, h}, Viewport{w / 3, 0, w / 3, h}}) {
                    const Viewport moved = Moved(ui, shift);
                    Check(moved.width == ui.width && moved.height == ui.height && std::fabs(moved.x + moved.width / 2.0 - aimX) <= (ui.x ? 2 : 1) &&
                              std::fabs(moved.y + moved.height / 2.0 - aimY) <= 1,
                          std::string(ui.x ? "the middle of a UI in the middle third" : "the middle of a UI over the screen") +
                              " is on the aim's pixel at " + what);
                }
                Check(std::hypot(w / 2.0 - aimX, h / 2.0 - aimY) > 40, std::string("where the middle of the screen is not, at ") + what);
            }
    ScreenShift none{};
    Check(CrosshairShift(clean, clean, 1.2f, 2.1f, none) && std::fabs(none.x) < 1e-4 && std::fabs(none.y) < 1e-4,
          "with no head pose the crosshair stays in the middle");
    SharedView back = ToShared(clean);
    back.rotation.yaw += 120;
    Check(!CrosshairShift(clean, ToEngine(back, clean), 1.2f, 2.1f, none), "an aim behind the drawn view has no place on it");
    back.rotation.yaw -= 31;
    Check(!CrosshairShift(clean, ToEngine(back, clean), 1.2f, 2.1f, none), "nor has one at 89 degrees, screens away from the view");
}

// A near target with the head leaned as well as turned: the crosshair and the
// held gun's forward, drawn at the hud's own FOV, both land where the drawn view
// draws the point the shot goes to, at 16:9 and 32:9. Pointed at the clean
// aim's direction, as before 2026-12-21, they missed it by the lean over the
// distance: 4.3 degrees for 15 cm at 2 m.
void AimDepths() {
    std::printf("The aim's depth\n");
    const float f[3] = {0, 0, 1}, u[3] = {0, 1, 0}, r[3] = {1, 0, 0}, p[3] = {2, 3, 4};
    const Camera clean = ToEngine({{350, -120, 160}, {-6, 40, 0}}, Basis(f, u, r, p));
    struct Head {
        double x, y, z, pitch, yaw, roll;
    };
    const Head heads[] = {{0, 15, 0, 0, 0, 0}, {-3, 9, 1, 0, 20, 0}, {5, -12, -4, 6, -25, 8}, {10, 0, 6, -10, 12, 0}};
    const auto seen = [](const Camera& drawn, const double (&to)[3], double m00, double m11, double& x, double& y) {
        double along = 0, across = 0, up = 0;
        for (int i = 0; i < 3; ++i) along += to[i] * drawn.forward[i], across += to[i] * drawn.right[i], up += to[i] * drawn.up[i];
        x = m00 * across / along, y = m11 * up / along;
    };
    const double m11 = 2.1143, hudM11 = 3.2534;
    for (const double aspect : {16.0 / 9, 32.0 / 9})
        for (const double distance : {1.0, 2.0, 6.0})
            for (const Head& head : heads) {
                SharedView v = ToShared(clean);
                v.location = {v.location.x + head.x, v.location.y + head.y, v.location.z + head.z};
                v.rotation = {v.rotation.pitch + head.pitch, v.rotation.yaw + head.yaw, head.roll};
                const Camera drawn = ToEngine(v, clean);
                float point[3];
                double to[3], x, y;
                for (int i = 0; i < 3; ++i)
                    point[i] = static_cast<float>(clean.position[i] + distance * clean.forward[i]), to[i] = double(point[i]) - drawn.position[i];
                seen(drawn, to, m11 / aspect, m11, x, y);
                char where[120];
                std::snprintf(where, sizeof(where), " at %.0f m, leaned %.0f %.0f %.0f cm at yaw %.0f on %.2f", distance, head.x, head.y, head.z, head.yaw, aspect);
                const Camera aim = OnTarget(clean, drawn, AimReciprocal(clean, point));
                ScreenShift shift{};
                Check(CrosshairShift(aim, drawn, static_cast<float>(m11 / aspect), static_cast<float>(m11), shift) && Near(shift.x, x, 1e-3) &&
                          Near(-shift.y, y, 1e-3),
                      std::string("the crosshair is on the target") + where);
                float item[16] = {};
                const float* const rows[4] = {drawn.right, drawn.up, drawn.forward, drawn.position};
                for (int row = 0; row < 4; ++row)
                    for (int i = 0; i < 3; ++i) item[4 * row + i] = rows[row][i];
                HudOnAim(aim, drawn, hudM11 / m11, item);
                const double barrel[3] = {item[8], item[9], item[10]};
                double gx, gy;
                seen(drawn, barrel, hudM11 / aspect, hudM11, gx, gy);
                Check(Near(gx, x, 1e-3) && Near(gy, y, 1e-3), std::string("and the gun points at it") + where);
                Check(Near(item[12], drawn.position[0], 1e-5) && Near(item[13], drawn.position[1], 1e-5) && Near(item[14], drawn.position[2], 1e-5),
                      std::string("from the drawn eye") + where);
            }
    SharedView v = ToShared(clean);
    v.location.y += 15;
    const Camera leaned = ToEngine(v, clean);
    const auto same = [](const Camera& a, const Camera& b) {
        bool eq = true;
        for (int i = 0; i < 3; ++i) eq = eq && Near(a.forward[i], b.forward[i], 1e-6) && Near(a.up[i], b.up[i], 1e-6) && Near(a.right[i], b.right[i], 1e-6);
        return eq;
    };
    Check(same(OnTarget(clean, leaned, 0), clean), "with no depth the aim is the clean camera's own direction");
    Check(same(OnTarget(clean, clean, 0.5), clean), "and so it is with no lean, whatever the depth");
    float at[3];
    const auto put = [&](const float* direction, double distance) {
        for (int i = 0; i < 3; ++i) at[i] = static_cast<float>(clean.position[i] + distance * direction[i]);
    };
    put(clean.forward, 4);
    Check(Near(AimReciprocal(clean, at), 0.25, 1e-5), "a point 4 m along the aim is 4 m away");
    put(clean.forward, 0.1);
    Check(Near(AimReciprocal(clean, at), 4, 1e-5), "one at the face counts as a quarter of a metre away");
    for (int i = 0; i < 3; ++i) at[i] = static_cast<float>(clean.position[i] + 0.1 * clean.forward[i] + 0.12 * clean.right[i]);
    Check(Near(AimReciprocal(clean, at), 4, 1e-5), "and so does one a small step has left beside the aim");
    put(clean.forward, -4);
    Check(AimReciprocal(clean, at) == 0, "one behind the eye is no depth");
    put(clean.right, 4);
    Check(AimReciprocal(clean, at) == 0, "nor is one off to the side, left from before a turn");
    const float nothing[3] = {3.40282347e38f, 3.40282347e38f, 3.40282347e38f};
    Check(AimReciprocal(clean, nothing) == 0, "nor the FLT_MAX the ray leaves when it meets nothing");
    Check(Near(EaseReciprocal(0.5, 0.1, 0), 0.5, 1e-9) && Near(EaseReciprocal(0.5, 0.1, 0.25), 0.1, 3e-3) && EaseReciprocal(0.5, 0.1, 0.02) < 0.5 &&
              EaseReciprocal(0.5, 0.1, 0.02) > 0.1,
          "the depth eases to a new one within a quarter of a second");
}

// A wall coming up to the face with the head at the lean limits and past them:
// the turn the crosshair and the gun are given never jumps, never passes what
// the lean across the view makes of half a metre, and is the target's own while
// that is half a metre or more ahead of the eye.
void AimAtTheFace() {
    std::printf("The aim at a wall in the face\n");
    const float f[3] = {0, 0, 1}, u[3] = {0, 1, 0}, r[3] = {1, 0, 0}, p[3] = {2, 3, 4};
    const Camera clean = ToEngine({{350, -120, 160}, {-6, 40, 0}}, Basis(f, u, r, p));
    constexpr double kDeg = 57.29577951308232, kStep = 0.001;
    // Metres right, up and forward.
    const double leans[][3] = {{0.3, 0, 0}, {-0.3, 0.2, 0.4}, {0.3, -0.2, 0.4}, {0.3, 0.2, -0.1}, {0.02, 0, 0.4}, {0.5, 0.5, 0.5}};
    for (const auto& lean : leans) {
        Camera drawn = clean;
        for (int i = 0; i < 3; ++i)
            drawn.position[i] += static_cast<float>(lean[0] * clean.right[i] + lean[1] * clean.up[i] + lean[2] * clean.forward[i]);
        const double across = std::hypot(lean[0], lean[1]);
        double jump = 0, most = 0, off = 0, noise = 0, last = -1;
        for (int n = 0; n <= 3900; ++n) {
            const double distance = 0.1 + n * kStep;
            const auto turned = [&](double at) {
                float point[3];
                for (int i = 0; i < 3; ++i) point[i] = static_cast<float>(clean.position[i] + at * clean.forward[i]);
                const Camera aim = OnTarget(clean, drawn, AimReciprocal(clean, point));
                double ahead = 0, side = 0;
                for (int i = 0; i < 3; ++i) {
                    ahead += double(aim.forward[i]) * clean.forward[i];
                    side -= aim.forward[i] * (lean[0] * clean.right[i] + lean[1] * clean.up[i]) / across;
                }
                return std::atan2(side, ahead) * kDeg;
            };
            const double angle = turned(distance);
            if (last >= 0) jump = std::fmax(jump, std::fabs(angle - last));
            last = angle;
            most = std::fmax(most, std::fabs(angle));
            noise = std::fmax(noise, std::fabs(turned(distance + 0.005) - turned(distance - 0.005)));
            if (distance - lean[2] >= 0.5) off = std::fmax(off, std::fabs(angle - std::atan2(across, distance - lean[2]) * kDeg));
        }
        char where[120];
        std::snprintf(where, sizeof(where), " leaned %.2f %.2f %.2f m (%.3f, %.1f, %.4f, %.2f degrees)", lean[0], lean[1], lean[2], jump, most, off, noise);
        Check(jump < 0.06, std::string("a millimetre moves the aim a sixteenth of a degree at most") + where);
        Check(noise < 0.6, std::string("and a centimetre's noise half a degree or so") + where);
        Check(most <= std::atan2(across, 0.5) * kDeg + 0.01, std::string("the turn stops at the lean across half a metre") + where);
        Check(off < 0.02, std::string("and it is the target's own from half a metre ahead of the eye on") + where);
    }
}

void Carry() {
    std::printf("Carry\n");
    const Camera level = Basis(std::array<float, 3>{0, 0, 1}.data(), std::array<float, 3>{0, 1, 0}.data(),
                               std::array<float, 3>{1, 0, 0}.data(), std::array<float, 3>{0, 0, 0}.data());
    const Camera drawn = ToEngine({{}, {0, 40, 0}}, level);
    const auto rows = [](const Camera& c) {
        std::array<std::array<float, 4>, 3> out{};
        for (int i = 0; i < 3; ++i) out[0][i] = c.right[i], out[1][i] = c.up[i], out[2][i] = c.forward[i];
        return out;
    };
    const auto clean = rows(level), turned = rows(drawn);
    float carried[3][4];
    std::memcpy(carried, clean.data(), sizeof(carried));
    const auto as = [](const std::array<std::array<float, 4>, 3>& a) { return reinterpret_cast<const float(*)[4]>(a.data()); };
    ::cameraunlock::effects::CarryTurn(carried, as(clean), as(turned), 1.0);
    bool same = true;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) same = same && Near(carried[i][j], turned[i][j], 1e-5);
    Check(same, "led by 1, a carried basis that sat on the view turns onto the drawn view");
    std::memcpy(carried, clean.data(), sizeof(carried));
    ::cameraunlock::effects::CarryTurn(carried, as(clean), as(turned), 1.5);
    Check(Near(::cameraunlock::effects::BasisTurnDegrees(as(clean), carried), 60, 1e-3), "led by 1.5, a 40 degree head turn takes it 60");
    Check(Near(carried[2][0], std::sin(60 * 3.14159265358979 / 180), 1e-4), "and the way the view turned");
    carried[0][3] = 7;
    ::cameraunlock::effects::CarryTurn(carried, as(clean), as(turned), 1.5);
    Check(carried[0][3] == 7, "the fourth float of a row is left alone");
}

void Values() {
    std::printf("Values\n");
    // A miniature process: an image whose static at +0x10 points at a player.
    alignas(16) std::uint8_t image[0x100] = {};
    alignas(16) std::uint8_t player[0x100] = {};
    alignas(16) std::uint8_t inventory[0x300] = {};
    alignas(16) std::uint8_t weapon[0x20] = {};
    const auto put = [](std::uint8_t* at, std::uint64_t v) { std::memcpy(at, &v, 8); };
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    put(image + 0x10, reinterpret_cast<std::uintptr_t>(player) + 0x20);  // the holder points past an adjustor
    put(player + 0x08, reinterpret_cast<std::uintptr_t>(inventory));
    put(inventory + 0x40, reinterpret_cast<std::uintptr_t>(weapon));
    weapon[0x11] = 2;

    values::Chain c;
    c.root = 0x10;
    c.hops = {-0x18, 0x40, 0x11};
    c.width = values::Width::U8;
    c.truthy = {1, 2, 3};
    auto v = values::Read(c, base);
    Check(v && *v == 2 && values::Truthy(c, *v), "a chain with a negative hop reads the weapon's aim byte");

    c.checks = {{2, 0x282, values::Width::U16}};
    Check(!values::Read(c, base), "a guard that reads zero makes it read nothing");
    inventory[0x282] = 32;
    Check(values::Read(c, base) == std::optional<std::uint64_t>(2), "and it reads once the guard is set");

    put(inventory + 0x40, 0);
    Check(!values::Read(c, base), "a null link reads nothing");
}

void Casts() {
    std::printf("Casts\n");
    // Code at 0x1000: an identity at 0, adjustors after it.
    std::vector<std::uint8_t> code(0x40, 0xCC);
    const auto put = [&](std::size_t at, std::initializer_list<std::uint8_t> bytes) { std::copy(bytes.begin(), bytes.end(), code.begin() + at); };
    const auto jmpTo = [&](std::size_t at, std::size_t to) {
        const std::int32_t rel = static_cast<std::int32_t>(to) - static_cast<std::int32_t>(at + 5);
        code[at] = 0xE9;  // jmp to
        std::memcpy(code.data() + at + 1, &rel, 4);
    };
    put(0x00, {0x48, 0x8B, 0xC1});                          // mov rax, rcx
    put(0x03, {0xC3});                                      // ret
    put(0x08, {0x48, 0x81, 0xE9, 0x20, 0x06, 0x00, 0x00});  // sub rcx, 0x620
    jmpTo(0x0F, 0x00);
    put(0x18, {0x48, 0x83, 0xE9, 0x10});                    // sub rcx, 0x10
    jmpTo(0x1C, 0x00);
    put(0x24, {0x48, 0x83, 0xE9, 0x10});                    // sub rcx, 0x10
    jmpTo(0x28, 0x30);
    put(0x30, {0x48, 0x8B, 0x01});                          // mov rax, [rcx]
    put(0x33, {0xC3});                                      // ret
    const auto read = [&](std::uint64_t a, std::uint8_t* out, std::size_t n) {
        if (a < 0x1000 || a + n > 0x1000 + code.size()) return false;
        std::memcpy(out, code.data() + (a - 0x1000), n);
        return true;
    };
    Check(cast::Shift(read, 0x1000) == std::optional<std::int64_t>(0), "mov rax, rcx ; ret casts to the object itself");
    Check(cast::Shift(read, 0x1008) == std::optional<std::int64_t>(-0x620), "sub rcx, 0x620 ; jmp to it backs up 0x620");
    Check(cast::Shift(read, 0x1018) == std::optional<std::int64_t>(-0x10), "and the short form of sub does the same");
    Check(!cast::Shift(read, 0x1024), "an adjustor onto anything but the identity is no cast it knows");
    Check(!cast::Shift(read, 0x1030), "nor is a function that reads through its object");

    // A live chain through a cast: the holder's object is 0x20 into the
    // player, whose vtable answers slot 0x10 with the identity.
    alignas(16) std::uint8_t image[0x100] = {};
    alignas(16) std::uint8_t player[0x100] = {};
    alignas(16) std::uint8_t identity[16] = {0x48, 0x8B, 0xC1,  // mov rax, rcx
                                             0xC3};             // ret
    std::uint64_t vtable[4] = {};
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto put64 = [](std::uint8_t* at, std::uint64_t v) { std::memcpy(at, &v, 8); };
    put64(image + 0x10, reinterpret_cast<std::uintptr_t>(player) + 0x20);
    put64(player, reinterpret_cast<std::uintptr_t>(vtable));
    vtable[2] = reinterpret_cast<std::uintptr_t>(identity);
    player[0x48] = 7;
    values::Chain c;
    c.root = 0x10;
    c.hops = {0x48};
    c.width = values::Width::U8;
    c.casts = {{1, -0x20, 0x10}};
    Check(values::Read(c, base) == std::optional<std::uint64_t>(7), "a chain casts the player before its next hop");
    identity[2] = 0x01;
    Check(!values::Read(c, base), "and reads nothing once the slot holds anything else");

    // A mask keeps only its bits: the Redux sights are one bit of the
    // player's state word.
    alignas(16) std::uint8_t state[0x20] = {};
    put64(image + 0x20, reinterpret_cast<std::uintptr_t>(state));
    values::Chain bit;
    bit.root = 0x20;
    bit.hops = {0x10};
    bit.width = values::Width::U16;
    bit.mask = 0x400;
    state[0x10] = 0x01;
    state[0x11] = 0x03;
    Check(values::Read(bit, base) == std::optional<std::uint64_t>(0), "a masked word reads 0 while its bit is clear, whatever its other bits");
    Check(!values::Truthy(bit, 0), "and is not truthy");
    state[0x11] = 0x04;
    Check(values::Read(bit, base) == std::optional<std::uint64_t>(0x400), "and reads the bit alone once it is set");
}

std::string ReadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

// A shipped profile, from this repository's folder or headstart-prerelease's.
profile::Profile Shipped(const std::string& file) {
    const std::string path = FindShippedProfile(UHT_4A_PROFILES_DIR, file).string();
    if (path.empty()) throw std::runtime_error("no shipped profile is called " + file);
    return profile::Parse(ReadFile(path), path);
}

bool Refused(const std::string& text, const std::string& expect) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(expect) != std::string::npos) return true;
        std::printf("    threw something else: %s\n", e.what());
        return false;
    }
    return false;
}

void Profiles() {
    std::printf("Profiles\n");
    const profile::Profile redux = Shipped("Metro2033Redux.toml");
    Check(redux.exes == std::vector<std::string>{"metro.exe"} && redux.files == std::vector<std::string>{"2033"},
          "Metro 2033 Redux is for metro.exe beside its 2033 folder");
    Check(profile::ValuesRead(redux) == std::vector<std::string>{"aiming", "health", "level", "paused", "player"},
          "it reads the player, its health and sights, the level's name and the pause");
    Check(redux.gates.size() == 5 && redux.follows.empty() && redux.ads && redux.ads->aiming == std::vector<std::string>{"aiming"},
          "five gates, the sights, and no torch yet");
    Check(redux.gates[0].path == "level" && redux.gates[0].value == 0x32E9CABB, "the main menu is the level whose name's CRC32 is 0x32E9CABB");

    const std::string head = "schema = 1\n[game]\nexe = \"X.exe\"\nengine = \"4a\"\n";
    const std::string noCollision = head + "[collision]\nenabled = false\n";
    Check(!Refused(noCollision, ""), "a profile with nothing but the game and no collision loads");
    Check(Refused(head, "no lean collision"), "a profile that leaves collision on is refused");
    Check(Refused(noCollision + "[[build]]\nname = \"b\"\ntime_date_stamp = 1\nsize_of_image = 2\n", "has no key 'build'"),
          "a [[build]] row is refused: nothing in a 4A profile is tied to a build");
    Check(Refused(head + "[[gate]]\nkind = \"class\"\npath = \"pawn\"\nforbid = [\"A\"]\n", "4A gates read values"),
          "a class gate is refused");
    Check(Refused(noCollision + "[[gate]]\nkind = \"while_true\"\npath = \"pased\"\n", "'pased' is no value discovery finds"),
          "a gate on a value discovery does not find is refused");
    Check(Refused(noCollision + "[[follow]]\ncomponent = \"paused\"\n", "paused is a state"), "a follow on a value that is no address is refused");
    Check(Refused(noCollision + "[ads]\naiming = [\"torch\"]\n", "is an object's address"), "a sight on a value that is no state is refused");
}

// The sixteen displacements of a float 4x4 at `at`, row after row.
std::vector<std::uint32_t> Rows(std::uint32_t at) {
    std::vector<std::uint32_t> out;
    for (std::uint32_t k = 0; k < 16; ++k) out.push_back(at + 4 * k);
    return out;
}

// How a synthetic builder reaches its projection: the bytes before it copies
// its block out of rcx into rbx, the bytes right after that copy, the bytes
// after it builds its view (its first call), and the floats it then loads off
// rbx, each `prefix` 0F 10 83 disp32 (F3 makes it a movss).
struct Projection {
    std::vector<int> beforeCopy;
    std::vector<int> afterCopy;
    std::vector<int> afterCall;
    std::vector<std::uint32_t> loads = Rows(0x80);
    int prefix = 0xF3;
};

// A synthetic x64 image with the shapes discovery looks for: a projection
// writer that tail-jumps into the view builder with its own first argument, a
// publisher that hands it a static block, and a decoy that narrows +0x40 and
// +0xC0 through two different routines. Each builder builds its view through
// one call, then loads its projection as `projection` says.
struct Synthetic {
    static constexpr std::uint32_t kText = 0x1000, kRdata = 0x3000, kData = 0x4000, kPdata = 0x5000, kSize = 0x6000;
    std::vector<std::uint8_t> image = std::vector<std::uint8_t>(kSize, 0);
    std::uint32_t at = kText, pdata = kPdata;
    std::uint32_t narrow = 0, lookAt = 0, builder = 0, block = kData + 0x3D0;
    Projection projection;

    void U16(std::uint32_t o, std::uint16_t v) { std::memcpy(&image[o], &v, 2); }
    void U32(std::uint32_t o, std::uint32_t v) { std::memcpy(&image[o], &v, 4); }
    void Bytes(std::initializer_list<int> b) {
        for (int x : b) image[at++] = static_cast<std::uint8_t>(x);
    }
    void Bytes(const std::vector<int>& b) {
        for (int x : b) image[at++] = static_cast<std::uint8_t>(x);
    }
    void Rel(int op, std::uint32_t target) {
        Bytes({op});
        U32(at, target - (at + 4));
        at += 4;
    }
    void LeaRip(std::initializer_list<int> op, std::uint32_t target) {
        Bytes(op);
        U32(at, target - (at + 4));
        at += 4;
    }
    void LeaRcxRbx(std::uint32_t disp) {
        Bytes({0x48, 0x8D, 0x8B});  // lea rcx, [rbx + disp]
        U32(at, disp);
        at += 4;
    }
    std::uint32_t Function(const std::function<void()>& body) {
        const std::uint32_t begin = at;
        body();
        U32(pdata, begin);
        U32(pdata + 4, at);
        U32(pdata + 8, kRdata);  // one shared empty unwind record
        pdata += 12;
        at = (at + 15) & ~15u;
        return begin;
    }
    void Builder(std::uint32_t first, std::uint32_t second) {
        Bytes({0x53});  // push rbx
        Bytes(projection.beforeCopy);
        Bytes({0x48, 0x8B, 0xD9});  // mov rbx, rcx
        Bytes(projection.afterCopy);
        LeaRcxRbx(0x100);
        Rel(0xE8, lookAt);
        Bytes(projection.afterCall);
        for (const std::uint32_t d : projection.loads) {
            Bytes({projection.prefix, 0x0F, 0x10, 0x83});  // movss xmm0, [rbx + d]
            U32(at, d);
            at += 4;
        }
        LeaRcxRbx(0x40);
        Rel(0xE8, first);
        LeaRcxRbx(0xC0);
        Rel(0xE8, second);
        LeaRcxRbx(0x200);
        Rel(0xE8, first);
        Bytes({0x5B});  // pop rbx
        Bytes({0xC3});  // ret
    }
    std::uint32_t Publisher(std::uint32_t writer, std::uint32_t staticRva) {
        return Function([&] {
            Bytes({0x48, 0x83, 0xEC, 0x28});  // sub rsp, 28h
            Bytes({0x48, 0x8D, 0x0D});        // lea rcx, [rip + static]
            U32(at, staticRva - (at + 4));
            at += 4;
            Rel(0xE8, writer);                // call writer
            Bytes({0x48, 0x83, 0xC4, 0x28});  // add rsp, 28h
            Bytes({0xC3});                    // ret
        });
    }

    Synthetic(bool secondBuilder, bool secondStatic, Projection shape = {}) : projection(std::move(shape)) {
        U16(0, 0x5A4D);
        U32(0x3C, 0x80);
        U32(0x80, 0x00004550);
        U16(0x84, 0x8664);
        U16(0x86, 4);       // sections
        U32(0x88, 0xABCD);  // TimeDateStamp
        U16(0x94, 0xF0);    // SizeOfOptionalHeader
        U16(0x98, 0x20B);
        U32(0x98 + 0x38, kSize);
        U32(0x98 + 0x6C, 16);  // NumberOfRvaAndSizes
        U32(0x98 + 0x70 + 3 * 8, kPdata);
        U32(0x98 + 0x70 + 3 * 8 + 4, 12 * 20);  // room for twenty functions
        const char* names[] = {".text", ".rdata", ".data", ".pdata"};
        const std::uint32_t rvas[] = {kText, kRdata, kData, kPdata};
        for (int i = 0; i < 4; ++i) {
            const std::uint32_t s = 0x98 + 0xF0 + i * 40;
            std::memcpy(&image[s], names[i], std::strlen(names[i]));
            U32(s + 8, 0x1000);
            U32(s + 12, rvas[i]);
        }
        image[kRdata] = 1;  // unwind version 1, no codes

        narrow = Function([&] { Bytes({0xC3}); });
        lookAt = Function([&] { Bytes({0xC3}); });
        const std::uint32_t other = Function([&] { Bytes({0xC3}); });
        Function([&] { Builder(narrow, other); });  // the decoy
        builder = Function([&] { Builder(narrow, narrow); });
        if (secondBuilder) Function([&] { Builder(other, other); });
        const std::uint32_t writer = Function([&] {
            Bytes({0x53});              // push rbx
            Bytes({0x48, 0x8B, 0xD9});  // mov rbx, rcx
            Bytes({0x48, 0x8B, 0xCB});  // mov rcx, rbx
            Bytes({0x5B});              // pop rbx
            Rel(0xE9, builder);         // jmp builder
        });
        Publisher(writer, block);
        Publisher(builder, block);
        if (secondStatic) Publisher(writer, kData + 0x800);
    }

    Image View() const { return {image.data(), image.size(), 0x140000000ull}; }
};

bool HasNote(const Resolved& r, const std::string& start) {
    for (const std::string& n : r.notes)
        if (n.rfind(start, 0) == 0) return true;
    return false;
}

void SyntheticImages() {
    std::printf("Synthetic images\n");
    {
        const Synthetic s(false, false);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        if (!r.found) std::printf("    %s\n", r.why.c_str());
        Check(r.found && r.found->pipeline == Pipeline{s.builder, s.block, s.narrow},
              "the builder, its narrowing and the block its callers hand it are found");
        Check(r.found && r.found->projectionM11 == 0x94, "the projection's m11 is 0x14 past the first float the builder loads off its block");
    }
    {
        Projection shuffled;
        std::reverse(shuffled.loads.begin(), shuffled.loads.end());
        const Resolution r = Resolve(Synthetic(false, false, shuffled).View(), profile::Profile{});
        Check(r.found && r.found->projectionM11 == 0x94, "the loads may come in any order");
    }
    const auto noProjection = [](const Projection& shape, const std::string& why, const std::string& what) {
        const Resolution r = Resolve(Synthetic(false, false, shape).View(), profile::Profile{});
        const bool refused = r.found && r.found->projectionM11 == 0 && HasNote(*r.found, "discovery: no projection, so the FOV goes unread: " + why);
        if (!Check(refused, what + ", so the camera runs without the FOV") && r.found)
            for (const std::string& n : r.found->notes) std::printf("    %s\n", n.c_str());
    };
    Projection fifteen;
    fifteen.loads.pop_back();
    noProjection(fifteen, "the view builder loads 15 floats", "a builder that loads 15 floats has no projection");
    Projection two;
    for (const std::uint32_t d : Rows(0x300)) two.loads.push_back(d);
    noProjection(two, "the view builder loads 32 floats", "nor does one that loads two matrices");
    Projection movupd;
    movupd.prefix = 0x66;
    noProjection(movupd, "the view builder loads 0 floats", "nor one whose loads are not movss");
    Projection strided;
    strided.loads.clear();
    for (std::uint32_t k = 0; k < 16; ++k) strided.loads.push_back(0x80 + 8 * k);
    noProjection(strided, "the view builder loads 16 floats off its block after its first call, not one 4x4 matrix",
                 "nor one whose sixteen floats are not one matrix's");
    Projection callFirst;
    callFirst.beforeCopy = {0xFF, 0xD0};  // call rax
    noProjection(callFirst, "the view builder leaves straight-line code before its first direct call", "nor one that calls through a register first");
    Projection vex;
    vex.beforeCopy = {0xC5, 0xF8, 0x28, 0xC1};  // vmovaps xmm0, xmm1
    noProjection(vex, "the view builder runs a VEX instruction at 0x", "nor one with VEX code, which is not followed");
    Projection vexAfter;
    vexAfter.afterCall = {0xC5, 0xF8, 0x28, 0xC1};  // vmovaps xmm0, xmm1
    noProjection(vexAfter, "the view builder runs a VEX instruction at 0x", "wherever it runs before the loads");
    Projection inRax;
    inRax.afterCopy = {0x48, 0x8B, 0xC1};  // mov rax, rcx
    noProjection(inRax, "the view builder keeps its block in no register across its first call", "nor one that keeps its block in rax, which the call answers in");
    Projection inR10;
    inR10.afterCopy = {0x4C, 0x8B, 0xD1};  // mov r10, rcx
    noProjection(inR10, "the view builder keeps its block in no register across its first call", "or in r10, which the call may change");
    Projection argumentLost;
    argumentLost.beforeCopy = {0x48, 0x8B, 0x49, 0x08};  // mov rcx, [rcx + 8]
    noProjection(argumentLost, "the view builder keeps its block in no register", "nor one that copies rcx after it stops being the block");
    Projection overwritten;
    overwritten.afterCopy = {0x48, 0x8B, 0xDA};  // mov rbx, rdx
    noProjection(overwritten, "the view builder keeps its block in no register across its first call",
                 "nor one that overwrites its copy of the block before its first call");
    Projection moved;
    moved.afterCall = {0x48, 0x81, 0xC3, 0x80, 0x00, 0x00, 0x00};  // add rbx, 0x80
    moved.loads = Rows(0);
    noProjection(moved, "the view builder changes the register its block is in", "nor one that moves its block register before the loads");
    Projection indirect;
    indirect.afterCall = {0xFF, 0xD0};  // call rax
    noProjection(indirect, "the view builder loads 0 floats", "nor one whose loads come after a second call");
    Projection view;
    view.loads = Rows(0x40);
    noProjection(view, "the matrix the view builder loads at +0x40 overlaps what it writes into the block", "nor one that loads the view it narrows");
    Projection doubles;
    doubles.loads = Rows(0x100);
    noProjection(doubles, "the matrix the view builder loads at +0x100 overlaps what it writes into the block", "nor one that loads the doubles it builds");
    Projection frustum;
    frustum.loads = Rows(0x260);
    noProjection(frustum, "the matrix the view builder loads at +0x260 overlaps what it writes into the block", "nor one that loads the frustum's planes");
    Projection count;
    count.loads = Rows(0x3C4);
    noProjection(count, "the matrix the view builder loads at +0x3C4 overlaps what it writes into the block", "or their count");
    {
        Projection past;
        past.loads = Rows(0x404);
        const Resolution r = Resolve(Synthetic(false, false, past).View(), profile::Profile{});
        Check(r.found && r.found->projectionM11 == 0x418, "a matrix just past the frustum's count is read");
    }
    Projection past;
    past.loads = Rows(0xC30);
    noProjection(past, "its m11 at +0xC44 is past the camera block's section", "nor one whose m11 lies past the block's section");
    {
        const Synthetic s(true, false);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(!r.found && r.why.find("2 functions have the view builder's shape") != std::string::npos,
              "two functions of the builder's shape stop discovery");
    }
    {
        const Synthetic s(false, true);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(!r.found && r.why.find("2 statics") != std::string::npos, "two statics handed to the builder stop discovery");
    }
    {
        const Synthetic s(false, false);
        profile::Profile p;
        p.gates.push_back({});
        p.gates.back().path = "paused";
        const Resolution r = Resolve(s.View(), p);
        Check(r.found && r.found->values.empty() && HasNote(*r.found, "profile: paused reads nothing on this build: ") &&
                  !HasNote(*r.found, "profile: equipment") && !HasNote(*r.found, "profile: player"),
              "a build whose values discovery cannot find says why each value the profile reads was not found, and nothing of the others");
    }
}

// A synthetic image of a render camera in the shape Resolve matches: a copier
// that stores its three pointer arguments into its first and an update that
// reads them back, each building the frustum of the static block from its
// view-projection. The camera's field offsets are this test's own.
struct RenderSynthetic {
    static constexpr std::uint32_t kText = 0x1000, kRdata = 0x3000, kData = 0x4000, kPdata = 0x5000, kSize = 0x6000;
    std::vector<std::uint8_t> image = std::vector<std::uint8_t>(kSize, 0);
    std::uint32_t at = kText, pdata = kPdata;
    std::uint32_t build = 0, finish = 0, copier = 0, update = 0, block = kData + 0x200, eye = 0, frame = 0;
    using Move = std::array<int, 3>;
    static constexpr Move kMovRdiR8 = {0x49, 0x8B, 0xF8};   // mov rdi, r8
    static constexpr Move kMovRdiR9 = {0x49, 0x8B, 0xF9};   // mov rdi, r9
    static constexpr Move kMovRdiRcx = {0x48, 0x8B, 0xF9};  // mov rdi, rcx

    void U32(std::uint32_t o, std::uint32_t v) { std::memcpy(&image[o], &v, 4); }
    void Bytes(std::initializer_list<int> b) {
        for (int x : b) image[at++] = static_cast<std::uint8_t>(x);
    }
    void Rip(std::initializer_list<int> op, std::uint32_t target) {
        Bytes(op);
        U32(at, target - (at + 4));
        at += 4;
    }
    std::uint32_t Function(const std::function<void()>& body) {
        const std::uint32_t begin = at;
        body();
        U32(pdata, begin);
        U32(pdata + 4, at);
        U32(pdata + 8, kRdata);
        pdata += 12;
        at = (at + 15) & ~15u;
        return begin;
    }
    void Frustum(std::uint32_t planes) {
        Rip({0x48, 0x8D, 0x15}, planes - 0x40);       // lea rdx, [rip + vp]
        Rip({0x48, 0x8D, 0x0D}, planes);              // lea rcx, [rip + planes]
        Bytes({0x41, 0xB8, 0x3F, 0x00, 0x00, 0x00});  // mov r8d, 0x3F
        Rip({0xE8}, build);                           // call build
        Rip({0x48, 0x8D, 0x0D}, planes);              // lea rcx, [rip + planes]
        Rip({0xE8}, finish);                          // call finish
    }

    // The player's eye in the shape the eye's finder matches: it copies the
    // block's position and forward, through rbx and rdi, which `forwardFrom`
    // moves an argument into, past the epilogue of a branch that returns
    // first and pops both.
    std::uint32_t Eye(const Move& forwardFrom) {
        return Function([&] {
            Bytes({0x53});                                      // push rbx
            Bytes({0x57});                                      // push rdi
            Bytes({0x48, 0x8B, 0xDA});                          // mov rbx, rdx
            for (int x : forwardFrom) image[at++] = static_cast<std::uint8_t>(x);
            Bytes({0x85, 0xC9});                                // test ecx, ecx
            Bytes({0x75, 0x03});                                // jnz +3
            Bytes({0x5F});                                      // pop rdi
            Bytes({0x5B});                                      // pop rbx
            Bytes({0xC3});                                      // ret
            Rip({0xF2, 0x0F, 0x10, 0x05}, block);               // movsd xmm0, [rip + block]
            Bytes({0xF2, 0x0F, 0x11, 0x03});                    // movsd [rbx], xmm0
            Rip({0x8B, 0x05}, block + 8);                       // mov eax, [rip + block + 8]
            Bytes({0x89, 0x43, 0x08});                          // mov [rbx + 8], eax
            Rip({0xF2, 0x0F, 0x10, 0x05}, block + 0x10);        // movsd xmm0, [rip + block + 0x10]
            Bytes({0xF2, 0x0F, 0x11, 0x07});                    // movsd [rdi], xmm0
            Rip({0x8B, 0x05}, block + 0x18);                    // mov eax, [rip + block + 0x18]
            Bytes({0x89, 0x47, 0x08});                          // mov [rdi + 8], eax
            Bytes({0x5F});                                      // pop rdi
            Bytes({0x5B});                                      // pop rbx
            Bytes({0xC3});                                      // ret
        });
    }

    // `updateReads` are the fields the update loads off its object before it
    // calls anything; `eyes` is how many copies of the player's eye there are,
    // and `eyeForward` the move that puts its forward's pointer in rdi (Eye).
    // The hud manager in the shape FindHudPlacement and FindHudSway match,
    // with the sway's record at offsets of this test's own. It places an
    // item: the block's right and up, the four rows of the hud's offset
    // matrix, then the placement. After the placement, its sway reads its
    // record off rdi, unless `sway` is kNoSway; kClobbered writes xmm0 between
    // the right's first float and its multiply, kNoLag leaves out the lag's
    // store.
    std::uint32_t HudManager(std::uint32_t offset, int sway) {
        return Function([&] {
            Rip({0x0F, 0x54, 0x05}, block + 0x30);         // andps xmm0, [rip + block + 0x30]
            Rip({0x0F, 0x54, 0x0D}, block + 0x20);         // andps xmm1, [rip + block + 0x20]
            for (std::uint32_t row = 0; row < 0x40; row += 0x10)
                Rip({0x0F, 0x28, 0x1D}, offset + row);     // movaps xmm3, [rip + offset + row]
            Rip({0xE8}, place);  // call place
            if (sway != kNoSway) {
                Bytes({0x0F, 0x10, 0x87, 0x00, 0x02, 0x00, 0x00});        // movups xmm0, [rdi + 0x200]
                if (sway != kNoLag) Bytes({0xF2, 0x0F, 0x11, 0x8F, 0x00, 0x02, 0x00, 0x00});  // movsd [rdi + 0x200], xmm1
                Rip({0xF3, 0x0F, 0x10, 0x3D}, block + 0x30);              // movss xmm7, [rip + block + 0x30]
                Rip({0xF3, 0x44, 0x0F, 0x10, 0x05}, block + 0x34);        // movss xmm8, [rip + block + 0x34]
                Rip({0xF3, 0x44, 0x0F, 0x10, 0x0D}, block + 0x38);        // movss xmm9, [rip + block + 0x38]
                Bytes({0x0F, 0x28, 0xC7});                                // movaps xmm0, xmm7
                if (sway == kClobbered) Bytes({0x0F, 0x57, 0xC0});        // xorps xmm0, xmm0
                Bytes({0xF3, 0x0F, 0x59, 0x87, 0x10, 0x02, 0x00, 0x00});  // mulss xmm0, [rdi + 0x210]
                Bytes({0x41, 0x0F, 0x28, 0xD0});                          // movaps xmm2, xmm8
                Bytes({0xF3, 0x0F, 0x59, 0x97, 0x14, 0x02, 0x00, 0x00});  // mulss xmm2, [rdi + 0x214]
                Bytes({0x41, 0x0F, 0x28, 0xC9});                          // movaps xmm1, xmm9
                Bytes({0xF3, 0x0F, 0x59, 0x8F, 0x18, 0x02, 0x00, 0x00});  // mulss xmm1, [rdi + 0x218]
                Rip({0xF3, 0x44, 0x0F, 0x10, 0x15}, block);               // movss xmm10, [rip + block]
                Rip({0xF3, 0x44, 0x0F, 0x10, 0x1D}, block + 4);           // movss xmm11, [rip + block + 4]
                Rip({0xF3, 0x44, 0x0F, 0x10, 0x25}, block + 8);           // movss xmm12, [rip + block + 8]
                Bytes({0x41, 0x0F, 0x28, 0xDA});                          // movaps xmm3, xmm10
                Bytes({0xF3, 0x0F, 0x5C, 0x9F, 0x20, 0x02, 0x00, 0x00});  // subss xmm3, [rdi + 0x220]
                Bytes({0x41, 0x0F, 0x28, 0xC3});                          // movaps xmm0, xmm11
                Bytes({0xF3, 0x0F, 0x5C, 0x87, 0x24, 0x02, 0x00, 0x00});  // subss xmm0, [rdi + 0x224]
                Bytes({0x41, 0x0F, 0x28, 0xCC});                          // movaps xmm1, xmm12
                Bytes({0xF3, 0x0F, 0x5C, 0x8F, 0x28, 0x02, 0x00, 0x00});  // subss xmm1, [rdi + 0x228]
            }
            Bytes({0xC3});  // ret
        });
    }
    static constexpr int kNoSway = 0, kSway = 1, kClobbered = 2, kNoLag = 3;
    // The hud's FOV, the chain FindHudFov matches, with a load into xmm7
    // between.
    std::uint32_t HudFov() {
        return Function([&] {
            Rip({0xF3, 0x0F, 0x10, 0x05}, hudCamera);           // movss xmm0, [rip + camera]
            Rip({0xF3, 0x0F, 0x59, 0x05}, hudScale);            // mulss xmm0, [rip + scale]
            Rip({0xF3, 0x0F, 0x10, 0x3D}, hudCamera + 8);       // movss xmm7, [rip + other]
            Rip({0xF3, 0x0F, 0x59, 0x05}, hudItem);             // mulss xmm0, [rip + item]
            Bytes({0xF3, 0x0F, 0x59, 0x83, 0x00, 0x03, 0x00, 0x00});  // mulss xmm0, [rbx + 0x300]
            Rip({0xF3, 0x0F, 0x59, 0x05}, kRdata + 0x104);      // mulss xmm0, [rip + pi/360]
            Rip({0xE8}, build);                                 // call build
            Bytes({0xC3});                                      // ret
        });
    }
    static constexpr std::uint32_t hudOffset = kData + 0x700, hudCamera = kData + 0x800, hudItem = kData + 0x804, hudScale = kRdata + 0x100;
    std::uint32_t place = 0, hudManager = 0;

    // How far below the frustum the update stores the block whole.
    std::uint32_t storedUpTo = 0x100;

    RenderSynthetic(std::vector<int> updateReads = {0x60, 0x78, 0x6C}, bool thirdBuilder = false, bool copierStores = true, int eyes = 1,
                    Move eyeForward = kMovRdiR8, bool eyeFrame = true, int hudManagers = 0, int hudFovs = 0, int sway = kNoSway,
                    std::uint32_t stored = 0x100)
        : storedUpTo(stored) {
        image[0] = 0x4D, image[1] = 0x5A;
        U32(0x3C, 0x80);
        U32(0x80, 0x00004550);
        image[0x84] = 0x64, image[0x85] = 0x86;
        image[0x86] = 4;
        U32(0x88, 0xABCD);
        image[0x94] = 0xF0;
        image[0x98] = 0x0B, image[0x99] = 0x02;
        U32(0x98 + 0x38, kSize);
        U32(0x98 + 0x6C, 16);  // NumberOfRvaAndSizes
        U32(0x98 + 0x70 + 3 * 8, kPdata);
        U32(0x98 + 0x70 + 3 * 8 + 4, 12 * 40);
        const char* names[] = {".text", ".rdata", ".data", ".pdata"};
        const std::uint32_t rvas[] = {kText, kRdata, kData, kPdata};
        for (int i = 0; i < 4; ++i) {
            const std::uint32_t s = 0x98 + 0xF0 + i * 40;
            std::memcpy(&image[s], names[i], std::strlen(names[i]));
            U32(s + 8, 0x1000);
            U32(s + 12, rvas[i]);
        }
        image[kRdata] = 1;

        build = Function([&] { Bytes({0xC3}); });   // ret
        finish = Function([&] { Bytes({0xC3}); });  // ret
        copier = Function([&] {
            Bytes({0x53});                                // push rbx
            Bytes({0x48, 0x8B, 0xD9});                    // mov rbx, rcx
            if (copierStores) Bytes({0x8B, 0x02});        // mov eax, [rdx]
            Bytes({0x89, 0x43, 0x60});                    // mov [rbx + 0x60], eax
            Bytes({0xF3, 0x41, 0x0F, 0x10, 0x18});        // movss xmm3, [r8]
            Bytes({0xF3, 0x0F, 0x11, 0x5B, 0x6C});        // movss [rbx + 0x6C], xmm3
            Bytes({0xF3, 0x41, 0x0F, 0x10, 0x21});        // movss xmm4, [r9]
            Bytes({0xF3, 0x0F, 0x11, 0x63, 0x78});        // movss [rbx + 0x78], xmm4
            Frustum(block + 0x100);
            Bytes({0x5B});                                // pop rbx
            Bytes({0xC3});                                // ret
        });
        update = Function([&] {
            Bytes({0x56});                                                       // push rsi
            Bytes({0x48, 0x8B, 0xF1});                                           // mov rsi, rcx
            for (const int d : updateReads) Bytes({0x44, 0x0F, 0x10, 0x56, d});  // movups xmm10, [rsi + d]
            for (std::uint32_t row = 0; row < storedUpTo; row += 0x10)
                Rip({0x0F, 0x29, 0x05}, block + 0x100 - storedUpTo + row);  // movaps [rip + block + row], xmm0
            Frustum(block + 0x100);
            Bytes({0x5E});                                                       // pop rsi
            Bytes({0xC3});                                                       // ret
        });
        if (thirdBuilder) Function([&] {
            Frustum(block + 0x100);
            Bytes({0xC3});  // ret
        });
        for (int i = 0; i < eyes; ++i) eye = Eye(eyeForward);
        if (eyeFrame) frame = Function([&] {
            Bytes({0x53});                                      // push rbx
            Bytes({0x49, 0x8B, 0xD9});                          // mov rbx, r9
            Rip({0xE8}, eye);                                   // call eye
            Rip({0xF2, 0x0F, 0x10, 0x05}, block + 0x30);        // movsd xmm0, [rip + block + 0x30]
            Bytes({0xF2, 0x0F, 0x11, 0x03});                    // movsd [rbx], xmm0
            Rip({0x8B, 0x05}, block + 0x38);                    // mov eax, [rip + block + 0x38]
            Bytes({0x89, 0x43, 0x08});                          // mov [rbx + 8], eax
            Bytes({0x5B});                                      // pop rbx
            Bytes({0xC3});                                      // ret
        });
        const float scale = 0.675f, halfDegree = static_cast<float>(3.14159265358979323846 / 360.0);
        std::memcpy(&image[hudScale], &scale, 4);
        std::memcpy(&image[kRdata + 0x104], &halfDegree, 4);
        if (hudManagers) place = Function([&] { Bytes({0xC3}); });  // ret
        for (int i = 0; i < hudManagers; ++i) hudManager = HudManager(hudOffset, sway);
        for (int i = 0; i < hudFovs; ++i) HudFov();
    }

    // The crosshair in the shape FindCrosshair matches: the function naming
    // "ui.ui_crosshair" hands the hud manager's widget at +0x180 to its
    // loader; the widget's draw reads 512 and 384, stores each tick's place at
    // +0x44 and +0x48, hands each tick to one element draw; the hud
    // manager's update hands the draw the widget at +`handed`. The viewport's
    // setter writes `command` and is handed `contexts` static objects.
    std::uint32_t elementDraw = 0, crosshairDraw = 0;
    std::uint32_t setViewport = 0;
    static constexpr std::uint32_t viewportContext = kData + 0x300;
    std::vector<std::uint32_t> tickReturns;
    void AddCrosshair(std::vector<std::uint32_t> ticks, std::uint32_t handed, std::uint32_t command = 0x7000000A, int contexts = 1) {
        const std::uint32_t name = kRdata + 0x200, wide = kRdata + 0x220, high = kRdata + 0x224;
        std::memcpy(&image[name], "ui.ui_crosshair", 16);
        const float half[2] = {512.0f, 384.0f};
        std::memcpy(&image[wide], half, 8);
        elementDraw = Function([&] {
            Bytes({0xC3});  // ret
        });
        const std::uint32_t load = Function([&] { Bytes({0xC3}); });  // ret
        const auto writesCommand = [&] {
            Bytes({0xC7, 0x00}), U32(at, command), at += 4;  // mov dword [rax], command
            Bytes({0xC3});                                   // ret
        };
        setViewport = Function([&] {
            Bytes({0x89, 0x91, 0xA0, 0x01, 0x00, 0x00});        // mov [rcx + 0x1A0], edx
            Bytes({0x44, 0x89, 0x81, 0xA4, 0x01, 0x00, 0x00});  // mov [rcx + 0x1A4], r8d
            Bytes({0x44, 0x89, 0x89, 0xA8, 0x01, 0x00, 0x00});  // mov [rcx + 0x1A8], r9d
            writesCommand();
        });
        Function(writesCommand);  // a setter the compiler put in line
        for (int i = 0; i < contexts; ++i)
            Function([&] {
                Rip({0x48, 0x8D, 0x0D}, viewportContext + 0x10 * i);  // lea rcx, [rip + context]
                Bytes({0x45, 0x33, 0xC0});                            // xor r8d, r8d
                Rip({0xE8}, setViewport);                             // call setViewport
                Bytes({0xC3});                                        // ret
            });
        Function([&] {
            Rip({0x48, 0x8D, 0x05}, name);                    // lea rax, [rip + "ui.ui_crosshair"]
            Bytes({0x48, 0x8B, 0x8B, 0x80, 0x01, 0x00, 0x00});  // mov rcx, [rbx + 0x180]
            Rip({0xE8}, load);                                // call load
            Bytes({0xC3});                                    // ret
        });
        const auto disp = [this](std::uint32_t d) { U32(at, d), at += 4; };
        crosshairDraw = Function([&] {
            Bytes({0x53});                       // push rbx
            Bytes({0x48, 0x8B, 0xD9});           // mov rbx, rcx
            Rip({0xF3, 0x0F, 0x10, 0x35}, wide);  // movss xmm6, [rip + 512]
            Rip({0xF3, 0x0F, 0x10, 0x2D}, high);  // movss xmm5, [rip + 384]
            for (const std::uint32_t k : ticks) {
                Bytes({0xF3, 0x0F, 0x11, 0xB3}), disp(k + 0x44);  // movss [rbx + k + 0x44], xmm6
                Bytes({0xF3, 0x0F, 0x11, 0xAB}), disp(k + 0x48);  // movss [rbx + k + 0x48], xmm5
                Bytes({0x48, 0x8D, 0x8B}), disp(k);               // lea rcx, [rbx + k]
                Rip({0xE8}, elementDraw);                         // call element draw
                tickReturns.push_back(at);
            }
            Bytes({0x5B});  // pop rbx
            Bytes({0xC3});  // ret
        });
        hudDraw = Function([&] {
            Bytes({0x49, 0x8B, 0x8F}), disp(handed);  // mov rcx, [r15 + handed]
            Rip({0xE8}, crosshairDraw);               // call draw
            for (const std::uint32_t draw : promptDraws) {
                Bytes({0x49, 0x8B, 0x8F}), disp(0x1A0);  // mov rcx, [r15 + 0x1A0]
                Rip({0xE8}, draw);                       // call draw
            }
            Bytes({0xC3});                            // ret
        });
    }
    std::uint32_t hudDraw = 0;

    // The look ray in the shape FindLookRay matches: it stores a point at
    // +0x320 of its object, or a row of FLT_MAX there, and calls the focus,
    // which reads the block's position and forward. `clears` false leaves out
    // the FLT_MAX, `focuses` false the call.
    // It also starts from the hud manager's position, [[+0x500] + 8] + 0x20 of
    // .data, once for each of `origins`, 0x10 apart.
    std::uint32_t AddLookRay(bool clears = true, bool focuses = true, int origins = 1) {
        const std::uint32_t nothing = kRdata + 0x260;
        for (int i = 0; i < 4; ++i) U32(nothing + 4 * i, 0x7F7FFFFF);
        const std::uint32_t focus = Function([&] {
            Rip({0x0F, 0x59, 0x05}, block + 0x10);  // mulps xmm0, [rip + block + 0x10]
            Rip({0x0F, 0x58, 0x05}, block);         // addps xmm0, [rip + block]
            Bytes({0xC3});                          // ret
        });
        return Function([&] {
            Bytes({0x57});                                           // push rdi
            Bytes({0x48, 0x8B, 0xF9});                               // mov rdi, rcx
            for (int i = 0; i < origins; ++i) {
                Rip({0x48, 0x8B, 0x0D}, kData + 0x500);                                      // mov rcx, [rip + holder]
                Bytes({0x48, 0x8B, 0x41, 0x08});                                             // mov rax, [rcx + 8]
                Bytes({0x44, 0x0F, 0x10, 0x50, static_cast<std::uint8_t>(0x20 + 0x10 * i)});  // movups xmm10, [rax + 0x20]
            }
            Bytes({0x0F, 0x11, 0xB7, 0x20, 0x03, 0x00, 0x00});       // movups [rdi + 0x320], xmm6
            Rip({0x66, 0x0F, 0x6F, 0x05}, nothing);                  // movdqa xmm0, [rip + FLT_MAX x 4]
            if (!clears) Bytes({0x0F, 0x57, 0xC0});                  // xorps xmm0, xmm0
            Bytes({0x0F, 0x11, 0x87, 0x20, 0x03, 0x00, 0x00});       // movups [rdi + 0x320], xmm0
            if (focuses) Rip({0xE8}, focus);                         // call focus
            Bytes({0x5F});                                           // pop rdi
            Bytes({0xC3});                                           // ret
        });
    }

    // The use prompt in the shape FindUsePrompt matches: its section is loaded
    // into the hud's widget at +0x1A0, which the hud's draw then hands to each
    // of `draws` functions. Goes before AddCrosshair, which writes that draw.
    std::vector<std::uint32_t> promptDraws;
    void AddUsePrompt(int draws) {
        const std::uint32_t name = kRdata + 0x240;
        std::memcpy(&image[name], "ui.ui_use_objects_icons", 24);
        const std::uint32_t load = Function([&] { Bytes({0xC3}); });  // ret
        Function([&] {
            Rip({0x48, 0x8D, 0x05}, name);                      // lea rax, [rip + "ui.ui_use_objects_icons"]
            Bytes({0x48, 0x8B, 0x8B, 0xA0, 0x01, 0x00, 0x00});  // mov rcx, [rbx + 0x1A0]
            Rip({0xE8}, load);                                  // call load
            Bytes({0xC3});                                      // ret
        });
        for (int i = 0; i < draws; ++i) promptDraws.push_back(Function([&] { Bytes({0xC3}); }));  // ret
    }

    // The use pick's camera in the shape FindPickCamera matches: the block's
    // position copied whole through r8, its forward through r9, the rows of
    // its view read up to `viewRows`, and a frustum built in the second
    // argument, or in the first when `ownPlanes` is false.
    std::uint32_t AddPickCamera(std::uint32_t viewRows = 4, bool ownPlanes = true) {
        return Function([&] {
            Bytes({0x53});                                        // push rbx
            if (ownPlanes) Bytes({0x48, 0x8B, 0xDA});             // mov rbx, rdx
            else Bytes({0x48, 0x8B, 0xD9});                       // mov rbx, rcx
            Bytes({0x48, 0x8D, 0x54, 0x24, 0x20});                // lea rdx, [rsp + 0x20]
            Bytes({0x48, 0x8B, 0xCB});                            // mov rcx, rbx
            Rip({0x0F, 0x28, 0x05}, block);                       // movaps xmm0, [rip + block]
            Bytes({0x41, 0x0F, 0x11, 0x00});                      // movups [r8], xmm0
            Rip({0x0F, 0x28, 0x0D}, block + 0x10);                // movaps xmm1, [rip + block + 0x10]
            Bytes({0x41, 0x0F, 0x11, 0x09});                      // movups [r9], xmm1
            for (std::uint32_t row = 0; row < viewRows; ++row)
                Rip({0x0F, 0x28, 0x1D}, block + 0x40 + 0x10 * row);  // movaps xmm3, [rip + block + 0x40 + row]
            Rip({0xE8}, build);                                   // call build
            Bytes({0x48, 0x8B, 0xCB});                            // mov rcx, rbx
            Rip({0xE8}, finish);                                  // call finish
            Bytes({0x5B});                                        // pop rbx
            Bytes({0xC3});                                        // ret
        });
    }

    Image View() const { return {image.data(), image.size(), 0x140000000ull}; }
};

void RenderCameraImages() {
    std::printf("Render camera images\n");
    {
        const RenderSynthetic s;
        const Resolution r = Resolve(s.View(), profile::Profile{});
        if (!r.found) std::printf("    %s\n", r.why.c_str());
        Pipeline expected;
        expected.kind = BuilderKind::RenderCamera;
        expected.viewBuilder = s.update;
        expected.cameraBlock = s.block;
        expected.cameraPosition = 0x60;
        expected.cameraForward = 0x6C;
        expected.cameraUp = 0x78;
        expected.frustum = 0x100;
        expected.frustumBuild = s.build;
        expected.frustumFinish = s.finish;
        expected.frustumMask = 0x3F;
        Check(r.found && r.found->pipeline == expected, "the update, the fields its copier fills and the block's frustum routines are found");
        Check(r.found && r.found->projectionM11 == 0x94, "and the projection is read at +0x94, laid out as Metro Exodus's");
        Check(r.found && r.found->eye == EyeGetters{s.eye, s.frame}, "and the player's eye and its frame, which copy the block's rows through their arguments");
        Check(r.found && r.found->rows == BlockRows{0, 0x10, 0x20, 0x30},
              "and the block's rows: the position and forward the eye copies, the right its frame copies, and the up the one left");
        Check(r.found && r.found->hud == HudPlacement{} && HasNote(*r.found, "discovery: no hud placement, so the hands and weapon stay on the drawn view: 0 calls"),
              "with no hud manager the hands are left on the drawn view, and the log says why");
        Check(r.found && r.found->crosshair == Crosshair{} &&
                  HasNote(*r.found, "discovery: no crosshair, so it stays in the middle of the screen: the string \"ui.ui_crosshair\""),
              "with no crosshair section the crosshair is left in the middle, and the log says why");
    }
    {
        RenderSynthetic s;
        s.AddCrosshair({0x80, 0x100, 0x180, 0x200}, 0x180);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Crosshair expected;
        expected.elementDraw = s.elementDraw;
        expected.returns = s.tickReturns;
        expected.setViewport = s.setViewport;
        expected.context = RenderSynthetic::viewportContext;
        expected.viewport = 0x1A0;
        expected.drawnIn = s.hudDraw;
        if (r.found && !(r.found->crosshair == expected))
            for (const std::string& n : r.found->notes) std::printf("    %s\n", n.c_str());
        Check(r.found && r.found->crosshair == expected && expected.returns.size() == 4,
              "the crosshair's draw is the one handed the widget the hud manager loads \"ui.ui_crosshair\" into, its ticks the elements it "
              "hands one element draw, and the viewport's setter the one that keeps what it is handed");
    }
    {
        RenderSynthetic s;
        s.AddCrosshair({0x80, 0x100, 0x180, 0x200}, 0x188);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(r.found && r.found->crosshair == Crosshair{} &&
                  HasNote(*r.found, "discovery: no crosshair, so it stays in the middle of the screen: 0 functions read 512 and 384"),
              "a draw handed another field than the crosshair's widget is not the crosshair's");
    }
    {
        RenderSynthetic s;
        s.AddCrosshair({0x80}, 0x180);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(r.found && r.found->crosshair == Crosshair{}, "nor is one that draws a single element");
    }
    {
        RenderSynthetic s;
        s.AddCrosshair({0x80, 0x100, 0x180, 0x200}, 0x180, 0x7000000B);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(r.found && r.found->crosshair == Crosshair{} &&
                  HasNote(*r.found, "discovery: no crosshair, so it stays in the middle of the screen: 0 of the 0 functions that write the viewport command"),
              "with no viewport setter the crosshair is not taken as found");
    }
    {
        RenderSynthetic s;
        s.AddCrosshair({0x80, 0x100, 0x180, 0x200}, 0x180, 0x7000000A, 2);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(r.found && r.found->crosshair == Crosshair{}, "nor with a setter handed two objects");
    }
    {
        const RenderSynthetic s({0x60, 0x78, 0x6C}, false, true, 1, RenderSynthetic::kMovRdiR8, true, 1, 1);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(r.found && r.found->hud == HudPlacement{s.hudManager, s.place, s.hudManager + 0x2F},
              "the hud manager is the function that calls the placement after loading a static matrix's four rows");
        Check(r.found && r.found->hudFov == HudFov{RenderSynthetic::hudCamera, RenderSynthetic::hudScale, RenderSynthetic::hudItem},
              "and the hud's FOV comes from the two statics and the constant multiplied into pi/360");
        Check(r.found && r.found->hudSway == HudSway{} &&
                  HasNote(*r.found, "discovery: no hud sway, so a head turn or lean still swings the hands and weapon: 0 fields"),
              "a manager that keeps no record of the camera has no sway to keep off the head, and the log says so");
    }
    {
        RenderSynthetic s;
        const std::uint32_t pick = s.AddPickCamera();
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(r.found && r.found->pick == PickCamera{pick},
              "the use pick's camera is the function that hands out the block's position and forward with a frustum made of its view");
    }
    {
        const auto noPick = [](std::vector<std::pair<std::uint32_t, bool>> picks, const std::string& what) {
            RenderSynthetic s;
            for (const auto& [rows, ownPlanes] : picks) s.AddPickCamera(rows, ownPlanes);
            const Resolution r = Resolve(s.View(), profile::Profile{});
            Check(r.found && r.found->pick == PickCamera{} && HasNote(*r.found, "discovery: no use pick, so what the use key takes follows the head: "), what);
        };
        noPick({}, "with none the pick follows the head, and the log says so");
        noPick({{3, true}}, "one that leaves out a row of the view is not it");
        noPick({{4, false}}, "nor one that builds the frustum in its first argument");
        noPick({{4, true}, {4, true}}, "and two are not told apart");
    }
    {
        RenderSynthetic s;
        const std::uint32_t look = s.AddLookRay();
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(r.found && r.found->look == LookRay{look, 0x320, RenderSynthetic::kData + 0x500, 8, 0x20},
              "the look ray is the function that keeps the point it met, or FLT_MAX for none, in its object and hands the distance to the focus");
    }
    {
        const auto noLook = [](const std::function<void(RenderSynthetic&)>& add, const std::string& what) {
            RenderSynthetic s;
            add(s);
            const Resolution r = Resolve(s.View(), profile::Profile{});
            Check(r.found && r.found->look == LookRay{} &&
                      HasNote(*r.found, "discovery: no look ray, so a lean carries the crosshair and the gun off a near target: "),
                  what);
        };
        noLook([](RenderSynthetic&) {}, "with none the aim has no depth, and the log says so");
        noLook([](RenderSynthetic& s) { s.AddLookRay(false); }, "a function that never writes FLT_MAX there is not it");
        noLook([](RenderSynthetic& s) { s.AddLookRay(true, false); }, "nor one that does not call the focus");
        noLook([](RenderSynthetic& s) { s.AddLookRay(), s.AddLookRay(); }, "and two are not told apart");
        noLook([](RenderSynthetic& s) { s.AddLookRay(true, true, 2); }, "nor is one that starts from two other places");
    }
    {
        RenderSynthetic s;
        const std::uint32_t look = s.AddLookRay(true, true, 0);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(r.found && r.found->look == LookRay{look, 0x320}, "one that only ever starts from the player's eye has no holder");
    }
    {
        RenderSynthetic s;
        s.AddUsePrompt(1);
        s.AddCrosshair({0x80, 0x100, 0x180, 0x200}, 0x180);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(r.found && r.found->prompt == UsePrompt{s.promptDraws[0]},
              "the use prompt's draw is what the hud's draw hands the widget it loads \"ui.ui_use_objects_icons\" into");
    }
    {
        RenderSynthetic s;
        s.AddUsePrompt(2);
        s.AddCrosshair({0x80, 0x100, 0x180, 0x200}, 0x180);
        const Resolution r = Resolve(s.View(), profile::Profile{});
        Check(r.found && !r.found->crosshair.returns.empty() && r.found->prompt == UsePrompt{} &&
                  HasNote(*r.found, "discovery: no use prompt, so it stays in the middle of the screen: the hud's draw at"),
              "a widget handed to two functions leaves the prompt in the middle, and the crosshair as it was");
    }
    const auto sway = [](int shape) {
        return Resolve(RenderSynthetic({0x60, 0x78, 0x6C}, false, true, 1, RenderSynthetic::kMovRdiR8, true, 1, 1, shape).View(), profile::Profile{});
    };
    {
        const Resolution r = sway(RenderSynthetic::kSway);
        Check(r.found && r.found->hudSway == HudSway{0x200, 0x210, 0x220},
              "the manager's last forward is the field each float of the block's right is multiplied by, its last position the one each "
              "float of the block's position is taken from, and its lag the other field loaded whole and stored back with movsd");
    }
    {
        const Resolution r = sway(RenderSynthetic::kClobbered);
        Check(r.found && r.found->hudSway == HudSway{} &&
                  HasNote(*r.found, "discovery: no hud sway, so a head turn or lean still swings the hands and weapon: 0 fields of the hud "
                                    "manager are multiplied by all three floats of the block's right"),
              "a register written between the right's float and the multiply ends that float's trail, and with it the record");
    }
    {
        const Resolution r = sway(RenderSynthetic::kNoLag);
        Check(r.found && r.found->hudSway == HudSway{} &&
                  HasNote(*r.found, "discovery: no hud sway, so a head turn or lean still swings the hands and weapon: 0 fields of the hud "
                                    "manager are loaded as a whole row"),
              "a lag that is loaded but never stored back is not taken for the lag");
    }
    {
        const Resolution r = Resolve(RenderSynthetic({0x60, 0x78, 0x6C}, false, true, 1, RenderSynthetic::kMovRdiR8, true, 2, 1).View(), profile::Profile{});
        Check(r.found && r.found->hud == HudPlacement{} && HasNote(*r.found, "discovery: no hud placement, so the hands and weapon stay on the drawn view: 2 calls"),
              "two hud managers leave the hands on the drawn view");
    }
    {
        const Resolution r = Resolve(RenderSynthetic({0x60, 0x78, 0x6C}, false, true, 1, RenderSynthetic::kMovRdiR8, true, 1, 2).View(), profile::Profile{});
        Check(r.found && r.found->hud == HudPlacement{} && HasNote(*r.found, "discovery: no hud FOV, so the hands and weapon stay on the drawn view: 2 FOVs"),
              "and so do two places that could make the hud's FOV, since the weapon would be turned by the wrong arc");
    }
    const auto refused = [](const RenderSynthetic& s, const std::string& expected, const std::string& what) {
        const Resolution r = Resolve(s.View(), profile::Profile{});
        if (!Check(!r.found && r.why.find(expected) != std::string::npos, what)) std::printf("    %s\n", r.why.c_str());
    };
    refused(RenderSynthetic({0x60, 0x78, 0x6C}, false, true, 2), "2 functions copy two of the camera block's rows, a position and a forward",
            "two functions copying the eye stop discovery, since the shot would follow the head through the other");
    refused(RenderSynthetic({0x60, 0x78, 0x6C}, false, true, 0), "0 functions copy two of the camera block's rows, a position and a forward",
            "and so does none");
    refused(RenderSynthetic({0x60, 0x78, 0x6C}, false, true, 1, RenderSynthetic::kMovRdiR9),
            "0 functions copy two of the camera block's rows, a position and a forward",
            "a forward copied through the fourth argument is not the eye's");
    refused(RenderSynthetic({0x60, 0x78, 0x6C}, false, true, 1, RenderSynthetic::kMovRdiRcx),
            "0 functions copy two of the camera block's rows, a position and a forward",
            "nor is one copied through the first");
    refused(RenderSynthetic({0x60, 0x78, 0x6C}, false, true, 1, RenderSynthetic::kMovRdiR8, false), "0 functions copy a row of the camera block, the right",
            "an eye with no frame copying the block's right stops discovery");
    refused(RenderSynthetic({0x60, 0x78, 0x6C}, false, true, 1, RenderSynthetic::kMovRdiR8, true, 0, 0, RenderSynthetic::kNoSway, 0xB0),
            "stores the block from", "an update that does not store the block down to +0xC0 below its view-projection stops discovery");
    refused(RenderSynthetic({0x60, 0x78, 0x6C}, false, true, 1, RenderSynthetic::kMovRdiR8, true, 0, 0, RenderSynthetic::kNoSway, 0x110),
            "stores the block from", "and so does one that stores more of it than that, since the view is read at +0x40");
    {
        const Resolution r = Resolve(RenderSynthetic({0x60, 0x78}).View(), profile::Profile{});
        Check(!r.found && r.why.find("does not read the camera's field +0x6C") != std::string::npos,
              "an update that does not read the forward the copier stores stops discovery");
    }
    {
        const Resolution r = Resolve(RenderSynthetic({0x60, 0x78, 0x6C}, true).View(), profile::Profile{});
        Check(!r.found && r.why.find("3 functions build the static block's frustum") != std::string::npos,
              "a third function building the block's frustum stops discovery");
    }
    {
        const Resolution r = Resolve(RenderSynthetic({0x60, 0x78, 0x6C}, false, false).View(), profile::Profile{});
        Check(!r.found && r.why.find("neither of the two functions") != std::string::npos,
              "a copier whose position does not come from its argument leaves neither function the copier, and stops discovery");
    }
}

// The aim states DiscoverAimingStates reads off a synthetic image whose .rdata
// holds "aiming" `names` times, "xaiming" (which is not the name) and "range",
// with one condition loader for each of `loaders`: lea rdx, [rip + "aiming"],
// then what the loader writes, where kCall stands for a direct call and kRange
// for lea r8, [rip + "range"]. The condition's mask byte is at +0x63.
constexpr int kCall = 0x100, kRange = 0x101;

std::optional<std::vector<std::uint64_t>> AimingStates(int names, const std::vector<std::vector<int>>& loaders, std::string& why) {
    Synthetic s(false, false);
    const std::uint32_t aiming = Synthetic::kRdata + 0x200, range = Synthetic::kRdata + 0x300;
    for (int i = 0; i < names; ++i) std::memcpy(&s.image[aiming + 0x10 * i], "aiming", 7);
    std::memcpy(&s.image[Synthetic::kRdata + 0x280], "xaiming", 8);
    std::memcpy(&s.image[range], "range", 6);
    for (const std::vector<int>& loader : loaders)
        s.Function([&] {
            s.LeaRip({0x48, 0x8D, 0x15}, aiming);  // lea rdx, [rip + aiming]
            for (const int b : loader) {
                if (b == kCall) s.Rel(0xE8, s.lookAt);                      // call lookAt
                else if (b == kRange) s.LeaRip({0x4C, 0x8D, 0x05}, range);  // lea r8, [rip + range]
                else s.Bytes({b});
            }
        });
    Fail fail(why);
    const Image img = s.View();
    const Analysis an(img);
    std::vector<std::uint64_t> states;
    if (!DiscoverAimingStates(img, an, 0x63, states, fail)) return std::nullopt;
    return states;
}

// The hand slots FindHandSlots reads off a synthetic image: an active-weapon
// fetch (mov dl, 1; call slots; ret) and a slot fetch that sets esi to 1 and
// then lets through `hands`.
std::optional<std::vector<std::uint8_t>> HandSlotsOf(const std::vector<int>& hands, std::string& why) {
    Synthetic s(false, false);
    const std::uint32_t slots = s.Function([&] {
        s.Bytes({0x31, 0xFF});        // xor edi, edi
        s.Bytes({0x8D, 0x77, 0x01});  // lea esi, [rdi + 1]
        s.Bytes(hands);
        s.Bytes({0x31, 0xC0});  // xor eax, eax
        s.Bytes({0xC3});        // ret
    });
    const std::uint32_t fetch = s.Function([&] {
        s.Bytes({0xB2, 0x01});  // mov dl, 1
        s.Rel(0xE8, slots);     // call slots
        s.Bytes({0xC3});        // ret
    });
    Fail fail(why);
    const Image img = s.View();
    const Analysis an(img);
    std::vector<std::uint8_t> out;
    if (!FindHandSlots(img, an, fetch, out, fail)) return std::nullopt;
    return out;
}

void HandSlots() {
    std::printf("The hand slots\n");
    const std::vector<int> test = {
        0x8D, 0x42, 0xFE,  // lea eax, [rdx - 2]
        0x40, 0x3A, 0xC6,  // cmp al, sil
        0x76, 0x05,        // jbe +5
        0x80, 0xFA, 0x20,  // cmp dl, 0x20
        0x74, 0x00,        // je +0
    };
    std::string why;
    const auto found = HandSlotsOf(test, why);
    if (!Check(found == std::vector<std::uint8_t>{2, 3, 0x20}, "slots 2 to 2 + esi, esi set to 1, and 0x20 are the hands"))
        std::printf("    %s\n", why.c_str());
    std::vector<int> imm = test;
    imm[3] = 0x80, imm[4] = 0xF8, imm[5] = 0x02;  // cmp al, 2
    why.clear();
    Check(HandSlotsOf(imm, why) == std::vector<std::uint8_t>{2, 3, 4, 0x20}, "a span compared as a number counts the same way");
    const auto refused = [](const std::vector<int>& hands, const std::string& what) {
        std::string why;
        const bool no = !HandSlotsOf(hands, why) && why.find("lets through 0 sets of hand slots") != std::string::npos;
        if (!Check(no, what)) std::printf("    %s\n", why.c_str());
    };
    std::vector<int> unknown = test;
    unknown[5] = 0xC1;  // cmp al, cl, which nothing set
    refused(unknown, "a span in a register nothing set is not read");
    std::vector<int> apart = test;
    apart[12] = 0x02;  // je past the jbe's target
    refused(apart, "two tests that take different branches are not the hands' test");
    std::vector<int> ah = test;
    ah.erase(ah.begin() + 3);  // cmp al, dh with no REX, not sil
    refused(ah, "with no REX the seventh byte register is dh, not the sil that was set");
    std::vector<int> paths = {0xEB, 0x05,                         // jmp past the next
                              0xBE, 0x03, 0x00, 0x00, 0x00};      // mov esi, 3
    paths.insert(paths.end(), test.begin(), test.end());
    refused(paths, "a span set to 1 on one way in and 3 on the other is not known");
    paths[1] = 0x00;  // jmp to the mov
    why.clear();
    Check(HandSlotsOf(paths, why) == std::vector<std::uint8_t>{2, 3, 4, 5, 0x20}, "and with both ways setting 3, the span is 3");
}

void AimingCondition() {
    std::printf("The \"aiming\" condition\n");
    const std::vector<std::uint64_t> oneToThree = {1, 2, 3};
    const auto found = [](const std::vector<std::vector<int>>& loaders, const std::vector<std::uint64_t>& expected, const std::string& what) {
        std::string why;
        const auto states = AimingStates(1, loaders, why);
        if (!Check(states == expected, what) && !states) std::printf("    %s\n", why.c_str());
    };
    const auto refused = [](int names, const std::vector<std::vector<int>>& loaders, const std::string& expected, const std::string& what) {
        std::string why;
        const bool no = !AimingStates(names, loaders, why) && why.rfind(expected, 0) == 0;
        if (!Check(no, what)) std::printf("    %s\n", why.c_str());
    };
    const std::vector<int> loadAl = {0x8A, 0x47, 0x63};         // mov al, [rdi + 0x63]
    const std::vector<int> loadCl = {0x8A, 0x4F, 0x63};         // mov cl, [rdi + 0x63]
    const std::vector<int> loadSil = {0x40, 0x8A, 0x77, 0x63};  // mov sil, [rdi + 0x63]
    const auto then = [](std::vector<int> a, const std::vector<int>& b) {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    };
    const std::vector<int> orAl = then(loadAl, {0x0C, 0x0E,  // or al, 0x0E
                                                0xC3});      // ret
    const std::string none = "the \"aiming\" condition ORs 0 masks into the byte at +0x63";

    found({orAl}, oneToThree, "the mask ORed into the condition's byte, loaded into al, is the set of aim states");
    found({then(loadCl, {0x80, 0xC9, 0x0E,  // or cl, 0x0E
                         0xC3})},           // ret
          oneToThree, "so is one ORed into cl in the group's byte form");
    found({{0x80, 0x4F, 0x63, 0x0E,  // or byte ptr [rdi + 0x63], 0x0E
            0xC3}},                  // ret
          oneToThree, "and one ORed straight into the byte");
    found({then(loadAl, {0x0D, 0x8E, 0x00, 0x00, 0x00,  // or eax, 0x8E
                         0xC3})},                       // ret
          {1, 2, 3, 7}, "and one ORed into eax");
    found({then(loadSil, {kCall,                   // call
                          0xFF, 0xD0,              // call rax
                          0x40, 0x80, 0xCE, 0x0E,  // or sil, 0x0E
                          0xC3})},                 // ret
          oneToThree, "calls are passed over, and a callee-saved register keeps its load across them");
    found({{0x8A, 0x5F, 0x63,  // mov bl, [rdi + 0x63]
            0xFF, 0xD0,        // call rax
            kCall,             // call
            0x80, 0xCB, 0x0E,  // or bl, 0x0E
            0xC3}},            // ret
          oneToThree, "so does bl, through a call through a register and a direct one");
    refused(1,
            {{0x8A, 0x57, 0x63,  // mov dl, [rdi + 0x63]
              0xFF, 0xD0,        // call rax
              0x80, 0xCA, 0x0E,  // or dl, 0x0E
              0xC3}},            // ret
            none, "dl does not keep it through a call through a register");
    found({then({0x80, 0xC9, 0x01,         // or cl, 1
                 0x80, 0x4F, 0x10, 0x01},  // or byte ptr [rdi + 0x10], 1
                orAl)},
          oneToThree, "an OR into anything else is passed over");

    refused(2, {orAl}, "the string \"aiming\" is in .rdata 2 times", "two copies of the name are refused");
    refused(1,
            {orAl, then(loadAl, {0x0C, 0x06,   // or al, 6
                                 0xC3})},      // ret
            "the \"aiming\" condition ORs 2 masks", "two loaders with different masks are refused");
    refused(1,
            {then(loadCl, {kCall,              // call
                           0x80, 0xC9, 0x0E,   // or cl, 0x0E
                           0xC3})},            // ret
            none, "a register a call may change is not the byte after it");
    refused(1,
            {then(loadCl, {0x8A, 0x4F, 0x10,   // mov cl, [rdi + 0x10]
                           0x80, 0xC9, 0x0E,   // or cl, 0x0E
                           0xC3})},            // ret
            none, "nor is one loaded again from elsewhere");
    refused(1,
            {{0x8A, 0x6F, 0x63,  // mov ch, [rdi + 0x63]
              kCall,             // call
              0x80, 0xCD, 0x0E,  // or ch, 0x0E
              0xC3}},            // ret
            none, "nor ch, which a call may change though its number is rbp's");
    refused(1,
            {then(loadAl, {0xC3,         // ret
                           0x0C, 0x0E,   // or al, 0x0E
                           0xC3})},      // ret
            none, "an OR past the loader's ret is not its mask");
    refused(1,
            {then(loadAl, {0xEB, 0x02,   // jmp +2
                           0x0C, 0x0E,   // or al, 0x0E
                           0xC3})},      // ret
            none, "nor is one past a jmp");
    refused(1,
            {then(loadAl, {kRange,       // lea r8, [rip + range]
                           0x0C, 0x0E,   // or al, 0x0E
                           0xC3})},      // ret
            none, "nor one past the next thing the loader reads out of .rdata");
    std::vector<int> distant = loadAl;
    for (int k = 0; k < 23; ++k) distant.push_back(0x90);  // nop
    refused(1,
            {then(distant, {0x0C, 0x0E,  // or al, 0x0E
                            0xC3})},     // ret
            none, "nor one past the 24 instructions after the name");
    refused(1,
            {then(loadAl, {0x0C, 0x00,   // or al, 0
                           0xC3})},      // ret
            "the \"aiming\" condition's mask holds no aim state", "an empty mask is refused");
    refused(1,
            {then(loadCl, {0x81, 0xC9, 0x00, 0x01, 0x00, 0x00,  // or ecx, 0x100
                           0xC3})},                             // ret
            "the \"aiming\" condition's mask 256 is wider than the byte", "a mask past the byte's eight states is refused");
    refused(1,
            {then(loadCl, {0x83, 0xC9, 0xFF,  // or ecx, -1
                           0xC3})},           // ret
            "the \"aiming\" condition's mask -1 is wider than the byte", "and so is a sign-extended one");
}

// The sights pack in the shape FindAimBit matches, with `between` after the
// word's load and `ands` in place of its three `and r16, 1`.
const std::vector<int> kAimAnds = {
    0x66, 0x83, 0xE3, 0x01,  // and bx, 1
    0x66, 0x83, 0xE5, 0x01,  // and bp, 1
    0x66, 0x83, 0xE7, 0x01,  // and di, 1
};
std::vector<int> AimPack(std::int64_t word, const std::vector<int>& between = {}, const std::vector<int>& ands = kAimAnds) {
    std::vector<int> b = {0x41, 0x0F, 0xB7, 0xB6};  // movzx esi, word [r14 + word]
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<int>((word >> (8 * i)) & 0xFF));
    b.insert(b.end(), between.begin(), between.end());
    b.insert(b.end(), {0x66, 0x23, 0xF0});        // and si, ax
    b.insert(b.end(), {0x66, 0x0B, 0xF5});        // or si, bp
    b.insert(b.end(), {0xFF, 0xD0});              // call rax, which si outlives
    b.insert(b.end(), ands.begin(), ands.end());  // `ands`, by default and bx, 1 / and bp, 1 / and di, 1
    b.insert(b.end(), {0x66, 0xC1, 0xE5, 0x0A});  // shl bp, 0xA
    b.insert(b.end(), {0x66, 0x0B, 0xEE});        // or bp, si
    b.insert(b.end(), {0xC3});                    // ret
    return b;
}

std::optional<std::int64_t> AimWord(const std::vector<std::vector<int>>& packs, std::string& why) {
    Synthetic s(false, false);
    for (const std::vector<int>& p : packs) s.Function([&] { s.Bytes(p); });
    Fail fail(why);
    const Image img = s.View();
    const Analysis an(img);
    AimBit aim;
    if (!FindAimBit(img, an, aim, fail)) return std::nullopt;
    return aim.word;
}

// A registrar and handler in the shape FindLevelName matches, with offsets of
// this test's own. The registrar loads the handler `gap` instructions (nops)
// before the name; the handler reads the game's level name off `game` and leas
// `leas` places past it.
std::optional<LevelName> LevelNameOf(int gap, const std::vector<std::uint32_t>& leas, std::string& why) {
    Synthetic s(false, false);
    const std::uint32_t name = Synthetic::kRdata + 0x400, game = Synthetic::kData + 0x900;
    std::memcpy(&s.image[name], "main_menu_handler", 18);
    const std::uint32_t handler = s.Function([&] {
        s.LeaRip({0x48, 0x8B, 0x05}, game);                    // mov rax, [rip + game]
        s.Bytes({0x90});                                       // nop: the field's load is the third after the game's
        s.Bytes({0x90});                                       // nop
        s.Bytes({0x48, 0x8B, 0x80, 0x40, 0x02, 0x00, 0x00});   // mov rax, [rax + 0x240]
        s.Bytes({0x90});                                       // nop
        for (const std::uint32_t d : leas) s.Bytes({0x48, 0x8D, 0x48, static_cast<int>(d)});  // lea rcx, [rax + d]
        s.Bytes({0xC3});                                       // ret
    });
    s.Function([&] {
        s.LeaRip({0x48, 0x8D, 0x05}, handler);          // lea rax, [rip + handler]
        for (int i = 0; i < gap; ++i) s.Bytes({0x90});  // nop
        s.LeaRip({0x48, 0x8D, 0x15}, name);             // lea rdx, [rip + "main_menu_handler"]
        s.Bytes({0xC3});                                // ret
    });
    Fail fail(why);
    const Image img = s.View();
    const Analysis an(img);
    LevelName out;
    if (!FindLevelName(img, an, game, out, fail)) return std::nullopt;
    return out;
}

void ReduxRecipes() {
    std::printf("The Redux sights and level name\n");
    std::string why;
    auto word = AimWord({AimPack(0x200)}, why);
    if (!Check(word == 0x200, "the word the sights pack is loaded from is the player's state word")) std::printf("    %s\n", why.c_str());
    why.clear();
    Check(!AimWord({AimPack(0x200), AimPack(0x208)}, why) && why.rfind("2 words", 0) == 0, "two words packed this way stop the recipe");
    why.clear();
    Check(!AimWord({AimPack(0x200, {0x8B, 0xF0})}, why) && why.rfind("0 words", 0) == 0,  // between: mov esi, eax
          "a mov into the word's register between its load and the OR ends the trail");
    why.clear();
    Check(!AimWord({AimPack(0x200, {}, {0x66, 0x83, 0xE3, 0x01,     // and bx, 1
                                        0x66, 0x83, 0xE5, 0x01})},  // and bp, 1
                   why) &&
              why.rfind("0 words", 0) == 0,
          "two bits cut to one are not the pack");
    why.clear();
    Check(!AimWord({AimPack(0x200, {}, {0x66, 0x83, 0xE3, 0x01,     // and bx, 1
                                        0x66, 0x83, 0xE3, 0x01,     // and bx, 1
                                        0x66, 0x83, 0xE3, 0x01})},  // and bx, 1
                   why) &&
              why.rfind("0 words", 0) == 0,
          "nor is one register cut three times");

    why.clear();
    auto level = LevelNameOf(4, {0x24}, why);
    if (!Check(level && level->field == 0x240 && level->crc == 0x20, "the level name's field and its CRC four bytes before the characters are found"))
        std::printf("    %s\n", why.c_str());
    why.clear();
    Check(!LevelNameOf(8, {0x24}, why) && why.find("registered with 0 handlers") != std::string::npos,
          "a handler loaded more than 8 instructions before the name is not the handler");
    why.clear();
    level = LevelNameOf(7, {0x24, 0x34}, why);
    if (!Check(level && level->crc == 0x20, "a handler 7 instructions before the name is the handler, and the first lea past the name is the characters"))
        std::printf("    %s\n", why.c_str());
    why.clear();
    Check(!LevelNameOf(4, {}, why) && why.find("0 ways") != std::string::npos, "a handler that leas nothing past the name stops the recipe");
}

// Attached items written by hand from what FindHudSync reads, with offsets
// of this test's own: a cvar record naming
// "hud_sync_with_camera" with a pointer to its value two slots on, the value
// inside the record and the next record's vtable after it, and one
// function reading that value which first asks a leaf for its argument's
// entity and then follows the entity's parent.
constexpr std::int64_t kHudOwner = 0x20, kHudParent = 0x180, kHudAdjust = 0xE0;
const std::vector<int> kHudLeaf = {0x48, 0x8B, 0x41, 0x20,                    // mov rax, [rcx + 0x20]
                                   0x48, 0x8B, 0x08,                          // mov rcx, [rax]
                                   0x48, 0x8D, 0x81, 0x20, 0xFF, 0xFF, 0xFF,  // lea rax, [rcx - 0xE0]
                                   0xC3};                                     // ret
const std::vector<int> kHudParentRead = {0x48, 0x8B, 0x88, 0x80, 0x01, 0x00, 0x00,   // mov rcx, [rax + 0x180]
                                         0x48, 0x8B, 0x01,                           // mov rax, [rcx]
                                         0x48, 0x8D, 0x88, 0x20, 0xFF, 0xFF, 0xFF};  // lea rcx, [rax - 0xE0]
// The same chain read inline, in the shape InlineHudChain matches, the parent
// field at +0x158.
const std::vector<int> kHudInline = {0x48, 0x8B, 0x47, 0x20,                    // mov rax, [rdi + 0x20]
                                     0xBA, 0x58, 0x01, 0x00, 0x00,              // mov edx, 0x158
                                     0x48, 0x8B, 0x08,                          // mov rcx, [rax]
                                     0x48, 0x85, 0xC9,                          // test rcx, rcx
                                     0x48, 0x8D, 0x41, 0x78,                    // lea rax, [rcx + 0x78]
                                     0x48, 0x0F, 0x44, 0xC2,                    // cmove rax, rdx
                                     0x48, 0x8B, 0x00,                          // mov rax, [rax]
                                     0x48, 0x8B, 0x10,                          // mov rdx, [rax]
                                     0x48, 0x85, 0xD2,                          // test rdx, rdx
                                     0x48, 0x8D, 0x8A, 0x20, 0xFF, 0xFF, 0xFF};  // lea rcx, [rdx - 0xE0]

struct HudShape {
    int names = 1, records = 1, readers = 1;
    bool valueInData = true, nextRecord = true;
    std::vector<int> leaf = kHudLeaf;
    std::vector<int> afterLeaf = kHudParentRead;
    // In place of the leaf's call and afterLeaf when set.
    std::vector<int> inlineChain;
};

std::optional<HudSync> HudSyncOf(const HudShape& h, std::uint32_t& place, std::string& why) {
    Synthetic s(false, false);
    // The record as both Steam builds of Exodus lay it out: vtable, name, a
    // pointer to the value at +0x10, the value at +0x20, the next record at +0x28.
    const std::uint32_t name = Synthetic::kRdata + 0x600, record = Synthetic::kData + 0xA00, value = record + 8 + 0x20;
    for (int i = 0; i < h.names; ++i) std::memcpy(&s.image[name + 0x20 * i], "hud_sync_with_camera", 21);
    std::memcpy(&s.image[Synthetic::kRdata + 0x6C0], "hud_sync_with_camera_x", 23);
    const std::uint64_t named = 0x140000000ull + name, vtable = 0x140000000ull + Synthetic::kRdata + 0x700;
    for (int i = 0; i < h.records; ++i) std::memcpy(&s.image[record + 0x40 * i + 8], &named, 8);
    std::memcpy(&s.image[record], &vtable, 8);
    if (h.nextRecord) std::memcpy(&s.image[record + 8 + 0x28], &vtable, 8);
    const std::uint64_t valuePointer = h.valueInData ? 0x140000000ull + value : 0x140000000ull + Synthetic::kText;
    std::memcpy(&s.image[record + 8 + 0x10], &valuePointer, 8);
    const std::uint32_t decoy = s.Function([&] {
        s.Bytes({0x48, 0x8B, 0x41, 0x28});  // mov rax, [rcx + 0x28]
        s.Bytes({0xC3});                    // ret
    });
    const std::uint32_t leaf = s.Function([&] { s.Bytes(h.leaf); });
    place = s.Function([&] {
        s.Bytes({0x53});              // push rbx
        s.Bytes({0x48, 0x8B, 0xD9});  // mov rbx, rcx
        s.Rel(0xE8, decoy);           // call decoy
        if (h.inlineChain.empty()) {
            s.Bytes({0x48, 0x8B, 0xCB});  // mov rcx, rbx
            s.Rel(0xE8, leaf);  // call leaf
            s.Bytes(h.afterLeaf);
        } else {
            s.Bytes(h.inlineChain);
        }
        s.LeaRip({0x8B, 0x05}, value);  // mov eax, [rip + value]
        s.Bytes({0x5B});                // pop rbx
        s.Bytes({0xC3});                // ret
    });
    for (int i = 1; i < h.readers; ++i)
        s.Function([&] {
            s.LeaRip({0x8B, 0x05}, value);  // mov eax, [rip + value]
            s.Bytes({0xC3});                // ret
        });
    Fail fail(why);
    const Image img = s.View();
    const Analysis an(img);
    HudSync out;
    if (!FindHudSync(img, an, out, fail)) return std::nullopt;
    return out;
}

void HudItems() {
    std::printf("Metro Exodus's attached items\n");
    std::uint32_t place = 0;
    std::string why;
    const std::optional<HudSync> found = HudSyncOf({}, place, why);
    if (!Check(found && found->place == place && found->owner == kHudOwner && found->parent == kHudParent && found->adjust == kHudAdjust,
               "the reader of hud_sync_with_camera places the items, with the entity at +0x20, its parent at +0x180 and references 0xE0 in"))
        std::printf("    %s\n", why.c_str());

    const auto refused = [](const HudShape& h, const std::string& expected, const std::string& what) {
        std::uint32_t at = 0;
        std::string why;
        const bool no = !HudSyncOf(h, at, why) && why.find(expected) != std::string::npos;
        if (!Check(no, what)) std::printf("    %s\n", why.c_str());
    };
    HudShape h;
    h.names = 2;
    refused(h, "is in .rdata 2 times", "two copies of the name are refused");
    h = {};
    h.records = 2;
    refused(h, "named by 2 pointers in .data", "two records naming it are refused");
    h = {};
    h.valueInData = false;
    refused(h, "points into itself 0 times", "a record whose value is not in itself is refused");
    h = {};
    h.nextRecord = false;
    refused(h, "is followed by no record of its kind", "a record with no record of its kind after it has no known end and is refused");
    h = {};
    h.readers = 2;
    refused(h, "2 functions read", "two readers of the value are refused");
    h = {};
    h.leaf[10] = 0x10, h.leaf[11] = h.leaf[12] = h.leaf[13] = 0;  // lea rax, [rcx + 0x10]
    refused(h, "calls no leaf that reads its argument's entity", "a leaf that does not back up to the entity is not the entity's");
    h = {};
    h.leaf.insert(h.leaf.begin(), {0x48, 0x8B, 0x01});  // mov rax, [rcx]
    h.leaf.erase(h.leaf.begin() + 3, h.leaf.begin() + 7);
    refused(h, "calls no leaf that reads its argument's entity", "nor is one that reads no field of its argument");
    h = {};
    h.afterLeaf.insert(h.afterLeaf.begin(), {0x48, 0x8B, 0xC3});  // mov rax, rbx
    refused(h, "reads no field of the entity it asked for", "the entity's register changed before its field is read stops the recipe");
    h = {};
    h.afterLeaf.insert(h.afterLeaf.begin(), {0xEB, 0x00});  // jmp
    refused(h, "reads no field of the entity it asked for", "and so does a jump before it");
    h = {};
    h.afterLeaf[9] = 0x08;  // mov rcx, [rax]
    refused(h, "does not follow the entity's field at +0x180", "a parent field not followed to its reference stops the recipe");
    h = {};
    h.afterLeaf[13] = 0x30;  // lea rcx, [rax - 0xD0]
    refused(h, "does not back the parent's reference up by the 224", "a parent backed up by other than the entity's 0xE0 stops the recipe");
    h = {};
    h.afterLeaf.insert(h.afterLeaf.begin() + 10, {0x48, 0x8B, 0xC3});  // mov rax, rbx
    refused(h, "does not back the parent's reference up", "and so does the parent's reference changed before it is backed up");
    h = {};
    h.afterLeaf[2] = 0x8B;  // mov rcx, [rbx + 0x180]
    refused(h, "reads no field of the entity it asked for", "a field read off another register is not the entity's");

    h = {};
    h.inlineChain = kHudInline;
    const std::optional<HudSync> inlined = HudSyncOf(h, place, why);
    if (!Check(inlined && inlined->place == place && inlined->owner == kHudOwner && inlined->parent == 0x158 && inlined->adjust == kHudAdjust,
               "the chain read inline gives the entity at +0x20, its parent at +0x158 and references 0xE0 in"))
        std::printf("    %s\n", why.c_str());
    h.inlineChain[5] = 0x50;  // mov edx, 0x150
    refused(h, "nor reads it inline", "an inline chain whose constant and field disagree on the 0xE0 is refused");
    h.inlineChain = kHudInline;
    h.inlineChain.insert(h.inlineChain.begin() + 9, {0x48, 0x8B, 0xC3});  // mov rax, rbx
    refused(h, "nor reads it inline", "and so is one whose reference is changed before it is loaded");
    h.inlineChain = kHudInline;
    h.inlineChain[36] = 0xFE;  // lea rcx, [rdx - 0x1E0]
    refused(h, "nor reads it inline", "and one whose parent is backed up by other than its entity's");
    h.inlineChain = kHudInline;
    h.inlineChain[19] = 0x48, h.inlineChain[20] = 0x8B, h.inlineChain[21] = 0xC3;  // mov rax, rbx
    h.inlineChain[22] = 0x90;                                                      // nop
    refused(h, "nor reads it inline", "and one whose field's address is overwritten by other than the constant");
    h.inlineChain = kHudInline;
    h.inlineChain[4] = 0xB8;  // mov eax, 0x158
    refused(h, "nor reads it inline", "and one whose constant overwrites the owner's load");
    h.inlineChain = kHudInline;
    h.inlineChain.erase(h.inlineChain.begin() + 19, h.inlineChain.begin() + 23);
    h.inlineChain.erase(h.inlineChain.begin() + 4, h.inlineChain.begin() + 9);
    refused(h, "nor reads it inline", "and one with no constant");
}

// What MayWrite says of one instruction: whether it may change each of `regs`.
void Writes(const std::vector<std::uint8_t>& bytes, const std::vector<int>& regs, const std::vector<int>& written, const std::string& what) {
    Insn in;
    if (!Check(cameraunlock::memory::DecodeX64(bytes.data(), bytes.size(), 0x1000, in) && in.len == bytes.size(), what + " decodes")) return;
    bool right = true;
    for (const int r : regs) right = right && MayWrite(bytes.data(), in, r) == (std::find(written.begin(), written.end(), r) != written.end());
    Check(right, what);
}

void RegisterWrites() {
    std::printf("Register writes\n");
    const std::vector<int> some = {0, 1, 2, 3, 6, 7, 11};
    Writes({0x0F, 0x31}, some, {0, 2}, "rdtsc writes rax and rdx, not rcx");
    Writes({0x0F, 0x01, 0x0B}, some, {}, "sidt [rbx] writes no general register");
    Writes({0x0F, 0xA2}, some, {0, 1, 2, 3}, "cpuid writes rax to rdx");
    Writes({0x0F, 0x05}, some, {0, 1, 11}, "syscall writes rax, rcx and r11");
    Writes({0x31, 0xD8}, some, {0}, "xor eax, ebx writes rax through its r/m operand");
    Writes({0x48, 0x39, 0xD8}, some, {}, "cmp rax, rbx writes nothing");
    Writes({0x48, 0x83, 0xC3, 0x10}, some, {3}, "add rbx, 0x10 writes rbx");
    Writes({0x48, 0x83, 0xFB, 0x10}, some, {}, "cmp rbx, 0x10 writes nothing");
    Writes({0x48, 0x8B, 0xD9}, some, {3}, "mov rbx, rcx writes rbx");
    Writes({0x88, 0xE5}, some, {1}, "mov ch, ah writes rcx through ch");
    Writes({0xB5, 0x01}, some, {1}, "mov ch, 1 writes rcx");
    Writes({0x41, 0xB3, 0x01}, some, {11}, "mov r11b, 1 writes r11, not rbx");
    Writes({0x90}, some, {}, "nop writes nothing");
    Writes({0x99}, some, {2}, "cdq writes rdx");
    Writes({0xF3, 0x48, 0xAB}, some, {1, 7}, "rep stosq writes rcx and rdi");
    Writes({0xA4}, some, {1, 6, 7}, "movs writes rcx, rsi and rdi");
    Writes({0xAC}, some, {0, 1, 6}, "lods writes rcx, rsi and rax");
    Writes({0xAE}, some, {1, 7}, "scas writes rcx and rdi");
    Writes({0x0F, 0x33}, some, {0, 2}, "rdpmc writes rax and rdx");
    Writes({0x0F, 0xB6, 0xC8}, some, {1}, "movzx ecx, al writes rcx");
    Writes({0x0F, 0xCB}, some, {3}, "bswap ebx writes rbx");
    Writes({0x66, 0x0F, 0x7E, 0xC3}, some, {3}, "movd ebx, xmm0 writes rbx");
    Writes({0xF3, 0x0F, 0x7E, 0xC3}, some, {}, "movq xmm0, xmm3 writes no general register");
    Writes({0xF3, 0x0F, 0x10, 0x83, 0x80, 0x00, 0x00, 0x00}, some, {}, "movss xmm0, [rbx + 0x80] writes no general register");
    Writes({0xF2, 0x0F, 0x38, 0xF1, 0xD8}, some, {3}, "crc32 ebx, eax writes rbx");
    Writes({0x66, 0x0F, 0x38, 0x40, 0xD8}, some, {}, "pmulld xmm3, xmm0 writes no general register");
    Writes({0x0F, 0x38, 0xC9, 0xD8}, some, {}, "sha1msg1 xmm3, xmm0 writes no general register");
    Writes({0x66, 0x0F, 0x3A, 0x16, 0xC3, 0x01}, some, {3}, "pextrd ebx, xmm0, 1 writes rbx");
    Writes({0x66, 0x0F, 0x3A, 0x63, 0xC1, 0x00}, some, {1}, "pcmpistri writes rcx");
    Writes({0xC5, 0xF9, 0x7E, 0xC3}, some, some, "a VEX instruction counts as writing every register");
    const std::vector<int> all = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    const std::vector<int> volatiles = {0, 1, 2, 8, 9, 10, 11};
    Writes({0xE8, 0x00, 0x00, 0x00, 0x00}, all, volatiles, "a call writes rax, rcx, rdx and r8 to r11, the Windows x64 volatile registers");
    Writes({0xFF, 0xD0}, all, volatiles, "and so does a call through a register");
    Writes({0xFF, 0x50, 0x10}, all, volatiles, "or through memory");
    Writes({0x41, 0xFF, 0xD3}, all, volatiles, "or through r11");
    Writes({0xFF, 0x18}, all, volatiles, "or a far call through memory");
    Writes({0xE8, 0x00, 0x00, 0x00, 0x00}, {3}, {}, "rbx survives a call");
    Writes({0xFF, 0xD0}, {3}, {}, "and a call through a register");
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

// The chain as plain hops once each cast is answered by `shifts` (cast slot to
// the shift the class answering it makes): what the running game reads.
values::Chain Literal(values::Chain c, const std::map<std::uint32_t, std::int64_t>& shifts) {
    for (const values::Cast& k : c.casts) c.hops.at(k.object - 1) += k.at + shifts.at(k.slot);
    c.casts.clear();
    return c;
}

bool Is(const values::Chain& found, const values::Chain& expected, const std::string& what) {
    const bool same = Check(found == expected, what);
    if (!same) std::printf("    found    %s\n    expected %s\n", Describe(found).c_str(), Describe(expected).c_str());
    return same;
}

void InstalledGame(const std::string& path) {
    std::printf("The installed %s\n", path.c_str());
    Mapped img;
    if (!Check(MapFromFile(path, img), "the exe maps")) return;
    // metro.exe is the Redux games'; any other exe is the game of the profile named for it.
    const std::string exeName = path.substr(path.find_last_of("/\\") + 1);
    const profile::Profile prof = Shipped(_stricmp(exeName.c_str(), "metro.exe") == 0
                                              ? "Metro2033Redux.toml"
                                              : exeName.substr(0, exeName.find_last_of('.')) + ".toml");
    const auto t0 = std::chrono::steady_clock::now();
    const Resolution r = Resolve({img.bytes.data(), img.bytes.size(), img.imageBase}, prof);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  resolved in %lld ms\n", static_cast<long long>(ms));
    if (!r.found) std::printf("  failed: %s\n", r.why.c_str());
    if (!Check(r.found.has_value(), "its profile resolves")) return;
    std::printf("  builder 0x%X, block 0x%X, narrowing 0x%X, projection m11 at +0x%X\n", r.found->pipeline.viewBuilder,
                r.found->pipeline.cameraBlock, r.found->pipeline.narrow, r.found->projectionM11);
    for (const std::string& n : r.found->notes) std::printf("  %s\n", n.c_str());
    for (const std::string& value : profile::ValuesRead(prof))
        Check(r.found->values.count(value) == 1 && r.found->values.at(value).width == values::kDiscovered.at(value), "discovery finds " + value);
    // The backend held m11 at +0x94 for both builds before discovery found it;
    // the fleet mod measured it there in play on the Enhanced Edition.
    Check(r.found->projectionM11 == 0x94, "the projection's m11 is at +0x94 of the camera block");
    std::uint32_t timeDateStamp = 0, lfanew = 0;
    std::memcpy(&lfanew, img.bytes.data() + 0x3C, 4);
    std::memcpy(&timeDateStamp, img.bytes.data() + lfanew + 8, 4);

    const std::map<std::string, values::Chain>& found = r.found->values;
    const auto read = [&](std::uint64_t a, std::uint8_t* out, std::size_t n) {
        if (a < img.imageBase || a - img.imageBase + n > img.bytes.size()) return false;
        std::memcpy(out, img.bytes.data() + (a - img.imageBase), n);
        return true;
    };
    // The shift made by the function in slot `slot` of the vtable at RVA `vtable`.
    const auto shiftIn = [&](std::uint32_t vtable, std::uint32_t slot) -> std::optional<std::int64_t> {
        std::uint64_t fn = 0;
        if (!read(img.imageBase + vtable + slot, reinterpret_cast<std::uint8_t*>(&fn), 8)) return std::nullopt;
        return cast::Shift(read, fn);
    };
    const values::Check guard{5, 0x282, values::Width::U16};

    // The original build (Steam 412020, 1.0.0.7), read live on 2026-11-02:
    // the hand slot's item casts to its weapon through vtable +0x30, an
    // adjustor backing up 0x580, and the byte 0x9C8 into the weapon (the
    // item's +0x448) read 0 at the hip and 2 with the right mouse held; the
    // pause flag read 1 in the pause menu and on the death screen.
    if (timeDateStamp == 0x5ECE495B) {
        const values::Chain aim{0x175FA28, {0x28, 0xE0, 0x0, 0xF70, 0xE0, 0x9C8}, values::Width::U8, {1, 2, 3}, {guard},
                                {{4, -0xE0, 0x848}, {6, 0, 0x30}}};
        Is(found.at("aim_hand_2"), aim, "the original build's aim state is 0x9C8 into the weapon its item casts to through vtable +0x30");
        Is(found.at("paused"), {0x1769D74, {}, values::Width::U8}, "the original build's pause flag is 0x1769D74");
        // The only code a hardware write watch saw write the torch's rows in
        // play on 2026-11-02, both times just after its two narrowing runs.
        Check(r.found->rowWriter == 0x3D4920, "the original build's transform row writer is 0x3D4920");
        // Read off this build's code at 0x3CFB16: the reader follows the
        // chain inline, its constant 0x158 the parent field of an absent entity.
        Check(r.found->hudSync == HudSync{0x3CFA50, 0x20, 0x158, 0xE0, {0x175FA28, {0x28, 0xE0, 0x0}, values::Width::U64}},
              "the original build's attached items are placed by 0x3CFA50, with the parent at +0x158");
    }

    // The Redux games' metro.exe, Steam, 2026 (TimeDateStamp 0x6ADB4A67), read
    // in the running game's memory. Seen
    // in play on 2026-11-08: a write watch caught the update writing the render
    // camera's FOV every frame and the copier its position, and the pause flag
    // read 1 in the pause menu and a load and 0 in play and the main menu.
    if (timeDateStamp == 0x6ADB4A67) {
        Pipeline expected;
        expected.kind = BuilderKind::RenderCamera;
        expected.viewBuilder = 0x6C3E90;
        expected.cameraBlock = 0xFC1170;
        expected.cameraPosition = 0x38;
        expected.cameraForward = 0x44;
        expected.cameraUp = 0x50;
        expected.frustum = 0x100;
        expected.frustumBuild = 0x939910;
        expected.frustumFinish = 0x9397F0;
        expected.frustumMask = 0x3F;
        Check(r.found->pipeline == expected, "the render camera's update is 0x6C3E90 and its block 0xFC1170");
        Is(found.at("paused"), {0xFC10E4, {}, values::Width::U8}, "the Redux pause flag is the engine's +0x3244, 0xFC10E4");
        // Read in play on 2026-11-08: the object at [0xFBD820] + 0x38 sat where
        // the camera was, its vtable +0x6E0 was `mov rax, rcx ; ret`, its +0x308
        // read 1.0 and bit 10 of its word at +0x18A0 was set only with the right
        // mouse button held. The level name's CRC32 read 0x32E9CABB on the
        // main menu and 0x5B6BB75E in the first level.
        values::Chain player{0xFBD820, {0x38, 0}, values::Width::U64};
        player.casts = {{2, 0, 0x6E0}};
        Is(found.at("player"), player, "the Redux player is [0xFBD820] + 0x38, through its own cast at vtable +0x6E0");
        values::Chain health = player;
        health.hops = {0x38, 0x308};
        health.width = values::Width::U32;
        Is(found.at("health"), health, "and its health the float at +0x308");
        values::Chain aiming = player;
        aiming.hops = {0x38, 0x18A0};
        aiming.width = values::Width::U16;
        aiming.mask = 0x400;
        Is(found.at("aiming"), aiming, "and its sights bit 10 of its state word at +0x18A0");
        Is(found.at("level"), {0xFBD820, {0x130, 0x10}, values::Width::U32}, "the level name's CRC32 is at [[0xFBD820] + 0x130] + 0x10");
        // The player's overrides of the base entity's eye virtuals (0x6D1D50
        // and 0x6D1D10, slots 0x480 and 0x478), read from this build's code.
        Check(r.found->eye == EyeGetters{0x2615A0, 0x261680}, "the player's eye is 0x2615A0 and its frame 0x261680");
        // The update's stores at 0x6C4A66 to 0x6C4BEB: the rows the backend
        // took as fixed at +0, +0x10, +0x20 and +0x30 until 2026-11-25.
        Check(r.found->rows == BlockRows{0, 0x10, 0x20, 0x30}, "the block keeps its position, forward, up and right at +0, +0x10, +0x20 and +0x30");
        // chud_item::update_hud at 0x254DE0 names itself; the hud's projection
        // made from 0xFD4E70 * 0.675 * 0xFD4E74 * the view's FOV is 34.2
        // degrees at 50.625, as the fleet mod measured.
        Check(r.found->hud == HudPlacement{0x281C40, 0x254DE0, 0x2823A0}, "the hud manager is 0x281C40, placing its items through 0x254DE0");
        Check(r.found->hudFov == HudFov{0xFD4E70, 0xE69024, 0xFD4E74}, "and the hud's FOV is made at 0x82F85F from 0xFD4E70, 0xE69024 and 0xFD4E74");
        // Read off this build's code at 0x281DD7 to 0x28202D: the forward
        // lagged through 0x286180 at +0xE8, the forward the block's right is
        // dotted with at +0xF4 and the position at +0x100.
        Check(r.found->hudSway == HudSway{0xE8, 0xF4, 0x100}, "and the manager keeps its lag at +0xE8, its last forward at +0xF4 and its last position at +0x100");
        // Read off this build's code: the crosshair's draw 0x520F90 stores each
        // tick's place at +0x44 and +0x48 of the elements at +0x80, +0x100,
        // +0x180 and +0x200 and hands each to 0x67DBE0; the hud manager's
        // update hands the draw [r15 + 0x180] at 0x285006.
        Check(r.found->crosshair == Crosshair{0x67DBE0, {0x52114C, 0x521172, 0x521198, 0x5211BE}, 0xEDA90, 0xF54EE0, 0x1A0, 0x284710},
              "the crosshair's four ticks are handed to the element draw at 0x67DBE0, and 0xEDA90 sets the viewport 0xF54EE0 keeps at +0x1A0");
        // Read off this build's code: the pick 0x397F60 gets its frustum,
        // position and forward from 0x399220, and 0x284710 hands the widget
        // at +0x1A0 to 0x533EC0 at 0x284F79 and 0x285039.
        Check(r.found->pick == PickCamera{0x399220}, "what the use key takes is picked off the block by 0x399220");
        Check(r.found->prompt == UsePrompt{0x533EC0}, "and its prompt is drawn by 0x533EC0");
        // Read off this build's code: 0x399DD0 stores eye + direction *
        // distance, or FLT_MAX, at +0x1320 of the player at 0x39A34A and 0x39A35B.
        Check(r.found->look == LookRay{0x399DD0, 0x1320, 0xFBD7A8, 8, 0x20},
              "the look ray is cast by 0x399DD0, keeps the point it met at +0x1320 of the player, and starts at times from the hud manager's +0x20");
    }

    // The Enhanced Edition, Steam, 2026-08-27 (TimeDateStamp 0x6A9046B0,
    // SizeOfImage 0x3234000): the build the profile pinned, from
    // metro-exodus-enhanced-edition-headtracking src/steam_offsets.cpp, until
    // discovery replaced the pins. Each old pin is checked against what
    // discovery finds, with the casts answered as this build's classes answer
    // them.
    if (timeDateStamp == 0x6A9046B0) {
        Check(r.found->pipeline == Pipeline{0x5C8CB0, 0x17033D0, 0x81710}, "discovery's pipeline is the pinned one");
        Check(r.found->rowWriter == 0, "the Enhanced Edition, whose narrowing writes the torch, has no transform row writer");
        const std::uint32_t playerSlot = found.at("equipment").casts.at(0).slot, componentSlot = found.at("torch").casts.at(1).slot;
        const std::uint32_t weaponSlot = found.at("aim_hand_1").casts.at(1).slot;
        // The player's class is vtable 0x11E7B18 and the equipment component
        // casts through the adjustor at 0x1ECD7C, both read live by the fleet
        // mod (its notes, "The torch entity").
        const std::optional<std::int64_t> player = shiftIn(0x11E7B18, playerSlot);
        const std::optional<std::int64_t> component = cast::Shift(read, img.imageBase + 0x1ECD7C);
        // A hand slot holds the item a weapon carries at +0x620: each of the
        // four weapon classes' constructors stores the item vtable there, and
        // its slot 0x30 backs up 0x620 to the weapon, whose aim state its own
        // vtable's setters write at +0xA88. Read from this exe, not in play.
        std::optional<std::int64_t> weapon;
        bool weaponsAgree = true;
        for (const std::uint32_t item : {0x121F1B0u, 0x1258A98u, 0x13123D0u, 0x1380A18u}) {
            const std::optional<std::int64_t> s = shiftIn(item, weaponSlot);
            weaponsAgree = weaponsAgree && s && (!weapon || *weapon == *s);
            weapon = s;
        }
        if (!Check(player && component && weapon && weaponsAgree, "the classes answer their casts")) return;
        Check(*weapon == -0x620, "every weapon's item casts to the weapon by backing up 0x620");
        const std::map<std::uint32_t, std::int64_t> shifts = {{playerSlot, *player}, {componentSlot, *component}, {weaponSlot, *weapon}};

        Is(Literal(found.at("equipment"), shifts), {0x1696CE0, {0x28, 0xE0, 0x0, 0x1010, 0x190}, values::Width::U64, {}, {guard}},
           "discovery's equipment is the pinned one");
        Is(Literal(found.at("torch"), shifts), {0x1696CE0, {0x28, 0xE0, 0x0, 0x1010, 0x190, -0x540, 0x0}, values::Width::U64, {}, {guard}},
           "discovery's torch is the pinned one");
        // The pins read each item's +0xA88, which is its weapon's +0x10A8 and
        // not the aim state: the engine reads the weapon's +0xA88, the item's +0x468.
        const std::pair<const char*, std::int64_t> hands[] = {{"aim_hand_1", 0xD8}, {"aim_hand_2", 0xE0}, {"aim_hand_3", 0x150}};
        for (const auto& [name, slot] : hands)
            Is(Literal(found.at(name), shifts), {0x1696CE0, {0x28, 0xE0, 0x0, 0x1010, slot, 0x468}, values::Width::U8, {1, 2, 3}, {guard}},
               std::string("discovery's ") + name + " is the weapon's aim state, the item's +0x468 where the pin read its +0xA88");
        // The pin read the game mode object's byte, [[0x1696CA0] + 8] + 0x152
        // under vtable 0x138BE30, which the fleet mod found by diffing memory,
        // not from code. Discovery reads the engine's own pause flag instead.
        // In the fleet mod's memory snapshots of this build (2026-09-05) both
        // read 1 in the pause menu and 0 in two unpaused levels; the flag also
        // read 1 in a save-loaded level and in one of three main menu
        // snapshots, where the pin's byte read 0.
        Is(found.at("paused"), {0x17032BC, {}, values::Width::U8}, "discovery's paused is the byte the engine's PUSH PAUSE setter stores");
        // Seen in play on 2026-11-09: every item 0x83DC50 placed near the eye
        // had the player (vtable 0x11E7B18) for its parent, and moving its
        // position by the lean put the arm, lighter and gun back where they
        // were drawn unleaned.
        Check(r.found->hudSync == HudSync{0x83DC50, 0x20, 0x180, 0xE0, {0x1696CE0, {0x28, 0xE0, 0x0}, values::Width::U64}},
              "the attached items are placed by 0x83DC50, and the player is read as the items' parent field holds it");
    }
}

// GameFov's bookkeeping on the block's projection (view_shared.h): a block
// still holding what was left there last frame reads as the game's own; any
// other is the game's new projection.
void ProjectionKept() {
    std::printf("GameFov on the block's projection\n");
    Check(view::kM11Index == 5, "m11 is a float 4x4's sixth float");
    const view::Projection none;
    float m00 = 1.2f, m11 = 2.1f;
    none.GameOwn(m00, m11);
    Check(m00 == 1.2f && m11 == 2.1f, "with nothing left yet, the block's projection is the game's");
    const view::Projection left{1.2f, 2.1f, 0.9f, 1.6f};
    m00 = 0.9f, m11 = 1.6f;
    left.GameOwn(m00, m11);
    Check(m00 == 1.2f && m11 == 2.1f, "the scaled projection left on the block reads as the game's own");
    m00 = 0.9f, m11 = 1.7f;
    left.GameOwn(m00, m11);
    Check(m00 == 0.9f && m11 == 1.7f, "a projection the game wrote since is the game's, even with m00 unchanged");
    m00 = 1.0f, m11 = 1.6f;
    left.GameOwn(m00, m11);
    Check(m00 == 1.0f && m11 == 1.6f, "and so is one with m11 unchanged");
}

void Run(const char* name, void (*step)()) {
    try {
        step();
    } catch (const std::exception& e) {
        Check(false, std::string(name) + " threw: " + e.what());
    }
}

std::uintptr_t g_stubSeen[2];
bool g_stubAligned = false;
bool g_stubWalksOut = false;
std::uintptr_t __fastcall StubTarget(std::uintptr_t a, std::uintptr_t b) {
    g_stubSeen[0] = a;
    g_stubSeen[1] = b;
    g_stubAligned = (reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress()) + 8) % 16 == 0;
    // Unwound the way exception dispatch does it: this frame, then the stub's.
    CONTEXT context{};
    RtlCaptureContext(&context);
    bool unwound = true;
    for (int frame = 0; frame < 2; ++frame) {
        DWORD64 base = 0;
        const PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
        unwound = function != nullptr;
        if (!unwound) break;
        void* handlerData = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &handlerData, &establisher, nullptr);
    }
    HMODULE module = nullptr;
    g_stubWalksOut = unwound &&
                     GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                        reinterpret_cast<LPCWSTR>(context.Rip), &module) &&
                     module == GetModuleHandleW(nullptr);
    return a * 3 + b;
}

void* Executable(std::initializer_list<std::uint8_t> code) {
    void* at = VirtualAlloc(nullptr, code.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!at) throw std::runtime_error("VirtualAlloc for test code failed");
    std::memcpy(at, code.begin(), code.size());
    FlushInstructionCache(GetCurrentProcess(), at, code.size());
    return at;
}

// The register-keeping stub the narrowing is hooked through hands its two
// arguments on, calls with rsp aligned, gives back what the detour answers, and
// keeps rcx, rdx, r8 to r11 and xmm5 across a detour that overwrites them all.
void KeepRegisters() {
    using Fn = std::uintptr_t(__fastcall*)(std::uintptr_t, std::uintptr_t);
    const auto stub = reinterpret_cast<Fn>(keep::Stub(reinterpret_cast<void*>(&StubTarget)));
    const std::uintptr_t got = stub(0x1234567890ull, 0x42);
    Check(g_stubSeen[0] == 0x1234567890ull && g_stubSeen[1] == 0x42, "the stub hands the detour both arguments");
    Check(got == 0x1234567890ull * 3 + 0x42, "the stub returns what the detour returns");
    Check(g_stubAligned, "the stub calls the detour with rsp 16 byte aligned");
    Check(g_stubWalksOut, "an unwind from the detour goes through the stub and back into its caller");

    void* clobber = Executable({
        0x48, 0xC7, 0xC1, 0xFF, 0xFF, 0xFF, 0xFF,  // mov rcx, -1
        0x48, 0xC7, 0xC2, 0xFF, 0xFF, 0xFF, 0xFF,  // mov rdx, -1
        0x49, 0xC7, 0xC0, 0xFF, 0xFF, 0xFF, 0xFF,  // mov r8, -1
        0x49, 0xC7, 0xC1, 0xFF, 0xFF, 0xFF, 0xFF,  // mov r9, -1
        0x49, 0xC7, 0xC2, 0xFF, 0xFF, 0xFF, 0xFF,  // mov r10, -1
        0x49, 0xC7, 0xC3, 0xFF, 0xFF, 0xFF, 0xFF,  // mov r11, -1
        0x66, 0x0F, 0x76, 0xED,                    // pcmpeqd xmm5, xmm5
        0xC3});
    void* kept = keep::Stub(clobber);
    // harness(stub, out): loads rcx, rdx, r8 to r11 and xmm5, calls the stub, stores them to out.
    void* harness = Executable({
        0x48, 0x89, 0xC8,                    // mov rax, rcx
        0x48, 0x89, 0x54, 0x24, 0x08,        // mov [rsp + 8], rdx
        0x48, 0x83, 0xEC, 0x28,              // sub rsp, 0x28
        0x49, 0xB8, 1, 0, 0, 0, 0, 0, 0, 0,  // mov r8, 1
        0x49, 0xB9, 2, 0, 0, 0, 0, 0, 0, 0,  // mov r9, 2
        0x49, 0xBA, 3, 0, 0, 0, 0, 0, 0, 0,  // mov r10, 3
        0x49, 0xBB, 4, 0, 0, 0, 0, 0, 0, 0,  // mov r11, 4
        0x66, 0x49, 0x0F, 0x6E, 0xE8,        // movq xmm5, r8
        0xB9, 5, 0, 0, 0,                    // mov ecx, 5
        0xBA, 6, 0, 0, 0,                    // mov edx, 6
        0xFF, 0xD0,                          // call rax
        0x48, 0x83, 0xC4, 0x28,              // add rsp, 0x28
        0x48, 0x8B, 0x44, 0x24, 0x08,        // mov rax, [rsp + 8]
        0x4C, 0x89, 0x00,                    // mov [rax], r8
        0x4C, 0x89, 0x48, 0x08,              // mov [rax + 8], r9
        0x4C, 0x89, 0x50, 0x10,              // mov [rax + 0x10], r10
        0x4C, 0x89, 0x58, 0x18,              // mov [rax + 0x18], r11
        0x66, 0x0F, 0xD6, 0x68, 0x20,        // movq [rax + 0x20], xmm5
        0x48, 0x89, 0x48, 0x28,              // mov [rax + 0x28], rcx
        0x48, 0x89, 0x50, 0x30,              // mov [rax + 0x30], rdx
        0xC3});
    std::uint64_t out[7] = {};
    reinterpret_cast<void(__fastcall*)(void*, std::uint64_t*)>(harness)(kept, out);
    Check(out[0] == 1 && out[1] == 2 && out[2] == 3 && out[3] == 4, "the stub keeps r8 to r11 across the detour");
    Check(out[4] == 1, "the stub keeps xmm5 across the detour");
    Check(out[5] == 5 && out[6] == 6, "the stub keeps rcx and rdx across the detour");
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "four_a_tests.prerelease.inc"
#endif

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("4A Engine backend tests\n=======================\n");
    Run("Frame", Frame);
    Run("Carry", Carry);
    Run("CrosshairOnAim", CrosshairOnAim);
    Run("AimDepths", AimDepths);
    Run("AimAtTheFace", AimAtTheFace);
    Run("ProjectionKept", ProjectionKept);
    Run("Values", Values);
    Run("Casts", Casts);
    Run("Profiles", Profiles);
    Run("SyntheticImages", SyntheticImages);
    Run("RenderCameraImages", RenderCameraImages);
    Run("AimingCondition", AimingCondition);
    Run("HandSlots", HandSlots);
    Run("ReduxRecipes", ReduxRecipes);
    Run("HudItems", HudItems);
    Run("RegisterWrites", RegisterWrites);
    Run("KeepRegisters", KeepRegisters);
    Run("RenderCameraHooks", [] { RenderCameraHooks(Check); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    Run("PrereleaseTests", PrereleaseTests);
#endif

    const char* exes = std::getenv("FOURA_GAME_EXES");
    if (exes == nullptr || *exes == '\0') {
        std::printf("No game exe named in FOURA_GAME_EXES: the real-image check did not run.\n");
    } else {
        const std::string list = exes;
        for (std::size_t start = 0; start <= list.size();) {
            const std::size_t end = list.find(';', start);
            const std::string one = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!one.empty()) {
                try {
                    InstalledGame(one);
                } catch (const std::exception& e) {
                    Check(false, "InstalledGame " + one + " threw: " + e.what());
                }
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    std::printf("\n4a: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
