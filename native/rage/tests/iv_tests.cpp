// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "iv/iv_body.h"
#include "iv/iv_discovery.h"
#include "iv/iv_first_person.h"
#include "iv/iv_game.h"
#include "iv/iv_hud_place.h"
#include "iv/iv_lean.h"
#include "iv/iv_natives.h"
#include "iv/iv_profile.h"
#include "../../common/tests/profile_dirs.h"

using namespace uht::rage::iv;

namespace {

void Put32(std::vector<std::uint8_t>& image, std::size_t at, std::uint32_t v) { std::memcpy(image.data() + at, &v, 4); }

const char* kMinimal = R"(schema = 1
[game]
name = "Test"
exe = "Test.exe"
engine = "rage"
[natives]
MP = "0x1234abcd"
[online]
while_true = "MP"
[viewport]
class = "CViewportGame"
[collision]
enabled = false
)";

bool Refused(const std::string& text) {
    try {
        profile::Parse(text, "test");
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

std::string Without(std::string text, const std::string& line) {
    text.erase(text.find(line), line.size());
    return text;
}

std::string Changed(std::string text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    if (at == std::string::npos) throw std::logic_error("the test text has no '" + from + "'");
    return text.replace(at, from.size(), to);
}

// GTA IV's and Max Payne 3's crosshair at 16:9, 21:9 and 32:9, and at 32:9 with a
// 16:9 picture between bars, against a pinhole written here from yaw and pitch. The
// fractions are placed only where 16:9, the picture and the window are one shape;
// there every centred scaling lays them alike, and the crosshair lands on the clean
// aim within half a pixel, from the screen centre (Max Payne 3's) and from a point
// off it (GTA IV's aim camera can hold one).
void CrosshairAtEveryShape() {
    namespace rendering = ::cameraunlock::rendering;
    namespace aim = ::uht::rage::reticle;
    const rendering::DrawnPicture shapes[] = {rendering::FullPicture(1920, 1080), rendering::FullPicture(3440, 1440),
                                              rendering::FullPicture(5120, 1440), {5120, 1440, {1280, 0, 2560, 1440}}};
    constexpr double kDeg = 3.14159265358979323846 / 180;
    const double tanY = std::tan(27.5 * kDeg);
    const double cleanYaw = 30, cleanPitch = -5;
    const double cleanEye[3] = {100, -200, 30};
    // Rows right, up, back and position, as camera_matrix.h; world z up.
    struct Camera {
        double right[3], up[3], forward[3];
        float m[16];
    };
    const auto cameraAt = [&](double yawDeg, double pitchDeg, const double eye[3]) {
        const double y = yawDeg * kDeg, p = pitchDeg * kDeg;
        Camera c{{std::cos(y), -std::sin(y), 0},
                 {-std::sin(y) * std::sin(p), -std::cos(y) * std::sin(p), std::cos(p)},
                 {std::sin(y) * std::cos(p), std::cos(y) * std::cos(p), std::sin(p)},
                 {}};
        for (int i = 0; i < 3; ++i) {
            c.m[i] = static_cast<float>(c.right[i]);
            c.m[4 + i] = static_cast<float>(c.up[i]);
            c.m[8 + i] = static_cast<float>(-c.forward[i]);
            c.m[12 + i] = static_cast<float>(eye[i]);
        }
        return c;
    };
    const Camera clean = cameraAt(cleanYaw, cleanPitch, cleanEye);
    const rendering::HudScaleMode modes[] = {rendering::HudScaleMode::Stretch, rendering::HudScaleMode::ShowAll,
                                             rendering::HudScaleMode::NoBorder, rendering::HudScaleMode::FitHeight,
                                             rendering::HudScaleMode::FitWidth};
    const std::pair<double, double> turns[] = {{20, 0}, {-20, 0}, {0, 10}, {0, -10}, {20, 10}, {20, -10}, {-20, 10}, {-20, -10}};
    constexpr double kOut = 50;
    double worstOld = 0;
    for (const rendering::DrawnPicture& s : shapes) {
        const rendering::PixelRect& pic = s.picture;
        const double w = s.backBufferWidth, h = s.backBufferHeight;
        const double tanX = tanY * pic.width / pic.height;
        const bool full = pic.width == w;
        const bool sixteenNine = full && std::fabs(w / h - 16.0 / 9) < 1e-9;
        CHECK(hud::FractionsUnsettled(tanX, tanY, w, h).empty() == sixteenNine);
        for (const auto& [rx, ry] : {std::pair{0.5, 0.5}, std::pair{0.53, 0.4}}) {
            double dir[3], target[3];
            for (int i = 0; i < 3; ++i)
                dir[i] = clean.forward[i] + (2 * rx - 1) * tanX * clean.right[i] + (1 - 2 * ry) * tanY * clean.up[i];
            const double n = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            for (int i = 0; i < 3; ++i) target[i] = cleanEye[i] + dir[i] / n * kOut;
            for (const auto& [yaw, pitch] : turns) {
                for (const double lean : {0.0, 0.1}) {
                    const Camera turned = cameraAt(cleanYaw + yaw, cleanPitch + pitch, cleanEye);
                    double eye[3];
                    for (int i = 0; i < 3; ++i) eye[i] = cleanEye[i] - lean * turned.right[i];
                    const Camera drawn = cameraAt(cleanYaw + yaw, cleanPitch + pitch, eye);
                    double v[3];
                    for (int i = 0; i < 3; ++i) v[i] = target[i] - eye[i];
                    const auto dot = [&](const double a[3]) { return v[0] * a[0] + v[1] * a[1] + v[2] * a[2]; };
                    const double wantX = pic.x + (1 + dot(drawn.right) / dot(drawn.forward) / tanX) / 2 * pic.width;
                    const double wantY = pic.y + (1 - dot(drawn.up) / dot(drawn.forward) / tanY) / 2 * pic.height;
                    const auto off = [&](const rendering::PixelPoint& px) { return std::hypot(px.x - wantX, px.y - wantY); };
                    const aim::Lens cleanLens{clean.m, tanX, tanY}, drawnLens{drawn.m, tanX, tanY};
                    if (sixteenNine) {
                        const auto placed = hud::Place(cleanLens, drawnLens, {rx, ry}, kOut);
                        CHECK(placed.has_value());
                        if (!placed) continue;
                        for (const rendering::HudScaleMode mode : modes) {
                            const rendering::HudSpace space{16, 9, 0, 0, false, mode};
                            CHECK(off(rendering::HudToBackBuffer({placed->x * 16, placed->y * 9}, w, h, space)) < 0.5);
                        }
                    }
                    // The old mapping took the fractions as the picture's. Past 16:9 that is
                    // right only for fractions of the whole screen over a picture filling it.
                    const auto old = aim::Moved(cleanLens, drawnLens, {rx, ry}, kOut);
                    CHECK(old.has_value());
                    if (!old) continue;
                    const rendering::HudSpace stretched{16, 9, 0, 0, false, rendering::HudScaleMode::Stretch};
                    const rendering::HudSpace heldAt169{16, 9, 0, 0, false, rendering::HudScaleMode::ShowAll};
                    const rendering::PixelPoint asStretched = rendering::HudToBackBuffer({old->x * 16, old->y * 9}, w, h, stretched);
                    const rendering::PixelPoint asHeld = rendering::HudToBackBuffer({old->x * 16, old->y * 9}, w, h, heldAt169);
                    if (sixteenNine) {
                        CHECK(off(asStretched) < 0.5 && off(asHeld) < 0.5);
                    } else if (full) {
                        CHECK(off(asStretched) < 0.5);
                        if (yaw != 0) {
                            CHECK(off(asHeld) > 50);
                            worstOld = std::max(worstOld, off(asHeld));
                        }
                    } else {
                        CHECK(off(asHeld) < 0.5);
                        if (yaw != 0) {
                            CHECK(off(asStretched) > 50);
                            worstOld = std::max(worstOld, off(asStretched));
                        }
                    }
                }
            }
        }
    }
    std::printf("   the old fractions missed by up to %.0f px past 16:9 where the HUD is not laid as the picture is\n", worstOld);
}

// First person is not held with the head pose, so where the crosshair has no known
// place the head is held and the crosshair is still placed. The drawn view is then the
// clean one moved to the eye, unturned. Placed as fractions of the screen, the
// crosshair is no farther from an independent pinhole of the clean aim than left
// where the game put it, under every centred scaling at 21:9, 32:9 and with bars;
// nearer under every one where the picture fills the screen, and on it where the
// fractions are stretched over that picture.
void FirstPersonHeldCrosshairComesNearer() {
    namespace rendering = ::cameraunlock::rendering;
    const rendering::DrawnPicture shapes[] = {rendering::FullPicture(3440, 1440), rendering::FullPicture(5120, 1440),
                                              {5120, 1440, {1280, 0, 2560, 1440}}};
    constexpr double kDeg = 3.14159265358979323846 / 180;
    const double tanY = std::tan(27.5 * kDeg);
    const double y = 30 * kDeg, p = -5 * kDeg;
    const double right[3] = {std::cos(y), -std::sin(y), 0};
    const double up[3] = {-std::sin(y) * std::sin(p), -std::cos(y) * std::sin(p), std::cos(p)};
    const double forward[3] = {std::sin(y) * std::cos(p), std::cos(y) * std::cos(p), std::sin(p)};
    const double cleanEye[3] = {100, -200, 30};
    const auto matrix = [&](const double eye[3], float m[16]) {
        for (int i = 0; i < 16; ++i) m[i] = 0;
        for (int i = 0; i < 3; ++i) {
            m[i] = static_cast<float>(right[i]);
            m[4 + i] = static_cast<float>(up[i]);
            m[8 + i] = static_cast<float>(-forward[i]);
            m[12 + i] = static_cast<float>(eye[i]);
        }
    };
    const rendering::HudScaleMode modes[] = {rendering::HudScaleMode::Stretch, rendering::HudScaleMode::ShowAll,
                                             rendering::HudScaleMode::NoBorder, rendering::HudScaleMode::FitHeight,
                                             rendering::HudScaleMode::FitWidth};
    const double eyeOffsets[][3] = {{0.3, 0.6, 0.2}, {-0.25, 0.4, 0.5}};
    constexpr double kOut = 8;
    for (const rendering::DrawnPicture& s : shapes) {
        const rendering::PixelRect& pic = s.picture;
        const double w = s.backBufferWidth, h = s.backBufferHeight;
        const double tanX = tanY * pic.width / pic.height;
        CHECK(!hud::FractionsUnsettled(tanX, tanY, w, h).empty());
        const bool full = pic.width == w;
        float cleanM[16];
        matrix(cleanEye, cleanM);
        for (const auto& o : eyeOffsets) {
            double eye[3], target[3], v[3];
            for (int i = 0; i < 3; ++i) {
                eye[i] = cleanEye[i] + o[0] * right[i] + o[1] * up[i] + o[2] * forward[i];
                target[i] = cleanEye[i] + forward[i] * kOut;
                v[i] = target[i] - eye[i];
            }
            float drawnM[16];
            matrix(eye, drawnM);
            const auto dot = [&](const double a[3]) { return v[0] * a[0] + v[1] * a[1] + v[2] * a[2]; };
            const double wantX = pic.x + (1 + dot(right) / dot(forward) / tanX) / 2 * pic.width;
            const double wantY = pic.y + (1 - dot(up) / dot(forward) / tanY) / 2 * pic.height;
            const auto off = [&](const rendering::PixelPoint& px) { return std::hypot(px.x - wantX, px.y - wantY); };
            const auto placed = hud::Place({cleanM, tanX, tanY}, {drawnM, tanX, tanY}, {0.5, 0.5}, kOut);
            CHECK(placed.has_value());
            if (!placed) continue;
            for (const rendering::HudScaleMode mode : modes) {
                const rendering::HudSpace space{16, 9, 0, 0, false, mode};
                const double moved = off(rendering::HudToBackBuffer({placed->x * 16, placed->y * 9}, w, h, space));
                const double left = off(rendering::HudToBackBuffer({8, 4.5}, w, h, space));
                CHECK(left > 5);
                CHECK(moved <= left + 0.01);
                if (full) CHECK(moved < left);
                if (full && mode == rendering::HudScaleMode::Stretch) CHECK(moved < 0.5);
            }
        }
    }
}

void ProfileRefusals() {
    const profile::Profile p = profile::Parse(kMinimal, "minimal");
    CHECK(p.natives.at("MP") == 0x1234abcdu && p.online == std::vector<std::string>{"MP"});
    CHECK(Refused(Without(kMinimal, "[online]\nwhile_true = \"MP\"\n")));
    CHECK(Refused(Without(kMinimal, "enabled = false\n")));
    CHECK(Refused(Without(kMinimal, "class = \"CViewportGame\"\n")));
    std::string wide = kMinimal;
    wide.replace(wide.find("0x1234abcd"), 10, "0x1234abcd00");
    CHECK(Refused(wide));
    // A hash is hex digits and nothing else, and the refusal names the native.
    for (const char* bad : {"0x-1234abc", "0x+1234abc", "0xzz"}) {
        std::string said = "(parsed)";
        try {
            profile::Parse(Changed(kMinimal, "0x1234abcd", bad), "test");
        } catch (const std::exception& e) {
            said = e.what();
        }
        CHECK(said.find("[natives] MP") != std::string::npos);
    }
    // Where the viewport keeps its parts is read from the game's code, never given.
    for (const char* key : {"grc_viewport = 0x10\n", "camera = 0x40\n", "projection = 0x1c0\n", "lens = 0x2b8\n"})
        CHECK(Refused(Changed(kMinimal, "class = \"CViewportGame\"\n", std::string("class = \"CViewportGame\"\n") + key)));
    CHECK(!p.reticle);
    const profile::Profile r = profile::Parse(std::string(kMinimal) + "[reticle]\nline_flags = 0x8e\n", "reticle");
    CHECK(r.reticle && r.reticle->lineFlags == 0x8e && r.reticle->distanceCm == 10000.0);
    CHECK(Refused(std::string(kMinimal) + "[reticle]\ndistance_m = 50\n"));
    CHECK(Refused(std::string(kMinimal) + "[reticle]\nline_flags = 0\n"));
    CHECK(Refused(std::string(kMinimal) + "[reticle]\nline_flags = 7\nflags = 7\n"));

    // Lean collision on names what it hits and the in-vehicle native.
    const std::string lean = Changed(kMinimal, "enabled = false\n", "line_flags = 7\nin_vehicle = \"MP\"\n");
    const profile::Profile l = profile::Parse(lean, "lean");
    CHECK(l.collision.enabled && l.collision.lineFlags == 7 && l.collision.inVehicle == "MP" && l.collision.radiusCm == 15.0);
    CHECK(Refused(Without(lean, "line_flags = 7\n")));
    CHECK(Refused(Without(lean, "in_vehicle = \"MP\"\n")));
    CHECK(Refused(Changed(lean, "in_vehicle = \"MP\"", "in_vehicle = \"XX\"")));
    CHECK(Refused(Without(kMinimal, "[collision]\nenabled = false\n")));

    // First person needs a known native and sound numbers.
    const std::string fp = std::string(kMinimal) +
                           "[first_person]\nbone_position = \"MP\"\nhead_bone = 0x4b5\neye_m = [0.0, 0.08, 0.14]\n"
                           "near_clip_m = 0.1\ndraw_under = [1, 9]\nyield_to = [27]\n";
    const profile::Profile f = profile::Parse(fp, "fp");
    CHECK(f.firstPerson && f.firstPerson->headBone == 0x4b5 && !f.firstPerson->startOn);
    CHECK(f.firstPerson && f.firstPerson->eyeM[1] == 0.08 && f.firstPerson->eyeM[2] == 0.14 && f.firstPerson->nearClipM == 0.1);
    CHECK(f.firstPerson && f.firstPerson->drawUnder == std::vector<std::uint32_t>({1, 9}) &&
          f.firstPerson->yieldTo == std::vector<std::uint32_t>({27}));
    CHECK(Refused(Changed(fp, "bone_position = \"MP\"", "bone_position = \"XX\"")));
    CHECK(Refused(Changed(fp, "eye_m = [0.0, 0.08, 0.14]", "eye_m = [0.0, 0.08]")));
    CHECK(Refused(Changed(fp, "eye_m = [0.0, 0.08, 0.14]", "eye_m = [0.0, 0.08, 0.9]")));
    CHECK(Refused(Changed(fp, "near_clip_m = 0.1", "near_clip_m = 0")));
    // Max Payne 3's first person hands the view back while natives read true, with no camera tree.
    const std::string byNatives = Changed(fp, "draw_under = [1, 9]\nyield_to = [27]\n", "yield_while = [\"MP\"]\n");
    const profile::Profile n = profile::Parse(byNatives, "yield_while");
    CHECK(n.firstPerson && n.firstPerson->yieldWhile == std::vector<std::string>({"MP"}) && n.firstPerson->drawUnder.empty());
    CHECK(Refused(Changed(byNatives, "yield_while = [\"MP\"]", "yield_while = [\"XX\"]")));
    // The gates hold every camera that is not the player's: no natives besides.
    const profile::Profile none = profile::Parse(Changed(byNatives, "yield_while = [\"MP\"]", "yield_while = []"), "none");
    CHECK(none.firstPerson && none.firstPerson->yieldWhile.empty() && none.firstPerson->drawUnder.empty());
    CHECK(Refused(Changed(byNatives, "yield_while = [\"MP\"]\n", "yield_while = [\"MP\"]\nyield_to = [27]\n")));
    // A native a gate already reads: first person would never see it read true.
    const std::string gated = Changed(byNatives, "MP = \"0x1234abcd\"", "MP = \"0x1234abcd\"\nPM = \"0x4321dcba\"") +
                              "\n[[gate]]\nkind = \"while_true\"\npath = \"PM\"\nreason = \"paused\"\n";
    CHECK(!Refused(gated));
    CHECK(Refused(Changed(gated, "path = \"PM\"", "path = \"MP\"")));
    CHECK(Refused(Changed(fp, "yield_to = [27]", "yield_to = [9]")));
    CHECK(Refused(Changed(fp, "draw_under = [1, 9]", "draw_under = []")));
    CHECK(Refused(Changed(fp, "head_bone = 0x4b5", "head_bone = 0")));
    CHECK(Refused(Changed(fp, "[first_person]\n", "[first_person]\nspeed = 2\n")));
    // strafe_task names a class; without it the body is left to the game.
    CHECK(profile::Parse(fp, "fp").firstPerson->strafeTask.empty());
    CHECK(profile::Parse(Changed(fp, "[first_person]\n", "[first_person]\nstrafe_task = \"CTaskSimpleMovePlayer\"\n"), "strafe")
              .firstPerson->strafeTask == "CTaskSimpleMovePlayer");
    CHECK(Refused(Changed(fp, "[first_person]\n", "[first_person]\nstrafe_task = \"\"\n")));
    CHECK(Refused(Changed(fp, "[first_person]\n", "[first_person]\nstrafe_task = \"move task\"\n")));
    CHECK(Refused(Changed(fp, "[first_person]\n", "[first_person]\nstrafe_task = 2\n")));
    // follow_camera names a class too, and needs strafe_task.
    CHECK(profile::Parse(fp, "fp").firstPerson->followCamera.empty());
    CHECK(profile::Parse(Changed(fp, "[first_person]\n", "[first_person]\nstrafe_task = \"T\"\nfollow_camera = \"CCamFollowPed\"\n"), "follow")
              .firstPerson->followCamera == "CCamFollowPed");
    CHECK(Refused(Changed(fp, "[first_person]\n", "[first_person]\nfollow_camera = \"CCamFollowPed\"\n")));
    CHECK(Refused(Changed(fp, "[first_person]\n", "[first_person]\nstrafe_task = \"T\"\nfollow_camera = \"\"\n")));
    CHECK(Refused(Changed(fp, "[first_person]\n", "[first_person]\nstrafe_task = \"T\"\nfollow_camera = \"a camera\"\n")));
    CHECK(Refused(Changed(fp, "[first_person]\n", "[first_person]\nstrafe_task = \"T\"\nfollow_camera = 4\n")));
    // The near plane must sit inside the lean's standoff.
    CHECK(Refused(Changed(fp, "enabled = false\n", "line_flags = 7\nin_vehicle = \"MP\"\nradius_cm = 8\n")));
    CHECK(profile::Parse(Changed(fp, "enabled = false\n", "line_flags = 7\nin_vehicle = \"MP\"\n"), "both").firstPerson);

    // [ads] reads camera types in the camera tree, and only [ads] reads them.
    const profile::Profile sights = profile::Parse(std::string(kMinimal) + "[ads]\naiming = [\"camera_type=27\", \"camera_type=9\"]\n", "ads");
    CHECK(sights.adsCameraTypes == std::vector<std::uint32_t>({27, 9}));
    CHECK(p.adsCameraTypes.empty());
    CHECK(Refused(std::string(kMinimal) + "[ads]\naiming = \"MP\"\n"));
    CHECK(Refused(std::string(kMinimal) + "[ads]\naiming = \"camera_type=256\"\n"));
    CHECK(Refused(std::string(kMinimal) + "[ads]\naiming = \"camera_type=\"\n"));
    CHECK(Refused(std::string(kMinimal) + "[ads]\naiming = \"camera_type=-1\"\n"));
    CHECK(Refused(std::string(kMinimal) + "[ads]\naiming = \"camera_type=0x1b\"\n"));
    CHECK(Refused(std::string(kMinimal) + "[ads]\naiming = \"NOPE\"\n"));
    // Or Max Payne 3's aim camera blend, read through a native, alone.
    const profile::Profile blend = profile::Parse(std::string(kMinimal) + "[ads]\naiming = \"aim_blend=MP\"\n", "blend");
    CHECK(blend.adsAimBlend == "MP" && blend.adsCameraTypes.empty() && p.adsAimBlend.empty());
    CHECK(Refused(std::string(kMinimal) + "[ads]\naiming = \"aim_blend=NOPE\"\n"));
    CHECK(Refused(std::string(kMinimal) + "[ads]\naiming = [\"aim_blend=MP\", \"camera_type=27\"]\n"));
    CHECK(Refused(std::string(kMinimal) + "[[gate]]\nkind = \"while_true\"\npath = \"aim_blend=MP\"\nreason = \"x\"\n"));
    CHECK(!Refused(std::string(kMinimal) + "[[gate]]\nkind = \"while_true\"\npath = \"MP\"\nunless = [\"MP\"]\nreason = \"x\"\n"));
    CHECK(Refused(std::string(kMinimal) + "[[gate]]\nkind = \"while_true\"\npath = \"MP\"\nunless = [\"aim_blend=MP\"]\nreason = \"x\"\n"));
    CHECK(Refused(std::string(kMinimal) + "[[gate]]\nkind = \"while_true\"\npath = \"MP\"\nunless_any = [\"aim_blend=MP\"]\nreason = \"x\"\n"));
    CHECK(Refused(Changed(kMinimal, "while_true = \"MP\"", "while_true = \"aim_blend=MP\"")));
    CHECK(Refused(std::string(kMinimal) + "[[gate]]\nkind = \"while_true\"\npath = \"camera_type=27\"\nreason = \"x\"\n"));
    CHECK(!Refused(std::string(kMinimal) + "[[gate]]\nkind = \"while_true\"\npath = \"MP\"\nreason = \"x\"\n"));
    CHECK(Refused(Changed(kMinimal, "while_true = \"MP\"", "while_true = \"camera_type=27\"")));

    // [absent] light-follow says what the game lacks; no other absent key but ads is read.
    const profile::Profile a = profile::Parse(std::string(kMinimal) + "[absent]\nlight-follow = \"no torch\"\n", "absent");
    CHECK(a.lightAbsent == "no torch");
    CHECK(Refused(std::string(kMinimal) + "[absent]\nlight-follow = \" \"\n"));
    CHECK(Refused(std::string(kMinimal) + "[absent]\nhead = \"none\"\n"));
}

void NativesAreFound() {
    std::vector<std::uint8_t> image(0x400, 0xCC);
    const std::uintptr_t base = 0x400000;
    // Three natives behind one call to 0x300, one behind a call to 0x380.
    const auto reg = [&](std::size_t at, std::uint32_t handler, std::uint32_t hash, std::uint32_t target) {
        image[at] = 0x68;
        Put32(image, at + 1, static_cast<std::uint32_t>(base) + handler);
        image[at + 5] = 0x68;
        Put32(image, at + 6, hash);
        image[at + 10] = 0xE8;
        Put32(image, at + 11, target - static_cast<std::uint32_t>(at + 15));
    };
    reg(0x10, 0x200, 0x11111111, 0x300);
    reg(0x20, 0x210, 0x22222222, 0x300);
    reg(0x30, 0x220, 0x33333333, 0x300);
    reg(0x40, 0x230, 0x44444444, 0x380);
    std::string why;
    const auto table = FindNativesIn(image.data(), image.size(), base, 3, why);
    CHECK(table.has_value());
    if (table) {
        CHECK(table->registrar == base + 0x300 && table->handlers.size() == 3);
        CHECK(table->handlers.at(0x22222222) == base + 0x210);
        CHECK(!table->handlers.count(0x44444444));
    }
    CHECK(!FindNativesIn(image.data(), image.size(), base, 4, why).has_value() && !why.empty());
}

void VtableIsFound() {
    std::vector<std::uint8_t> image(0x200, 0);
    const std::uintptr_t base = 0x400000;
    const char name[] = ".?AVCViewportGame@@";
    std::memcpy(image.data() + 0x48, name, sizeof(name));  // type descriptor at 0x40
    // Complete object locator at 0x100: 0, 0, 0, type descriptor; vtable at 0x184 after its pointer.
    Put32(image, 0x10C, static_cast<std::uint32_t>(base + 0x40));
    Put32(image, 0x180, static_cast<std::uint32_t>(base + 0x100));
    std::string why;
    const auto vt = FindVtable(image.data(), image.size(), base, "CViewportGame", why);
    CHECK(vt && *vt == base + 0x184);
    CHECK(!FindVtable(image.data(), image.size(), base, "CViewport", why).has_value() && !why.empty());
}

// RTTI for CViewportGame deriving from CViewport, laid out as MSVC lays it out,
// and the root class's constructor building a member at +0x10 as it sets its
// vtable. The layout and the offset are this test's own.
void RenderViewportIsFound() {
    std::vector<std::uint8_t> image(0x400, 0);
    const std::uintptr_t base = 0x400000;
    const auto va = [&](std::size_t at) { return static_cast<std::uint32_t>(base + at); };
    const char root[] = ".?AVCViewport@@", game[] = ".?AVCViewportGame@@";
    std::memcpy(image.data() + 0x48, root, sizeof(root));  // type descriptors at 0x40 and 0x80
    std::memcpy(image.data() + 0x88, game, sizeof(game));
    Put32(image, 0xC0, va(0x80));   // base class descriptors: the class itself, then its base
    Put32(image, 0xD0, va(0x40));
    Put32(image, 0xE0, va(0xC0));   // the base class array
    Put32(image, 0xE4, va(0xD0));
    Put32(image, 0xF8, 2);          // class hierarchy descriptor at 0xF0: attributes 0, two classes
    Put32(image, 0xFC, va(0xE0));
    Put32(image, 0x10C, va(0x80));  // CViewportGame's locator at 0x100, its vtable at 0x184
    Put32(image, 0x110, va(0xF0));
    Put32(image, 0x180, va(0x100));
    Put32(image, 0x12C, va(0x40));  // CViewport's locator at 0x120, its vtable at 0x1A4
    Put32(image, 0x1A0, va(0x120));
    const auto ctor = [&](std::size_t at, std::uint8_t member, std::uint32_t vtable) {
        image[at] = 0x8D;  // lea ecx, [edi + member]
        image[at + 1] = 0x4F;
        image[at + 2] = member;
        image[at + 3] = 0xC7;  // mov dword [edi], vtable
        image[at + 4] = 0x07;
        Put32(image, at + 5, vtable);
        image[at + 9] = 0xE8;  // call
    };
    ctor(0x200, 0x10, va(0x1A4));
    std::string why;
    const auto vt = FindVtable(image.data(), image.size(), base, "CViewportGame", why);
    CHECK(vt && *vt == base + 0x184);
    const auto found = vt ? FindRenderViewport(image.data(), image.size(), base, *vt, why) : std::nullopt;
    CHECK(found && *found == 0x10);
    // Another class's vtable is not one of the hierarchy's.
    Put32(image, 0x205, va(0x1C4));
    CHECK(!FindRenderViewport(image.data(), image.size(), base, base + 0x184, why).has_value() && !why.empty());
    Put32(image, 0x205, va(0x1A4));
    // A store through another register than the lea's is not the constructor's.
    image[0x204] = 0x06;
    CHECK(!FindRenderViewport(image.data(), image.size(), base, base + 0x184, why).has_value());
    image[0x204] = 0x07;
    // Nor is a lea into another register than ecx, a member at +0 (the vtable
    // pointer's place) or one at a negative displacement.
    image[0x201] = 0x47;
    CHECK(!FindRenderViewport(image.data(), image.size(), base, base + 0x184, why).has_value());
    image[0x201] = 0x4F;
    for (const std::uint8_t member : std::initializer_list<std::uint8_t>{0x00, 0x90}) {
        image[0x202] = member;
        CHECK(!FindRenderViewport(image.data(), image.size(), base, base + 0x184, why).has_value());
    }
    image[0x202] = 0x10;
    // The derived class's constructor alone is not the root's building its member.
    image[0x205] = 0;
    ctor(0x240, 0x10, va(0x184));
    CHECK(!FindRenderViewport(image.data(), image.size(), base, base + 0x184, why).has_value() &&
          why.find("root") != std::string::npos);
    Put32(image, 0x205, va(0x1A4));
    // The derived class's constructor building the same member agrees.
    ctor(0x240, 0x10, va(0x184));
    CHECK(FindRenderViewport(image.data(), image.size(), base, base + 0x184, why) == std::optional<std::uint32_t>(0x10));
    // One building another member does not.
    ctor(0x240, 0x20, va(0x184));
    CHECK(!FindRenderViewport(image.data(), image.size(), base, base + 0x184, why).has_value());
    ctor(0x240, 0x10, va(0x184));
    // Multiple or virtual inheritance may move the member.
    Put32(image, 0xF4, 1);
    CHECK(!FindRenderViewport(image.data(), image.size(), base, base + 0x184, why).has_value() && !why.empty());
    Put32(image, 0xF4, 0);
    CHECK(FindRenderViewport(image.data(), image.size(), base, base + 0x184, why).has_value());
}

// The integer shape FindCameraSetter takes: the camera's last row copied
// float by float into the viewport at +camera, then lea r, [viewport + camera
// + 0x100]; push r; call. Written out by hand: edx is the camera and ebx the
// viewport here, and nops of this test's own stand between the start and the copy.
std::vector<std::uint8_t> SetterBody(bool interleaved, bool ccInSetup = false, std::uint8_t camera = 0x40) {
    std::vector<std::uint8_t> code = {0x55,              // push ebp
                                      0x8B, 0xEC,        // mov ebp, esp
                                      0x90, 0x90, 0x90}; // nop x3
    // mov eax, [ebp - 0x34]: a 0xCC byte inside the function, before the copy.
    if (ccInSetup) code.insert(code.begin() + 3, {0x8B, 0x45, 0xCC});
    const std::uint8_t rows[] = {0x30, 0x34, 0x38};
    const auto lea = static_cast<std::uint32_t>(camera) + 0x100;
    const auto b0 = static_cast<std::uint8_t>(lea), b1 = static_cast<std::uint8_t>(lea >> 8);
    for (std::uint8_t d : rows) {
        code.insert(code.end(), {0x8B, 0x4A, d});  // mov ecx, [edx + d]
        if (interleaved && d == 0x38) code.insert(code.end(), {0x8D, 0x82, b0, b1, 0x00, 0x00});  // lea eax, [edx + camera + 0x100]
        code.insert(code.end(), {0x89, 0x4B, static_cast<std::uint8_t>(camera + d)});  // mov [ebx + camera + d], ecx
    }
    code.insert(code.end(), {0x8D, 0x83, b0, b1, 0x00, 0x00,  // lea eax, [ebx + camera + 0x100]
                             0x50,                            // push eax
                             0xE8, 0, 0, 0, 0});              // call
    return code;
}

void CameraSetterIsFound() {
    std::vector<std::uint8_t> image(0x400, 0xCC);
    const std::uintptr_t base = 0x400000;
    const auto real = SetterBody(false);
    const auto other = SetterBody(true);  // the two-matrix setter interleaves the lea into the copy
    std::memcpy(image.data() + 0x100, real.data(), real.size());
    std::memcpy(image.data() + 0x200, other.data(), other.size());
    std::string why;
    const auto found = FindCameraSetter(image.data(), image.size(), base, why);
    CHECK(found && found->function == base + 0x100 && found->camera == 0x40);
    std::memcpy(image.data() + 0x300, real.data(), real.size());
    CHECK(!FindCameraSetter(image.data(), image.size(), base, why).has_value() && !why.empty());

    std::vector<std::uint8_t> cc(0x200, 0xCC);
    const auto withCc = SetterBody(false, true);
    std::memcpy(cc.data() + 0x80, withCc.data(), withCc.size());
    const auto start = FindCameraSetter(cc.data(), cc.size(), base, why);
    CHECK(start && start->function == base + 0x80);

    std::vector<std::uint8_t> noPrologue(0x200, 0xCC);
    std::memcpy(noPrologue.data() + 0x80, real.data() + 3, real.size() - 3);
    CHECK(!FindCameraSetter(noPrologue.data(), noPrologue.size(), base, why).has_value());

    // The row's middle float stored through another register is not the copy.
    std::vector<std::uint8_t> split(0x200, 0xCC);
    std::memcpy(split.data() + 0x80, real.data(), real.size());
    split[0x80 + 16] = 0x49;  // mov [ecx + 0x74], ecx
    CHECK(!FindCameraSetter(split.data(), split.size(), base, why).has_value());
    split[0x80 + 16] = 0x43;  // mov [ebx + 0x74], eax: not the register loaded
    CHECK(!FindCameraSetter(split.data(), split.size(), base, why).has_value());
    split[0x80 + 16] = 0x4B;
    split[0x80 + 13] = 0x4B;  // mov ecx, [ebx + 0x34]: loaded from somewhere other than the camera
    CHECK(!FindCameraSetter(split.data(), split.size(), base, why).has_value());
    split[0x80 + 13] = 0x4A;
    split[0x80 + 25] = 0x82;  // lea eax, [edx + 0x140]: off the camera, not the viewport
    CHECK(!FindCameraSetter(split.data(), split.size(), base, why).has_value());
    split[0x80 + 25] = 0x83;
    split[0x80 + 30] = 0x51;  // push ecx: not what the lea made
    CHECK(!FindCameraSetter(split.data(), split.size(), base, why).has_value());
    split[0x80 + 30] = 0x50;
    CHECK(FindCameraSetter(split.data(), split.size(), base, why).has_value());
    // The middle store a row past the others is not one row's copy.
    split[0x80 + 17] = 0x64;
    CHECK(!FindCameraSetter(split.data(), split.size(), base, why).has_value());
    split[0x80 + 17] = 0x74;
    // A store at a negative displacement is not the copy.
    split[0x80 + 17] = 0xF4;
    CHECK(!FindCameraSetter(split.data(), split.size(), base, why).has_value());
    split[0x80 + 17] = 0x74;
    // A 4x4 that is not 0x100 past the copy is not the setter's.
    split[0x80 + 26] = 0x50;
    CHECK(!FindCameraSetter(split.data(), split.size(), base, why).has_value());

    // The camera offset is read from the copy: at +0x30 it is found there, and
    // a copy to an offset that is not a multiple of 16 is not a matrix's.
    for (const auto& [camera, taken] : {std::pair<std::uint8_t, bool>{0x30, true}, {0x00, true}, {0x44, false}}) {
        std::vector<std::uint8_t> at(0x200, 0xCC);
        const auto body = SetterBody(false, false, camera);
        std::memcpy(at.data() + 0x80, body.data(), body.size());
        const auto s = FindCameraSetter(at.data(), at.size(), base, why);
        CHECK(s.has_value() == taken && (!s || (s->function == base + 0x80 && s->camera == camera)));
    }
}

// Writes `code` at `at` in an image of int3, -1 standing for a byte that can be anything (0x5A here).
void Place(std::vector<std::uint8_t>& image, std::size_t at, std::initializer_list<int> code) {
    for (const int b : code) image[at++] = static_cast<std::uint8_t>(b < 0 ? 0x5A : b);
}

// The signature ReticleGetters searches for, written out by instruction. The
// point's offset is this test's own.
const std::initializer_list<int> kReticlePoint = {
    0x8B, 0x0D, -1, -1, -1, -1,          // mov ecx, [root]
    0x6A, 0x00,                          // push 0
    0x6A, 0x09,                          // push 9
    0xE8, -1, -1, -1, -1,                // call find
    0x85, 0xC0,                          // test eax, eax
    0x74, -1,                            // je
    0x8B, 0x90, 0xC0, 0x01, 0x00, 0x00,  // mov edx, [eax + 0x1c0]
    -1, -1, -1, -1, -1, -1,              // six bytes the finder does not read
    0x8B, 0x88, 0xC4, 0x01, 0x00, 0x00}; // mov ecx, [eax + 0x1c4]

void ReticlePointIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    Place(image, 0x100, kReticlePoint);
    std::string why;
    // Nothing calls it yet.
    CHECK(!FindReticlePoint(image.data(), image.size(), base, why).has_value() && !why.empty());
    // One function, opening after int3, calls it twice.
    Place(image, 0x300, {0x55,               // push ebp
                         0x8B, 0xEC,         // mov ebp, esp
                         0x83, 0xEC, 0x40});  // sub esp, 0x40
    image[0x310] = 0xE8;
    Put32(image, 0x311, static_cast<std::uint32_t>(0x100 - (0x310 + 5)));
    image[0x330] = 0xE8;
    Put32(image, 0x331, static_cast<std::uint32_t>(0x100 - (0x330 + 5)));
    const auto found = FindReticlePoint(image.data(), image.size(), base, why);
    CHECK(found && found->function == base + 0x100 && found->pointOffset == 0x1C0 && found->hud == base + 0x300);
    // A call from a function with no frame after it is not put down to it.
    image[0x340] = 0xC3;
    Place(image, 0x350, {0x83, 0xEC, 0x10});  // sub esp, 0x10
    image[0x360] = 0xE8;
    Put32(image, 0x361, static_cast<std::uint32_t>(0x100 - (0x360 + 5)));
    CHECK(!FindReticlePoint(image.data(), image.size(), base, why).has_value() && !why.empty());
    image[0x360] = 0xCC;
    CHECK(FindReticlePoint(image.data(), image.size(), base, why).has_value());
    // Its address kept somewhere is a call nobody can count.
    Put32(image, 0x3F0, static_cast<std::uint32_t>(base + 0x100));
    CHECK(!FindReticlePoint(image.data(), image.size(), base, why).has_value() && !why.empty());
    Put32(image, 0x3F0, 0xCCCCCCCC);
    // A call from a second function might be the shot's.
    Place(image, 0x380, {0x55,               // push ebp
                         0x8B, 0xEC,         // mov ebp, esp
                         0x83, 0xEC, 0x40});  // sub esp, 0x40
    image[0x390] = 0xE8;
    Put32(image, 0x391, static_cast<std::uint32_t>(0x100 - (0x390 + 5)));
    CHECK(!FindReticlePoint(image.data(), image.size(), base, why).has_value() && !why.empty());
    image[0x390] = 0xCC;
    // Another camera kind is another getter.
    image[0x109] = 0x0A;
    CHECK(!FindReticlePoint(image.data(), image.size(), base, why).has_value() && !why.empty());
    image[0x109] = 0x09;
    // y not straight after x is not the point.
    image[0x121] = 0xD0;
    CHECK(!FindReticlePoint(image.data(), image.size(), base, why).has_value());
    image[0x121] = 0xC4;
    // Not where a function starts.
    image[0xFF] = 0x90;
    CHECK(!FindReticlePoint(image.data(), image.size(), base, why).has_value());
    image[0xFF] = 0xCC;
    Place(image, 0x200, kReticlePoint);
    CHECK(!FindReticlePoint(image.data(), image.size(), base, why).has_value());
}

void LineTestIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    // The start FunctionStart looks for, then nops of this test's own.
    Place(image, 0x100, {0x55,                                             // push ebp
                         0x8B, 0xEC,                                       // mov ebp, esp
                         0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90});  // nop x9
    // The signature FindLineTest searches for, written out by instruction.
    Place(image, 0x10C, {0x8B, 0x0D, -1, -1, -1, -1,  // mov ecx, [world]
                         0x6A, 0x00,                  // push 0
                         0xFF, 0x75, 0x1C,            // push [ebp + 0x1c]
                         0x6A, 0x07,                  // push 7
                         0x6A, 0xFF,                  // push -1
                         0x52,                        // push edx
                         0x50});                      // push eax
    std::string why;
    const auto found = FindLineTest(image.data(), image.size(), base, why);
    CHECK(found && *found == base + 0x100);
    // A probe handed another constant than 7 is not the world line test.
    image[0x10C + 12] = 0x03;
    CHECK(!FindLineTest(image.data(), image.size(), base, why).has_value() && !why.empty());
    image[0x10C + 12] = 0x07;
    // A function that does not start with push ebp; mov ebp, esp is not it, and
    // the one before it, which ends in ret, is not taken instead.
    Place(image, 0x40, {0x55,         // push ebp
                        0x8B, 0xEC,   // mov ebp, esp
                        0x90,         // nop
                        0xC3});       // ret
    image[0x100] = 0x53;
    CHECK(!FindLineTest(image.data(), image.size(), base, why).has_value() && !why.empty());
}

void PlayerPedIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    // What FindPlayerPed searches for, written out by instruction: a function
    // that opens with a call and has the run 23 bytes in. The bytes between
    // are this test's own.
    const std::initializer_list<int> body = {
        0xE8, -1, -1, -1, -1,                                                    // call
        -1,   -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,  // 18 bytes the finder does not read
        0x85, 0xC0,                                                              // test eax, eax
        0x7E, -1,                                                                // jle
        0x8B, 0x0D, -1, -1, -1, -1,                                              // mov ecx, [pool]
        0x50,                                                                    // push eax
        0xE8, -1, -1, -1, -1,                                                    // call
        0x85, 0xC0,                                                              // test eax, eax
        0x75, -1,                                                                // jne
        0x6A, 0x00,                                                              // push 0
        0xE8};                                                                   // call
    Place(image, 0x100, body);
    std::string why;
    const auto found = FindPlayerPed(image.data(), image.size(), base, why);
    CHECK(found && *found == base + 0x100);
    // The getter that leaves on a je there is another one.
    image[0x100 + 41] = 0x74;
    CHECK(!FindPlayerPed(image.data(), image.size(), base, why).has_value() && !why.empty());
    image[0x100 + 41] = 0x75;
    // The run 23 bytes into something that does not open with a call is not it.
    image[0x100] = 0x90;
    CHECK(!FindPlayerPed(image.data(), image.size(), base, why).has_value());
    image[0x100] = 0xE8;
    // Nor is it where no function starts 23 bytes before.
    image[0xFF] = 0x90;
    CHECK(!FindPlayerPed(image.data(), image.size(), base, why).has_value());
    image[0xFF] = 0xCC;
    CHECK(FindPlayerPed(image.data(), image.size(), base, why).has_value());
    Place(image, 0x200, body);
    CHECK(!FindPlayerPed(image.data(), image.size(), base, why).has_value() && !why.empty());
}

void HeadLookIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    Place(image, 0x100, {0x55,         // push ebp
                         0x8B, 0xEC});  // mov ebp, esp
    // The three signatures FindHeadLook searches for, written out by instruction;
    // the offsets, addresses and blend time in them are this test's own.
    Place(image, 0x124, {0x8B, 0xF8,                          // mov edi, eax
                         0x85, 0xFF,                          // test edi, edi
                         0x0F, 0x84, -1, -1, -1, -1,          // je
                         0x8B, 0x86, 0xF8, 0x01, 0x00, 0x00,  // mov eax, [esi + 0x1f8]
                         0x85, 0xC0,                          // test eax, eax
                         0x0F, 0x84, -1, -1, -1, -1,          // je
                         0x3B, 0xC7});                        // cmp eax, edi
    Place(image, 0x140, {0xFF, 0x35, 0x00, 0x03, 0x40, 0x00,  // push [0x400300]
                         0xF3, 0x0F, 0x58, -1, -1, -1,        // addss
                         0x68, 0x10, 0x03, 0x40, 0x00,        // push 0x400310
                         0x8D, 0x8F, 0xA0, 0x07, 0x00, 0x00,  // lea ecx, [edi + 0x7a0]
                         0xF3, 0x0F, 0x11, -1, -1, -1,        // movss
                         0xF3, 0x0F, 0x11, -1, -1, -1,        // movss
                         0xE8});                              // call 0x400380
    Put32(image, 0x140 + 36, 0x380 - (0x140 + 40));
    std::string why;
    // No abort of the same look in the function: not this one.
    CHECK(!FindHeadLook(image.data(), image.size(), base, why).has_value() && !why.empty());
    Place(image, 0x180, {0xFF, 0x35, 0x00, 0x03, 0x40, 0x00,  // push [0x400300]
                         0x8D, 0x8F, 0xA0, 0x07, 0x00, 0x00,  // lea ecx, [edi + 0x7a0]
                         0x68, 0x64, 0x00, 0x00, 0x00,        // push 0x64
                         0xE8});                              // call 0x4003a0
    Put32(image, 0x180 + 18, 0x3A0 - (0x180 + 22));
    const auto found = FindHeadLook(image.data(), image.size(), base, why);
    CHECK(found && found->function == base + 0x100 && found->hash == base + 0x300 && found->name == base + 0x310 &&
          found->ik == 0x7A0 && found->look == base + 0x380 && found->abort == base + 0x3A0 && found->target == 0x1F8);
    // The nearest start before the call is the function's.
    Place(image, 0x120, {0x55,         // push ebp
                         0x8B, 0xEC});  // mov ebp, esp
    const auto nearer = FindHeadLook(image.data(), image.size(), base, why);
    CHECK(nearer && nearer->function == base + 0x120);
    // An abort of another look id does not count.
    image[0x182] = 0x04;
    CHECK(!FindHeadLook(image.data(), image.size(), base, why).has_value());
    image[0x182] = 0x00;
    // Nor does one past the function's end.
    image[0x170] = 0xC3;
    CHECK(!FindHeadLook(image.data(), image.size(), base, why).has_value());
    image[0x170] = 0xCC;
    // Without the check of the camera's target it is not this function.
    image[0x124 + 11] = 0x87;
    CHECK(!FindHeadLook(image.data(), image.size(), base, why).has_value());
    image[0x124 + 11] = 0x86;
    // The ik manager taken from another register than the ped's is not this call.
    image[0x140 + 18] = 0x8E;
    CHECK(!FindHeadLook(image.data(), image.size(), base, why).has_value());
    image[0x140 + 18] = 0x8F;
    CHECK(FindHeadLook(image.data(), image.size(), base, why).has_value());
    // A look call outside the image is not this one.
    Put32(image, 0x140 + 36, 0x10000);
    CHECK(!FindHeadLook(image.data(), image.size(), base, why).has_value() && !why.empty());
}

void Code(std::vector<std::uint8_t>& out, std::initializer_list<std::uint8_t> bytes) { out.insert(out.end(), bytes); }

void Code32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

// The render viewport's perspective setter as FindPerspective takes it, at 0x100 in an image of
// int3: GTA IV's opening (pushed) or Max Payne 3's, storing its four float
// arguments at the lens on, then the flag, the call to the rebuild at 0x200
// and ret 0x10. The rebuild writes the five perspective entries of the
// projection, each through edi by one of the store forms the finder reads, and
// returns. The lens, the projection and the flag's offset are this test's own.
std::vector<std::uint8_t> PerspectiveImage(bool pushed, std::uint32_t lens, std::uint32_t projection) {
    std::vector<std::uint8_t> image(0x400, 0xCC);
    std::vector<std::uint8_t> f;
    if (pushed) Code(f, {0x51});  // push ecx
    for (std::uint32_t k = 0; k < 4; ++k) {
        Code(f, {0xF3, 0x0F, 0x10, 0x44, 0x24, static_cast<std::uint8_t>((pushed ? 8 : 4) + 4 * k)});  // movss xmm0, [esp + a]
        Code(f, {0xF3, 0x0F, 0x11, 0x81});                                                            // movss [ecx + lens + 4k], xmm0
        Code32(f, lens + 4 * k);
    }
    Code(f, {0xC6, 0x81, 0x00, 0x03, 0x00, 0x00, 0x01});  // mov byte [ecx + 0x300], 1
    const std::size_t call = 0x100 + f.size();
    Code(f, {0xE8});
    Code32(f, static_cast<std::uint32_t>(0x200 - (call + 5)));  // call 0x200
    if (pushed) Code(f, {0x59});                                // pop ecx
    Code(f, {0xC2, 0x10, 0x00});                                // ret 0x10
    std::memcpy(image.data() + 0x100, f.data(), f.size());

    std::vector<std::uint8_t> r;
    Code(r, {0x57, 0x8B, 0xF9});  // push edi; mov edi, ecx
    Code(r, {0xF3, 0x0F, 0x11, 0x87});
    Code32(r, projection);  // movss [edi + p], xmm0
    Code(r, {0xF3, 0x0F, 0x11, 0x8F});
    Code32(r, projection + 0x14);  // movss [edi + p + 0x14], xmm1
    Code(r, {0x89, 0x87});
    Code32(r, projection + 0x28);  // mov [edi + p + 0x28], eax
    Code(r, {0xC7, 0x87});
    Code32(r, projection + 0x2c);
    Code32(r, 0xBF800000);  // mov dword [edi + p + 0x2c], -1.0
    Code(r, {0xD9, 0x9F});
    Code32(r, projection + 0x38);  // fstp dword [edi + p + 0x38]
    Code(r, {0x5F, 0xC3});         // pop edi; ret
    std::memcpy(image.data() + 0x200, r.data(), r.size());
    return image;
}

void PerspectiveIsFound() {
    const std::uintptr_t base = 0x400000;
    std::string why;
    for (const bool pushed : {true, false}) {
        auto image = PerspectiveImage(pushed, 0x1d0, 0x150);
        const auto found = FindPerspective(image.data(), image.size(), base, why);
        CHECK(found && found->function == base + 0x100 && found->lens == 0x1d0 && found->projection == 0x150);
        const std::size_t first = pushed ? 1 : 0;
        // The first float taken from another argument is not this shape.
        image[0x100 + first + 5] += 4;
        CHECK(!FindPerspective(image.data(), image.size(), base, why).has_value() && !why.empty());
        image[0x100 + first + 5] -= 4;
        // Nor is a third store off the lens.
        image[0x100 + first + 28 + 10] += 4;
        CHECK(!FindPerspective(image.data(), image.size(), base, why).has_value());
        image[0x100 + first + 28 + 10] -= 4;
        // Nor one that returns taking another count of bytes off the stack.
        image[0x100 + first + 56 + 12 + first + 1] = 0x0C;
        CHECK(!FindPerspective(image.data(), image.size(), base, why).has_value());
        image[0x100 + first + 56 + 12 + first + 1] = 0x10;
        // Nor one that does not start after int3 padding.
        image[0xFF] = 0x90;
        CHECK(!FindPerspective(image.data(), image.size(), base, why).has_value());
        image[0xFF] = 0xCC;
        CHECK(FindPerspective(image.data(), image.size(), base, why).has_value());
        // What follows the rebuild's ret is another function's: a second set of
        // entries there is not read.
        {
            auto after = image;
            std::size_t at = 0x280;
            for (const std::uint32_t o : {0x00u, 0x14u, 0x28u, 0x2cu, 0x38u}) {
                after[at] = 0x89;  // mov [edi + 0x250 + o], eax
                after[at + 1] = 0x87;
                Put32(after, at + 2, 0x250 + o);
                at += 6;
            }
            const auto one = FindPerspective(after.data(), after.size(), base, why);
            CHECK(one && one->projection == 0x150);
        }
        // Entries written through two registers are not one projection's.
        image[0x200 + 3 + 8 + 3] = 0x8E;  // movss [esi + p + 0x14], xmm1
        CHECK(!FindPerspective(image.data(), image.size(), base, why).has_value());
        image[0x200 + 3 + 8 + 3] = 0x8F;
        // A rebuild missing one entry writes no projection.
        image[0x200 + 3 + 8 + 8 + 2] += 4;  // the store to +0x28 moved to +0x2c
        CHECK(!FindPerspective(image.data(), image.size(), base, why).has_value() &&
              why.find("perspective entries") != std::string::npos);
        image[0x200 + 3 + 8 + 8 + 2] -= 4;
        // A projection that is not 16-byte aligned is not a matrix's.
        auto odd = PerspectiveImage(pushed, 0x1d0, 0x154);
        CHECK(!FindPerspective(odd.data(), odd.size(), base, why).has_value());
        // Two functions of the shape: neither is taken.
        image.resize(0x500, 0xCC);
        std::memcpy(image.data() + 0x300, image.data() + 0x100, 0x80);
        std::memcpy(image.data() + 0x400, image.data() + 0x200, 0x80);
        CHECK(!FindPerspective(image.data(), image.size(), base, why).has_value() && why.find("2") != std::string::npos);
    }
}

void CameraTreeIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    Place(image, 0x100, kReticlePoint);
    Put32(image, 0x102, static_cast<std::uint32_t>(base + 0x3F0));
    Put32(image, 0x10B, static_cast<std::uint32_t>(0x380 - (0x10A + 5)));
    std::string why;
    const auto tree = FindCameraTree(image.data(), image.size(), base, why);
    CHECK(tree && tree->root == base + 0x3F0 && tree->find == base + 0x380);
    // The root kept outside the image is not the game's.
    Put32(image, 0x102, 0x10);
    CHECK(!FindCameraTree(image.data(), image.size(), base, why).has_value() && !why.empty());
    Put32(image, 0x102, static_cast<std::uint32_t>(base + 0x3F0));
    Place(image, 0x200, kReticlePoint);
    CHECK(!FindCameraTree(image.data(), image.size(), base, why).has_value() && !why.empty());
}

void BoneMatrixIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    // The handler.
    Place(image, 0x100, {0xFF, 0x74, 0x24, 0x04,        // push [esp + 4]
                         0x68, 0x00, 0x02, 0x40, 0x00,  // push 0x400200
                         0xE8, -1, -1, -1, -1,          // call 0x400380
                         0x83, 0xC4, 0x08,              // add esp, 8
                         0xC3});                        // ret
    // impl: nops of this test's own, then the call FindBoneMatrix reads.
    Place(image, 0x200, {0x90, 0x90, 0x90, 0x90, 0x90, 0x90});  // nop x6
    Place(image, 0x258, {0xFF, 0x75, 0x0C,         // push [ebp + 0xc]
                         0x8D, 0x4C, 0x24, 0x44,   // lea ecx, [esp + 0x44]
                         0x51,                     // push ecx
                         0x8B, 0xC8,               // mov ecx, eax
                         0xE8});                   // call 0x400300
    Put32(image, 0x258 + 11, static_cast<std::uint32_t>(0x300 - (0x258 + 15)));
    std::string why;
    const auto found = FindBoneMatrix(image.data(), image.size(), base, base + 0x100, why);
    CHECK(found && *found == base + 0x300);
    // A handler of another shape is not this native's.
    CHECK(!FindBoneMatrix(image.data(), image.size(), base, base + 0x200, why).has_value() && !why.empty());
    // Two such calls: the getter cannot be told.
    Place(image, 0x268, {0xFF, 0x75, 0x0C,         // push [ebp + 0xc]
                         0x8D, 0x4C, 0x24, 0x44,   // lea ecx, [esp + 0x44]
                         0x51,                     // push ecx
                         0x8B, 0xC8,               // mov ecx, eax
                         0xE8});                   // call
    CHECK(!FindBoneMatrix(image.data(), image.size(), base, base + 0x100, why).has_value() && !why.empty());
    // A handler outside the image.
    CHECK(!FindBoneMatrix(image.data(), image.size(), base, base + 0x1000, why).has_value());
}

void EntityMatrixIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    // The getter: a ped with no skeleton copies its own matrix (GTA IV's 1.2.0.59 shape).
    Place(image, 0x100, {0x57,                    // push edi
                         0x8B, 0xF9});            // mov edi, ecx
    Place(image, 0x1D0, {0x8B, 0x57, 0x20,        // mov edx, [edi + 0x20]
                         0x8B, 0x4C, 0x24, 0x08,  // mov ecx, [esp + 8]
                         0x8B, 0x02});            // mov eax, [edx]
    std::string why;
    const auto found = FindEntityMatrix(image.data(), image.size(), base, base + 0x100, why);
    CHECK(found && *found == 0x20);
    // A copy that does not read the matrix it loaded is not this one.
    image[0x1D8] = 0x01;
    CHECK(!FindEntityMatrix(image.data(), image.size(), base, base + 0x100, why).has_value() && !why.empty());
    image[0x1D8] = 0x02;
    // Two such copies: which is the ped's is not known.
    Place(image, 0x1E0, {0x8B, 0x57, 0x24, 0x8B, 0x4C, 0x24, 0x08, 0x8B, 0x02});
    CHECK(!FindEntityMatrix(image.data(), image.size(), base, base + 0x100, why).has_value() && !why.empty());
    // From a getter at 0x60 the second copy lies past its first 0x180 bytes, so only the first is read.
    CHECK(FindEntityMatrix(image.data(), image.size(), base, base + 0x60, why) == 0x20u);
    // A getter outside the image.
    CHECK(!FindEntityMatrix(image.data(), image.size(), base, base + 0x3F0, why).has_value() && !why.empty());
}

// The move task's update, strafe and the three things strafe calls, laid out
// by instruction. Every offset is this test's own.
void PlaceMoveTask(std::vector<std::uint8_t>& image, std::uintptr_t base) {
    const auto call = [&](std::size_t at, std::size_t to) {
        image[at] = 0xE8;
        Put32(image, at + 1, static_cast<std::uint32_t>(to - (at + 5)));
    };
    // A vtable of three slots: two functions that are not the update, then the update.
    Put32(image, 0x100, static_cast<std::uint32_t>(base + 0x900));
    Put32(image, 0x104, static_cast<std::uint32_t>(base + 0x980));
    Put32(image, 0x108, static_cast<std::uint32_t>(base + 0x200));
    Put32(image, 0x10C, 0);
    Place(image, 0x900, {0xC3});
    Place(image, 0x980, {0xC3});
    // update: two pushes, then the two ways to move.
    Place(image, 0x200, {0x53,     // push ebx
                         0x56});   // push esi
    Place(image, 0x210, {0x80, 0x7B, 0x31, 0x00,   // cmp byte [ebx + 0x31], 0
                         0x75, 0x04,               // jne
                         0xC6, 0x43, 0x30, 0x00,   // mov byte [ebx + 0x30], 0
                         0x80, 0x7B, 0x30, 0x00,   // cmp byte [ebx + 0x30], 0
                         0xC6, 0x43, 0x31, 0x00,   // mov byte [ebx + 0x31], 0
                         0x56,                     // push esi
                         0x8B, 0xCB,               // mov ecx, ebx
                         0x74, 0x07,               // je
                         0xE8, -1, -1, -1, -1,     // call strafe
                         0xEB, 0x05,               // jmp
                         0xE8, -1, -1, -1, -1});   // call walk
    call(0x210 + 23, 0x300);
    call(0x210 + 30, 0xA00);
    Place(image, 0xA00, {0xC2, 0x04, 0x00});  // ret 4
    // strafe
    Place(image, 0x300, {0x55,         // push ebp
                         0x8B, 0xEC,   // mov ebp, esp
                         0x6A, 0x01,   // push 1
                         0x8B, 0xCF}); // mov ecx, edi
    call(0x307, 0x700);                // call thunk
    // thunk
    Place(image, 0x700, {0x8B, 0x89, 0xA0, 0x05, 0x00, 0x00,   // mov ecx, [ecx + 0x5a0]
                         0xE9, 0x00, 0x00, 0x00, 0x00});       // jmp set
    Put32(image, 0x707, static_cast<std::uint32_t>(0x7E0 - 0x70B));
    // set
    Place(image, 0x7E0, {0x8A, 0x44, 0x24, 0x04,   // mov al, [esp + 4]
                         0x8B, 0x51, 0x30,         // mov edx, [ecx + 0x30]
                         0x84, 0xC0,               // test al, al
                         0x74, 0x27,               // je
                         0xF6, 0xC2, 0x02});       // test dl, 2
    Place(image, 0x380, {0x8B, 0x47, 0x14,                  // mov eax, [edi + 0x14]
                         0xF3, 0x0F, 0x10, 0x5C, 0x24, 0x24,  // movss xmm3, [esp + 0x24]
                         0xF3, 0x0F, 0x10, 0x00,            // movss xmm0, [eax]
                         0xF3, 0x0F, 0x59, 0x44, 0x24, 0x20});  // mulss xmm0, [esp + 0x20]
    // a call to the desired heading setter
    call(0x340, 0x740);
    Place(image, 0x740, {0xF3, 0x0F, 0x10, 0x44, 0x24, 0x04,         // movss xmm0, [esp + 4]
                         0xF3, 0x0F, 0x11, 0x81, 0xC4, 0x05, 0x00, 0x00,  // movss [ecx + 0x5c4], xmm0
                         0xC2, 0x04, 0x00});                          // ret 4
    call(0x400, 0x780);  // call ratios
    Place(image, 0x410, {0x0F, 0x51, 0xC0,               // sqrtps xmm0, xmm0
                         0x0F, 0x2F, 0xC8,               // comiss xmm1, xmm0
                         0xF3, 0x0F, 0x11, 0x40, 0x28,   // movss [eax + 0x28], xmm0
                         0xC2, 0x04, 0x00});             // ret 4
    // ratios
    Place(image, 0x780, {0xF3, 0x0F, 0x10, 0x44, 0x24, 0x08,   // movss xmm0, [esp + 8]
                         0x8B, 0x01,                           // mov eax, [ecx]
                         0xF3, 0x0F, 0x11, 0x41, 0x1C,         // movss [ecx + 0x1c], xmm0
                         0xF3, 0x0F, 0x10, 0x44, 0x24, 0x04,   // movss xmm0, [esp + 4]
                         0xF3, 0x0F, 0x11, 0x41, 0x20,         // movss [ecx + 0x20], xmm0
                         0xFF, 0x50, 0x4C,                     // call [eax + 0x4c]
                         0xC2, 0x0C, 0x00});                   // ret 0xc
}

void MoveTaskIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x1200, 0xCC);
    PlaceMoveTask(image, base);
    std::string why;
    const auto found = FindMoveTask(image.data(), image.size(), base, base + 0x100, why);
    CHECK(found.has_value());
    if (found) {
        CHECK(found->update == base + 0x200 && found->strafes == 0x30 && found->asked == 0x31 && found->ratio == 0x28);
        CHECK(found->setStrafing == base + 0x700 && found->blender == 0x5a0 && found->aside == 0x1c && found->ahead == 0x20);
        CHECK(found->desiredHeading == 0x5c4 && found->flags == 0x30 && found->strafing == 0x02 && found->matrix == 0x14);
    }
    // A second slot with the update's shape: which one moves the player cannot be told.
    std::vector<std::uint8_t> two = image;
    Put32(two, 0x104, static_cast<std::uint32_t>(base + 0x200));
    CHECK(!FindMoveTask(two.data(), two.size(), base, base + 0x100, why).has_value() && !why.empty());
    // No slot has it.
    std::vector<std::uint8_t> none = image;
    none[0x210] = 0x90;
    CHECK(!FindMoveTask(none.data(), none.size(), base, base + 0x100, why).has_value());
    // The strafe without its heading setter, and with a second setter that writes another field.
    std::vector<std::uint8_t> noHeading = image;
    noHeading[0x740] = 0x90;
    CHECK(!FindMoveTask(noHeading.data(), noHeading.size(), base, base + 0x100, why).has_value());
    std::vector<std::uint8_t> twoHeadings = image;
    Place(twoHeadings, 0x7C0, {0xF3, 0x0F, 0x10, 0x44, 0x24, 0x04,         // movss xmm0, [esp + 4]
                               0xF3, 0x0F, 0x11, 0x81, 0xC8, 0x05, 0x00, 0x00,  // movss [ecx + 0x5c8], xmm0
                               0xC2, 0x04, 0x00});                          // ret 4
    twoHeadings[0x350] = 0xE8;
    Put32(twoHeadings, 0x351, static_cast<std::uint32_t>(0x7C0 - 0x355));
    CHECK(!FindMoveTask(twoHeadings.data(), twoHeadings.size(), base, base + 0x100, why).has_value());
    // The setter tests no bit, or the flags or the matrix lie at an offset a signed byte cannot hold.
    std::vector<std::uint8_t> noBit = image;
    noBit[0x7E0 + 13] = 0x00;
    CHECK(!FindMoveTask(noBit.data(), noBit.size(), base, base + 0x100, why).has_value());
    std::vector<std::uint8_t> farFlags = image;
    farFlags[0x7E0 + 6] = 0x90;
    CHECK(!FindMoveTask(farFlags.data(), farFlags.size(), base, base + 0x100, why).has_value());
    std::vector<std::uint8_t> farMatrix = image;
    farMatrix[0x382] = 0x90;
    CHECK(!FindMoveTask(farMatrix.data(), farMatrix.size(), base, base + 0x100, why).has_value());
    // The setter behind the thunk has another shape, or the ped's matrix is not read.
    std::vector<std::uint8_t> noSetter = image;
    noSetter[0x7E0 + 11] = 0x90;
    CHECK(!FindMoveTask(noSetter.data(), noSetter.size(), base, base + 0x100, why).has_value());
    std::vector<std::uint8_t> noMatrix = image;
    noMatrix[0x380] = 0x90;
    CHECK(!FindMoveTask(noMatrix.data(), noMatrix.size(), base, base + 0x100, why).has_value());
    // The strafe ends before its ratios: a ret an int3 follows.
    std::vector<std::uint8_t> shortStrafe = image;
    shortStrafe[0x3F0] = 0xC3;
    CHECK(!FindMoveTask(shortStrafe.data(), shortStrafe.size(), base, base + 0x100, why).has_value());
    // The thunk is not one, or the ratios are not handed over as expected.
    std::vector<std::uint8_t> noThunk = image;
    noThunk[0x706] = 0x90;
    CHECK(!FindMoveTask(noThunk.data(), noThunk.size(), base, base + 0x100, why).has_value());
    std::vector<std::uint8_t> noRatios = image;
    noRatios[0x780 + 24] = 0x90;
    CHECK(!FindMoveTask(noRatios.data(), noRatios.size(), base, base + 0x100, why).has_value());
    // A vtable outside the image.
    CHECK(!FindMoveTask(image.data(), image.size(), base, base + 0x2000, why).has_value());
}

void SprintIsOnlyStraightAhead() {
    CHECK(body::SprintsAhead(3.0f, 2.0f, 0.0f));
    CHECK(body::SprintsAhead(3.0f, 2.0f, -0.9f));
    CHECK(!body::SprintsAhead(3.0f, 2.0f, 2.0f));   // ahead and aside together
    CHECK(!body::SprintsAhead(3.0f, 0.0f, 2.0f));   // sideways
    CHECK(!body::SprintsAhead(3.0f, -2.0f, 0.0f));  // backwards
    CHECK(!body::SprintsAhead(2.0f, 2.0f, 0.0f));   // a run
    CHECK(body::KeepsSprinting(3.0f, 0.0f) && body::KeepsSprinting(3.0f, -0.5f));
    CHECK(!body::KeepsSprinting(3.0f, 0.6f) && !body::KeepsSprinting(2.0f, 0.0f) && !body::KeepsSprinting(0.0f, 0.0f));
}

// The follow camera's vtable and update, laid out by instruction. The offset is this test's own.
void PlaceFollowCamera(std::vector<std::uint8_t>& image, std::uintptr_t base, std::size_t at) {
    // Three slots: one function twice, then the update. What follows is not code.
    Put32(image, 0x100, static_cast<std::uint32_t>(base + 0x900));
    Put32(image, 0x104, static_cast<std::uint32_t>(base + 0x900));
    Put32(image, 0x108, static_cast<std::uint32_t>(base + 0x200));
    Put32(image, 0x10C, 0x3f800000);
    Place(image, 0x900, {0xC3});
    Place(image, 0x200, {0x56,         // push esi
                         0x8B, 0xF1}); // mov esi, ecx
    Place(image, at, {0xF3, 0x0F, 0x5C, 0x86, 0x58, 0x01, 0x00, 0x00,         // subss xmm0, [esi + 0x158]
                      0xF3, 0x0F, 0x10, 0x94, 0x24, 0x80, 0x00, 0x00, 0x00,   // movss xmm2, [esp + 0x80]
                      0xF3, 0x0F, 0x10, 0x8C, 0x24, 0x84, 0x00, 0x00, 0x00,   // movss xmm1, [esp + 0x84]
                      0xF3, 0x0F, 0x5C, 0x96, 0x50, 0x01, 0x00, 0x00,         // subss xmm2, [esi + 0x150]
                      0xF3, 0x0F, 0x5C, 0x8E, 0x54, 0x01, 0x00, 0x00,         // subss xmm1, [esi + 0x154]
                      0x90,                                                   // nop
                      0xC3});                                                 // ret
}

void FollowCameraIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x1200, 0xCC);
    PlaceFollowCamera(image, base, 0x230);
    std::string why;
    const auto found = FindFollowCamera(image.data(), image.size(), base, base + 0x100, why);
    CHECK(found && found->update == base + 0x200 && found->position == 0x150);
    // The three floats are not one after the other.
    std::vector<std::uint8_t> apart = image;
    apart[0x230 + 38] = 0x5C;
    CHECK(!FindFollowCamera(apart.data(), apart.size(), base, base + 0x100, why).has_value() && !why.empty());
    // The update fills a second slot as well: it is still the one function.
    std::vector<std::uint8_t> twice = image;
    Put32(twice, 0x104, static_cast<std::uint32_t>(base + 0x200));
    const auto again = FindFollowCamera(twice.data(), twice.size(), base, base + 0x100, why);
    CHECK(again && again->update == base + 0x200);
    // The next class's vtable follows this one's, and a function of that class has the shape too: the
    // walk ends at the locator before it.
    std::vector<std::uint8_t> next = image;
    Put32(next, 0x10C, static_cast<std::uint32_t>(base + 0x140));
    Put32(next, 0x110, static_cast<std::uint32_t>(base + 0xA00));
    Put32(next, 0x140, 0);
    Put32(next, 0x14C, static_cast<std::uint32_t>(base + 0x160));
    Place(next, 0x168, {'.', '?', 'A', 'V'});
    for (std::size_t i = 0; i < 44; ++i) next[0xA00 + i] = image[0x230 + i];
    const auto first = FindFollowCamera(next.data(), next.size(), base, base + 0x100, why);
    CHECK(first && first->update == base + 0x200);
    // The function with the shape takes an argument (ret 4): it is not the update.
    std::vector<std::uint8_t> argument = image;
    Place(argument, 0x230 + 43, {0xC2, 0x04, 0x00});  // ret 4
    CHECK(!FindFollowCamera(argument.data(), argument.size(), base, base + 0x100, why).has_value());
    // The function runs into another of the vtable's with no ret of its own before it.
    std::vector<std::uint8_t> runsOn = image;
    runsOn[0x230 + 43] = 0x90;
    Put32(runsOn, 0x100, static_cast<std::uint32_t>(base + 0x230 + 44));
    Put32(runsOn, 0x104, static_cast<std::uint32_t>(base + 0x230 + 44));
    Place(runsOn, 0x230 + 44, {0xC3});
    CHECK(!FindFollowCamera(runsOn.data(), runsOn.size(), base, base + 0x100, why).has_value());
    // Two functions of the vtable have the shape.
    std::vector<std::uint8_t> two = image;
    Place(two, 0x900, {0x56,         // push esi
                       0x8B, 0xF1});  // mov esi, ecx
    for (std::size_t i = 0; i < 44; ++i) two[0x910 + i] = image[0x230 + i];
    CHECK(!FindFollowCamera(two.data(), two.size(), base, base + 0x100, why).has_value());
    // The shape lies past the function's end.
    std::vector<std::uint8_t> past = image;
    past[0x210] = 0xC3;
    CHECK(!FindFollowCamera(past.data(), past.size(), base, base + 0x100, why).has_value());
    // A vtable outside the image.
    CHECK(!FindFollowCamera(image.data(), image.size(), base, base + 0x2000, why).has_value());
}

// A stand-in move task, ped and blender for the hold, laid out with offsets of this test's own.
struct FakeMove {
    static constexpr MoveTask kLayout{0, 0x30, 0x31, 0x28, 0, 0x10, 0x30, 0x02, 0x14, 0x1c, 0x20, 0x44};
    std::uint8_t task[0x40] = {};
    std::uint8_t ped[0x60] = {};
    std::uint8_t blender[0x40] = {};
    float matrix[16] = {};
    FakeMove() {
        const std::uintptr_t b = reinterpret_cast<std::uintptr_t>(blender), m = reinterpret_cast<std::uintptr_t>(matrix);
        std::memcpy(ped + 0x10, &b, sizeof(b));
        std::memcpy(ped + 0x14, &m, sizeof(m));
    }
    float Desired() const {
        float v;
        std::memcpy(&v, ped + kLayout.desiredHeading, 4);
        return v;
    }
    bool Strafing() const { return (blender[0x30] & 0x02) != 0; }
};
std::uint8_t* BlenderOf(void* ped) {
    std::uintptr_t blender;
    std::memcpy(&blender, static_cast<std::uint8_t*>(ped) + 0x10, sizeof(blender));
    return reinterpret_cast<std::uint8_t*>(blender);
}
int g_strafingSet = 0, g_strafingCleared = 0, g_strafed = 0, g_walked = 0;
// What the stick asks for in the stand-in game's update, and the heading its walk turns the ped to.
float g_stickRatio = 0.0f, g_stickAhead = 0.0f, g_stickAside = 0.0f, g_walkHeading = 0.0f;
void __fastcall FakeSetStrafing(void* ped, void*, int on) {
    ++(on ? g_strafingSet : g_strafingCleared);
    std::uint8_t& flags = BlenderOf(ped)[0x30];
    flags = static_cast<std::uint8_t>(on ? flags | 0x02 : flags & ~0x02);
}
bool g_updateReturnsEarly = false;
// Run inside the stand-in game's update, before it moves the player.
std::function<void()> g_duringUpdate;
// As the game's: the strafe turns the blender's strafing on, the walk leaves it as it is.
bool __fastcall FakeUpdate(void* task, void*, void* ped) {
    if (g_updateReturnsEarly) return true;
    if (g_duringUpdate) g_duringUpdate();
    auto* t = static_cast<std::uint8_t*>(task);
    auto* p = static_cast<std::uint8_t*>(ped);
    if (!t[0x31]) t[0x30] = 0;
    const bool strafes = t[0x30] != 0;
    t[0x31] = 0;
    ++(strafes ? g_strafed : g_walked);
    std::memcpy(t + 0x28, &g_stickRatio, 4);
    std::uint8_t* b = BlenderOf(ped);
    if (strafes) b[0x30] |= 0x02;
    const float aside = strafes ? g_stickAside : 0.0f, ahead = strafes ? g_stickAhead : g_stickRatio;
    std::memcpy(b + 0x1c, &aside, 4);
    std::memcpy(b + 0x20, &ahead, 4);
    if (!strafes && g_stickRatio > 0.0f) std::memcpy(p + 0x44, &g_walkHeading, 4);
    return false;
}
MoveTask FakeLayout() {
    MoveTask layout = FakeMove::kLayout;
    layout.setStrafing = reinterpret_cast<std::uintptr_t>(&FakeSetStrafing);
    return layout;
}

void HoldStrafesThePlayerAlongTheView() {
    FakeMove m;
    std::optional<float> view;
    body::Hold hold(FakeLayout(), [&view] { return view; }, [] { return 0.0; });
    g_strafingSet = g_strafingCleared = g_strafed = g_walked = 0;
    g_stickRatio = 1.0f, g_stickAhead = 0.0f, g_stickAside = -1.0f, g_walkHeading = 2.0f;

    // The eye is not drawn: the game's own walk, the heading the game's.
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(g_walked == 1 && g_strafed == 0 && m.Desired() == 2.0f && !m.Strafing());
    // Drawn: the task strafes and the ped turns to the view.
    view = 0.5f;
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(g_strafed == 1 && m.Desired() == 0.5f && m.Strafing());
    // Another ped's task is never touched.
    FakeMove other;
    hold.Run(other.task, other.ped, false, &FakeUpdate);
    CHECK(g_walked == 2 && other.Desired() == 2.0f && !other.Strafing());
    // The game asks for the strafe itself (the player aims): it runs untouched, heading and all,
    // and the blender's strafing is left on for it.
    m.task[0x30] = m.task[0x31] = 1;
    const float aimed = 1.25f;
    std::memcpy(m.ped + 0x44, &aimed, 4);
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(g_strafed == 2 && m.Desired() == 1.25f && g_strafingCleared == 0 && m.Strafing());
    // The game's aim ends and the game turns its strafing off. Its walk is asked for (asked, not
    // strafes): the hold strafes over it.
    FakeSetStrafing(m.ped, nullptr, 0);
    m.task[0x30] = 0;
    m.task[0x31] = 1;
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(g_strafed == 3 && m.Desired() == 0.5f && m.Strafing());
    // A sprint straight ahead: strafing is let go once, and from the next update the game's walk runs
    // him, still turned to the view.
    g_stickRatio = 3.0f, g_stickAhead = 2.0f, g_stickAside = 0.0f, g_walkHeading = 0.6f;
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(g_strafed == 4 && g_strafingCleared == 2 && !m.Strafing());
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    // Another ped's update in between does not end the sprint.
    hold.Run(other.task, other.ped, false, &FakeUpdate);
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(g_strafed == 4 && g_walked == 5 && g_strafingCleared == 2 && m.Desired() == 0.5f);
    // The stick swings to the side with the sprint still held: one walk update sees it, then the strafe is back.
    g_walkHeading = 0.5f + 1.5f;
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(g_walked == 6 && m.Desired() == 0.5f);
    g_stickAhead = 0.0f, g_stickAside = 2.0f;
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(g_strafed == 5 && g_strafingCleared == 2 && m.Strafing());
    // An update that returns before it moves the player (it leaves `asked` alone) changes nothing.
    g_updateReturnsEarly = true;
    const float before = 0.25f;
    std::memcpy(m.ped + 0x44, &before, 4);
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(m.task[0x30] == 1 && m.task[0x31] == 0 && m.Desired() == 0.25f && g_strafed == 5 && g_walked == 6);
    g_updateReturnsEarly = false;
    // The eye is no longer drawn: the blender's strafing is turned off once and the walk is the game's.
    view.reset();
    g_stickRatio = 1.0f;
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(g_walked == 8 && g_strafingCleared == 3 && m.Desired() == 2.0f && !m.Strafing());
}

void HoldLetsGoFromTheFrame() {
    std::optional<float> view = 0.5f;
    double now = 1000.0;
    body::Hold hold(FakeLayout(), [&view] { return view; }, [&now] { return now; });
    g_strafingSet = g_strafingCleared = g_strafed = g_walked = 0;
    g_stickRatio = 1.0f, g_stickAhead = 0.0f, g_stickAside = -1.0f, g_walkHeading = 2.0f;
    g_updateReturnsEarly = false;

    // Frames keep the hold while the task keeps running, however many come between two updates.
    FakeMove m;
    hold.Frame(m.ped);
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    for (int i = 0; i < 10; ++i) hold.Frame(m.ped);
    now += 200.0;
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    now += body::Hold::kStoppedMs;
    hold.Frame(m.ped);
    CHECK(m.Strafing() && g_strafingCleared == 0);
    // The task has stopped (a vehicle, a ragdoll, a cutscene): the frame lets go, once.
    now += 1.0;
    hold.Frame(m.ped);
    CHECK(!m.Strafing() && g_strafingCleared == 1);
    hold.Frame(m.ped);
    CHECK(g_strafingCleared == 1);
    // The eye stops being drawn with no update after it: the next frame lets go.
    hold.Run(m.task, m.ped, true, &FakeUpdate);
    CHECK(m.Strafing());
    view.reset();
    hold.Frame(m.ped);
    CHECK(!m.Strafing() && g_strafingCleared == 2);
    // The held ped is no longer the player's (he died and the game made another): it is not touched.
    FakeMove gone;
    view = 0.5f;
    hold.Run(gone.task, gone.ped, true, &FakeUpdate);
    view.reset();
    hold.Frame(m.ped);
    CHECK(gone.Strafing() && g_strafingCleared == 2);
    // Nor is it when the game has no player ped at all.
    FakeMove none;
    view = 0.5f;
    hold.Run(none.task, none.ped, true, &FakeUpdate);
    view.reset();
    hold.Frame(nullptr);
    CHECK(none.Strafing() && g_strafingCleared == 2);
    // Something else turned the strafing off since the hold's update: nothing is written.
    FakeMove changed;
    view = 0.5f;
    hold.Run(changed.task, changed.ped, true, &FakeUpdate);
    FakeSetStrafing(changed.ped, nullptr, 0);
    view.reset();
    hold.Frame(changed.ped);
    CHECK(!changed.Strafing() && g_strafingCleared == 3 && g_strafingSet == 0);
    // The bit was on when the hold began (the game's own aim had just ended): it goes off with the hold.
    FakeMove was;
    was.blender[0x30] |= 0x02;
    view = 0.5f;
    hold.Run(was.task, was.ped, true, &FakeUpdate);
    view.reset();
    hold.Frame(was.ped);
    CHECK(!was.Strafing() && g_strafingCleared == 4);
    // Let go while he sprints, where the hold itself turned the strafing off: it stays off.
    FakeMove runner;
    view = 0.5f;
    g_stickRatio = 3.0f, g_stickAhead = 2.0f, g_stickAside = 0.0f;
    hold.Run(runner.task, runner.ped, true, &FakeUpdate);
    CHECK(!runner.Strafing() && g_strafingCleared == 5);
    view.reset();
    hold.Frame(runner.ped);
    CHECK(!runner.Strafing() && g_strafingCleared == 5 && g_strafingSet == 0);
    // The frame lets go while the game's update is running, and the strafe that update was held in
    // turns the bit on after: the update's end turns it off.
    FakeMove mid;
    view = 0.5f;
    g_stickRatio = 1.0f, g_stickAhead = 0.0f, g_stickAside = -1.0f;
    hold.Run(mid.task, mid.ped, true, &FakeUpdate);
    g_duringUpdate = [&] {
        view.reset();
        hold.Frame(mid.ped);
        view = 0.5f;
    };
    const float his = 0.1f;
    std::memcpy(mid.ped + 0x44, &his, 4);
    hold.Run(mid.task, mid.ped, true, &FakeUpdate);
    g_duringUpdate = nullptr;
    CHECK(!mid.Strafing() && mid.Desired() == 0.1f);
    view.reset();
}

void FollowCameraKeepsItsLineToThePlayer() {
    FakeMove m;
    std::uint8_t camera[0x40] = {}, another[0x40] = {};
    const auto stood = [](std::uint8_t* c, float x, float y, float z) {
        const float v[3] = {x, y, z};
        std::memcpy(c + 0x20, v, sizeof(v));
    };
    const auto stands = [](const std::uint8_t* c, float x, float y, float z) {
        float v[3];
        std::memcpy(v, c + 0x20, sizeof(v));
        return v[0] == x && v[1] == y && v[2] == z;
    };
    const auto player = [&m](float x, float y, float z) { m.matrix[12] = x, m.matrix[13] = y, m.matrix[14] = z; };
    body::Follow follow(0x20, 0x14);
    stood(camera, 1.0f, 2.0f, 3.0f);
    player(10.0f, 20.0f, 30.0f);
    // The first update under the eye only notes where the player is.
    follow.Before(camera, m.ped, 1000.0);
    CHECK(stands(camera, 1.0f, 2.0f, 3.0f));
    // He steps half a metre aside and a quarter up: where the camera stood moves as far.
    player(10.5f, 20.0f, 30.25f);
    follow.Before(camera, m.ped, 1016.0);
    CHECK(stands(camera, 1.5f, 2.0f, 3.25f));
    // The game's update puts the camera somewhere of its own, and the next step moves that.
    stood(camera, 5.0f, 5.0f, 5.0f);
    player(11.5f, 21.0f, 30.25f);
    follow.Before(camera, m.ped, 1032.0);
    CHECK(stands(camera, 6.0f, 6.0f, 5.0f));
    // The camera was not updated for a second (another camera had the view): his move since is not a step.
    player(111.5f, 21.0f, 30.25f);
    follow.Before(camera, m.ped, 2032.0);
    CHECK(stands(camera, 6.0f, 6.0f, 5.0f));
    // The eye was not drawn for an update: the move across it is not carried over either.
    follow.Before(camera, nullptr, 2048.0);
    player(112.5f, 21.0f, 30.25f);
    follow.Before(camera, m.ped, 2064.0);
    CHECK(stands(camera, 6.0f, 6.0f, 5.0f));
    // The player's ped is another one (he died and the game made a new one): his place is only noted.
    FakeMove reborn;
    reborn.matrix[12] = 500.0f;
    follow.Before(camera, reborn.ped, 2070.0);
    CHECK(stands(camera, 6.0f, 6.0f, 5.0f));
    follow.Before(camera, m.ped, 2075.0);
    CHECK(stands(camera, 6.0f, 6.0f, 5.0f));
    // Another camera of the class starts from nothing.
    player(113.5f, 21.0f, 30.25f);
    follow.Before(another, m.ped, 2080.0);
    CHECK(stands(another, 0.0f, 0.0f, 0.0f) && stands(camera, 6.0f, 6.0f, 5.0f));
}

void InVehicleIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    // The handler: five bytes the finder does not read, then the call it follows.
    Place(image, 0x100, {-1, -1, -1, -1, -1,  // left as int3
                         0x8B, 0x46, 0x08,    // mov eax, [esi + 8]
                         0xFF, 0x30,          // push [eax]
                         0xE8});              // call 0x400200
    Put32(image, 0x10B, static_cast<std::uint32_t>(0x200 - (0x10A + 5)));
    // The implementation in the shape FindInVehicle checks, written out by
    // instruction; the two offsets and the mask are this test's own.
    Place(image, 0x200, {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1,    // ten bytes the finder does not read
                         0xE8, -1, -1, -1, -1,                      // call
                         0xF6, 0x80, 0xD4, 0x01, 0x00, 0x00, 0x10,  // test byte [eax + 0x1d4], 0x10
                         0x74, -1,                                  // je
                         0x83, 0xB8, 0x48, 0x07, 0x00, 0x00, 0x00,  // cmp dword [eax + 0x748], 0
                         0x74});                                    // je
    std::string why;
    const auto found = FindInVehicle(image.data(), image.size(), base, base + 0x100, why);
    CHECK(found && found->flags == 0x1D4 && found->mask == 0x10 && found->vehicle == 0x748);
    // A vehicle compared with something other than null is not the test.
    image[0x200 + 30] = 0x01;
    CHECK(!FindInVehicle(image.data(), image.size(), base, base + 0x100, why).has_value() && !why.empty());
    image[0x200 + 30] = 0x00;
    // Nor is a flag read without a call before it to give the ped.
    image[0x200 + 10] = 0x90;
    CHECK(!FindInVehicle(image.data(), image.size(), base, base + 0x100, why).has_value());
    image[0x200 + 10] = 0xE8;
    // A mask of nothing tests nothing.
    image[0x200 + 21] = 0x00;
    CHECK(!FindInVehicle(image.data(), image.size(), base, base + 0x100, why).has_value());
    image[0x200 + 21] = 0x10;
    CHECK(FindInVehicle(image.data(), image.size(), base, base + 0x100, why).has_value());
    // A handler that pushes through another register is not this native's.
    image[0x109] = 0x31;
    CHECK(!FindInVehicle(image.data(), image.size(), base, base + 0x100, why).has_value() && !why.empty());
}

void EyeIsAheadOfTheHeadAlongTheView() {
    // Looking along +y (back is -y), level: right +x, up +z.
    const float level[16] = {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 5, 5, 5, 1};
    const float head[3] = {10, 20, 1.6f};
    const double offset[3] = {0.0, 0.08, 0.14};
    float eye[3];
    first_person::EyeAt(level, head, offset, eye);
    CHECK(uht::test::Near(eye[0], 10, 1e-5) && uht::test::Near(eye[1], 20.14, 1e-5) && uht::test::Near(eye[2], 1.68, 1e-5));
    // Looking straight down along the same heading: the eye stays level ahead of the head.
    const float down[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    first_person::EyeAt(down, head, offset, eye);
    CHECK(uht::test::Near(eye[0], 10, 1e-5) && uht::test::Near(eye[1], 20.14, 1e-5) && uht::test::Near(eye[2], 1.68, 1e-5));
    // Heading along +x, pitched up 45 degrees: ahead is +x, level.
    const float h = 0.70710678f;
    const float east[16] = {0, -1, 0, 0, -h, 0, h, 0, -h, 0, -h, 0, 0, 0, 0, 1};
    first_person::EyeAt(east, head, offset, eye);
    CHECK(uht::test::Near(eye[0], 10.14, 1e-5) && uht::test::Near(eye[1], 20, 1e-5) && uht::test::Near(eye[2], 1.68, 1e-5));
}

// A stand-in game for the switch: one camera tree, one player whose head is at kHead.
int g_cameraTypes[4] = {};
int g_cameraCount = 0;
void* g_root = nullptr;
bool g_player = true;
constexpr float kHead[3] = {10.0f, 20.0f, 1.6f};
void* __fastcall FakeFind(void*, void*, int type, int) {
    for (int i = 0; i < g_cameraCount; ++i)
        if (g_cameraTypes[i] == type) return &g_cameraTypes[i];
    return nullptr;
}
void* __cdecl FakePlayer() { return g_player ? &g_cameraCount : nullptr; }
// A wall `g_wallAt` metres from the head along the trace, or none at 0.
float g_wallAt = 0.0f;
bool FakeTrace(const float*, const float*, float& distanceM) {
    distanceM = g_wallAt;
    return g_wallAt > 0.0f;
}
unsigned __fastcall FakeBone(void*, void*, float* out, int tag) {
    for (int i = 0; i < 16; ++i) out[i] = 0;
    if (tag != 0x4b5) return 0;
    out[12] = kHead[0];
    out[13] = kHead[1];
    out[14] = kHead[2];
    return 1;
}

// A stand-in camera in a tree laid out as FakeLinks says, its type answered by
// the one GetType in its vtable.
struct FakeCam {
    const void* vtable;
    int type;
    FakeCam* first = nullptr;
    FakeCam* next = nullptr;
    FakeCam* previous = nullptr;
    std::uint8_t flags = 0;
};
int __fastcall FakeCamType(void* cam, void*) { return static_cast<FakeCam*>(cam)->type; }
const void* const kFakeCamVtable[2] = {nullptr, reinterpret_cast<const void*>(&FakeCamType)};
CameraLinks FakeLinks() {
    CameraLinks l;
    l.firstChild = offsetof(FakeCam, first);
    l.nextSibling = offsetof(FakeCam, next);
    l.previousSibling = offsetof(FakeCam, previous);
    l.flags = offsetof(FakeCam, flags);
    l.typeSlot = sizeof(void*);
    return l;
}
// Children in sibling order, first to last.
void Children(FakeCam& parent, std::initializer_list<FakeCam*> kids) {
    parent.first = nullptr;
    FakeCam* before = nullptr;
    for (FakeCam* k : kids) {
        k->previous = before;
        k->next = nullptr;
        (before ? before->next : parent.first) = k;
        before = k;
    }
}
constexpr std::uint8_t kDrawn = kCameraUpdated | kCameraHandsUp;

void CameraTreeHandsUpTheDrawnChild() {
    const CameraLinks l = FakeLinks();
    FakeCam root{kFakeCamVtable, 5}, game{kFakeCamVtable, 7}, cutscene{kFakeCamVtable, 15}, radar{kFakeCamVtable, 29};
    CHECK(CameraType(l, &cutscene) == 15);
    CHECK(DrawnChild(l, &root) == nullptr);
    Children(root, {&game, &cutscene, &radar});
    game.flags = kDrawn;
    // Updated but not handing its frame up, as CCamFinal leaves CCamRadar.
    radar.flags = kCameraUpdated;
    CHECK(DrawnChild(l, &root) == &game);
    // The walk starts at the last child, so a later drawn sibling is the one taken.
    cutscene.flags = kDrawn;
    CHECK(DrawnChild(l, &root) == &cutscene);
    // Held back, or not updated, it is passed over.
    cutscene.flags = kDrawn | kCameraHeldBack;
    CHECK(DrawnChild(l, &root) == &game);
    cutscene.flags = kCameraHandsUp;
    CHECK(DrawnChild(l, &root) == &game);
    game.flags = 0;
    CHECK(DrawnChild(l, &root) == nullptr);
}

void CameraLinksAreFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    // CCam's child update, as FindCameraLinks reads it: flags +0x13c, previous sibling +0x120.
    const std::initializer_list<int> update = {
        0x56,                                      // push esi
        0xE8, -1,   -1,   -1,   -1,                // call <last child>
        0x8B, 0xF0,                                // mov esi, eax
        0x85, 0xF6,                                // test esi, esi
        0x75, 0x04,                                // jnz
        0x32, 0xC0,                                // xor al, al
        0x5E,                                      // pop esi
        0xC3,                                      // ret
        0x53,                                      // push ebx
        0x57,                                      // push edi
        0x33, 0xDB,                                // xor ebx, ebx
        0x33, 0xFF,                                // xor edi, edi
        0xF6, 0x86, 0x3C, 0x01, 0x00, 0x00, 0x04,  // test byte [esi + 0x13c], 4
        0x74, 0x10,                                // jz
        0x83, 0xBE, 0x40, 0x00, 0x00, 0x00, 0x00,  // cmp dword [esi + 0x40], 0
        0x75, 0x08,                                // jnz
        0x8B, 0xCE,                                // mov ecx, esi
        0x43,                                      // inc ebx
        0xE8, 0x00, 0x00, 0x00, 0x00,              // call <update>
        0x85, 0xFF,                                // test edi, edi
        0x75, 0x0F,                                // jnz
        0x8A, 0x86, 0x3C, 0x01, 0x00, 0x00,        // mov al, [esi + 0x13c]
        0xA8, 0x08,                                // test al, 8
        0x74, 0x05,                                // jz
        0xA8, 0x02,                                // test al, 2
        0x0F, 0x44, 0xFE,                          // cmovz edi, esi
        0x8B, 0xB6, 0x20, 0x01, 0x00, 0x00,        // mov esi, [esi + 0x120]
        0x85, 0xF6,                                // test esi, esi
        0x75, 0xC9};                               // jnz
    // The last child helper: first child +0x124, next sibling +0x11c.
    const std::initializer_list<int> last = {
        0x8B, 0x81, 0x24, 0x01, 0x00, 0x00,  // mov eax, [ecx + 0x124]
        0x85, 0xC0,                          // test eax, eax
        0x74, 0x16,                          // jz
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90,  // six bytes the finder does not read
        0x8B, 0x88, 0x1C, 0x01, 0x00, 0x00,  // mov ecx, [eax + 0x11c]
        0x85, 0xC9};                         // test ecx, ecx
    // The tree's search, GetType at vtable +0x28.
    const std::initializer_list<int> find = {
        0x56,              // push esi
        0x8B, 0xF1,        // mov esi, ecx
        0x57,              // push edi
        0x8B, 0x06,        // mov eax, [esi]
        0xFF, 0x50, 0x28}; // call [eax + 0x28]
    Place(image, 0x100, update);
    Put32(image, 0x102, static_cast<std::uint32_t>(0x200 - (0x101 + 5)));
    Place(image, 0x200, last);
    Place(image, 0x300, find);
    std::string why;
    const auto l = FindCameraLinks(image.data(), image.size(), base, base + 0x300, why);
    CHECK(l && l->firstChild == 0x124 && l->nextSibling == 0x11c && l->previousSibling == 0x120 && l->flags == 0x13c &&
          l->typeSlot == 0x28);
    // A search that does not call GetType through the vtable gives no type slot.
    image[0x306] = 0x90;
    CHECK(!FindCameraLinks(image.data(), image.size(), base, base + 0x300, why).has_value() && !why.empty());
    image[0x306] = 0xFF;
    // A helper that does not walk the siblings.
    image[0x211] = 0x90;
    CHECK(!FindCameraLinks(image.data(), image.size(), base, base + 0x300, why).has_value() && !why.empty());
    image[0x211] = 0x88;
    // A loop that tests one flags byte and reads another.
    image[0x100 + 54] = 0x40;
    CHECK(!FindCameraLinks(image.data(), image.size(), base, base + 0x300, why).has_value() && !why.empty());
    image[0x100 + 54] = 0x3C;
    CHECK(FindCameraLinks(image.data(), image.size(), base, base + 0x300, why).has_value());
    // Two such loops: not one.
    Place(image, 0x180, update);
    CHECK(!FindCameraLinks(image.data(), image.size(), base, base + 0x300, why).has_value() && !why.empty());
}

void SwitchDrawsTheEyeUnderThePlayersCamera() {
    profile::FirstPerson section;
    section.headBone = 0x4b5;
    section.eyeM[1] = 0.08;
    section.eyeM[2] = 0.14;
    section.nearClipM = 0.1;
    section.drawUnder = {1, 9};
    section.yieldTo = {27, 15};
    FakeCam root{kFakeCamVtable, 5}, gameCam{kFakeCamVtable, 7}, follow{kFakeCamVtable, 1}, scope{kFakeCamVtable, 27},
        cutscene{kFakeCamVtable, 15};
    Children(root, {&gameCam, &cutscene});
    Children(gameCam, {&follow});
    gameCam.flags = follow.flags = kDrawn;
    g_root = &root;
    first_person::Switch s(section, {reinterpret_cast<std::uintptr_t>(&FakePlayer), reinterpret_cast<std::uintptr_t>(&FakeBone),
                                     reinterpret_cast<std::uintptr_t>(&g_root), reinterpret_cast<std::uintptr_t>(&FakeFind),
                                     FakeLinks()});
    // The game's camera 3 m behind and 1 m above the head, looking along +y.
    const float game[16] = {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 10, 17, 2.6f, 1};
    g_cameraTypes[0] = 1;
    g_cameraCount = 1;
    uht::rage::SharedView v;
    // Off: the game's camera, no near plane.
    CHECK(!s.Frame(game, "", 45.0, v) && s.NearClip() == 0.0f);
    CHECK(uht::test::Near(v.location.x, 1000, 1e-3) && uht::test::Near(v.location.y, -1700, 1e-3));
    s.Flip();
    // Switched on: the camera flies in from the game's camera and reaches the eye.
    CHECK(s.Frame(game, "", 45.0, v) && s.NearClip() == 0.1f);
    const auto atEye = [&v] {
        return uht::test::Near(v.location.x, 1000, 1e-2) && uht::test::Near(v.location.y, -2014, 1e-2) &&
               uht::test::Near(v.location.z, 168, 1e-2);
    };
    for (int i = 0; i < 200 && !atEye(); ++i) {
        Sleep(10);
        s.Frame(game, "", 45.0, v);
    }
    CHECK(atEye());
    // The view keeps the game camera's look.
    CHECK(uht::test::Near(v.rotation.yaw, -90, 1e-3) && uht::test::Near(v.rotation.pitch, 0, 1e-3));
    // The body faces the game camera's heading, north here, while the eye is drawn.
    CHECK(s.BodyHeading().has_value() && uht::test::Near(*s.BodyHeading(), 0.0, 1e-6));
    // A gate cuts straight back to the game's camera.
    CHECK(!s.Frame(game, "the pause menu is up", 45.0, v) && s.NearClip() == 0.0f);
    CHECK(!s.BodyHeading().has_value());
    CHECK(uht::test::Near(v.location.y, -1700, 1e-3));
    // And back to the eye at once, with no flight.
    CHECK(s.Frame(game, "", 45.0, v) && uht::test::Near(v.location.y, -2014, 1e-2));
    // The heading turned to +x: the eye goes ahead of the head that way, the look stays the game's.
    const float east[16] = {0, -1, 0, 0, 0, 0, 1, 0, -1, 0, 0, 0, 7, 20, 2.6f, 1};
    CHECK(s.Frame(east, "", 45.0, v) && uht::test::Near(v.location.x, 1014, 1e-2) &&
          uht::test::Near(v.location.y, -2000, 1e-2) && uht::test::Near(v.rotation.yaw, 0, 1e-3));
    CHECK(s.BodyHeading().has_value() && uht::test::Near(*s.BodyHeading(), -1.5707963, 1e-5));
    // A heading no frame has renewed for over half a second is not the view's any more.
    Sleep(600);
    CHECK(!s.BodyHeading().has_value());
    CHECK(s.Frame(east, "", 45.0, v) && s.BodyHeading().has_value());
    // A cutscene camera under the root that the tree search finds, as CCamFinal
    // keeps one, takes nothing while the game does not draw it (the owner's log
    // of 2026-11-21).
    g_cameraTypes[1] = 15;
    g_cameraCount = 2;
    CHECK(s.Frame(game, "", 45.0, v));
    // Drawn, it is the game's own camera.
    cutscene.flags = kDrawn;
    CHECK(!s.Frame(game, "", 45.0, v));
    cutscene.flags = 0;
    g_cameraCount = 1;
    // So is the scope, drawn below the player's camera.
    Children(follow, {&scope});
    scope.flags = kDrawn;
    CHECK(!s.Frame(game, "", 45.0, v));
    // Not drawn, it is not.
    scope.flags = kCameraUpdated;
    CHECK(s.Frame(game, "", 45.0, v));
    follow.first = nullptr;
    // Neither a follow nor an aim camera: a camera of the game's own.
    g_cameraTypes[0] = 15;
    CHECK(!s.Frame(game, "", 45.0, v));
    g_cameraTypes[0] = 9;
    CHECK(s.Frame(game, "", 45.0, v));
    // No player, no eye.
    g_player = false;
    CHECK(!s.Frame(game, "", 45.0, v));
    g_player = true;
    // No camera tree yet.
    g_root = nullptr;
    CHECK(!s.Frame(game, "", 45.0, v));
    g_root = &root;
    // Switched off: the camera flies back out before it rests on the game's.
    CHECK(s.Frame(game, "", 45.0, v));
    s.Flip();
    CHECK(s.Frame(game, "", 45.0, v) && s.NearClip() == 0.1f);
    bool landed = false;
    for (int i = 0; i < 200 && !landed; ++i) {
        Sleep(10);
        landed = !s.Frame(game, "", 45.0, v);
    }
    CHECK(landed && s.NearClip() == 0.0f && uht::test::Near(v.location.y, -1700, 1e-3));
}

void PointIsCarriedWithItsEntity() {
    // A car at (100, 50, 0) facing +y, then 0.5 m further along and turned to face +x.
    const float was[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 100, 50, 0, 1};
    const float now[16] = {0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 100, 50.5f, 0, 1};
    // A head 0.3 m left of the car's middle, 0.2 m ahead and 1 m up.
    float head[3] = {99.7f, 50.2f, 1.0f};
    first_person::CarryAlong(was, now, head);
    // Facing +x, the car's left is +y and ahead is +x.
    CHECK(uht::test::Near(head[0], 100.2, 1e-4) && uht::test::Near(head[1], 50.8, 1e-4) && uht::test::Near(head[2], 1.0, 1e-4));
    // A car that has not moved leaves the point where it is.
    float still[3] = {99.7f, 50.2f, 1.0f};
    first_person::CarryAlong(was, was, still);
    CHECK(uht::test::Near(still[0], 99.7, 1e-4) && uht::test::Near(still[1], 50.2, 1e-4) && uht::test::Near(still[2], 1.0, 1e-4));
}

// A stand-in for the entity the player rides: a pointer to its matrix at +8.
struct FakeRide {
    std::uint32_t pad[2] = {};
    const float* matrix = nullptr;
};
FakeRide g_car, g_feet;
FakeRide* g_riding = nullptr;
void* FakeCarrier() { return g_riding; }

void EyeMovesWithTheCarSinceTheSkeletonWasBuilt() {
    profile::FirstPerson section;
    section.headBone = 0x4b5;
    section.eyeM[2] = 0.14;
    section.nearClipM = 0.1;
    section.drawUnder = {2};
    section.startOn = true;
    FakeCam root{kFakeCamVtable, 5};
    g_root = &root;
    g_player = true;
    g_cameraTypes[0] = 2;
    g_cameraCount = 1;
    first_person::Game game{reinterpret_cast<std::uintptr_t>(&FakePlayer), reinterpret_cast<std::uintptr_t>(&FakeBone),
                            reinterpret_cast<std::uintptr_t>(&g_root), reinterpret_cast<std::uintptr_t>(&FakeFind),
                            FakeLinks()};
    game.carrier = &FakeCarrier;
    game.entityMatrix = offsetof(FakeRide, matrix);
    first_person::Switch s(section, game);
    // The camera looks along +y; the head bone always reads kHead, as a skeleton built a frame ago would.
    const float camera[16] = {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 10, 17, 2.6f, 1};
    const float at0[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 10, 19, 0, 1};
    const float at1[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 10, 19.5f, 0, 1};
    uht::rage::SharedView v;
    g_car.matrix = at0;
    g_riding = &g_car;
    // The first frame in the car has nothing to carry from: the eye 0.14 m ahead of the bone.
    CHECK(s.Frame(camera, "", 45.0, v) && uht::test::Near(v.location.y, -2014, 1e-2));
    // The car moved 0.5 m since: so did the head the game draws, and the eye with it.
    g_car.matrix = at1;
    CHECK(s.Frame(camera, "", 45.0, v) && uht::test::Near(v.location.y, -2064, 1e-2));
    // A frame in which the car did not move carries nothing.
    CHECK(s.Frame(camera, "", 45.0, v) && uht::test::Near(v.location.y, -2014, 1e-2));
    // Out of the car onto his feet: another entity, nothing carried that frame.
    g_feet.matrix = at0;
    g_riding = &g_feet;
    CHECK(s.Frame(camera, "", 45.0, v) && uht::test::Near(v.location.y, -2014, 1e-2));
    // An entity with no matrix carries nothing, and the next frame has nothing to carry from.
    g_feet.matrix = nullptr;
    CHECK(s.Frame(camera, "", 45.0, v) && uht::test::Near(v.location.y, -2014, 1e-2));
    g_feet.matrix = at1;
    CHECK(s.Frame(camera, "", 45.0, v) && uht::test::Near(v.location.y, -2014, 1e-2));
    // Switched off, the ride is still followed, so the first frame back on carries the head at once.
    s.Flip();
    g_feet.matrix = at0;
    s.Frame(camera, "", 45.0, v);
    s.Flip();
    g_feet.matrix = at1;
    CHECK(s.Frame(camera, "", 45.0, v) && uht::test::Near(v.location.y, -2064, 1e-2));
    // A multiplayer reset forgets the ride.
    s.Reset();
    g_feet.matrix = at0;
    CHECK(s.Frame(camera, "", 45.0, v) && uht::test::Near(v.location.y, -2014, 1e-2));
    g_riding = nullptr;
}

void EyeIsPulledBackFromAWall() {
    profile::FirstPerson section;
    section.headBone = 0x4b5;
    section.eyeM[2] = 0.14;
    section.nearClipM = 0.1;
    section.drawUnder = {1};
    section.startOn = true;
    FakeCam root{kFakeCamVtable, 5};
    g_root = &root;
    g_player = true;
    g_cameraTypes[0] = 1;
    g_cameraCount = 1;
    first_person::Game game{reinterpret_cast<std::uintptr_t>(&FakePlayer), reinterpret_cast<std::uintptr_t>(&FakeBone),
                            reinterpret_cast<std::uintptr_t>(&g_root), reinterpret_cast<std::uintptr_t>(&FakeFind),
                            FakeLinks()};
    game.trace = &FakeTrace;
    first_person::Switch s(section, game);
    const float game0[16] = {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 10, 17, 2.6f, 1};
    uht::rage::SharedView v;
    // Started on: no flight, the eye at once. No wall: 0.14 m ahead.
    g_wallAt = 0.0f;
    CHECK(s.Frame(game0, "", 45.0, v) && uht::test::Near(v.location.y, -2014, 1e-2));
    // A wall 0.17 m ahead: the near plane 0.1 m ahead of the eye stops at it.
    g_wallAt = 0.17f;
    CHECK(s.Frame(game0, "", 45.0, v) && uht::test::Near(v.location.y, -2007, 1e-2));
    // Closer than the near plane: the eye goes no further back than the head.
    g_wallAt = 0.05f;
    CHECK(s.Frame(game0, "", 45.0, v) && uht::test::Near(v.location.y, -2000, 1e-2));
    g_wallAt = 0.0f;
}

// A stand-in world for the lean: a wall across y = kWallY in the game's world,
// its results laid out as this test's own kLeanResult.
constexpr float kWallY = 20.5f;
constexpr HitLayout kLeanResult{0x50, 0x8, 0x20};
void* g_skipped = nullptr;
int __cdecl FakeLineTest(const float* a, const float* b, void* ignore, void* results, std::uint32_t, int) {
    g_skipped = ignore;
    if (b[1] < kWallY) return 0;
    const float t = (kWallY - a[1]) / (b[1] - a[1]);
    auto* r = static_cast<std::uint8_t*>(results);
    const std::uint32_t instance = 1;
    std::memcpy(r + kLeanResult.instance, &instance, 4);
    const float at[3] = {a[0] + (b[0] - a[0]) * t, kWallY, a[2] + (b[2] - a[2]) * t};
    std::memcpy(r + kLeanResult.position, at, sizeof(at));
    return 1;
}
alignas(16) std::uint8_t g_ped[0x40] = {};
void* __cdecl FakeLeanPlayer() { return g_ped; }

void LeanStopsAtTheWall() {
    lean::Probe probe;
    probe.lineTest.fn = reinterpret_cast<std::uintptr_t>(&FakeLineTest);
    probe.lineTest.result = kLeanResult;
    probe.playerPed = reinterpret_cast<std::uintptr_t>(&FakeLeanPlayer);
    probe.inVehicle = {0x10, 4, 0x20};
    probe.flags = 7;
    probe.radiusCm = 15;
    const uht::view::LeanQuery q = lean::Query(probe);
    // The eye at (10, 20, 1.6) m leaning toward +y in the game, -y in the shared frame (cm).
    const cameraunlock::math::Vec3 start{1000.0f, -2000.0f, 160.0f};
    const cameraunlock::math::Vec3 toWall{0.0f, -1.0f, 0.0f};
    cameraunlock::camera::LeanObstruction o = q.query(q.context, start, toWall, 100.0f);
    CHECK(o.queried && o.blocked && uht::test::Near(o.distance, 35, 0.5));
    CHECK(g_skipped == g_ped);
    // Away from the wall: nothing.
    o = q.query(q.context, start, {0.0f, 1.0f, 0.0f}, 100.0f);
    CHECK(o.queried && !o.blocked);
    // In a vehicle the trace skips the vehicle instead.
    int vehicle = 0;
    void* vp = &vehicle;
    g_ped[0x10] = 4;
    std::memcpy(g_ped + 0x20, &vp, sizeof(vp));
    q.query(q.context, start, toWall, 100.0f);
    CHECK(g_skipped == &vehicle);
    // The eye's own trace, in metres in the game's world.
    const float head[3] = {10, 20, 1.6f};
    const float ahead[3] = {10, 21, 1.6f};
    float d = 0;
    CHECK(lean::Trace(head, ahead, d) && uht::test::Near(d, 0.5, 1e-4) && g_skipped == &vehicle);
    const float behind[3] = {10, 19, 1.6f};
    CHECK(!lean::Trace(head, behind, d));
    g_ped[0x10] = 0;
}

// Max Payne 3 keeps each handler in a cell, stored just before the cell is
// pushed: mov dword [cell + 4], handler; (a test of the cell's guard); push
// cell; push hash; call register.
bool MixedRefused(const std::vector<std::uint8_t>& image, std::uintptr_t base) {
    std::string why;
    try {
        FindNativesIn(image.data(), image.size(), base, 3, why);
    } catch (const std::exception& e) {
        return std::string(e.what()).find("3 of its 4") != std::string::npos;
    }
    return false;
}

void NativesAreFoundInCells() {
    std::vector<std::uint8_t> image(0x400, 0xCC);
    const std::uintptr_t base = 0x400000;
    const auto reg = [&](std::size_t at, std::uint32_t cell, std::uint32_t handler, std::uint32_t hash, bool stored) {
        if (stored) {
            image[at] = 0xC7;
            image[at + 1] = 0x05;
            Put32(image, at + 2, static_cast<std::uint32_t>(base) + cell + 4);
            Put32(image, at + 6, static_cast<std::uint32_t>(base) + handler);
        }
        image[at + 12] = 0x68;
        Put32(image, at + 13, static_cast<std::uint32_t>(base) + cell);
        image[at + 17] = 0x68;
        Put32(image, at + 18, hash);
        image[at + 22] = 0xE8;
        Put32(image, at + 23, 0x300 - static_cast<std::uint32_t>(at + 27));
    };
    reg(0x10, 0x380, 0x200, 0x11111111, true);
    reg(0x30, 0x388, 0x210, 0x22222222, true);
    reg(0x50, 0x390, 0x220, 0x33333333, true);
    std::string why;
    auto table = FindNativesIn(image.data(), image.size(), base, 3, why);
    CHECK(table && table->registration == Registration::Cell && table->handlers.size() == 3);
    if (table) CHECK(table->handlers.at(0x22222222) == base + 0x210);
    // One call with no store before it: half cells and half handlers would call data.
    reg(0x70, 0x398, 0x230, 0x44444444, false);
    CHECK(MixedRefused(image, base));
    // No store before any call: the pushes are the handlers themselves.
    for (const std::size_t at : {0x10, 0x30, 0x50}) image[at] = 0xCC;
    table = FindNativesIn(image.data(), image.size(), base, 3, why);
    CHECK(table && table->registration == Registration::Direct && table->handlers.at(0x22222222) == base + 0x388);
    // A store of an address outside the image is not a cell's handler.
    reg(0x10, 0x380, 0x200, 0x11111111, true);
    reg(0x30, 0x388, 0x210, 0x22222222, true);
    reg(0x50, 0x390, 0x220, 0x33333333, true);
    reg(0x70, 0x398, 0x230, 0x44444444, true);
    CHECK(FindNativesIn(image.data(), image.size(), base, 3, why));
    Put32(image, 0x70 + 6, 0x10);
    CHECK(MixedRefused(image, base));
}

// Max Payne 3's handlers find the result through the context's +4.
void __cdecl AnswersNineAtFour(void** ctx) { *static_cast<std::uint32_t*>(ctx[1]) = 9; }

void CellNativeIsCalled() {
    CHECK(CallNoArgsCell(reinterpret_cast<std::uintptr_t>(&AnswersNineAtFour)) == 9);
    CHECK(ReaderFor(Registration::Cell) == &CallNoArgsCell && ReaderFor(Registration::Direct) == &CallNoArgs);
}

// The x87 shape FindCameraSetter takes: a function start, lea r, [dst +
// camera + 0x100], nine fld [src + k] and fstp [dst + camera + k] pairs for k
// from 0x10 to 0x38, then a call. The registers, the camera offset (0x40 unless
// given) and the call's target are this test's own.
std::vector<std::uint8_t> X87SetterBody(std::uint8_t camera = 0x40) {
    const auto lea = static_cast<std::uint32_t>(camera) + 0x100;
    std::vector<std::uint8_t> code = {0x55,                                  // push ebp
                                      0x8B, 0xEC,                            // mov ebp, esp
                                      0x8D, 0x86, static_cast<std::uint8_t>(lea), static_cast<std::uint8_t>(lea >> 8), 0x00,
                                      0x00};                                 // lea eax, [esi + camera + 0x100]
    for (const std::uint8_t k : std::initializer_list<std::uint8_t>{0x10, 0x14, 0x18, 0x20, 0x24, 0x28, 0x30, 0x34, 0x38}) {
        code.insert(code.end(), {0xD9, 0x42, k});                                        // fld dword [edx + k]
        code.insert(code.end(), {0xD9, 0x5E, static_cast<std::uint8_t>(camera + k)});  // fstp dword [esi + camera + k]
    }
    code.insert(code.end(), {0xE8, 0, 0, 0, 0});  // call
    return code;
}

void X87CameraSetterIsFound() {
    std::vector<std::uint8_t> image(0x400, 0xCC);
    const std::uintptr_t base = 0x400000;
    const auto body = X87SetterBody();
    std::memcpy(image.data() + 0x100, body.data(), body.size());
    std::string why;
    const auto found = FindCameraSetter(image.data(), image.size(), base, why);
    CHECK(found && found->function == base + 0x100 && found->camera == 0x40);
    // A row stored through another register is not the copy.
    image[0x100 + 9 + 6 * 4 + 4] = 0x5F;
    CHECK(!FindCameraSetter(image.data(), image.size(), base, why).has_value() && !why.empty());
    image[0x100 + 9 + 6 * 4 + 4] = 0x5E;
    // Nor is one whose row lands off the camera.
    image[0x100 + 9 + 6 * 4 + 5] += 4;
    CHECK(!FindCameraSetter(image.data(), image.size(), base, why).has_value());
    image[0x100 + 9 + 6 * 4 + 5] -= 4;
    // Nor at a negative displacement.
    image[0x100 + 9 + 6 * 4 + 5] = 0xE4;
    CHECK(!FindCameraSetter(image.data(), image.size(), base, why).has_value());
    image[0x100 + 9 + 6 * 4 + 5] = 0x64;
    // Nor is one with no call after it.
    image[0x100 + 9 + 6 * 9] = 0x90;
    CHECK(!FindCameraSetter(image.data(), image.size(), base, why).has_value());
    image[0x100 + 9 + 6 * 9] = 0xE8;
    // Nor one whose 4x4 is not at the copy's register + camera + 0x100.
    image[0x100 + 4] = 0x87;
    CHECK(!FindCameraSetter(image.data(), image.size(), base, why).has_value());
    image[0x100 + 4] = 0x86;
    CHECK(FindCameraSetter(image.data(), image.size(), base, why).has_value());
    std::memcpy(image.data() + 0x200, body.data(), body.size());
    CHECK(!FindCameraSetter(image.data(), image.size(), base, why).has_value() && !why.empty());

    // The camera offset is read from the copy; one not a multiple of 16 is not a matrix's.
    for (const auto& [camera, taken] : {std::pair<std::uint8_t, bool>{0x30, true}, {0x34, false}}) {
        std::vector<std::uint8_t> at(0x400, 0xCC);
        const auto other = X87SetterBody(camera);
        std::memcpy(at.data() + 0x100, other.data(), other.size());
        const auto s = FindCameraSetter(at.data(), at.size(), base, why);
        CHECK(s.has_value() == taken && (!s || (s->function == base + 0x100 && s->camera == camera)));
    }
}


void Mp3PlayerPedIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    // The player-by-index getter.
    Place(image, 0x100, {0x56,                     // push esi
                         0x8B, 0x74, 0x24, 0x08,   // mov esi, [esp + 8]
                         0x85, 0xF6,               // test esi, esi
                         0x75, 0x06,               // jne +6
                         0x5E,                     // pop esi
                         0xE9});                   // jmp 0x400200
    Put32(image, 0x10B, static_cast<std::uint32_t>(0x200 - (0x10A + 5)));
    // The local player's.
    Place(image, 0x200, {0xA1, -1, -1, -1, -1,  // mov eax, [g]
                         0x85, 0xC0,            // test eax, eax
                         0x74, 0x04,            // je +4
                         0x8B, 0x40, 0x04,      // mov eax, [eax + 4]
                         0xC3,                  // ret
                         0x33, 0xC0,            // xor eax, eax
                         0xC3});                // ret
    std::string why;
    const auto found = FindPlayerPed(image.data(), image.size(), base, why);
    CHECK(found && *found == base + 0x200);
    // A second getter of the shape, jumped to from a second index getter: neither is taken.
    Place(image, 0x140, {0x56,                     // push esi
                         0x8B, 0x74, 0x24, 0x08,   // mov esi, [esp + 8]
                         0x85, 0xF6,               // test esi, esi
                         0x75, 0x06,               // jne +6
                         0x5E,                     // pop esi
                         0xE9});                   // jmp 0x400280
    Put32(image, 0x14B, static_cast<std::uint32_t>(0x280 - (0x14A + 5)));
    Place(image, 0x280, {0xA1, -1, -1, -1, -1,  // mov eax, [g]
                         0x85, 0xC0,            // test eax, eax
                         0x74, 0x04,            // je +4
                         0x8B, 0x40, 0x04,      // mov eax, [eax + 4]
                         0xC3});                // ret
    CHECK(!FindPlayerPed(image.data(), image.size(), base, why).has_value() && why.find("2 places") != std::string::npos);
    image[0x140] = 0x90;
    CHECK(FindPlayerPed(image.data(), image.size(), base, why).has_value());
    // A jump to something that does not read the player's ped at +4 is not it.
    image[0x200 + 11] = 0x08;
    CHECK(!FindPlayerPed(image.data(), image.size(), base, why).has_value() && !why.empty());
}

void Mp3BoneMatrixIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    // The handler.
    Place(image, 0x100, {0x8B, 0x44, 0x24, 0x04,        // mov eax, [esp + 4]
                         0x50,                          // push eax
                         0x68, 0x00, 0x02, 0x40, 0x00,  // push 0x400200
                         0xE8, -1, -1, -1, -1});        // call
    // impl, in the shape FindBoneMatrix matches, the tag pushed 16 bytes before the matrix.
    for (std::size_t i = 0x240; i < 0x260; ++i) image[i] = 0x90;  // nop
    Place(image, 0x240, {0x51});                                    // push ecx (the tag)
    Place(image, 0x241, {0x8D, 0x54, 0x24, 0x20});                  // lea edx, [esp + 0x20]
    Place(image, 0x250, {0x52});                                    // push edx
    Place(image, 0x251, {0x8B, 0xC8});                              // mov ecx, eax
    Place(image, 0x253, {0xF3, 0x0F, 0x11, 0x44, 0x24, 0x30});      // movss [esp + 0x30], xmm0
    image[0x259] = 0xE8;                                            // call 0x400300
    Put32(image, 0x259 + 1, static_cast<std::uint32_t>(0x300 - (0x259 + 5)));
    std::string why;
    const auto found = FindBoneMatrix(image.data(), image.size(), base, base + 0x100, why);
    CHECK(found && *found == base + 0x300);
    // With no tag pushed before it, the call is not the bone getter's.
    image[0x240] = 0x90;
    CHECK(!FindBoneMatrix(image.data(), image.size(), base, base + 0x100, why).has_value() && !why.empty());
    // No float stored on the way.
    Place(image, 0x260, {0x51,                    // push ecx
                         0x8D, 0x54, 0x24, 0x20,  // lea edx, [esp + 0x20]
                         0x52,                    // push edx
                         0x8B, 0xC8,              // mov ecx, eax
                         0xE8});                  // call 0x400320
    Put32(image, 0x260 + 9, static_cast<std::uint32_t>(0x320 - (0x260 + 13)));
    const auto direct = FindBoneMatrix(image.data(), image.size(), base, base + 0x100, why);
    CHECK(direct && *direct == base + 0x320);
}

// Max Payne 3's ped head look: two calls of one shape in one function, with
// this test's own ms, names, ik and look.
void PlaceLookCall(std::vector<std::uint8_t>& image, std::size_t at, std::uint32_t name, std::uint32_t ik, std::size_t look) {
    Place(image, at, {0x68, 0xD0, 0xFF, 0x00, 0x00,   // push 0xffd0
                      0x68, 0x00, 0x01, 0x00, 0x00,   // push 0x100
                      0x50,                           // push eax
                      0x6A, 0x00,                     // push 0
                      0x68});                         // push name
    Put32(image, at + 14, name);
    Place(image, at + 18, {0x8D, 0x8E});              // lea ecx, [esi + ik]
    Put32(image, at + 20, ik);
    image[at + 24] = 0xE8;                            // call look
    Put32(image, at + 25, static_cast<std::uint32_t>(look - (at + 29)));
}

void PedLookIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x600, 0xCC);
    for (std::size_t i = 0x100; i < 0x1C0; ++i) image[i] = 0x90;  // nop
    PlaceLookCall(image, 0x120, 0x401111, 0x1200, 0x500);
    PlaceLookCall(image, 0x160, 0x402222, 0x1200, 0x500);
    std::string why;
    const auto found = FindPedLook(image.data(), image.size(), base, why);
    CHECK(found && found->function == base + 0x100 && found->look == base + 0x500 && found->ik == 0x1200 &&
          found->name == 0x401111);
    // A third call of the shape: not the two of one function.
    std::vector<std::uint8_t> three = image;
    for (std::size_t i = 0x300; i < 0x340; ++i) three[i] = 0x90;
    PlaceLookCall(three, 0x310, 0x403333, 0x1200, 0x500);
    CHECK(!FindPedLook(three.data(), three.size(), base, why).has_value() && why.find("3 places") != std::string::npos);
    // Two int3s off a 16-byte boundary are bytes inside a function, not its start.
    std::vector<std::uint8_t> inside = image;
    Place(inside, 0x104, {0xCC, 0xCC});
    CHECK(!FindPedLook(inside.data(), inside.size(), base, why).has_value() && why.find("0 places") != std::string::npos);
    // Two IK managers: not one ped's.
    Put32(image, 0x160 + 20, 0x1204);
    CHECK(!FindPedLook(image.data(), image.size(), base, why).has_value());
}

// Max Payne 3's aim camera, in the shape FindAimBlend matches: the native's
// handler, its test, the manager, the active camera's read, the blend's two
// steps in a function whose one caller is an update in the aim camera's
// vtable. The addresses and offsets are this test's own.
void AimBlendIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x1000, 0xCC);
    const auto call = [&](std::size_t at, std::size_t to) {
        image[at] = 0xE8;
        Put32(image, at + 1, static_cast<std::uint32_t>(to - (at + 5)));
    };
    call(0x100, 0x200);                       // handler: call test
    Place(image, 0x200, {0x56,                // push esi
                         0xE8, 0, 0, 0, 0,    // call manager
                         0x8B, 0xF0,          // mov esi, eax
                         0x6A, 0x00,          // push 0
                         0x8B, 0xCE,          // mov ecx, esi
                         0xE8, 0, 0, 0, 0});  // call is
    call(0x201, 0x280);
    call(0x20C, 0x2C0);
    Place(image, 0x280, {0xB8, 0x00, 0x0E, 0x40, 0x00,  // mov eax, 0x400e00
                         0xC3});                        // ret
    Place(image, 0x2C0, {0x8B, 0x44, 0x24, 0x04,        // mov eax, [esp + 4]
                         0x90,                          // nop
                         0x90,                          // nop
                         0x50,                          // push eax
                         0x90,                          // nop
                         0x90,                          // nop
                         0xE8, 0, 0, 0, 0});            // call active
    call(0x2C9, 0x300);
    Place(image, 0x300, {0x56,                                  // push esi
                         0x8B, 0xF1,                            // mov esi, ecx
                         0x8B, 0x8E, 0x40, 0x01, 0x00, 0x00});  // mov ecx, [esi + 0x140]
    // The step across and the step down, with nops between what FindAimBlend reads.
    const auto steps = [&](std::vector<std::uint8_t>& img, std::size_t at, std::uint32_t across, std::uint32_t down) {
        std::fill(img.begin() + at, img.begin() + at + 81, std::uint8_t{0x90});  // nop
        Place(img, at, {0xF3, 0x0F, 0x10, 0x86});        // movss xmm0, [esi + across]
        Put32(img, at + 4, across);
        Place(img, at + 33, {0xF3, 0x0F, 0x11, 0x96});   // movss [esi + across], xmm2
        Put32(img, at + 37, across);
        Place(img, at + 45, {0xF3, 0x0F, 0x10, 0x86});   // movss xmm0, [esi + down]
        Put32(img, at + 49, down);
        Place(img, at + 73, {0xF3, 0x0F, 0x11, 0x8E});   // movss [esi + down], xmm1
        Put32(img, at + 77, down);
    };
    Place(image, 0x3F0, {0x55,         // the easer: push ebp
                         0x8B, 0xEC});  // mov ebp, esp
    for (std::size_t i = 0x3F3; i < 0x400; ++i) image[i] = 0x90;  // nop
    steps(image, 0x400, 0x200, 0x200);
    Place(image, 0x900, {0x55,         // the update: push ebp
                         0x8B, 0xEC});  // mov ebp, esp
    for (std::size_t i = 0x903; i < 0x910; ++i) image[i] = 0x90;  // nop
    call(0x910, 0x3F0);
    Put32(image, 0xA00, static_cast<std::uint32_t>(base + 0x980));                          // the locator
    Put32(image, 0x980, 0);
    Put32(image, 0x98C, static_cast<std::uint32_t>(base + 0x9C0));
    Place(image, 0x9C8, {'.', '?', 'A', 'V', 'c', 'a', 'm', '@', '@', 0});
    Put32(image, 0xA04, static_cast<std::uint32_t>(base + 0x600));                          // slot 0
    Put32(image, 0xA08, static_cast<std::uint32_t>(base + 0x900));                          // slot 1: the update
    std::string why;
    const auto found = FindAimBlend(image.data(), image.size(), base, base + 0x100, why);
    CHECK(found && found->manager == base + 0xE00 && found->camera == 0x140 && found->blend == 0x200 &&
          found->vtable == base + 0xA04);
    // A manager outside the image.
    std::vector<std::uint8_t> away = image;
    Put32(away, 0x281, 0x00900000);
    CHECK(!FindAimBlend(away.data(), away.size(), base, base + 0x100, why).has_value() &&
          why.find("camera manager does not lie") != std::string::npos);
    // A blend past any camera's size.
    std::vector<std::uint8_t> huge = image;
    steps(huge, 0x400, 0x20000, 0x20000);
    CHECK(!FindAimBlend(huge.data(), huge.size(), base, base + 0x100, why).has_value() &&
          why.find("larger than any camera's") != std::string::npos);
    // The easer called from a second place: not one camera's update.
    std::vector<std::uint8_t> twice = image;
    twice[0x915] = 0xE8;
    Put32(twice, 0x916, static_cast<std::uint32_t>(0x3F0 - (0x915 + 5)));
    CHECK(!FindAimBlend(twice.data(), twice.size(), base, base + 0x100, why).has_value() &&
          why.find("one caller") != std::string::npos);
    // The update in two vtables: not one class's.
    std::vector<std::uint8_t> shared = image;
    Put32(shared, 0xB00, static_cast<std::uint32_t>(base + 0x900));
    CHECK(!FindAimBlend(shared.data(), shared.size(), base, base + 0x100, why).has_value() &&
          why.find("one vtable slot") != std::string::npos);
    // No locator before the vtable.
    std::vector<std::uint8_t> bare = image;
    Place(bare, 0x9C8, {'x'});
    CHECK(!FindAimBlend(bare.data(), bare.size(), base, base + 0x100, why).has_value() &&
          why.find("no RTTI locator") != std::string::npos);
    // The step down easing another field: not one blend.
    std::vector<std::uint8_t> other = image;
    steps(other, 0x400, 0x200, 0x204);
    CHECK(!FindAimBlend(other.data(), other.size(), base, base + 0x100, why).has_value() && why.find("0 places") != std::string::npos);
    // The step across storing another field: not one blend either.
    std::vector<std::uint8_t> apart = image;
    Put32(apart, 0x400 + 37, 0x204);
    CHECK(!FindAimBlend(apart.data(), apart.size(), base, base + 0x100, why).has_value() && why.find("0 places") != std::string::npos);
    // Two cameras easing a blend each: not one.
    std::vector<std::uint8_t> two = image;
    steps(two, 0x600, 0x204, 0x204);
    CHECK(!FindAimBlend(two.data(), two.size(), base, base + 0x100, why).has_value() && why.find("2 places") != std::string::npos);
    // A handler that calls something else.
    CHECK(!FindAimBlend(image.data(), image.size(), base, base + 0x101, why).has_value());
}

// Max Payne 3's UI layout in a vtable slot, in the shape FindCrosshairLayout
// matches, with the two setters it fetches from the element's vtable. The
// slots and fields are this test's own.
void CrosshairLayoutIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x1000, 0xCC);
    const std::size_t vtable = 0x800, layout = 0x100;
    for (std::size_t slot = 0; slot < 256; ++slot) Put32(image, vtable + slot * 4, static_cast<std::uint32_t>(base + 0x600));
    Place(image, 0x600, {0xC3});  // ret
    Put32(image, vtable + 40 * 4, static_cast<std::uint32_t>(base + layout));
    for (std::size_t i = layout; i < layout + 100; ++i) image[i] = 0x90;  // nop
    Place(image, layout + 60, {0x8B, 0x3B});                    // mov edi, [ebx]
    Place(image, layout + 88, {0x8B, 0x3B});                    // mov edi, [ebx]
    Place(image, layout, {0x53,                          // push ebx
                          0x8B, 0xD9,                    // mov ebx, ecx
                          0x8B, 0x03,                    // mov eax, [ebx]
                          0x8B, 0x90, 0x00, 0x01, 0, 0,  // mov edx, [eax + 0x100]
                          0x56,                          // push esi
                          0x57,                          // push edi
                          0xFF, 0xD2});                  // call edx
    Place(image, layout + 66, {0x8B, 0x87, 0x04, 0x01, 0, 0});  // mov eax, [edi + 0x104] (across)
    Place(image, layout + 94, {0x8B, 0x97, 0x0C, 0x01, 0, 0});  // mov edx, [edi + 0x10c] (down)
    const auto setter = [&](std::size_t at, std::uint8_t field) {
        Place(image, at, {0xF3, 0x0F, 0x10, 0x44, 0x24, 0x04,  // movss xmm0, [esp + 4]
                          0xF3, 0x0F, 0x11, 0x41, field,       // movss [ecx + field], xmm0
                          0xC2, 0x04, 0x00});                  // ret 4
    };
    setter(0x400, 0x20);
    setter(0x420, 0x24);
    Put32(image, vtable + 0x104, static_cast<std::uint32_t>(base + 0x400));
    Put32(image, vtable + 0x10C, static_cast<std::uint32_t>(base + 0x420));
    std::string why;
    const auto found = FindCrosshairLayout(image.data(), image.size(), base, base + vtable, why);
    CHECK(found && found->layout == base + layout && found->across == 0x20 && found->down == 0x24);
    // The down setter writing somewhere other than 4 bytes on: not a place.
    std::vector<std::uint8_t> apart = image;
    Place(apart, 0x42A, {0x2C});
    CHECK(!FindCrosshairLayout(apart.data(), apart.size(), base, base + vtable, why).has_value() &&
          why.find("0 places") != std::string::npos);
    // The across slot holding no setter.
    std::vector<std::uint8_t> none = image;
    Put32(none, vtable + 0x104, static_cast<std::uint32_t>(base + 0x600));
    CHECK(!FindCrosshairLayout(none.data(), none.size(), base, base + vtable, why).has_value());
    // The across setter fetched into another register: not this shape.
    std::vector<std::uint8_t> other = image;
    Place(other, layout + 67, {0x8F});
    CHECK(!FindCrosshairLayout(other.data(), other.size(), base, base + vtable, why).has_value() &&
          why.find("0 places") != std::string::npos);
    // The down setter fetched from something other than the element's vtable.
    std::vector<std::uint8_t> elsewhere = image;
    Place(elsewhere, layout + 89, {0x3E});
    CHECK(!FindCrosshairLayout(elsewhere.data(), elsewhere.size(), base, base + vtable, why).has_value() &&
          why.find("0 places") != std::string::npos);
    // The layout in a second slot is still one layout.
    std::vector<std::uint8_t> again = image;
    Put32(again, vtable + 120 * 4, static_cast<std::uint32_t>(base + layout));
    const auto once = FindCrosshairLayout(again.data(), again.size(), base, base + vtable, why);
    CHECK(once && once->layout == base + layout);
    // A second function of the same shape: not one layout.
    std::vector<std::uint8_t> two = image;
    std::copy(image.begin() + layout, image.begin() + layout + 0x80, two.begin() + 0x200);
    Put32(two, vtable + 120 * 4, static_cast<std::uint32_t>(base + 0x200));
    CHECK(!FindCrosshairLayout(two.data(), two.size(), base, base + vtable, why).has_value() &&
          why.find("2 places") != std::string::npos);
    // The next vtable's locator before slot 40 ends this vtable there.
    std::vector<std::uint8_t> shorter = image;
    Put32(shorter, vtable + 30 * 4, static_cast<std::uint32_t>(base + 0xE00));
    Put32(shorter, 0xE00, 0);
    Put32(shorter, 0xE0C, static_cast<std::uint32_t>(base + 0xE40));
    Place(shorter, 0xE48, {'.', '?', 'A', 'V', 'u', 'i', '@', '@', 0});
    CHECK(!FindCrosshairLayout(shorter.data(), shorter.size(), base, base + vtable, why).has_value() &&
          why.find("0 places of its vtable's 30 slots") != std::string::npos);
    // Setters writing below the element (a negative disp8).
    std::vector<std::uint8_t> negative = image;
    Place(negative, 0x40A, {0xF0});
    Place(negative, 0x42A, {0xF4});
    CHECK(!FindCrosshairLayout(negative.data(), negative.size(), base, base + vtable, why).has_value());
}

void Mp3InVehicleIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x400, 0xCC);
    // The handler.
    Place(image, 0x100, {0x56,                    // push esi
                         0x8B, 0x74, 0x24, 0x08,  // mov esi, [esp + 8]
                         0x8B, 0x46, 0x0C,        // mov eax, [esi + 0xc]
                         0x8B, 0x00,              // mov eax, [eax]
                         0x50,                    // push eax
                         0xE8});                  // call 0x400200
    Put32(image, 0x10C, static_cast<std::uint32_t>(0x200 - (0x10B + 5)));
    // impl, with this test's own offsets and mask.
    for (std::size_t i = 0x200; i < 0x226; ++i) image[i] = 0x90;  // nop
    Place(image, 0x205, {0xE8, -1, -1, -1, -1});                    // call (the ped from its handle)
    Place(image, 0x20A, {0x8B, 0xC8});                              // mov ecx, eax
    Place(image, 0x211, {0x85, 0xC9});                              // test ecx, ecx
    Place(image, 0x213, {0x74, -1});                                // je
    Place(image, 0x215, {0xF6, 0x81, 0x00, 0x02, 0x00, 0x00, 0x08});  // test byte [ecx + 0x200], 8
    Place(image, 0x21C, {0x74, -1});                                // je
    Place(image, 0x21E, {0x83, 0xB9, 0x00, 0x03, 0x00, 0x00, 0x00});  // cmp dword [ecx + 0x300], 0
    Place(image, 0x225, {0x74});                                    // je
    std::string why;
    const auto found = FindInVehicle(image.data(), image.size(), base, base + 0x100, why);
    CHECK(found && found->flags == 0x200 && found->mask == 0x08 && found->vehicle == 0x300);
    // A vehicle compared with something other than null is not the test.
    image[0x200 + 36] = 0x01;
    CHECK(!FindInVehicle(image.data(), image.size(), base, base + 0x100, why).has_value() && !why.empty());
}

// Max Payne 3's line-of-sight test, in the shape FindProbe matches: how it
// turns the skipped entity into its physics instance, how it builds the Params,
// then the call to the core. What FindProbe does not read is left to the nops
// around it, and the offsets and constants are this test's own.
void PlaceProbeKinds(std::vector<std::uint8_t>& image, std::size_t at) {
    Place(image, at, {0x8B, 0x41, 0x30});                   // mov eax, [ecx + 0x30]
    Place(image, at + 3, {0xC1, 0xE8, 0x05});               // shr eax, 5
    Place(image, at + 6, {0x83, 0xE0, 0x07});               // and eax, 7
    Place(image, at + 9, {0x83, 0xF8, 0x02});               // cmp eax, 2 (a ped)
    Place(image, at + 12, {0x75, 0x21});                    // jne +0x21
    Place(image, at + 14, {0xF6, 0xC2, 0x10});              // test dl, 0x10
    Place(image, at + 35, {0x8B, 0x81, 0x00, 0x10, 0, 0});  // mov eax, [ecx + 0x1000] (its instance)
    Place(image, at + 47, {0x83, 0xF8, 0x05});              // cmp eax, 5 (a vehicle)
    Place(image, at + 50, {0x75, 0x30});                    // jne +0x30
    Place(image, at + 52, {0x8B, 0x11});                    // mov edx, [ecx]
    Place(image, at + 54, {0x8B, 0x82, 0x80, 0, 0, 0});     // mov eax, [edx + 0x80]
}
// The Params at [esp + 0xc0]: results +0x8, skips +0x10, skipCount +0x30,
// flags +0x34, start +0x50, end +0x60, one +0x70; a hits array at 0x400700 of
// 0x10 hits of 0x70 bytes, cleared from 0xc past it, so the instance is at +4
// and the level index at +8.
const std::initializer_list<int> kProbeBuild = {
    0xB9, 0xFF, 0xFF, 0x00, 0x00,                                      // mov ecx, 0xffff
    0x66, 0x89, 0x48, 0xFC,                                            // mov word [eax - 4], cx
    0x33, 0xC9,                                                        // xor ecx, ecx
    0xC7, 0x40, 0xF8, 0x00, 0x00, 0x00, 0x00,                          // mov dword [eax - 8], 0
    0x66, 0x89, 0x08,                                                  // mov word [eax], cx
    0x83, 0xE8, 0x90,                                                  // sub eax, -0x70
    0x3D, 0x0C, 0x0E, 0x40, 0x00,                                      // cmp eax, 0x400700 + 0xc + 0x10 * 0x70
    0x7C, 0xE1,                                                        // jl (the mov ecx)
    0xF3, 0x0F, 0x11, 0x8C, 0x24, 0x10, 0x01, 0x00, 0x00,              // movss [esp + 0x110], xmm1
    0xF3, 0x0F, 0x11, 0x94, 0x24, 0x14, 0x01, 0x00, 0x00,              // movss [esp + 0x114], xmm2
    0xF3, 0x0F, 0x11, 0x9C, 0x24, 0x18, 0x01, 0x00, 0x00,              // movss [esp + 0x118], xmm3
    0xF3, 0x0F, 0x11, 0x84, 0x24, 0x1C, 0x01, 0x00, 0x00,              // movss [esp + 0x11c], xmm0
    0xF3, 0x0F, 0x11, 0xA4, 0x24, 0x20, 0x01, 0x00, 0x00,              // movss [esp + 0x120], xmm4
    0xF3, 0x0F, 0x11, 0xAC, 0x24, 0x24, 0x01, 0x00, 0x00,              // movss [esp + 0x124], xmm5
    0xF3, 0x0F, 0x11, 0xB4, 0x24, 0x28, 0x01, 0x00, 0x00,              // movss [esp + 0x128], xmm6
    0xF3, 0x0F, 0x11, 0x84, 0x24, 0x2C, 0x01, 0x00, 0x00,              // movss [esp + 0x12c], xmm0
    0x88, 0x9C, 0x24, 0x30, 0x01, 0x00, 0x00,                          // mov byte [esp + 0x130], bl
    0xC7, 0x84, 0x24, 0xC8, 0x00, 0x00, 0x00, 0x00, 0x07, 0x40, 0x00,  // mov dword [esp + 0xc8], 0x400700
    0xC7, 0x84, 0x24, 0xF0, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,  // mov dword [esp + 0xf0], 1
    0x33, 0xC0,                                                        // xor eax, eax
    0x8B, 0x4C, 0x84, 0x14,                                            // mov ecx, [esp + eax*4 + 0x14]
    0x89, 0x8C, 0x84, 0xD0, 0x00, 0x00, 0x00,                          // mov [esp + eax*4 + 0xd0], ecx
    0x40,                                                              // inc eax
    0x3B, 0x84, 0x24, 0xF0, 0x00, 0x00, 0x00,                          // cmp eax, [esp + 0xf0]
    0x7C, 0xEB,                                                        // jl (the mov ecx)
    0x89, 0x94, 0x24, 0xF4, 0x00, 0x00, 0x00,                          // mov [esp + 0xf4], edx
    0x8D, 0x94, 0x24, 0xC0, 0x00, 0x00, 0x00};                         // lea edx, [esp + 0xc0]
const std::initializer_list<int> kProbeCall = {
    0x52,                                                              // push edx (the Params)
    0x89, 0xB4, 0x24, 0x00, 0x01, 0x00, 0x00,                          // mov [esp + 0x100], esi
    0xC6, 0x84, 0x24, 0x04, 0x01, 0x00, 0x00, 0x07,                    // mov byte [esp + 0x104], 7
    0xC7, 0x84, 0x24, 0x08, 0x01, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00,  // mov dword [esp + 0x108], 0x10
    0xE8};                                                             // call core
constexpr std::size_t kProbeBuildAt = 0x180, kProbeCallAt = kProbeBuildAt + 169, kProbeCoreAt = 0x300;
// Where in kProbeBuild the floats start, and the skip loop's store.
constexpr std::size_t kProbeFloats = kProbeBuildAt + 31, kProbeSkipStore = kProbeFloats + 72 + 7 + 22 + 2 + 4;

std::vector<std::uint8_t> ProbeImage() {
    std::vector<std::uint8_t> image(0x800, 0xCC);
    Place(image, 0x100, {0x55,         // push ebp
                         0x8B, 0xEC});  // mov ebp, esp
    for (std::size_t i = 0x103; i < kProbeBuildAt; ++i) image[i] = 0x90;  // nop
    PlaceProbeKinds(image, 0x110);
    // Where the jne past the vehicle lands.
    Place(image, 0x110 + 52 + 0x30, {0x8B, 0x49, 0x40});  // mov ecx, [ecx + 0x40]
    Place(image, kProbeBuildAt, kProbeBuild);
    Place(image, kProbeCallAt, kProbeCall);
    Put32(image, kProbeCallAt + 28, static_cast<std::uint32_t>(kProbeCoreAt - (kProbeCallAt + 32)));
    Place(image, kProbeCoreAt, {0x55,         // the core: push ebp
                                0x8B, 0xEC});  // mov ebp, esp
    return image;
}

void ProbeIsFound() {
    const std::uintptr_t base = 0x400000;
    CHECK(kProbeBuild.size() == kProbeCallAt - kProbeBuildAt);
    std::vector<std::uint8_t> image = ProbeImage();
    std::string why;
    const auto p = FindProbe(image.data(), image.size(), base, why);
    CHECK(p && p->core == base + kProbeCoreAt && p->most == 0x10 && p->ragdollFlags == 0x10 && p->kind == 0x30 &&
          p->kindShift == 5 && p->kindMask == 7 && p->pedKind == 2 && p->vehicleKind == 5 && p->pedInst == 0x1000 &&
          p->vehicleInst == 0x80 && p->entityInst == 0x40);
    CHECK(p && p->params.results == 0x8 && p->params.skips == 0x10 && p->params.skipCount == 0x30 &&
          p->params.flags == 0x34 && p->params.types == 0x3C && p->params.seven == 0x40 && p->params.most == 0x44 &&
          p->params.start == 0x50 && p->params.end == 0x60 && p->params.one == 0x70);
    CHECK(p && p->hit.size == 0x70 && p->hit.instance == 4 && p->hitLevelIndex == 8 && p->hit.position == 0);
    // A call into the middle of a function is not the core's.
    image[kProbeCoreAt - 1] = 0x90;
    CHECK(!FindProbe(image.data(), image.size(), base, why).has_value());
    image[kProbeCoreAt - 1] = 0xCC;
    // More hits than the backend has room for.
    Put32(image, kProbeCallAt + 23, Probe::kMostHits + 1);
    CHECK(!FindProbe(image.data(), image.size(), base, why).has_value());
    Put32(image, kProbeCallAt + 23, 0x10);
    // An and of 0x80 or over sign-extends: not a mask this reads.
    image[0x110 + 8] = 0x87;
    CHECK(!FindProbe(image.data(), image.size(), base, why).has_value());
    image[0x110 + 8] = 0x07;
    // A second line-of-sight test of the same shape: neither is taken.
    std::vector<std::uint8_t> twice(0x800, 0xCC);
    std::copy(image.begin(), image.begin() + 0x400, twice.begin());
    std::copy(image.begin() + 0x100, image.begin() + 0x260, twice.begin() + 0x500);
    Put32(twice, 0x400 + kProbeCallAt + 28, static_cast<std::uint32_t>(kProbeCoreAt - (0x400 + kProbeCallAt + 32)));
    CHECK(FindProbe(twice.data(), 0x400, base, why).has_value());
    CHECK(!FindProbe(twice.data(), twice.size(), base, why).has_value() && why.find("2 places") != std::string::npos);
    // Any other entity's instance not read where the jne lands: not this shape.
    image[0x110 + 52 + 0x30 + 1] = 0x48;
    CHECK(!FindProbe(image.data(), image.size(), base, why).has_value() && !why.empty());
    image[0x110 + 52 + 0x30 + 1] = 0x49;
    // A call handed another constant than 7 is not the probe's.
    image[kProbeCallAt + 15] = 0x03;
    CHECK(!FindProbe(image.data(), image.size(), base, why).has_value());
    image[kProbeCallAt + 15] = 0x07;
    CHECK(FindProbe(image.data(), image.size(), base, why).has_value());
    // The Params' build read off the code, each part refused alone.
    const auto refused = [&](const std::vector<std::uint8_t>& changed, const char* said) {
        return !FindProbe(changed.data(), changed.size(), base, why).has_value() && why.find(said) != std::string::npos;
    };
    const auto refusedWith = [&](std::size_t at, std::initializer_list<int> code) {
        std::vector<std::uint8_t> changed = image;
        Place(changed, at, code);
        return refused(changed, "Params");
    };
    // Seven floats, not two points.
    CHECK(refusedWith(kProbeFloats, {0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90}));
    // The end 0x14 past the start, not 0x10.
    CHECK(refusedWith(kProbeFloats + 4 * 9 + 5, {0x24, 0x01}));
    // A second byte stored into the Params, in place of the skip count's 1.
    CHECK(refusedWith(kProbeFloats + 72 + 7 + 11, {0x88, 0x9C, 0x24, 0x2C, 0x01, 0x00, 0x00, 0x90, 0x90, 0x90, 0x90}));
    // A hits array that does not hold as many hits as the call asks for.
    CHECK(refusedWith(kProbeBuildAt + 24, {0x3D, 0x0C, 0x0F, 0x40, 0x00}));
    // No loop copying the skipped instances.
    CHECK(refusedWith(kProbeSkipStore, {0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90}));
    // The flags not stored just before the Params' address is taken.
    CHECK(refusedWith(kProbeCallAt - 14, {0x89, 0x9C}));
    // Hits whose size is not a multiple of 16: 0x10 hits of 0x68 bytes.
    std::vector<std::uint8_t> odd = image;
    Place(odd, kProbeBuildAt + 23, {0x98});                          // sub eax, -0x68
    Place(odd, kProbeBuildAt + 24, {0x3D, 0x8C, 0x0D, 0x40, 0x00});  // cmp eax, 0x400700 + 0xc + 0x10 * 0x68
    CHECK(refused(odd, "probe hits"));
}

// The measuring function both reader tests call: the distance between the
// points at ecx and [esp + 4].
const std::initializer_list<int> kDistance = {
    0x8B, 0x44, 0x24, 0x04,              // mov eax, [esp + 4]
    0xD9, 0x01, 0xD8, 0x20,              // fld [ecx]; fsub [eax]
    0xD9, 0x41, 0x04, 0xD8, 0x60, 0x04,  // fld [ecx + 4]; fsub [eax + 4]
    0xD9, 0x41, 0x08, 0xD8, 0x60, 0x08,  // fld [ecx + 8]; fsub [eax + 8]
    0xDC, 0xC8,                          // fmul st(0), st(0)
    0xD9, 0xFA,                          // fsqrt
    0xC2, 0x04, 0x00};                   // ret 4

// A caller of `fn` that takes the hits as its second argument and measures
// from the point at the hit's +0x20 to the start, inline (`inlined`, z read
// from [esp + zAt]) or through the distance function.
void PlaceHitReader(std::vector<std::uint8_t>& image, std::size_t at, std::size_t fn, std::size_t distance, bool inlined,
                    int zAt) {
    Place(image, at, {0x6A, 0x01,              // push 1
                      0x8D, 0x54, 0x24, 0x44,  // lea edx, [esp + 0x44] (the hits, 0x4c past esp at the call)
                      0x52,                    // push edx
                      0x8D, 0x44, 0x24, 0x18,  // lea eax, [esp + 0x18] (the start, 0x1c past it)
                      0x50,                    // push eax
                      0xE8});                  // call fn
    Put32(image, at + 13, static_cast<std::uint32_t>(fn - (at + 17)));
    Place(image, at + 17, {0x83, 0xC4, 0x0C,   // add esp, 0xc
                           0x85, 0xC0,         // test eax, eax
                           0x74, 0x40});       // je
    if (inlined) {
        Place(image, at + 24, {0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x60,   // movss xmm1, [esp + 0x60] (the hit's +0x20)
                               0xF3, 0x0F, 0x5C, 0x4C, 0x24, 0x10,   // subss xmm1, [esp + 0x10]
                               0xF3, 0x0F, 0x10, 0x54, 0x24, 0x64,   // movss xmm2, [esp + 0x64]
                               0xF3, 0x0F, 0x5C, 0x54, 0x24, 0x14,   // subss xmm2, [esp + 0x14]
                               0xF3, 0x0F, 0x10, 0x44, 0x24, zAt,    // movss xmm0, [esp + zAt]
                               0xF3, 0x0F, 0x5C, 0x44, 0x24, 0x18,   // subss xmm0, [esp + 0x18]
                               0xC3});                               // ret
    } else {
        Place(image, at + 24, {0x8D, 0x4C, 0x24, 0x60,  // lea ecx, [esp + 0x60] (the hit's +0x20)
                               0x51,                    // push ecx
                               0x8D, 0x4C, 0x24, 0x14,  // lea ecx, [esp + 0x14] (the start)
                               0xE8});                  // call distance
        Put32(image, at + 34, static_cast<std::uint32_t>(distance - (at + 38)));
        Place(image, at + 38, {0xC3});  // ret
    }
}

void HitPositionIsFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x1000, 0xCC);
    constexpr std::size_t fn = 0x100, distance = 0x180;
    Place(image, fn, {0x55, 0x8B, 0xEC, 0x5D, 0xC3});  // push ebp; mov ebp, esp; pop ebp; ret
    Place(image, distance, kDistance);
    for (std::size_t i = 0x200; i < 0x900; ++i) image[i] = 0x90;  // nop
    std::string why;
    // No caller: nothing to read it from.
    CHECK(!FindHitPosition(image.data(), image.size(), base, base + fn, 1, 0x70, why) && !why.empty());
    PlaceHitReader(image, 0x400, fn, distance, true, 0x68);
    CHECK(FindHitPosition(image.data(), image.size(), base, base + fn, 1, 0x70, why) == 0x20u);
    PlaceHitReader(image, 0x500, fn, distance, false, 0);
    CHECK(FindHitPosition(image.data(), image.size(), base, base + fn, 1, 0x70, why) == 0x20u);
    // The hits taken as the last argument, the start: every reader's two points then lie in the same hit.
    CHECK(!FindHitPosition(image.data(), image.size(), base, base + fn, 0, 0x70, why));
    // Hits too short to hold the point.
    CHECK(!FindHitPosition(image.data(), image.size(), base, base + fn, 1, 0x28, why));
    // Two readers that disagree.
    PlaceHitReader(image, 0x600, fn, distance, false, 0);
    image[0x600 + 27] = 0x70;  // lea ecx, [esp + 0x70]: the hit's +0x30
    CHECK(!FindHitPosition(image.data(), image.size(), base, base + fn, 1, 0x70, why) &&
          why.find("agree") != std::string::npos);
    image[0x600 + 27] = 0x60;
    // An inline reader that reads z from elsewhere shows nothing; the others still do.
    PlaceHitReader(image, 0x700, fn, distance, true, 0x6C);
    CHECK(FindHitPosition(image.data(), image.size(), base, base + fn, 1, 0x70, why) == 0x20u);
    // A function that is not a distance shows nothing, and with the inline readers gone nothing is left.
    image[distance + 23] = 0xFB;  // fsincos
    for (const std::size_t at : {std::size_t{0x400}, std::size_t{0x700}}) Place(image, at + 24, {0xC3});
    CHECK(!FindHitPosition(image.data(), image.size(), base, base + fn, 1, 0x70, why));
}

// GTA IV's line test, the other caller of its world probe that walks a static
// results array, and a caller of the line test that measures from the hit, in
// this test's own layout: results of 0x50 bytes, the instance at +8, the
// position at +0x20.
void LineTestHitsAreFound() {
    const std::uintptr_t base = 0x400000;
    std::vector<std::uint8_t> image(0x2000, 0xCC);
    constexpr std::size_t test = 0x100, probe = 0x200, walker = 0x300, distance = 0x480, caller = 0x600;
    constexpr std::uint32_t array = base + 0x1800;
    Place(image, test, {0x55,                    // push ebp
                        0x8B, 0xEC,              // mov ebp, esp
                        0xFF, 0x75, 0x14,        // push [ebp + 0x14]
                        0x8D, 0x44, 0x24, 0x1C,  // lea eax, [esp + 0x1c]
                        0x50,                    // push eax
                        0xE8});                  // call probe
    Put32(image, test + 12, static_cast<std::uint32_t>(probe - (test + 16)));
    Place(image, test + 16, {0x8B, 0xE5,   // mov esp, ebp
                             0x5D,         // pop ebp
                             0xC3});       // ret
    Place(image, probe, {0x55, 0x8B, 0xEC,     // push ebp; mov ebp, esp
                         0x5D,                 // pop ebp
                         0xC2, 0x20, 0x00});   // ret 0x20
    Place(image, walker, {0x55, 0x8B, 0xEC,    // push ebp; mov ebp, esp
                          0xB8});              // mov eax, array
    Put32(image, walker + 4, array);
    Place(image, walker + 8, {0xC7, 0x00, 0x00, 0x00, 0x00, 0x00,  // mov dword [eax], 0
                              0x83, 0xC0, 0x50,                    // add eax, 0x50
                              0x3D});                              // cmp eax, array + 0x500
    Put32(image, walker + 18, array + 0x500);
    Place(image, walker + 22, {0x7C, 0xF0,     // jl (the mov dword)
                               0x68});         // push array
    Put32(image, walker + 25, array);
    Place(image, walker + 29, {0xE8});         // call probe
    Put32(image, walker + 30, static_cast<std::uint32_t>(probe - (walker + 34)));
    Place(image, walker + 34, {0xBE});         // mov esi, array + 0x10
    Put32(image, walker + 35, array + 0x10);
    Place(image, walker + 39, {0x8B, 0x56, 0xF8,  // mov edx, [esi - 8]
                               0x85, 0xD2,        // test edx, edx
                               0x74, 0x00,        // je
                               0x83, 0xC6, 0x50,  // add esi, 0x50
                               0xC3});            // ret
    Place(image, distance, kDistance);
    for (std::size_t i = 0x500; i < 0x700; ++i) image[i] = 0x90;  // nop
    Place(image, caller, {0x6A, 0x01,              // push 1
                          0x6A, 0x06,              // push 6
                          0x8D, 0x44, 0x24, 0x48,  // lea eax, [esp + 0x48] (the results, 0x58 past esp at the call)
                          0x50,                    // push eax
                          0x6A, 0x00,              // push 0
                          0x8D, 0x44, 0x24, 0x18,  // lea eax, [esp + 0x18] (the end)
                          0x50,                    // push eax
                          0x8D, 0x44, 0x24, 0x24,  // lea eax, [esp + 0x24] (the start)
                          0x50,                    // push eax
                          0xE8});                  // call test
    Put32(image, caller + 22, static_cast<std::uint32_t>(test - (caller + 26)));
    Place(image, caller + 26, {0x83, 0xC4, 0x18,        // add esp, 0x18
                               0x8D, 0x4C, 0x24, 0x60,  // lea ecx, [esp + 0x60] (the results' +0x20)
                               0x51,                    // push ecx
                               0x8D, 0x4C, 0x24, 0x14,  // lea ecx, [esp + 0x14] (the start)
                               0xE8});                  // call distance
    Put32(image, caller + 39, static_cast<std::uint32_t>(distance - (caller + 43)));
    Place(image, caller + 43, {0xC3});
    std::string why;
    const auto l = FindLineTestHits(image.data(), image.size(), base, base + test, why);
    CHECK(l && l->size == 0x50 && l->instance == 8 && l->position == 0x20);
    // A walk that does not step a result at a time is not read.
    image[walker + 48] = 0x40;
    CHECK(!FindLineTestHits(image.data(), image.size(), base, base + test, why) && !why.empty());
    image[walker + 48] = 0x50;
    // Results whose size is not a multiple of 16.
    image[walker + 16] = 0x48;
    image[walker + 48] = 0x48;
    Put32(image, walker + 18, array + 0x480);
    CHECK(!FindLineTestHits(image.data(), image.size(), base, base + test, why) &&
          why.find("multiple of 16") != std::string::npos);
    image[walker + 16] = 0x50;
    image[walker + 48] = 0x50;
    Put32(image, walker + 18, array + 0x500);
    // The array cleared is not the one handed to the probe.
    Put32(image, walker + 25, array + 0x10);
    CHECK(!FindLineTestHits(image.data(), image.size(), base, base + test, why));
    Put32(image, walker + 25, array);
    // The line test's first call not handed its results.
    image[test + 5] = 0x10;
    CHECK(!FindLineTestHits(image.data(), image.size(), base, base + test, why) &&
          why.find("first call") != std::string::npos);
    image[test + 5] = 0x14;
    CHECK(FindLineTestHits(image.data(), image.size(), base, base + test, why).has_value());
}

// A stand-in for Max Payne 3's probe core: four hits, the farther first, the
// third empty and the last the nearest, laid out as g_fakeProbe says, and what
// it was handed kept for the test to read.
const Probe* g_fakeProbe = nullptr;
std::uint8_t g_params[ProbeParams::kRoom];
int __cdecl FakeProbeCore(void* params) {
    const Probe& probe = *g_fakeProbe;
    auto* p = static_cast<std::uint8_t*>(params);
    std::memcpy(g_params, p, sizeof(g_params));
    std::uint8_t* hits;
    std::memcpy(&hits, p + probe.params.results, sizeof(hits));
    const auto hit = [&](int i, float y) {
        const std::uint32_t inst = 0x1234;
        std::memcpy(hits + i * probe.hit.size + probe.hit.instance, &inst, 4);
        const float at[3] = {1, y, 0};
        std::memcpy(hits + i * probe.hit.size + probe.hit.position, at, sizeof(at));
    };
    hit(0, 9.0f);
    hit(1, 4.0f);
    hit(3, 2.0f);
    const float empty[3] = {1, 1, 0};
    std::memcpy(hits + 2 * probe.hit.size + probe.hit.position, empty, sizeof(empty));
    return 4;
}
void* __fastcall FakeVehicleInst(void*, void*) { return reinterpret_cast<void*>(0x5678); }

void ProbeHitIsTheNearest() {
    Probe probe;
    probe.core = reinterpret_cast<std::uintptr_t>(&FakeProbeCore);
    probe.params = {0x8, 0x10, 0x30, 0x34, 0x3C, 0x40, 0x44, 0x50, 0x60, 0x70};
    probe.hit = {0x70, 4, 0x20};
    probe.hitLevelIndex = 8;
    probe.kind = 0x28;
    probe.kindShift = 6;
    probe.kindMask = 0xF;
    probe.pedKind = 4;
    probe.vehicleKind = 3;
    probe.pedInst = 0x40;
    probe.vehicleInst = 0x8;
    probe.entityInst = 0x34;
    probe.most = 32;
    g_fakeProbe = &probe;
    const Test test{probe.core, {}, probe};
    alignas(16) std::uint8_t ped[0x80] = {};
    const std::uint32_t pedWord = 4u << 6;
    std::memcpy(ped + 0x28, &pedWord, 4);
    void* pedInst = reinterpret_cast<void*>(0x4321);
    std::memcpy(ped + 0x40, &pedInst, sizeof(pedInst));
    const float a[3] = {1, 0, 0}, b[3] = {1, 20, 0};
    float at[3] = {};
    CHECK(line_test::Hit(test, a, b, ped, 0x86, at));
    CHECK(at[0] == 1.0f && at[1] == 2.0f && at[2] == 0.0f);
    const ProbeParams& q = probe.params;
    std::uint32_t flags, skips, most, types;
    void* skipped;
    std::memcpy(&flags, g_params + q.flags, 4);
    std::memcpy(&skips, g_params + q.skipCount, 4);
    std::memcpy(&most, g_params + q.most, 4);
    std::memcpy(&types, g_params + q.types, 4);
    std::memcpy(&skipped, g_params + q.skips, sizeof(skipped));
    CHECK(flags == 0x86 && skips == 1 && skipped == pedInst && most == 32 && types == 0xFFFFFFFFu);
    CHECK(g_params[q.seven] == 7 && g_params[q.one] == 1);
    float start[3], end[3];
    std::memcpy(start, g_params + q.start, sizeof(start));
    std::memcpy(end, g_params + q.end, sizeof(end));
    CHECK(start[1] == 0.0f && end[1] == 20.0f);
    // A vehicle's instance comes from its getter.
    alignas(16) std::uint8_t vehicle[0x80] = {};
    const std::uint32_t vehicleWord = 3u << 6;
    std::memcpy(vehicle + 0x28, &vehicleWord, 4);
    void* vtable[4] = {nullptr, nullptr, reinterpret_cast<void*>(&FakeVehicleInst), nullptr};
    void* vt = vtable;
    std::memcpy(vehicle, &vt, sizeof(vt));
    CHECK(line_test::Hit(test, a, b, vehicle, 0x86, at));
    std::memcpy(&skipped, g_params + q.skips, sizeof(skipped));
    CHECK(skipped == reinterpret_cast<void*>(0x5678));
    // Nothing to skip: no skips.
    CHECK(line_test::Hit(test, a, b, nullptr, 0x86, at));
    std::memcpy(&skips, g_params + q.skipCount, 4);
    CHECK(skips == 0);
    // Hits past the most asked for are not read.
    Probe three = probe;
    three.most = 3;
    g_fakeProbe = &three;
    CHECK(line_test::Hit(Test{three.core, {}, three}, a, b, nullptr, 0x86, at) && at[1] == 4.0f);
    g_fakeProbe = nullptr;
}

std::uint32_t g_yield = 0;
std::uint32_t FakeRead(std::uintptr_t) { return g_yield; }

void SwitchYieldsWhileANativeReadsTrue() {
    profile::FirstPerson section;
    section.headBone = 0x4b5;
    section.eyeM[1] = 0.08;
    section.eyeM[2] = 0.14;
    section.nearClipM = 0.1;
    section.yieldWhile = {"is_bullet_camera_active"};
    first_person::Game game{reinterpret_cast<std::uintptr_t>(&FakePlayer), reinterpret_cast<std::uintptr_t>(&FakeBone)};
    game.yieldWhile = {{"is_bullet_camera_active", 1}};
    game.read = &FakeRead;
    first_person::Switch s(section, game);
    const float cam[16] = {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 10, 17, 2.6f, 1};
    uht::rage::SharedView v;
    s.Flip();
    bool atEye = false;
    for (int i = 0; i < 200 && !atEye; ++i) {
        Sleep(10);
        s.Frame(cam, "", 45.0, v);
        atEye = uht::test::Near(v.location.y, -2014, 1e-2);
    }
    // No camera tree is read: the eye is drawn with no camera types listed.
    CHECK(atEye);
    g_yield = 1;
    CHECK(!s.Frame(cam, "", 45.0, v) && uht::test::Near(v.location.y, -1700, 1e-3));
    g_yield = 0;
    CHECK(s.Frame(cam, "", 45.0, v));
}

void __cdecl AnswersSeven(void** ctx) { *static_cast<std::uint32_t*>(ctx[0]) = 7; }

void NoArgNativeIsCalled() { CHECK(CallNoArgs(reinterpret_cast<std::uintptr_t>(&AnswersSeven)) == 7); }

void Run(const char* name, void (*test)()) {
    try {
        test();
    } catch (const std::exception& e) {
        ++uht::test::g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

std::string ReadFile(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error(std::string("cannot open ") + path);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// GTA IV build 14009960 declares a final section that extends 3072 bytes beyond SizeOfImage.
std::size_t MappedBytes(std::size_t imageSize, std::uint32_t va, std::uint32_t vsize, std::uint32_t rawSize) {
    if (va > imageSize) throw std::runtime_error("section starts beyond SizeOfImage");
    return std::min<std::size_t>({imageSize - va, vsize, rawSize});
}

void MappedSections() {
    CHECK(MappedBytes(29254656, 28229632, 1028096, 1028096) == 1025024);
    CHECK(MappedBytes(4096, 1024, 100, 512) == 100);
    CHECK(MappedBytes(4096, 1024, 512, 100) == 100);
    CHECK(MappedBytes(4096, 4096, 100, 0) == 0);
}

// RAGE_IV_IMAGE names an installed GTAIV.exe, and RAGE_MP3_IMAGE an installed
// MaxPayne3.exe: the exe file is mapped here by its sections, as loaded, at the
// ImageBase its header names (nothing in it runs). Every finder that game uses
// runs over it with its shipped profile's values and must find its target, and
// Max Payne 3's probe must find nothing in GTA IV. A finder finds nothing unless
// exactly one place matches, so each line printed is the only match. `shipped`
// is the game's profile.
void InstalledExe(const char* path, bool mp3, const std::filesystem::path& shipped) {
    const std::string disk = ReadFile(path);
    std::uint32_t pe = 0, base32 = 0, imageSize = 0, headers = 0, stamp = 0;
    std::uint16_t sections = 0, optionalSize = 0;
    if (disk.size() < 0x1000 || disk.compare(0, 2, "MZ") != 0) throw std::runtime_error(std::string(path) + " is not a PE file");
    std::memcpy(&pe, disk.data() + 0x3C, 4);
    if (pe > disk.size() - 0x100) throw std::runtime_error(std::string(path) + " is not a PE file");
    std::memcpy(&sections, disk.data() + pe + 6, 2);
    std::memcpy(&stamp, disk.data() + pe + 8, 4);
    std::memcpy(&optionalSize, disk.data() + pe + 20, 2);
    std::memcpy(&base32, disk.data() + pe + 24 + 28, 4);
    std::memcpy(&imageSize, disk.data() + pe + 24 + 56, 4);
    std::memcpy(&headers, disk.data() + pe + 24 + 60, 4);
    if (headers > disk.size() || headers > imageSize) throw std::runtime_error(std::string(path) + "'s headers run past it");
    std::string file(imageSize, char{0});
    std::memcpy(file.data(), disk.data(), headers);
    for (std::uint16_t k = 0; k < sections; ++k) {
        const std::size_t h = pe + 24 + optionalSize + 40u * k;
        if (h + 40 > disk.size()) throw std::runtime_error(std::string(path) + "'s section table runs past it");
        std::uint32_t vsize = 0, va = 0, rawSize = 0, raw = 0;
        std::memcpy(&vsize, disk.data() + h + 8, 4);
        std::memcpy(&va, disk.data() + h + 12, 4);
        std::memcpy(&rawSize, disk.data() + h + 16, 4);
        std::memcpy(&raw, disk.data() + h + 20, 4);
        const std::size_t n = MappedBytes(file.size(), va, vsize, rawSize);
        if (raw > disk.size() || n > disk.size() - raw)
            throw std::runtime_error(std::string(path) + "'s sections run past it");
        std::memcpy(file.data() + va, disk.data() + raw, n);
    }
    const auto* image = reinterpret_cast<const std::uint8_t*>(file.data());
    const std::size_t size = file.size();
    const std::uintptr_t base = base32;
    const std::string name = shipped.filename().string();
    const profile::Profile p = profile::Parse(ReadFile(shipped.string().c_str()), name);
    std::printf("%s: %zu bytes, loaded at 0x%x, PE timestamp 0x%08x\n", path, size, base32, stamp);

    std::string why;
    const auto rva = [&](const char* what, const std::optional<std::uintptr_t>& at) {
        CHECK(at.has_value());
        if (at)
            std::printf("  %s: RVA 0x%x\n", what, static_cast<unsigned>(*at - base));
        else
            std::printf("  %s: not found: %s\n", what, why.c_str());
    };
    const auto table = FindNativesIn(image, size, base, 1000, why);
    CHECK(table.has_value());
    if (!table) {
        std::printf("  natives: not found: %s\n", why.c_str());
        return;
    }
    std::printf("  natives: %zu behind the registrar at RVA 0x%x\n", table->handlers.size(),
                static_cast<unsigned>(table->registrar - base));
    CHECK(table->registration == (mp3 ? Registration::Cell : Registration::Direct));
    const auto handler = [&](const std::string& name) -> std::uintptr_t {
        const auto it = table->handlers.find(p.natives.at(name));
        CHECK(it != table->handlers.end());
        if (it == table->handlers.end()) return 0;
        std::printf("  native %s: handler at RVA 0x%x\n", name.c_str(), static_cast<unsigned>(it->second - base));
        return it->second;
    };
    // Where the viewport keeps its parts, as the profiles gave them before they
    // were read from the code: 0x10, 0x40 and 0x1c0 in both games, the lens 0x2b8
    // in GTA IV 1.2.0.59 and 0x338 in Max Payne 3's Steam exe of 2026-11-11.
    const auto vtable = FindVtable(image, size, base, p.viewport.viewportClass, why);
    rva("FindVtable", vtable);
    const auto grc = vtable ? FindRenderViewport(image, size, base, *vtable, why) : std::nullopt;
    CHECK(grc == std::optional<std::uint32_t>(0x10));
    if (grc)
        std::printf("  FindRenderViewport: +0x%x\n", *grc);
    else
        std::printf("  FindRenderViewport: not found: %s\n", why.c_str());
    const auto setter = FindCameraSetter(image, size, base, why);
    CHECK(setter && setter->camera == 0x40);
    if (setter)
        std::printf("  FindCameraSetter: RVA 0x%x, camera +0x%x\n", static_cast<unsigned>(setter->function - base), setter->camera);
    else
        std::printf("  FindCameraSetter: not found: %s\n", why.c_str());
    rva("FindPlayerPed", FindPlayerPed(image, size, base, why));
    const auto perspective = FindPerspective(image, size, base, why);
    CHECK(perspective && perspective->lens == (mp3 ? 0x338u : 0x2b8u) && perspective->projection == 0x1c0);
    if (perspective)
        std::printf("  FindPerspective: RVA 0x%x, lens +0x%x, projection +0x%x\n",
                    static_cast<unsigned>(perspective->function - base), perspective->lens, perspective->projection);
    else
        std::printf("  FindPerspective: not found: %s\n", why.c_str());
    rva("FindBoneMatrix", FindBoneMatrix(image, size, base, handler(p.firstPerson->bonePosition), why));
    const auto vehicle = FindInVehicle(image, size, base, handler(p.collision.inVehicle), why);
    CHECK(vehicle.has_value());
    if (vehicle)
        std::printf("  FindInVehicle: flags 0x%x, mask 0x%x, vehicle 0x%x\n", vehicle->flags, vehicle->mask, vehicle->vehicle);
    else
        std::printf("  FindInVehicle: not found: %s\n", why.c_str());
    const auto probe = FindProbe(image, size, base, why);
    if (mp3) {
        CHECK(probe.has_value() && !FindLineTest(image, size, base, why));
        const auto pedLook = FindPedLook(image, size, base, why);
        CHECK(pedLook.has_value());
        if (pedLook)
            std::printf("  FindPedLook: function RVA 0x%x, look RVA 0x%x, ik 0x%x\n",
                        static_cast<unsigned>(pedLook->function - base), static_cast<unsigned>(pedLook->look - base), pedLook->ik);
        else
            std::printf("  FindPedLook: not found: %s\n", why.c_str());
        // GTA IV's reticle getter must not match, or the backend would take its route.
        CHECK(!FindReticlePoint(image, size, base, why).has_value());
        const auto crosshair = FindVtable(image, size, base, "UICrosshair", why);
        const auto layout = crosshair ? FindCrosshairLayout(image, size, base, *crosshair, why) : std::nullopt;
        CHECK(layout.has_value());
        if (layout)
            std::printf("  FindCrosshairLayout: layout RVA 0x%x, across +0x%x, down +0x%x (UICrosshair vtable RVA 0x%x)\n",
                        static_cast<unsigned>(layout->layout - base), layout->across, layout->down,
                        static_cast<unsigned>(*crosshair - base));
        else
            std::printf("  FindCrosshairLayout: not found: %s\n", why.c_str());
        CHECK(!p.adsAimBlend.empty());
        const auto blend = FindAimBlend(image, size, base, handler(p.adsAimBlend), why);
        CHECK(blend.has_value());
        if (blend)
            std::printf("  FindAimBlend: manager RVA 0x%x, active camera +0x%x, blend +0x%x, aim camera vtable RVA 0x%x\n",
                        static_cast<unsigned>(blend->manager - base), blend->camera, blend->blend,
                        static_cast<unsigned>(blend->vtable - base));
        else
            std::printf("  FindAimBlend: not found: %s\n", why.c_str());
        if (probe)
            std::printf("  FindProbe: core RVA 0x%x, most %d, ragdoll flags 0x%x\n", static_cast<unsigned>(probe->core - base),
                        probe->most, probe->ragdollFlags);
        else
            std::printf("  FindProbe: not found: %s\n", why.c_str());
        // As the backend had them before they were read from the code, in the
        // Steam exe of 2026-11-11.
        if (probe) {
            const ProbeParams& q = probe->params;
            CHECK(q.results == 0 && q.skips == 4 && q.skipCount == 0x84 && q.flags == 0x88 && q.types == 0x8c &&
                  q.seven == 0x90 && q.most == 0x94 && q.start == 0xb0 && q.end == 0xc0 && q.one == 0xd0);
            CHECK(probe->hit.size == 0x80 && probe->hit.instance == 0 && probe->hitLevelIndex == 4);
            std::printf("  FindProbe: Params results +0x%x, skips +0x%x, skipCount +0x%x, flags +0x%x, types +0x%x, seven "
                        "+0x%x, most +0x%x, start +0x%x, end +0x%x, one +0x%x; hits 0x%x, instance +0x%x, level index "
                        "+0x%x\n",
                        q.results, q.skips, q.skipCount, q.flags, q.types, q.seven, q.most, q.start, q.end, q.one,
                        probe->hit.size, probe->hit.instance, probe->hitLevelIndex);
            const auto position = FindProbeHitPosition(image, size, base, *probe, why);
            CHECK(position == 0x10u);
            if (position)
                std::printf("  FindProbeHitPosition: +0x%x\n", *position);
            else
                std::printf("  FindProbeHitPosition: not found: %s\n", why.c_str());
        }
        return;
    }
    CHECK(!probe);
    const auto lineTest = FindLineTest(image, size, base, why);
    rva("FindLineTest", lineTest);
    // 0x60 bytes, the instance at +0 and the position at +0x10 in 1.2.0.59, as
    // the backend had them before they were read from the code.
    const auto lineHits = lineTest ? FindLineTestHits(image, size, base, *lineTest, why) : std::nullopt;
    CHECK(lineHits && lineHits->size == 0x60 && lineHits->instance == 0 && lineHits->position == 0x10);
    if (lineHits)
        std::printf("  FindLineTestHits: size 0x%x, instance +0x%x, position +0x%x\n", lineHits->size, lineHits->instance,
                    lineHits->position);
    else
        std::printf("  FindLineTestHits: not found: %s\n", why.c_str());

    const auto point = FindReticlePoint(image, size, base, why);
    CHECK(point.has_value());
    if (point)
        std::printf("  FindReticlePoint: function RVA 0x%x, point offset 0x%x, hud RVA 0x%x\n",
                    static_cast<unsigned>(point->function - base), point->pointOffset, static_cast<unsigned>(point->hud - base));
    else
        std::printf("  FindReticlePoint: not found: %s\n", why.c_str());
    const auto tree = FindCameraTree(image, size, base, why);
    CHECK(tree.has_value());
    if (tree)
        std::printf("  FindCameraTree: root RVA 0x%x, find RVA 0x%x\n", static_cast<unsigned>(tree->root - base),
                    static_cast<unsigned>(tree->find - base));
    else
        std::printf("  FindCameraTree: not found: %s\n", why.c_str());
    const auto links = tree ? FindCameraLinks(image, size, base, tree->find, why) : std::nullopt;
    CHECK(links.has_value());
    if (links)
        std::printf("  FindCameraLinks: first child +0x%x, next +0x%x, previous +0x%x, flags +0x%x, type at vtable +0x%x\n",
                    links->firstChild, links->nextSibling, links->previousSibling, links->flags, links->typeSlot);
    else
        std::printf("  FindCameraLinks: not found: %s\n", why.c_str());
    CHECK(p.firstPerson && !p.firstPerson->strafeTask.empty());
    const auto moveVtable = FindVtable(image, size, base, p.firstPerson->strafeTask, why);
    const auto move = moveVtable ? FindMoveTask(image, size, base, *moveVtable, why) : std::nullopt;
    CHECK(move.has_value());
    if (move)
        std::printf("  FindMoveTask: update RVA 0x%x, strafes +0x%x, asked +0x%x, ratio +0x%x, set strafing RVA 0x%x, blender "
                    "+0x%x, flags +0x%x bit 0x%x, aside +0x%x, ahead +0x%x, desired heading +0x%x, matrix +0x%x\n",
                    static_cast<unsigned>(move->update - base), move->strafes, move->asked, move->ratio,
                    static_cast<unsigned>(move->setStrafing - base), move->blender, move->flags, move->strafing, move->aside,
                    move->ahead, move->desiredHeading, move->matrix);
    else
        std::printf("  FindMoveTask: not found: %s\n", why.c_str());
    CHECK(!p.firstPerson->followCamera.empty());
    const auto followVtable = FindVtable(image, size, base, p.firstPerson->followCamera, why);
    const auto follow = followVtable ? FindFollowCamera(image, size, base, *followVtable, why) : std::nullopt;
    CHECK(follow.has_value());
    // The profile's comment names slot 4.
    if (follow && followVtable) {
        std::uint32_t slot4;
        std::memcpy(&slot4, image + (*followVtable - base) + 16, sizeof(slot4));
        CHECK(follow->update == slot4);
    }
    if (follow)
        std::printf("  FindFollowCamera: update RVA 0x%x, position +0x%x\n", static_cast<unsigned>(follow->update - base),
                    follow->position);
    else
        std::printf("  FindFollowCamera: not found: %s\n", why.c_str());
    const auto look = FindHeadLook(image, size, base, why);
    CHECK(look.has_value());
    if (look)
        std::printf("  FindHeadLook: function RVA 0x%x, look RVA 0x%x, abort RVA 0x%x, target 0x%x, hash RVA 0x%x, "
                    "name RVA 0x%x, ik 0x%x\n",
                    static_cast<unsigned>(look->function - base), static_cast<unsigned>(look->look - base),
                    static_cast<unsigned>(look->abort - base), look->target, static_cast<unsigned>(look->hash - base),
                    static_cast<unsigned>(look->name - base), look->ik);
    else
        std::printf("  FindHeadLook: not found: %s\n", why.c_str());
}

void TheGtaIvProfileReads() {
    const profile::Profile p = profile::Parse(ReadFile(UHT_PROFILES_DIR "/GTAIV.toml"), "GTAIV.toml");
    CHECK(p.exes.size() == 1 && p.exes[0] == "GTAIV.exe");
    CHECK(!p.online.empty());
    CHECK(p.viewport.viewportClass == "CViewportGame");
    CHECK(p.reticle && p.reticle->lineFlags == 7 && p.reticle->distanceCm == 20000.0);
    CHECK(p.collision.enabled && p.collision.lineFlags == 7 && p.collision.inVehicle == "PED_IN_VEHICLE" &&
          p.collision.radiusCm == 15.0);
    CHECK(p.firstPerson && p.firstPerson->bonePosition == "PED_BONE_POSITION" && p.firstPerson->headBone == 0x4b5);
    CHECK(p.firstPerson && p.firstPerson->nearClipM * 100.0 < p.collision.radiusCm);
    CHECK(!p.lightAbsent.empty());
    CHECK(p.adsCameraTypes == std::vector<std::uint32_t>({27}));
    CHECK(p.firstPerson && p.firstPerson->strafeTask == "CTaskSimpleMovePlayer" && p.firstPerson->followCamera == "CCamFollowPed");
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "iv_tests.prerelease.inc"
#endif

int main() {
    Run("CrosshairAtEveryShape", CrosshairAtEveryShape);
    Run("FirstPersonHeldCrosshairComesNearer", FirstPersonHeldCrosshairComesNearer);
    Run("ProfileRefusals", ProfileRefusals);
    Run("NativesAreFound", NativesAreFound);
    Run("VtableIsFound", VtableIsFound);
    Run("RenderViewportIsFound", RenderViewportIsFound);
    Run("CameraSetterIsFound", CameraSetterIsFound);
    Run("NoArgNativeIsCalled", NoArgNativeIsCalled);
    Run("ReticlePointIsFound", ReticlePointIsFound);
    Run("LineTestIsFound", LineTestIsFound);
    Run("PlayerPedIsFound", PlayerPedIsFound);
    Run("HeadLookIsFound", HeadLookIsFound);
    Run("PerspectiveIsFound", PerspectiveIsFound);
    Run("CameraTreeIsFound", CameraTreeIsFound);
    Run("CameraLinksAreFound", CameraLinksAreFound);
    Run("CameraTreeHandsUpTheDrawnChild", CameraTreeHandsUpTheDrawnChild);
    Run("BoneMatrixIsFound", BoneMatrixIsFound);
    Run("EntityMatrixIsFound", EntityMatrixIsFound);
    Run("InVehicleIsFound", InVehicleIsFound);
    Run("MoveTaskIsFound", MoveTaskIsFound);
    Run("SprintIsOnlyStraightAhead", SprintIsOnlyStraightAhead);
    Run("HoldStrafesThePlayerAlongTheView", HoldStrafesThePlayerAlongTheView);
    Run("HoldLetsGoFromTheFrame", HoldLetsGoFromTheFrame);
    Run("FollowCameraIsFound", FollowCameraIsFound);
    Run("FollowCameraKeepsItsLineToThePlayer", FollowCameraKeepsItsLineToThePlayer);
    Run("EyeIsAheadOfTheHeadAlongTheView", EyeIsAheadOfTheHeadAlongTheView);
    Run("SwitchDrawsTheEyeUnderThePlayersCamera", SwitchDrawsTheEyeUnderThePlayersCamera);
    Run("EyeIsPulledBackFromAWall", EyeIsPulledBackFromAWall);
    Run("PointIsCarriedWithItsEntity", PointIsCarriedWithItsEntity);
    Run("EyeMovesWithTheCarSinceTheSkeletonWasBuilt", EyeMovesWithTheCarSinceTheSkeletonWasBuilt);
    Run("NativesAreFoundInCells", NativesAreFoundInCells);
    Run("CellNativeIsCalled", CellNativeIsCalled);
    Run("X87CameraSetterIsFound", X87CameraSetterIsFound);
    Run("Mp3PlayerPedIsFound", Mp3PlayerPedIsFound);
    Run("Mp3BoneMatrixIsFound", Mp3BoneMatrixIsFound);
    Run("Mp3InVehicleIsFound", Mp3InVehicleIsFound);
    Run("PedLookIsFound", PedLookIsFound);
    Run("AimBlendIsFound", AimBlendIsFound);
    Run("CrosshairLayoutIsFound", CrosshairLayoutIsFound);
    Run("ProbeIsFound", ProbeIsFound);
    Run("ProbeHitIsTheNearest", ProbeHitIsTheNearest);
    Run("HitPositionIsFound", HitPositionIsFound);
    Run("LineTestHitsAreFound", LineTestHitsAreFound);
    Run("SwitchYieldsWhileANativeReadsTrue", SwitchYieldsWhileANativeReadsTrue);
    Run("LeanStopsAtTheWall", LeanStopsAtTheWall);
    Run("MappedSections", MappedSections);
    Run("TheGtaIvProfileReads", TheGtaIvProfileReads);
    if (const char* path = std::getenv("RAGE_IV_IMAGE"); path && *path) {
        try {
            InstalledExe(path, false, std::filesystem::path(UHT_PROFILES_DIR) / "GTAIV.toml");
        } catch (const std::exception& e) {
            CHECK(false);
            std::printf("InstalledExe: %s\n", e.what());
        }
    } else {
        std::printf("No exe named in RAGE_IV_IMAGE: that installed-exe check did not run.\n");
    }
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
