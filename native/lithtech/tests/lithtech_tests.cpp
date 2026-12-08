// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "check.h"
#include "flash_place.h"
#include "frame.h"
#include "game_object.h"
#include "image.h"
#include "interfaces.h"
#include "profile.h"

#define UHT_PROFILES_DIR_W L"" UHT_PROFILES_DIR

using namespace uht;
using namespace uht::lithtech;

namespace {

lt::Rotation About(double x, double y, double z, double degrees) {
    const double h = degrees * kPi / 360.0;
    return {static_cast<float>(x * std::sin(h)), static_cast<float>(y * std::sin(h)), static_cast<float>(z * std::sin(h)),
            static_cast<float>(std::cos(h))};
}

bool NearVec(const lt::Vector& a, double x, double y, double z) {
    return test::Near(a.x, x, 1e-4) && test::Near(a.y, y, 1e-4) && test::Near(a.z, z, 1e-4);
}

// The engine's frame: x right, y up, z forward. A positive turn about +y turns
// the view right and about +x tips it down (fear-headtracking src/engine_boundary.h,
// measured in game).
void Frame() {
    CHECK(test::Near(ToShared(lt::Vector{1, 2, 3}).x, 3) && test::Near(ToShared(lt::Vector{1, 2, 3}).y, 1) &&
          test::Near(ToShared(lt::Vector{1, 2, 3}).z, 2));
    const lt::Vector back = FromShared(ToShared(lt::Vector{1, 2, 3}));
    CHECK(NearVec(back, 1, 2, 3));

    const Rot right = ToShared(About(0, 1, 0, 30));
    CHECK(test::Near(right.yaw, 30, 1e-4) && test::Near(right.pitch, 0, 1e-4) && test::Near(right.roll, 0, 1e-4));
    const Rot up = ToShared(About(1, 0, 0, -20));
    CHECK(test::Near(up.pitch, 20, 1e-4) && test::Near(up.yaw, 0, 1e-4));
    // About +z tips the top of the view left, which is negative roll in the shared frame.
    const Rot left = ToShared(About(0, 0, 1, 15));
    CHECK(test::Near(left.roll, -15, 1e-4));

    // A shared yaw of 90 looks down the engine's +x.
    CHECK(NearVec(Forward(FromShared(Rot{0, 90, 0})), 1, 0, 0));
    CHECK(NearVec(Forward(FromShared(Rot{90, 0, 0})), 0, 1, 0));

    const Rot r{12, -40, 7};
    const Rot round = ToShared(FromShared(r));
    CHECK(test::Near(round.pitch, r.pitch, 1e-3) && test::Near(round.yaw, r.yaw, 1e-3) && test::Near(round.roll, r.roll, 1e-3));

    // Mul applies the right-hand rotation first, as the engine's LTRotation does.
    const lt::Rotation both = Mul(About(0, 1, 0, 90), About(1, 0, 0, -90));
    CHECK(NearVec(Forward(both), 0, 1, 0));
    CHECK(NearVec(Rotate(Inverse(About(0, 1, 0, 90)), {1, 0, 0}), 0, 0, 1));
    CHECK(test::Near(AngleBetween({0, 0, 1}, {1, 0, 1}), 45, 1e-6));
    const lt::Rotation unit = Normalized({0, 2, 0, 2});
    CHECK(test::Near(unit.y, std::sqrt(0.5), 1e-6) && test::Near(unit.w, std::sqrt(0.5), 1e-6) && unit.x == 0 && unit.z == 0);

    // The pinhole projection: straight ahead is the centre, a point at the edge
    // of a 90 degree field is the edge, up is toward the top, behind is refused.
    constexpr double kQuarter = kPi / 2;
    const lt::RigidTransform eye{{10, 20, 30}, {0, 0, 0, 1}};
    ScreenPoint s;
    CHECK(Project(eye, {10, 20, 130}, kQuarter, kQuarter, s) && test::Near(s.x, 0.5) && test::Near(s.y, 0.5));
    CHECK(Project(eye, {110, 20, 130}, kQuarter, kQuarter, s) && test::Near(s.x, 1) && test::Near(s.y, 0.5));
    CHECK(Project(eye, {10, 70, 130}, kQuarter, kQuarter, s) && test::Near(s.y, 0.25));
    CHECK(!Project(eye, {10, 20, -5}, kQuarter, kQuarter, s));
    // Turned 30 degrees right, a point dead ahead of the unturned eye sits left of centre.
    const lt::RigidTransform turned{{10, 20, 30}, About(0, 1, 0, 30)};
    CHECK(Project(turned, {10, 20, 130}, kQuarter, kQuarter, s) && test::Near(s.x, 0.5 - 0.5 * std::tan(kQuarter / 3), 1e-5));
}

// F.E.A.R. 2's crosshair on its HUD movie's stage at 16:9, 21:9 and 32:9, and at
// 32:9 with a 16:9 picture between bars, against a pinhole written here from yaw and
// pitch. The stage is placed on only where it, the picture and the window are one
// shape; there every centred scale mode lays it alike, and the crosshair lands on the
// clean aim within half a pixel.
void Fear2CrosshairAtEveryShape() {
    namespace rendering = ::cameraunlock::rendering;
    struct Shape {
        rendering::DrawnPicture picture;
    };
    const Shape shapes[] = {{rendering::FullPicture(1920, 1080)},
                            {rendering::FullPicture(3440, 1440)},
                            {rendering::FullPicture(5120, 1440)},
                            {{5120, 1440, {1280, 0, 2560, 1440}}}};
    constexpr double kDeg = kPi / 180;
    const double tanY = std::tan(32.5 * kDeg);
    const double cleanYaw = 30, cleanPitch = 5;
    const lt::Vector cleanEye{100, -200, 300};
    struct Basis {
        lt::Vector right, up, forward;
    };
    const auto basisOf = [&](double yawDeg, double pitchDeg) {
        const double y = yawDeg * kDeg, p = pitchDeg * kDeg;
        return Basis{{static_cast<float>(std::cos(y)), 0, static_cast<float>(-std::sin(y))},
                     {static_cast<float>(-std::sin(y) * std::sin(p)), static_cast<float>(std::cos(p)),
                      static_cast<float>(-std::cos(y) * std::sin(p))},
                     {static_cast<float>(std::sin(y) * std::cos(p)), static_cast<float>(std::sin(p)),
                      static_cast<float>(std::cos(y) * std::cos(p))}};
    };
    const Basis clean = basisOf(cleanYaw, cleanPitch);
    const lt::Vector target{cleanEye.x + 1000 * clean.forward.x, cleanEye.y + 1000 * clean.forward.y,
                            cleanEye.z + 1000 * clean.forward.z};
    const rendering::HudScaleMode modes[] = {rendering::HudScaleMode::Stretch, rendering::HudScaleMode::ShowAll,
                                             rendering::HudScaleMode::NoBorder, rendering::HudScaleMode::FitHeight,
                                             rendering::HudScaleMode::FitWidth};
    const std::pair<double, double> turns[] = {{20, 0}, {-20, 0}, {0, 10}, {0, -10}, {20, 10}, {20, -10}, {-20, 10}, {-20, -10}};
    double worstOld = 0;
    for (const Shape& s : shapes) {
        const rendering::PixelRect& pic = s.picture.picture;
        const double w = s.picture.backBufferWidth, h = s.picture.backBufferHeight;
        const double shape = pic.width / pic.height;
        const double tanX = tanY * shape;
        const bool full = pic.width == w;
        const bool sixteenNine = full && std::fabs(shape - 16.0 / 9) < 1e-9;
        // The 1280x720 stage the crosshair was seen resting at the middle of, the
        // measured rest, and a stage the window's own size.
        CHECK(flash::StageUnsettled(639.75, 360.5, shape, w, h).empty() == sixteenNine);
        CHECK(flash::StageUnsettled(640, 360, shape, w, h).empty() == sixteenNine);
        CHECK(flash::StageUnsettled(w / 2, h / 2, shape, w, h).empty() == full);
        for (const auto& [yaw, pitch] : turns) {
            const Basis drawn = basisOf(cleanYaw + yaw, cleanPitch + pitch);
            for (const double lean : {0.0, 10.0}) {
                const lt::Vector eye{cleanEye.x - static_cast<float>(lean) * drawn.right.x, cleanEye.y - static_cast<float>(lean) * drawn.right.y,
                                     cleanEye.z - static_cast<float>(lean) * drawn.right.z};
                const lt::Vector v{target.x - eye.x, target.y - eye.y, target.z - eye.z};
                const double ahead = Dot(v, drawn.forward);
                const double wantX = pic.x + (1 + Dot(v, drawn.right) / ahead / tanX) / 2 * pic.width;
                const double wantY = pic.y + (1 - Dot(v, drawn.up) / ahead / tanY) / 2 * pic.height;
                ScreenPoint at;
                const lt::RigidTransform drawnEye{eye, FromShared(Rot{cleanPitch + pitch, cleanYaw + yaw, 0})};
                CHECK(Project(drawnEye, target, 2 * std::atan(tanX), 2 * std::atan(tanY), at));
                const auto off = [&](const rendering::PixelPoint& px) { return std::hypot(px.x - wantX, px.y - wantY); };
                for (const auto& [restX, restY] : {std::pair{640.0, 360.0}, std::pair{w / 2, h / 2}}) {
                    if (!flash::StageUnsettled(restX, restY, shape, w, h).empty()) continue;
                    const rendering::HudPoint stage = flash::OnStage(at, restX, restY, w, h);
                    for (const rendering::HudScaleMode mode : modes) {
                        rendering::HudSpace space = flash::StageOf(restX, restY);
                        space.mode = mode;
                        CHECK(off(rendering::HudToBackBuffer(stage, w, h, space)) < 0.5);
                    }
                }
                // The old mapping put the picture's fraction on the 1280x720 stage
                // stretched over the window: right only where GFx stretches it, or at
                // 16:9 where every mode agrees.
                const rendering::HudPoint old{2 * at.x * 640, 2 * at.y * 360};
                rendering::HudSpace stretched = flash::StageOf(640, 360), heldAt169 = flash::StageOf(640, 360);
                heldAt169.mode = rendering::HudScaleMode::ShowAll;
                if (sixteenNine) {
                    CHECK(off(rendering::HudToBackBuffer(old, w, h, stretched)) < 0.5);
                    CHECK(off(rendering::HudToBackBuffer(old, w, h, heldAt169)) < 0.5);
                } else if (full) {
                    // A stage held at 16:9 in the middle of a wider picture.
                    CHECK(off(rendering::HudToBackBuffer(old, w, h, stretched)) < 0.5);
                    if (yaw != 0) {
                        CHECK(off(rendering::HudToBackBuffer(old, w, h, heldAt169)) > 50);
                        worstOld = std::max(worstOld, off(rendering::HudToBackBuffer(old, w, h, heldAt169)));
                    }
                } else {
                    // Between bars a stage held at 16:9 lies over the picture, and a
                    // stretched one misses across.
                    CHECK(off(rendering::HudToBackBuffer(old, w, h, heldAt169)) < 0.5);
                    if (yaw != 0) {
                        CHECK(off(rendering::HudToBackBuffer(old, w, h, stretched)) > 50);
                        worstOld = std::max(worstOld, off(rendering::HudToBackBuffer(old, w, h, stretched)));
                    }
                }
            }
        }
    }
    std::printf("   F.E.A.R. 2's old stage mapping missed by up to %.0f px past 16:9 where the stage is not stretched\n", worstOld);
}

void Paths() {
    CHECK(ParsePath("console.FovY").root == Path::Root::Console);
    CHECK(ParsePath("console.FovY").name == "FovY");
    CHECK(ParsePath("light.carried").root == Path::Root::Light);
    CHECK(test::Throws([] { ParsePath("light.lamp"); }));
    CHECK(test::Throws([] { ParsePath("player.Health"); }));
    CHECK(test::Throws([] { ParsePath("console."); }));
    CHECK(test::Throws([] { ParsePath("console.2x"); }));
    const Path hud = ParsePath("flash._root.HUD._visible");
    CHECK(hud.root == Path::Root::Flash && hud.name == "_root.HUD._visible");
    CHECK(ParsePath("flash._global.g_bX").root == Path::Root::Flash);
    CHECK(test::Throws([] { ParsePath("flash.HUD._visible"); }));
    CHECK(test::Throws([] { ParsePath("flash._root."); }));
    CHECK(ParsePath("engine.game_mode").root == Path::Root::Engine);
    CHECK(test::Throws([] { ParsePath("engine.paused"); }));
    CHECK(ParsePath("view.zoomed").root == Path::Root::View && ParsePath("view.zoomed").name == "zoomed");
    CHECK(test::Throws([] { ParsePath("view.fov"); }));
}

// Every path a profile reads a value through, in the order the gates, [ads]
// and [zoom] give them: the order the HUD movie's values are watched in.
void ProfileReads() {
    const Profile p = Parse("schema = 1\n[game]\nengine = \"lithtech\"\n[flash]\nmovie_global = \"_global.g_x\"\n"
                            "[[gate]]\nkind = \"while_true\"\npath = \"console.A\"\nunless = [\"console.B\"]\n"
                            "unless_any = [\"flash._root.C\"]\n"
                            "[[gate]]\nkind = \"while_false\"\npath = \"view.zoomed\"\n"
                            "[ads]\naiming = \"console.D\"\n[zoom]\nbase = \"console.E\"\n",
                            "test");
    std::vector<std::string> seen;
    ForEachRead(p, [&](const Path& path) { seen.push_back(path.text); });
    CHECK(seen == std::vector<std::string>({"console.A", "console.B", "flash._root.C", "view.zoomed", "console.D", "console.E"}));
    std::size_t none = 0;
    ForEachRead(Parse("schema = 1\n[game]\nengine = \"lithtech\"\n", "test"), [&](const Path&) { ++none; });
    CHECK(none == 0);
}

// view.zoomed: magnified past kZoomedBelow, in half-angle tangents.
void ZoomState() {
    CHECK(Zoomed(65, 65) == false);
    CHECK(Zoomed(70, 65) == false);
    // F.E.A.R. 2's zoom settles at 26 to 36 degrees against 65.
    CHECK(Zoomed(36, 65) == true && Zoomed(26, 65) == true);
    // The edge: tan(31.6) / tan(32.5) is about 0.97, tan(30.5) / tan(32.5) about 0.92.
    CHECK(Zoomed(63.2, 65) == false && Zoomed(61, 65) == true);
    CHECK(!Zoomed(0, 65) && !Zoomed(36, 0) && !Zoomed(-1, 65) && !Zoomed(36, 180) && !Zoomed(std::nan(""), 65));
}

void Profiles() {
    const Profile defaults = Load(UHT_PROFILES_DIR_W, L"NoSuchGame.exe");
    CHECK(defaults.pausedGate && defaults.playerViewGate && defaults.collision.enabled);
    CHECK(!defaults.reticle && !defaults.head);
    CHECK(!defaults.light);

    const Profile fear = Load(UHT_PROFILES_DIR_W, L"FEAR.exe");
    CHECK(fear.name == "F.E.A.R.");
    CHECK(fear.reticle && fear.reticle->className == "CHUDCrosshair" && !fear.reticle->Flash());
    CHECK(fear.head && fear.head->socket == "Camera" && fear.head->head == "Head");
    // Found by its RTTI names, its layout read off the game code at load.
    CHECK(fear.light && fear.light->owner == "CPlayerMgr" && fear.light->className == "Flashlight" && !fear.light->noRtti &&
          fear.light->count == 0 && fear.light->effect.light == 0 && !fear.lightMultiplier);
    CHECK(Load(UHT_PROFILES_DIR_W, L"fear.EXE").name == "F.E.A.R.");
    CHECK(!HoldsOutsideSinglePlayer(fear, 3));
    {
        const std::string g = "schema = 1\n[game]\nengine = \"lithtech\"\n[[gate]]\npath = \"engine.game_mode\"\nvalue = 4\npvp = true\n";
        CHECK(HoldsOutsideSinglePlayer(Parse(g + "kind = \"unless_equals\"\n", "test"), 5));
        // A gate letting only the no-game mode through says nothing about single player.
        CHECK(!HoldsOutsideSinglePlayer(Parse(g + "kind = \"unless_equals\"\n", "test"), 4));
        // A gate that a match could get past does not stand in for IsMultiplayerExe.
        CHECK(!HoldsOutsideSinglePlayer(Parse(g + "kind = \"while_equals\"\n", "test"), 5));
        CHECK(!HoldsOutsideSinglePlayer(Parse(g + "kind = \"unless_equals\"\nunreadable = \"pass\"\n", "test"), 5));
        CHECK(!HoldsOutsideSinglePlayer(Parse(g + "kind = \"unless_equals\"\nunless = [\"console.X\"]\n", "test"), 5));
        const std::string notPvp =
            "schema = 1\n[game]\nengine = \"lithtech\"\n[[gate]]\npath = \"engine.game_mode\"\nvalue = 4\nkind = \"unless_equals\"\n";
        CHECK(!HoldsOutsideSinglePlayer(Parse(notPvp, "test"), 5));

        // CheckFits: what each executable can give.
        lt::FearLayout fearExe;  // F.E.A.R.: IsMultiplayerExe there, GetGameMode recognised
        fearExe.gameMode = true;
        fearExe.gameModeNone = 3;
        lt::FearLayout xp = fearExe;  // Extraction Point: no IsMultiplayerExe
        xp.multiplayerExe = false;
        xp.gameModeNone = 5;
        lt::FearLayout perseus = fearExe;  // Perseus Mandate: IsMultiplayerExe a stub
        perseus.expansion = true;
        const lt::FearLayout unknownMode;  // GetGameMode not recognised
        const Profile modeGate = Parse(g + "kind = \"unless_equals\"\n", "test");
        const std::string empty = "schema = 1\n[game]\nengine = \"lithtech\"\n";
        const Profile none = Parse(empty, "test");
        const Profile noAntiCheat = Parse(empty + "anticheat = []\n", "test");
        CHECK(!test::Throws([&] { CheckFits(modeGate, lt::Generation::Fear, fearExe); }));
        CHECK(!test::Throws([&] { CheckFits(modeGate, lt::Generation::Fear, xp); }));
        CHECK(!test::Throws([&] { CheckFits(none, lt::Generation::Fear, fearExe); }));
        // No IsMultiplayerExe: a profile gating player fights must tell a match.
        CHECK(test::Throws([&] { CheckFits(none, lt::Generation::Fear, xp); }));
        CHECK(test::Throws([&] { CheckFits(none, lt::Generation::Fear, perseus); }));
        CHECK(!test::Throws([&] { CheckFits(modeGate, lt::Generation::Fear, perseus); }));
        CHECK(test::Throws([&] { CheckFits(Parse(g + "kind = \"while_equals\"\n", "test"), lt::Generation::Fear, xp); }));
        // With no anti-cheat the pvp gates are lifted, and nothing needs telling.
        CHECK(!test::Throws([&] { CheckFits(noAntiCheat, lt::Generation::Fear, xp); }));
        CHECK(test::Throws([&] { CheckFits(modeGate, lt::Generation::Fear, unknownMode); }));
        CHECK(test::Throws([&] { CheckFits(modeGate, lt::Generation::Fear2, fearExe); }));
        const Profile consoleGate = Parse(empty + "[[gate]]\nkind = \"while_true\"\npath = \"console.X\"\n", "test");
        CHECK(!test::Throws([&] { CheckFits(consoleGate, lt::Generation::Fear, fearExe); }));
        CHECK(test::Throws([&] { CheckFits(consoleGate, lt::Generation::Fear2, fearExe); }));
        const Profile liftedBy =
            Parse(empty + "[[gate]]\nkind = \"while_true\"\npath = \"console.X\"\nunless = [\"engine.game_mode\"]\n", "test");
        CHECK(test::Throws([&] { CheckFits(liftedBy, lt::Generation::Fear, unknownMode); }));
        // view.zoomed is read in either engine, for [ads] or a gate, never as the zoom reference.
        const Profile zoomedAds = Parse(empty + "[ads]\naiming = \"view.zoomed\"\n", "test");
        CHECK(zoomedAds.ads && zoomedAds.ads->aiming.size() == 1 && zoomedAds.ads->aiming[0].root == Path::Root::View);
        CHECK(!test::Throws([&] { CheckFits(zoomedAds, lt::Generation::Fear2, fearExe); }));
        CHECK(!test::Throws([&] { CheckFits(zoomedAds, lt::Generation::Fear, fearExe); }));
        CHECK(!test::Throws([&] { Parse(empty + "[[gate]]\nkind = \"while_true\"\npath = \"view.zoomed\"\n", "test"); }));
        CHECK(test::Throws([&] { Parse(empty + "[zoom]\nbase = \"view.zoomed\"\n", "test"); }));
        CHECK(test::Throws([&] { Parse(empty + "[ads]\naiming = \"light.carried\"\n", "test"); }));
    }
    CHECK(test::Throws([&] { CheckFits(fear, lt::Generation::Fear2, {}); }));
    CHECK(!fear.flash);

    const std::string head = "schema = 1\n[game]\nengine = \"lithtech\"\n";
    const std::string light = "[light]\nowner = \"CPlayerMgr\"\nclass = \"Flashlight\"\n";
    const Profile p = Parse(head +
                                "[gates]\npaused = false\nplayer_view_cm = 90\n"
                                "[[gate]]\nkind = \"while_above\"\npath = \"console.CinematicMode\"\nvalue = 0\n"
                                "[[follow]]\ncomponent = \"light.carried\"\nmultiplier = 2\n" +
                                light + "[collision]\nradius_cm = 20\n",
                            "test");
    CHECK(!p.pausedGate && p.playerViewGate && test::Near(p.playerViewCm, 90));
    CHECK(p.gates.size() == 1 && p.gates[0].path.name == "CinematicMode");
    CHECK(p.light && p.lightMultiplier == 2.0 && p.light->className == "Flashlight" && p.light->stride == 0);
    CHECK(test::Near(p.collision.radiusCm, 20));

    CHECK(test::Throws([&] { Parse(head + "[[gate]]\nkind = \"while_true\"\npath = \"light.carried\"\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + "[[gate]]\nkind = \"view_near\"\npath = \"console.X\"\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + "[[follow]]\ncomponent = \"console.X\"\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + "[reticle]\n", "test"); }));
    // The HUD movie: [flash] names the global the game reads off it; a clip
    // crosshair and flash.* paths need it, and a crosshair is a class or a
    // clip, not both.
    const std::string movie = "[flash]\nmovie_global = \"_global.g_x\"\n";
    const std::string clip = "[reticle]\nclip = \"_root.a.b\"\n";
    const std::string hudGate = "[[gate]]\nkind = \"while_false\"\npath = \"flash._root.HUD._visible\"\n";
    const Profile flash = Parse(head + movie + clip + hudGate, "test");
    CHECK(flash.flash && flash.reticle->Flash() && flash.gates.size() == 1 && flash.gates[0].path.root == Path::Root::Flash);
    CHECK(test::Throws([&] { Parse(head + clip, "test"); }));
    CHECK(test::Throws([&] { Parse(head + hudGate, "test"); }));
    CHECK(test::Throws([&] { Parse(head + movie + clip + "class = \"CHUDCrosshair\"\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + "[flash]\nmovie_global = \"g_x\"\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + "[flash]\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + movie + "[reticle]\nclip = \"HUD.a\"\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + movie + "[reticle]\nclip = \"_root.a..b\"\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + "[[follow]]\ncomponent = \"light.carried\"\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + "[light]\nowner = \"CPlayerMgr\"\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + light + "stray = 1\n", "test"); }));
    // F.E.A.R.'s game code shows every member, so none is a profile key.
    for (const char* key : {"follows = 8", "on = 12", "lights = 20", "stride = 40", "count = 300", "max = 3", "effect = 500",
                            "effect_list = 8", "effect_type_offset = 36", "effect_type = 3", "effect_light = 100"})
        CHECK(test::Throws([&] { Parse(head + light + key + "\n", "test"); }));
    // F.E.A.R. 2's light: no RTTI names and every member read off the code,
    // so [light] is empty.
    const std::string codeLight = "[light]\n";
    const Profile inCode = Parse(head + codeLight, "test");
    CHECK(inCode.light && inCode.light->noRtti && inCode.light->owner.empty() && inCode.light->effect.light == 0 &&
          inCode.light->effect.instance == 0);
    for (const char* key : {"follows = 8", "on = 12", "effect = 500", "player = [36, 208, 288]", "class = \"Flashlight\"",
                            "effect_type_offset = 36", "effect_type = 3", "effect_light = 100"})
        CHECK(test::Throws([&] { Parse(head + codeLight + key + "\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + "[head]\nsocket = \"Camera\"\n", "test"); }));
    CHECK(test::Throws([&] { Parse(head + "[gates]\nplayer_veiw = true\n", "test"); }));
    CHECK(test::Throws([&] { Parse("schema = 1\n[game]\nengine = \"hpl3\"\n", "test"); }));
}

// A module laid out in a buffer: read-only data in the first half, writable
// data in the second.
struct FakeModule {
    std::uint8_t* base;
    Module m;
    FakeModule() {
        base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x10000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        const auto b = reinterpret_cast<std::uintptr_t>(base);
        m.base = b;
        m.end = b + 0x10000;
        m.name = "fake.dll";
        m.sections = {{b, b + 0x8000, false, true}, {b + 0x8000, b + 0x10000, true}};
    }
    ~FakeModule() { VirtualFree(base, 0, MEM_RELEASE); }
    std::uint32_t At(std::size_t offset) const { return static_cast<std::uint32_t>(m.base + offset); }
    void Word(std::size_t offset, std::uint32_t v) { std::memcpy(base + offset, &v, 4); }
    void Text(std::size_t offset, const char* s) { std::memcpy(base + offset, s, std::strlen(s) + 1); }
    void Bytes(std::size_t offset, const std::vector<std::uint8_t>& b) { std::memcpy(base + offset, b.data(), b.size()); }
};

// The functions F.E.A.R.'s builds part on, each written out here from its
// encoding to carry the instructions one shape:: reader keys on, or to lack
// them. Which slot has which shape was seen in the running Steam copies
// (FEAR.exe, FEARXP.exe and FEARXP2.exe, 2026-11-05); the instructions around
// the shapes, and every address and offset, are this test's own.
const std::vector<std::uint8_t> kMultiplayerExeFalse = {0x32, 0xC0,   // xor al, al
                                                        0xC3,         // ret
                                                        0xCC, 0xCC};  // int3 padding
// What the expansions have at IsMultiplayerExe's slot: a getter, no constant answer.
const std::vector<std::uint8_t> kStringGetter = {0x8B, 0x44, 0x24, 0x04,  // mov eax, [esp + 4]
                                                 0x85, 0xC0,              // test eax, eax
                                                 0x74, 0x03,              // je to the ret
                                                 0x8B, 0x40, 0x08,        // mov eax, [eax + 8]
                                                 0xC2, 0x04, 0x00};       // ret 4
const std::vector<std::uint8_t> kFindObjectsInBox = {0x8B, 0x44, 0x24, 0x10,        // mov eax, [esp + 0x10]
                                                     0x85, 0xC0,                    // test eax, eax
                                                     0x75, 0x08,                    // jne past the ret
                                                     0xB8, 0x3C, 0x00, 0x00, 0x00,  // mov eax, 0x3c
                                                     0xC2, 0x10, 0x00,              // ret 0x10
                                                     0x83, 0xEC, 0x20};             // sub esp, 0x20
// The slot beside it: takes an object and checks its type first.
const std::vector<std::uint8_t> kObjectQuery = {0x8B, 0x44, 0x24, 0x04,  // mov eax, [esp + 4]
                                                0x85, 0xC0,              // test eax, eax
                                                0x74, 0x0B,              // je to the xor
                                                0x80, 0x78, 0x20, 0x02,  // cmp byte [eax + 0x20], 2
                                                0x75, 0x05,              // jne to the xor
                                                0xB0, 0x01,              // mov al, 1
                                                0xC2, 0x04, 0x00,        // ret 4
                                                0x32, 0xC0,              // xor al, al
                                                0xC2, 0x04, 0x00};       // ret 4
const std::vector<std::uint8_t> kGetCameraFov = {0x8B, 0x44, 0x24, 0x04,  // mov eax, [esp + 4]
                                                 0x8B, 0x54, 0x24, 0x08,  // mov edx, [esp + 8]
                                                 0x8B, 0x48, 0x30,        // mov ecx, [eax + 0x30]
                                                 0x89, 0x0A,              // mov [edx], ecx
                                                 0x33, 0xC0,              // xor eax, eax
                                                 0xC2, 0x0C, 0x00};       // ret 0xc
const std::vector<std::uint8_t> kSetCameraFov = {0x8B, 0x4C, 0x24, 0x04,  // mov ecx, [esp + 4]
                                                 0x85, 0xC9,              // test ecx, ecx
                                                 0x74, 0x07,              // je to the ret
                                                 0xD9, 0x44, 0x24, 0x08,  // fld dword [esp + 8]
                                                 0xD9, 0x59, 0x30,        // fstp dword [ecx + 0x30]
                                                 0xC2, 0x0C, 0x00};       // ret 0xc
// The tail GameModeNone matches in GetGameMode, writing `none` when no game
// runs: 5 in FEARXP.exe, 3 in FEAR.exe. The nops before it are this test's own.
std::vector<std::uint8_t> GetGameMode(std::uint8_t none) {
    return {0x90, 0x90, 0x90, 0x90,              // nop x4
            0x8B, 0x54, 0x24, 0x04,              // mov edx, [esp + 4]
            0x89, 0x0A,                          // mov [edx], ecx
            0x33, 0xC0,                          // xor eax, eax
            0xC3,                                // ret
            0x8B, 0x44, 0x24, 0x04,              // mov eax, [esp + 4]
            0xC7, 0x00, none, 0x00, 0x00, 0x00,  // mov dword [eax], none
            0x33, 0xC0,                          // xor eax, eax
            0xC3};                               // ret
}
const std::vector<std::uint8_t> kGetGameMode = GetGameMode(5);
const std::vector<std::uint8_t> kFearGetGameMode = GetGameMode(3);

// RunConsoleString (FEAR.exe slot 65) and GetConsoleVariableFloat (FEAR.exe
// 69) are the signatures their readers match from end to end, with a call
// distance and a float's address of this test's own. kRunConsoleCommand stands
// for the two-argument command Perseus Mandate has before RunConsoleString
// (FEARXP2.exe slot 65).
const std::vector<std::uint8_t> kRunConsoleString = {0x8B, 0x44, 0x24, 0x04,        // mov eax, [esp + 4]
                                                     0x50,                          // push eax
                                                     0x6A, 0x00,                    // push 0
                                                     0x6A, 0xFF,                    // push -1
                                                     0xE8, 0x40, 0x02, 0x00, 0x00,  // call +0x240
                                                     0x83, 0xC4, 0x0C,              // add esp, 0xc
                                                     0xC2, 0x04, 0x00};             // ret 4
const std::vector<std::uint8_t> kRunConsoleCommand = {0x8B, 0x4C, 0x24, 0x04,        // mov ecx, [esp + 4]
                                                      0x8B, 0x54, 0x24, 0x08,        // mov edx, [esp + 8]
                                                      0x52,                          // push edx
                                                      0x51,                          // push ecx
                                                      0x6A, 0x00,                    // push 0
                                                      0xE8, 0x40, 0x02, 0x00, 0x00,  // call +0x240
                                                      0x83, 0xC4, 0x0C,              // add esp, 0xc
                                                      0xC2, 0x08, 0x00};             // ret 8
const std::vector<std::uint8_t> kConsoleFloat = {0x8B, 0x44, 0x24, 0x04,              // mov eax, [esp + 4]
                                                 0x85, 0xC0,                          // test eax, eax
                                                 0x75, 0x09,                          // jne to the second fld
                                                 0xD9, 0x05, 0x00, 0x90, 0x40, 0x00,  // fld dword [0x409000]
                                                 0xC2, 0x04, 0x00,                    // ret 4
                                                 0xD9, 0x40, 0x1C,                    // fld dword [eax + 0x1c]
                                                 0xC2, 0x04, 0x00};                   // ret 4
// GetConsoleVariable (FEAR.exe 67): a null name is refused too, but with no float.
const std::vector<std::uint8_t> kConsoleVariable = {0x8B, 0x4C, 0x24, 0x04,  // mov ecx, [esp + 4]
                                                    0x85, 0xC9,              // test ecx, ecx
                                                    0x75, 0x05,              // jne to the mov eax
                                                    0x33, 0xC0,              // xor eax, eax
                                                    0xC2, 0x04, 0x00,        // ret 4
                                                    0x8B, 0x41, 0x10,        // mov eax, [ecx + 0x10]
                                                    0xC2, 0x04, 0x00};       // ret 4

void Shapes() {
    const auto has = [](const std::vector<std::uint8_t>& b) { return b.data(); };
    // F.E.A.R. 2's ILTModel slot 24 (AddNodeControlFn for one node) refuses
    // the invalid node and slot 23 (the overload for every node) has no node
    // to refuse, as seen in the running Steam build. Both are written out here
    // around that one compare.
    const std::vector<std::uint8_t> perNode = {0x55,                                      // push ebp
                                               0x8B, 0xEC,                                // mov ebp, esp
                                               0x8B, 0x45, 0x08,                          // mov eax, [ebp + 8]
                                               0x81, 0x7D, 0x0C, 0xFF, 0x00, 0x00, 0x00,  // cmp dword [ebp + 0xc], 0xff
                                               0x74, 0x05,                                // je to the xor
                                               0x8B, 0x40, 0x04,                          // mov eax, [eax + 4]
                                               0x5D,                                      // pop ebp
                                               0xC3,                                      // ret
                                               0x33, 0xC0,                                // xor eax, eax
                                               0x5D,                                      // pop ebp
                                               0xC3};                                     // ret
    const std::vector<std::uint8_t> everyNode = {0x8B, 0x44, 0x24, 0x04,        // mov eax, [esp + 4]
                                                 0xFF, 0x74, 0x24, 0x0C,        // push dword [esp + 0xc]
                                                 0xFF, 0x74, 0x24, 0x0C,        // push dword [esp + 0xc]
                                                 0x50,                          // push eax
                                                 0xE8, 0x40, 0x02, 0x00, 0x00,  // call +0x240
                                                 0x83, 0xC4, 0x0C,              // add esp, 0xc
                                                 0xC3};                         // ret
    CHECK(shape::RefusesInvalidNode(perNode.data(), perNode.size()));
    CHECK(!shape::RefusesInvalidNode(everyNode.data(), everyNode.size()));
    CHECK(!shape::RefusesInvalidNode(perNode.data(), 12));
    CHECK(shape::ConstantBool(has(kMultiplayerExeFalse), kMultiplayerExeFalse.size()) == false);
    const std::vector<std::uint8_t> yes = {0xB0, 0x01, 0xC3};
    CHECK(shape::ConstantBool(yes.data(), yes.size()) == true);
    CHECK(!shape::ConstantBool(kStringGetter.data(), kStringGetter.size()));
    CHECK(!shape::ConstantBool(yes.data(), 2));
    CHECK(shape::RefusesFourArguments(kFindObjectsInBox.data(), kFindObjectsInBox.size()));
    CHECK(!shape::RefusesFourArguments(kObjectQuery.data(), kObjectQuery.size()));
    // LT_INVALIDPARAMS with another argument count is not it.
    std::vector<std::uint8_t> eight = kFindObjectsInBox;
    eight[14] = 0x08;
    CHECK(!shape::RefusesFourArguments(eight.data(), eight.size()));
    CHECK(shape::LoadsFloatArgument(kSetCameraFov.data(), kSetCameraFov.size()));
    CHECK(!shape::LoadsFloatArgument(kGetCameraFov.data(), kGetCameraFov.size()));
    CHECK(shape::GameModeNone(kGetGameMode.data(), kGetGameMode.size()) == 5);
    CHECK(shape::GameModeNone(kFearGetGameMode.data(), kFearGetGameMode.size()) == 3);
    CHECK(!shape::ConstantBool(nullptr, 0) && !shape::RefusesFourArguments(nullptr, 0) && !shape::LoadsFloatArgument(nullptr, 0) &&
          !shape::GameModeNone(nullptr, 0));
    CHECK(!shape::GameModeNone(kGetGameMode.data(), kGetGameMode.size() - 3));
    CHECK(!shape::GameModeNone(kGetCameraFov.data(), kGetCameraFov.size()));
    CHECK(shape::RunsConsoleString(kRunConsoleString.data(), kRunConsoleString.size()));
    CHECK(!shape::RunsConsoleString(kRunConsoleCommand.data(), kRunConsoleCommand.size()));
    CHECK(!shape::RunsConsoleString(kRunConsoleString.data(), kRunConsoleString.size() - 1));
    CHECK(shape::ReadsConsoleFloat(kConsoleFloat.data(), kConsoleFloat.size()));
    CHECK(!shape::ReadsConsoleFloat(kConsoleVariable.data(), kConsoleVariable.size()));
    CHECK(!shape::ReadsConsoleFloat(kConsoleFloat.data(), kConsoleFloat.size() - 1));
    CHECK(!shape::RunsConsoleString(nullptr, 0) && !shape::ReadsConsoleFloat(nullptr, 0));
}

void Holders() {
    {
        // Code bytes above 0x7F match as bytes (sub esp,10h; mov ecx,[esp+14h]).
        FakeModule code;
        code.Word(0x300, 0x8B10EC83);
        code.Word(0x304, 0x14244C);
        const auto hits = FindBytes(code.m, std::string("\x83\xEC\x10\x8B\x4C\x24\x14", 7));
        CHECK(hits.size() == 1 && hits[0] == code.At(0x300));
        // Overlapping matches are each found.
        code.Text(0x400, "aaaa");
        const auto overlapping = FindBytes(code.m, "aaa");
        CHECK(overlapping.size() == 2 && overlapping[0] == code.At(0x400) && overlapping[1] == code.At(0x401));
    }
    {
        // A match across the boundary of two 64 KiB reads is found once.
        auto* const big = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x20000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        const auto b = reinterpret_cast<std::uintptr_t>(big);
        Module m;
        m.base = b;
        m.end = b + 0x20000;
        m.sections = {{b, b + 0x20000, false}};
        std::memcpy(big + 0xFFFE, "edge", 4);
        const auto hits = FindBytes(m, "edge");
        CHECK(hits.size() == 1 && hits[0] == b + 0xFFFE);
        VirtualFree(big, 0, MEM_RELEASE);
    }
    FakeModule f;
    f.Text(0x100, "ILTClient.Default");
    f.Text(0x140, "ILTClient.DefaultX");
    // CAPIHolder { vtable, name, version, &var }, and the variable it fills.
    f.Word(0x8100, f.At(0x200));
    f.Word(0x8104, f.At(0x100));
    f.Word(0x8108, 105);
    f.Word(0x810C, f.At(0x8200));
    f.Word(0x8200, 0x12345678);
    // A pointer to the name that is not a holder: its vtable is not read-only.
    f.Word(0x8300, f.At(0x8000));
    f.Word(0x8304, f.At(0x100));
    const auto holders = FindHolders(f.m, "ILTClient.Default");
    CHECK(holders.size() == 1);
    CHECK(holders.size() == 1 && holders[0].version == 105 && holders[0].impl == 0x12345678 && holders[0].at == f.At(0x8100));
    CHECK(FindHolders(f.m, "ILTRenderer.Default").empty());

    // A holder the engine has not connected yet reads impl 0.
    f.Word(0x8200, 0);
    const auto unconnected = FindHolders(f.m, "ILTClient.Default");
    CHECK(unconnected.size() == 1 && unconnected[0].impl == 0);

    // The later form, { vtable, name, &var }, carries no version: the word after
    // the name is the variable's address.
    FakeModule later;
    later.Text(0x100, "ILTClient.Default");
    later.Word(0x8100, later.At(0x200));
    later.Word(0x8104, later.At(0x100));
    later.Word(0x8108, later.At(0x8200));
    later.Word(0x810C, 0xFFFFFFFF);
    later.Word(0x8200, 0x12345678);
    const auto unversioned = FindHolders(later.m, "ILTClient.Default");
    CHECK(unversioned.size() == 1 && !unversioned[0].version && unversioned[0].var == later.At(0x8200) &&
          unversioned[0].impl == 0x12345678);
}

void InterfaceDiscovery() {
    FakeModule exe;
    // ILTClient: a static object in the executable whose vtable's slots point into it.
    const std::size_t clientObject = 0x8800, clientVtable = 0x1000, rendererObject = 0x8900, rendererVtable = 0x1400;
    exe.Word(clientObject, exe.At(clientVtable));
    // One slot more than F.E.A.R.'s, as Perseus Mandate has.
    for (std::size_t i = 0; i <= lt::client_slot::Count; ++i) exe.Word(clientVtable + i * 4, exe.At(0x3000 + i));
    exe.Word(clientObject + lt::client_member::GetClientObject, exe.At(0x3804));
    // F.E.A.R.'s layout: code where the builds part.
    exe.Bytes(0x4000, kMultiplayerExeFalse);
    exe.Bytes(0x4100, kFindObjectsInBox);
    exe.Bytes(0x4200, kObjectQuery);
    exe.Bytes(0x4300, kGetCameraFov);
    exe.Bytes(0x4400, kSetCameraFov);
    exe.Bytes(0x4500, kGetGameMode);
    exe.Bytes(0x4600, kStringGetter);
    exe.Bytes(0x4700, kFearGetGameMode);
    // A jmp thunk to FindObjectsInBox: the shape is read where it leads.
    exe.Bytes(0x4800, {0xE9, 0xFB, 0xF8, 0xFF, 0xFF});  // jmp 0x4100
    exe.Bytes(0x4900, kRunConsoleString);
    exe.Bytes(0x4A00, kRunConsoleCommand);
    exe.Bytes(0x4B00, kConsoleFloat);
    const auto slot = [&](std::size_t s, std::size_t code) { exe.Word(clientVtable + s * 4, exe.At(code)); };
    const auto fearLayout = [&] {
        for (const std::size_t s : {65, 66, 69, 70, 96, 97, 120, 121}) slot(s, 0x3000 + s);
        slot(65, 0x4900);
        slot(69, 0x4B00);
        exe.Word(clientVtable + lt::client_slot::IsMultiplayerExe * 4, exe.At(0x4000));
        exe.Word(clientVtable + 95 * 4, exe.At(0x4100));
        exe.Word(clientVtable + 96 * 4, exe.At(0x4200));
        exe.Word(clientObject + 80, exe.At(0x4300));
        exe.Word(clientObject + 84, exe.At(0x4400));
    };
    fearLayout();
    exe.Word(clientObject + lt::client_member::GetGameMode, exe.At(0x4500));
    exe.Word(rendererObject, exe.At(rendererVtable));
    for (std::size_t i = 0; i < lt::renderer_slot::Count; ++i) exe.Word(rendererVtable + i * 4, exe.At(0x3400 + i));

    FakeModule game;
    game.Text(0x100, lt::kClientName);
    game.Text(0x140, lt::kRendererName);
    const auto holder = [&](std::size_t at, std::size_t name, std::int32_t version, std::size_t var, std::uint32_t impl) {
        game.Word(at, game.At(0x200));
        game.Word(at + 4, game.At(name));
        game.Word(at + 8, static_cast<std::uint32_t>(version));
        game.Word(at + 12, game.At(var));
        game.Word(var, impl);
    };
    holder(0x8100, 0x100, lt::kClientVersion, 0x8400, exe.At(clientObject));
    holder(0x8120, 0x140, lt::kRendererVersion, 0x8404, exe.At(rendererObject));
    const Interfaces found = FindInterfaces({game.m, exe.m}, exe.m);
    CHECK(found.client == exe.At(clientObject) && found.renderer == exe.At(rendererObject) && found.clientVersion == 105);
    CHECK(found.fear.multiplayerExe && found.fear.findObjectsInBox == 95 && found.fear.getCameraFov == 80 &&
          found.fear.gameMode && found.fear.gameModeNone == 5);
    CHECK(found.fear.later == 0 && found.fear.getConsoleVariable == 67 && found.fear.getConsoleVariableFloat == 69 &&
          found.fear.isMultiplayerExe == 120 && !found.fear.expansion);
    exe.Word(clientObject + lt::client_member::GetGameMode, exe.At(0x4700));
    CHECK(FindInterfaces({game.m, exe.m}, exe.m).fear.gameModeNone == 3);
    // F.E.A.R. has IsMultiplayerExe, so an unrecognised GetGameMode is no reason to refuse it.
    exe.Word(clientObject + lt::client_member::GetGameMode, exe.At(0x4300));
    CHECK(!FindInterfaces({game.m, exe.m}, exe.m).fear.gameMode);
    exe.Word(clientObject + lt::client_member::GetGameMode, exe.At(0x4500));
    exe.Word(clientVtable + 95 * 4, exe.At(0x4800));
    CHECK(FindInterfaces({game.m, exe.m}, exe.m).fear.findObjectsInBox == 95);
    exe.Word(clientVtable + 95 * 4, exe.At(0x4100));

    // The expansions' layout: no IsMultiplayerExe, the box query and the field
    // of view getter one place on.
    exe.Word(clientVtable + lt::client_slot::IsMultiplayerExe * 4, exe.At(0x4600));
    exe.Word(clientVtable + 95 * 4, exe.At(0x4200));
    exe.Word(clientVtable + 96 * 4, exe.At(0x4100));
    exe.Word(clientObject + 80, exe.At(0x4400));
    exe.Word(clientObject + 84, exe.At(0x4300));
    const Interfaces expansion = FindInterfaces({game.m, exe.m}, exe.m);
    CHECK(!expansion.fear.multiplayerExe && expansion.fear.findObjectsInBox == 96 && expansion.fear.getCameraFov == 84 &&
          expansion.fear.expansion);
    // Code that fits neither way is refused, not guessed.
    exe.Word(clientVtable + 95 * 4, exe.At(0x4100));
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
    exe.Word(clientVtable + 95 * 4, exe.At(0x4200));
    exe.Word(clientObject + 80, exe.At(0x4300));
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
    exe.Word(clientObject + lt::client_member::GetGameMode, exe.At(0x4300));
    exe.Word(clientObject + 80, exe.At(0x4400));
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
    exe.Word(clientObject + lt::client_member::GetGameMode, exe.At(0x4500));
    fearLayout();

    // Perseus Mandate's: a console command before RunConsoleString moves every
    // slot from 65 on one later, and IsMultiplayerExe is back, at 121.
    const auto perseusLayout = [&] {
        for (const std::size_t s : {65, 66, 69, 70, 96, 97, 120, 121}) slot(s, 0x3000 + s);
        slot(65, 0x4A00);
        slot(66, 0x4900);
        slot(70, 0x4B00);
        slot(96, 0x4200);
        slot(97, 0x4100);
        slot(120, 0x4600);
        slot(121, 0x4000);
        exe.Word(clientObject + 80, exe.At(0x4400));
        exe.Word(clientObject + 84, exe.At(0x4300));
    };
    perseusLayout();
    const Interfaces perseus = FindInterfaces({game.m, exe.m}, exe.m);
    CHECK(perseus.fear.later == 1 && perseus.fear.getConsoleVariable == 68 && perseus.fear.getConsoleVariableFloat == 70 &&
          perseus.fear.isMultiplayerExe == 121 && perseus.fear.multiplayerExe && perseus.fear.findObjectsInBox == 97 &&
          perseus.fear.getCameraFov == 84 && perseus.fear.gameMode && perseus.fear.expansion);
    // RunConsoleString moved but the float read did not: refused.
    slot(70, 0x3046);
    slot(69, 0x4B00);
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
    perseusLayout();
    // RunConsoleString in both places, or in neither: refused.
    slot(65, 0x4900);
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
    slot(65, 0x4A00);
    slot(66, 0x4A00);
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
    // The box query is looked for among the moved slots, not F.E.A.R.'s.
    perseusLayout();
    slot(95, 0x4100);
    slot(96, 0x4200);
    slot(97, 0x3061);
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
    slot(95, 0x305F);
    exe.Word(clientObject + 80, exe.At(0x4300));
    exe.Word(clientObject + 84, exe.At(0x4400));
    fearLayout();

    // Not connected yet: nothing found, nothing thrown.
    game.Word(0x8400, 0);
    CHECK(FindInterfaces({game.m, exe.m}, exe.m).client == 0);
    game.Word(0x8400, exe.At(clientObject));

    // Another version is refused, as is an implementation outside the executable.
    game.Word(0x8108, 106);
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
    game.Word(0x8108, lt::kClientVersion);
    exe.Word(clientVtable + 7 * 4, 0x10);
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
    exe.Word(clientVtable + 7 * 4, exe.At(0x3007));
    CHECK(FindInterfaces({game.m, exe.m}, exe.m).client == exe.At(clientObject));

    // Two holders that disagree are refused.
    holder(0x8140, 0x100, lt::kClientVersion, 0x8408, exe.At(rendererObject));
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
}

// F.E.A.R. 2: the game code's holders carry no version, and the layout is taken
// only once the engine's own names sit in the slots it expects.
void Fear2Discovery() {
    FakeModule exe;
    const std::size_t clientObject = 0x8800, clientVtable = 0x1000, rendererObject = 0x8900, rendererVtable = 0x1400;
    exe.Word(clientObject, exe.At(clientVtable));
    for (std::size_t i = 0; i < lt::fear2::client_slot::Count; ++i) exe.Word(clientVtable + i * 4, exe.At(0x3000 + i));
    exe.Word(rendererObject, exe.At(rendererVtable));
    for (std::size_t i = 0; i < lt::fear2::renderer_slot::Count; ++i) exe.Word(rendererVtable + i * 4, exe.At(0x3400 + i));
    // Each named slot's function pushes a pointer to a table entry that holds its name.
    std::size_t k = 0;
    for (const lt::fear2::NamedSlot& n : lt::fear2::kClientNames) {
        const std::size_t fn = 0x5000 + k * 0x40, text = 0x6000 + k * 0x40, entry = 0x9000 + k * 4;
        exe.Text(text, n.name);
        exe.Word(entry, exe.At(text));
        exe.base[fn] = 0x68;
        exe.Word(fn + 1, exe.At(entry));
        exe.Word(clientVtable + n.slot * 4, exe.At(fn));
        ++k;
    }
    // A holder of the later form in the executable itself names something else
    // and is not the game code's: it is passed over.
    exe.Text(0x7000, lt::kClientName);
    exe.Word(0x8A00, exe.At(0x200));
    exe.Word(0x8A04, exe.At(0x7000));
    exe.Word(0x8A08, exe.At(0x8A20));
    exe.Word(0x8A20, exe.At(0x200));

    FakeModule game;
    game.Text(0x100, lt::kClientName);
    game.Text(0x140, lt::kRendererName);
    const auto holder = [&](std::size_t at, std::size_t name, std::size_t var, std::uint32_t impl) {
        game.Word(at, game.At(0x200));
        game.Word(at + 4, game.At(name));
        game.Word(at + 8, game.At(var));
        game.Word(var, impl);
    };
    holder(0x8100, 0x100, 0x8400, exe.At(clientObject));
    holder(0x8120, 0x140, 0x8404, exe.At(rendererObject));
    const Interfaces found = FindInterfaces({game.m, exe.m}, exe.m);
    CHECK(found.client == exe.At(clientObject) && found.renderer == exe.At(rendererObject));
    CHECK(found.generation == lt::Generation::Fear2);
    // No ILTModel holder: the backend runs, and only the head is refused.
    CHECK(found.model == 0 && found.modelRefused.find("no connected ILTModelClient.Default") != std::string::npos);

    // ILTModel: each named slot names itself, and the per-node ones refuse node 0xFF.
    const std::size_t modelObject = 0x8B00, modelVtable = 0x1800;
    exe.Word(modelObject, exe.At(modelVtable));
    for (std::size_t i = 0; i < lt::fear2::model_slot::Count; ++i) exe.Word(modelVtable + i * 4, exe.At(0x3800 + i));
    k = 0;
    for (const lt::fear2::NamedSlot& n : lt::fear2::kModelNames) {
        const std::size_t fn = 0x5400 + k * 0x40, text = 0x6400 + k * 0x40, entry = 0x9100 + k * 4;
        exe.Text(text, n.name);
        exe.Word(entry, exe.At(text));
        exe.base[fn] = 0x68;
        exe.Word(fn + 1, exe.At(entry));
        // The node check FindInterfaces wants in the AddNodeControlFn and RemoveNodeControlFn slots.
        if (n.slot == lt::fear2::model_slot::AddNodeControlFn || n.slot == lt::fear2::model_slot::RemoveNodeControlFn)
            exe.Bytes(fn + 5, {0x81, 0x7D, 0x0C, 0xFF, 0x00, 0x00, 0x00});  // cmp dword ptr [ebp + 0xc], 0xff
        exe.Word(modelVtable + n.slot * 4, exe.At(fn));
        ++k;
    }
    game.Text(0x180, lt::fear2::kModelName);
    holder(0x8140, 0x180, 0x8408, exe.At(modelObject));
    const Interfaces withModel = FindInterfaces({game.m, exe.m}, exe.m);
    CHECK(withModel.model == exe.At(modelObject) && withModel.modelRefused.empty());
    // The overload beside it takes no node, so it does not refuse one: not the per-node slot.
    const std::size_t addAt = 0x5400 + 5 * 0x40;
    exe.Bytes(addAt + 5, {0x8B, 0x44, 0x24, 0x04,  // mov eax, [esp + 4]
                          0x90, 0x90, 0x90});      // nop x3
    const Interfaces overload = FindInterfaces({game.m, exe.m}, exe.m);
    CHECK(overload.model == 0 && overload.modelRefused.find("slot 24 does not take a node") != std::string::npos);
    CHECK(overload.client == exe.At(clientObject));
    exe.Bytes(addAt + 5, {0x81, 0x7D, 0x0C, 0xFF, 0x00, 0x00, 0x00});  // cmp dword ptr [ebp + 0xc], 0xff
    // A named slot that has moved.
    exe.Word(modelVtable + lt::fear2::model_slot::GetNode * 4, exe.At(0x3800));
    CHECK(FindInterfaces({game.m, exe.m}, exe.m).modelRefused.find("is not ILTModel::GetNode") != std::string::npos);
    exe.Word(modelVtable + lt::fear2::model_slot::GetNode * 4, exe.At(0x5400 + 2 * 0x40));
    CHECK(FindInterfaces({game.m, exe.m}, exe.m).model == exe.At(modelObject));

    // A vtable entry that is a jmp thunk names itself through the body it leads to.
    const std::size_t thunk = 0x7800, body = 0x5000 + 2 * 0x40;  // kClientNames[2]'s function
    exe.Bytes(thunk, {0xE9});  // jmp rel32, the offset written next
    exe.Word(thunk + 1, static_cast<std::uint32_t>(body - (thunk + 5)));
    CHECK(NamesItself(exe.m, exe.At(thunk), lt::fear2::kClientNames[2].name));
    CHECK(!NamesItself(exe.m, exe.At(thunk), lt::fear2::kClientNames[1].name));
    exe.Word(clientVtable + lt::fear2::kClientNames[2].slot * 4, exe.At(thunk));
    CHECK(FindInterfaces({game.m, exe.m}, exe.m).generation == lt::Generation::Fear2);
    exe.Word(clientVtable + lt::fear2::kClientNames[2].slot * 4, exe.At(body));

    // A slot that does not name itself as F.E.A.R. 2's does is refused.
    const std::uint32_t moved = exe.At(0x5000);
    exe.Word(clientVtable + lt::fear2::client_slot::GetObjectPos * 4, exe.At(0x3000));
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
    exe.Word(clientVtable + lt::fear2::client_slot::GetObjectPos * 4, moved + 0x40);
    CHECK(FindInterfaces({game.m, exe.m}, exe.m).generation == lt::Generation::Fear2);

    // A versioned renderer beside an unversioned client is a mix no game has.
    game.Word(0x8128, 0);
    game.Word(0x812C, game.At(0x8404));
    CHECK(test::Throws([&] { FindInterfaces({game.m, exe.m}, exe.m); }));
}

void Rtti() {
    FakeModule f;
    const char* name = ".?AVCHUDCrosshair@@";
    // TypeDescriptor { vtable, spare, name }.
    f.Text(0x308, name);
    f.Text(0x388, ".?AVCHUDCrosshairX@@");
    // CompleteObjectLocator { 0, 0, 0, descriptor, hierarchy }.
    f.Word(0x40C, f.At(0x300));
    // The vtable, with the locator in the slot before it.
    f.Word(0x500, f.At(0x400));
    f.Word(0x504, f.At(0x600));
    const std::uintptr_t vtable = FindVtable(f.m, name);
    CHECK(vtable == f.At(0x504));
    CHECK(FindVtable(f.m, ".?AVCHUDMissing@@") == 0);

    std::uint32_t object[4] = {static_cast<std::uint32_t>(vtable), 0, 0, 0};
    const auto objectAt = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(object));
    CHECK(FindObject(f.m, vtable).object == 0);
    f.Word(0x9000, objectAt);
    f.Word(0x9010, objectAt);
    const Reach reach = FindObject(f.m, vtable);
    CHECK(reach.object == objectAt && reach.slot == f.At(0x9000));
    std::uint32_t other[4] = {static_cast<std::uint32_t>(vtable), 0, 0, 0};
    f.Word(0x9020, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(other)));
    CHECK(FindObject(f.m, vtable).object == 0);
    f.Word(0x9020, 0);

    // A static object of the class sits in the writable data itself.
    FakeModule s;
    s.Text(0x308, name);
    s.Word(0x40C, s.At(0x300));
    s.Word(0x500, s.At(0x400));
    s.Word(0x504, s.At(0x600));
    s.Word(0xA000, s.At(0x504));
    const Reach st = FindObject(s.m, s.At(0x504));
    CHECK(st.object == s.At(0xA000) && st.slot == 0);
}

void Objects() {
    FakeModule f;
    // Two classes, each with a TypeDescriptor, a locator and a vtable.
    const auto rtti = [&](std::size_t at, const char* name) {
        f.Text(at + 8, name);
        f.Word(at + 0x10C, f.At(at));
        f.Word(at + 0x200, f.At(at + 0x100));
        return f.At(at + 0x204);
    };
    const std::uint32_t ownerVtable = rtti(0x300, ".?AVCPlayerMgr@@");
    const std::uint32_t lightVtable = rtti(0x1000, ".?AVFlashlight@@");
    std::uint32_t light[4] = {lightVtable, 0, 0, 0};
    std::uint32_t owner[64] = {ownerVtable};
    owner[9] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(light));
    const auto ownerAt = reinterpret_cast<std::uintptr_t>(owner);
    f.Word(0x9000, static_cast<std::uint32_t>(ownerAt));

    const std::optional<Located> found = Locate({f.m}, "CPlayerMgr");
    CHECK(found && found->slot == f.At(0x9000) && found->Live() == ownerAt && found->module == "fake.dll");
    CHECK(!Locate({f.m}, "CPlayerMissing"));
    CHECK(FindMember(ownerAt, lightVtable, sizeof owner) == 36);
    // A second pointer to the same light is the same member; one to another light is ambiguous.
    owner[20] = owner[9];
    CHECK(FindMember(ownerAt, lightVtable, sizeof owner) == 36);
    std::uint32_t other[4] = {lightVtable, 0, 0, 0};
    owner[20] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(other));
    CHECK(FindMember(ownerAt, lightVtable, sizeof owner) == 0);

    // The pointer emptied, or reaching another class, reads as no object.
    f.Word(0x9000, 0);
    CHECK(found->Live() == 0);
    f.Word(0x9000, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(light)));
    CHECK(found->Live() == 0);
}

// What FindLightUpdate keys on in F.E.A.R. 2's Flashlight update: padding, a
// start with sub esp on 16 bytes, and a loop that hands each light handle to
// ILTClient slot 24 through the holder variable. The stride, count and path
// are this test's own. Written out by hand: the instructions are the ones the finder
// matches, and everything between and after them is nops.
void LightUpdateLoop() {
    FakeModule f;
    const std::uint32_t var = f.At(0x9000);
    // Seven nops stand between the head and the tail, and `filler` more put
    // the tail that many bytes further off, which the match allows up to 16 in
    // all.
    const auto loop = [&](std::size_t at, std::uint8_t stride, std::size_t filler = 0) {
        std::vector<std::uint8_t> b = {0x8B, 0x0D};  // mov ecx, [var]
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(var >> (8 * i)));
        const std::vector<std::uint8_t> head = {0x8B, 0x11,         // mov edx, [ecx]
                                                0x8B, 0x52, 0x60};  // mov edx, [edx + 0x60]
        const std::vector<std::uint8_t> call = {0xFF, 0xD2,        // call edx
                                                0x83, 0xC7, 0x01,  // add edi, 1
                                                0x83, 0xC3};       // add ebx, stride
        const std::vector<std::uint8_t> compare = {0x3B, 0xBE, 0xB0, 0x01, 0x00, 0x00};  // cmp edi, [esi + 0x1b0]
        b.insert(b.end(), head.begin(), head.end());
        b.insert(b.end(), 7 + filler, 0x90);
        b.insert(b.end(), call.begin(), call.end());
        b.push_back(stride);
        b.insert(b.end(), compare.begin(), compare.end());
        f.Bytes(at, b);
    };
    const std::vector<std::uint8_t> padding = {0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,
                                               0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
    f.Bytes(0x1F0, padding);
    f.Bytes(0x200, {0x83, 0xEC, 0x30});  // sub esp, 0x30
    loop(0x3C0, 0x58);
    CHECK(FindLightUpdate(f.m, var, 0x60, 0x58, 0x1B0).at == f.At(0x200));
    // Another stride, another count, another holder: not this loop.
    CHECK(FindLightUpdate(f.m, var, 0x60, 0x54, 0x1B0).at == 0);
    CHECK(FindLightUpdate(f.m, var, 0x60, 0x58, 0x1AC).at == 0);
    CHECK(FindLightUpdate(f.m, var + 4, 0x60, 0x58, 0x1B0).at == 0);
    CHECK(test::Throws([&] { FindLightUpdate(f.m, var, 0x60, 0x80, 0x1B0); }));
    CHECK(test::Throws([&] { FindLightUpdate(f.m, var, 0x80, 0x58, 0x1B0); }));
    CHECK(test::Throws([&] { FindLightUpdate(f.m, var, 0x60, 0x58, 0x7C); }));
    // The call 16 bytes after the head is the same loop; 17 is not.
    loop(0x3C0, 0x58, 9);
    CHECK(FindLightUpdate(f.m, var, 0x60, 0x58, 0x1B0).at == f.At(0x200));
    loop(0x3C0, 0x58, 10);
    CHECK(FindLightUpdate(f.m, var, 0x60, 0x58, 0x1B0).at == 0);
    f.Bytes(0x3C0, std::vector<std::uint8_t>(0x30, 0x90));
    loop(0x3C0, 0x58);
    // A stray int3 byte between the start and the loop leaves the function unfound.
    f.Bytes(0x300, {0xCC});  // int3
    CHECK(FindLightUpdate(f.m, var, 0x60, 0x58, 0x1B0).at == 0);
    f.Bytes(0x300, {0x90});  // nop
    CHECK(FindLightUpdate(f.m, var, 0x60, 0x58, 0x1B0).at == f.At(0x200));
    // A loop whose function does not start on 16 bytes with sub esp is not taken.
    f.Bytes(0x200, {0x55,         // push ebp
                    0x8B, 0xEC});  // mov ebp, esp
    CHECK(FindLightUpdate(f.m, var, 0x60, 0x58, 0x1B0).at == 0);
    f.Bytes(0x200, {0x83, 0xEC, 0x30});  // sub esp, 0x30
    // A second function with the same loop is refused.
    f.Bytes(0x5F0, padding);
    f.Bytes(0x600, {0x83, 0xEC, 0x20});  // sub esp, 0x20
    loop(0x640, 0x58);
    CHECK(FindLightUpdate(f.m, var, 0x60, 0x58, 0x1B0).several && FindLightUpdate(f.m, var, 0x60, 0x58, 0x1B0).at == 0);
    f.Bytes(0x5F0, std::vector<std::uint8_t>(0x80, 0x90));
    // The same loop in writable data is not code.
    f.Bytes(0x85F0, padding);
    f.Bytes(0x8600, {0x83, 0xEC, 0x20});  // sub esp, 0x20
    loop(0x8640, 0x58);
    CHECK(FindLightUpdate(f.m, var, 0x60, 0x58, 0x1B0).at == f.At(0x200));

    // The player's light leads back to itself: [[light + 0x24] + 0xD0] + 0x120.
    std::uint32_t component[0x52] = {}, character[0x40] = {}, npcLight[0x60] = {};
    std::uint32_t* const playerLight = &component[0x48];
    const auto at = [](const void* p) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p)); };
    playerLight[0x24 / 4] = at(character);
    character[0xD0 / 4] = at(component);
    npcLight[0x24 / 4] = at(character);
    const std::vector<std::uint32_t> path = {0x24, 0xD0, 0x120};
    CHECK(LeadsBack(reinterpret_cast<std::uintptr_t>(playerLight), path));
    CHECK(!LeadsBack(reinterpret_cast<std::uintptr_t>(npcLight), path));
    npcLight[0x24 / 4] = 0;
    CHECK(!LeadsBack(reinterpret_cast<std::uintptr_t>(npcLight), path));
}

void EffectLists() {
    const auto at = [](const void* p) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p)); };
    std::uint32_t vtableA[1] = {}, vtableB[1] = {};
    // An effect: its vtable, then its list link {prev, next, the effect itself}.
    std::uint32_t a[4] = {at(vtableA), 0, 0, 0}, b[4] = {at(vtableB), 0, 0, 0};
    a[3] = at(a);
    b[3] = at(b);
    // The instance: its vtable, then the list head {prev, next} at +4.
    std::uint32_t instance[3] = {at(vtableA), 0, 0};
    const std::uintptr_t head = reinterpret_cast<std::uintptr_t>(&instance[1]);

    instance[2] = static_cast<std::uint32_t>(head);
    EffectList empty = Effects(reinterpret_cast<std::uintptr_t>(instance), 4, 64);
    CHECK(empty.effects.empty() && empty.error.empty());

    instance[2] = at(&a[1]);
    a[2] = at(&b[1]);
    b[2] = static_cast<std::uint32_t>(head);
    EffectList two = Effects(reinterpret_cast<std::uintptr_t>(instance), 4, 64);
    CHECK(two.error.empty() && two.effects.size() == 2);
    CHECK(two.effects[0] == at(a) && two.effects[1] == at(b));
    CHECK(Effects(reinterpret_cast<std::uintptr_t>(instance), 4, 1).error.find("runs past 1 effects") != std::string::npos);

    // A list that never comes back to its head stops at the bound.
    b[2] = at(&a[1]);
    EffectList loop = Effects(reinterpret_cast<std::uintptr_t>(instance), 4, 64);
    CHECK(loop.error.find("runs past 64") != std::string::npos && loop.effects.size() == 64);
    b[2] = static_cast<std::uint32_t>(head);

    const auto error = [&] { return Effects(reinterpret_cast<std::uintptr_t>(instance), 4, 64).error; };
    b[0] = 0;
    CHECK(error().find("no vtable") != std::string::npos);
    b[0] = at(vtableB);
    b[3] = 0;
    CHECK(error().find("no effect") != std::string::npos);
    b[3] = at(b);
    a[2] = 0x10;
    CHECK(error().find("cannot be read") != std::string::npos);
}


// A code shape laid out as bytes: its literal bytes, a nop for each ??, and
// each capture from `values`.
std::vector<std::uint8_t> Lay(std::string_view shape, const std::map<std::string, std::uint32_t>& values) {
    std::vector<std::uint8_t> out;
    std::size_t i = 0;
    while (i < shape.size()) {
        if (shape[i] == ' ') {
            ++i;
            continue;
        }
        const std::size_t end = std::min(shape.find(' ', i), shape.size());
        const std::string token(shape.substr(i, end - i));
        i = end;
        if (token == "??") {
            out.push_back(0x90);
        } else if (token.front() == '{') {
            const std::size_t colon = token.find(':');
            const std::string name = token.substr(1, (colon == std::string::npos ? token.size() - 1 : colon) - 1);
            const std::size_t size = colon == std::string::npos ? 1 : 4;
            const std::uint32_t v = values.at(name);
            for (std::size_t b = 0; b < size; ++b) out.push_back(static_cast<std::uint8_t>(v >> (8 * b)));
        } else {
            out.push_back(static_cast<std::uint8_t>(std::stoi(token, nullptr, 16)));
        }
    }
    return out;
}

void CodeShapes() {
    FakeModule f;
    f.Bytes(0x100, {0x8B, 0x47, 0x18, 0x90, 0x8B, 0x80, 0xE8, 0x00, 0x00, 0x00, 0x8B, 0x47, 0x18});
    const std::vector<ShapeMatch> one = FindShape(f.m, "8B 47 {a} ?? 8B 80 {b:4} 8B 47 {a}");
    CHECK(one.size() == 1 && one[0].at == f.At(0x100) && one[0]["a"] == 0x18 && one[0]["b"] == 0xE8);
    // A name read twice must read the same.
    f.Bytes(0x10C, {0x1C});
    CHECK(FindShape(f.m, "8B 47 {a} ?? 8B 80 {b:4} 8B 47 {a}").empty());
    f.Bytes(0x10C, {0x18});
    // Outside the window, or in writable data, is no match.
    CHECK(FindShape(f.m, "8B 47 {a} ?? 8B 80", f.At(0x101)).empty());
    CHECK(FindShape(f.m, "8B 47 {a} ?? 8B 80", 0, f.At(0x100)).empty());
    f.Bytes(0x8100, {0x8B, 0x47, 0x18, 0x90, 0x8B, 0x80});
    CHECK(FindShape(f.m, "8B 47 {a} ?? 8B 80").size() == 1);
    CHECK(test::Throws([&] { FindShape(f.m, "?? {a}"); }));
    CHECK(test::Throws([&] { FindShape(f.m, "8B {a:2}"); }));
    CHECK(test::Throws([&] { FindShape(f.m, "8G 47"); }));
    CHECK(test::Throws([&] { FindShape(f.m, "8B {a} {a:4}"); }));
    CHECK(ShapeSize("8B 47 {a} ?? {b:4}") == 8);
}

// F.E.A.R. 2's Flashlight as FindFear2Light reads it, laid out by its shapes;
// every value and address is this test's own.
struct Fear2LightCode {
    FakeModule f;
    std::map<std::string, std::uint32_t> v = {{"on", 0x2C},     {"p0", 0x34},      {"p1", 0x1A4},      {"p2", 0x2B0},
                                              {"lights", 0x48}, {"count", 0x18C},  {"iface", 0x12345}, {"slot", 0x14},
                                              {"stride", 0x38}, {"max", 3},        {"sequence", 0x260}, {"link", 0x24},
                                              {"next", 0x10},   {"list", 0xC}};
    static constexpr std::size_t kTurnOn = 0x100, kTurnOff = 0x400, kEnd = 0x5E4, kLoop = 0x1000, kPush = 0x1020,
                                 kCall = 0x1040, kShow = 0x1200, kText = 0x7000;
    Fear2LightCode() {
        f.Bytes(kTurnOn, Lay(fear2_light::kTurnOn, v));
        f.Bytes(kTurnOff, Lay(fear2_light::kTurnOff, v));
        f.Bytes(kEnd, Lay(fear2_light::kSequenceEnd, v));
        f.Text(kText, "LoopFX");
        f.Bytes(kLoop, Lay(fear2_light::kLoopLink, v));
        f.Bytes(kPush, {0x68});
        f.Word(kPush + 1, f.At(kText));
        v["show"] = static_cast<std::uint32_t>(kShow - (kCall + ShapeSize(fear2_light::kLoopShow)));
        f.Bytes(kCall, Lay(fear2_light::kLoopShow, v));
        f.Bytes(kShow, Lay(fear2_light::kShow, v));
    }
};

void Fear2LightLayout() {
    {
        Fear2LightCode c;
        const Fear2LightFound found = FindFear2Light({c.f.m});
        CHECK(found.light && found.why.empty());
        if (found.light) {
            const Fear2Light& l = *found.light;
            CHECK(l.player == std::vector<std::uint32_t>({0x34, 0x1A4, 0x2B0}) && l.on == 0x2C && l.lights == 0x48 &&
                  l.stride == 0x38 && l.count == 0x18C && l.max == 3);
            CHECK(l.sequence == 0x260 && l.link == 0x24 && l.effectList == 0xC && l.module == "fake.dll");
            CHECK(l.turnOn == c.f.At(c.kTurnOn) && l.turnOff == c.f.At(c.kTurnOff) && l.loop == c.f.At(c.kLoop));
        }
    }
    {
        // TurnOn and TurnOff that read the count at different places are no light.
        Fear2LightCode c;
        c.v["count"] = 0x188;
        c.f.Bytes(c.kTurnOff, Lay(fear2_light::kTurnOff, c.v));
        const Fear2LightFound found = FindFear2Light({c.f.m});
        CHECK(!found.light && found.why.find("read count differently") != std::string::npos);
    }
    {
        // A second TurnOn is refused.
        Fear2LightCode c;
        c.f.Bytes(0x2000, Lay(fear2_light::kTurnOn, c.v));
        const Fear2LightFound found = FindFear2Light({c.f.m});
        CHECK(!found.light && found.why.find("2 function(s) turn a carried light on") != std::string::npos);
    }
    {
        // No End state within TurnOff's reach.
        Fear2LightCode c;
        c.f.Bytes(c.kEnd, std::vector<std::uint8_t>(16, 0x90));
        c.f.Bytes(c.kTurnOff + fear2_light::kTurnOffReach, Lay(fear2_light::kSequenceEnd, c.v));
        CHECK(FindFear2Light({c.f.m}).why.find("no ClientFX sequence(s) sent to their End state") != std::string::npos);
    }
    {
        // "LoopFX" at the end of a longer string is not the name.
        Fear2LightCode c;
        c.f.Text(c.kText - 1, "xLoopFX");
        CHECK(FindFear2Light({c.f.m}).why.find("no ClientFX sequence Loop state(s)") != std::string::npos);
    }
    {
        // A light whose TurnOn walks no lights is refused at load, not left to break in play.
        Fear2LightCode c;
        c.v["max"] = 0;
        c.f.Bytes(c.kTurnOn, Lay(fear2_light::kTurnOn, c.v));
        CHECK(FindFear2Light({c.f.m}).why.find("walks no lights") != std::string::npos);
    }
    {
        // A byte read sign-extended past 0x7F is a negative offset.
        Fear2LightCode c;
        c.v["on"] = 0x9C;
        c.f.Bytes(c.kTurnOn, Lay(fear2_light::kTurnOn, c.v));
        c.f.Bytes(c.kTurnOff, Lay(fear2_light::kTurnOff, c.v));
        CHECK(FindFear2Light({c.f.m}).why.find("reads on as a negative byte") != std::string::npos);
    }
    {
        // A Show whose walk reads a next that is not the head's second word.
        Fear2LightCode c;
        c.v["next"] = 0x14;
        c.f.Bytes(c.kShow, Lay(fear2_light::kShow, c.v));
        CHECK(FindFear2Light({c.f.m}).why.find("does not walk an effect list") != std::string::npos);
    }
}

// F.E.A.R.'s Flashlight as FindFearLight reads it, laid out by its shapes;
// every value and address is this test's own.
struct FearLightCode {
    FakeModule f;
    std::map<std::string, std::uint32_t> v = {{"on", 0x2C},      {"count", 0x1A8}, {"lights", 0x34}, {"iface", 0x12345},
                                              {"slot", 0x14},    {"stride", 0x5C}, {"max", 3},       {"sequence", 0x2A0},
                                              {"follows", 0x14}, {"link", 0x20},   {"next", 0x10},   {"list", 0xC}};
    static constexpr std::size_t kTurnOff = 0x100, kEnd = 0x240, kTurnOn = 0x400, kNow = 0x4E0, kUpdate = 0x700,
                                 kTransform = 0x800, kLoop = 0x1000, kPush = 0x1040, kCall = 0x10A0, kShow = 0x1200,
                                 kUnlinked = 0x1400, kRtti = 0x3000, kText = 0x7000;
    FearLightCode() {
        f.Bytes(kTurnOff, Lay(fear_light::kTurnOff, v));
        f.Bytes(kEnd, Lay(fear_light::kSequenceEnd, v));
        f.Bytes(kTurnOn, Lay(fear_light::kTurnOn, v));
        v["update"] = static_cast<std::uint32_t>(kUpdate - (kNow + ShapeSize(fear_light::kUpdateNow)));
        f.Bytes(kNow, Lay(fear_light::kUpdateNow, v));
        v["transform"] = static_cast<std::uint32_t>(kTransform - (kUpdate + ShapeSize(fear_light::kUpdate)));
        f.Bytes(kUpdate, Lay(fear_light::kUpdate, v));
        f.Bytes(kTransform, Lay(fear_light::kGetTransform, v));
        f.Text(kText, "LoopFX");
        f.Bytes(kLoop, Lay(fear_light::kLoopLink, v));
        f.Bytes(kPush, {0x68});
        f.Word(kPush + 1, f.At(kText));
        v["show"] = static_cast<std::uint32_t>(kShow - (kCall + ShapeSize(fear_light::kLoopShow)));
        f.Bytes(kCall, Lay(fear_light::kLoopShow, v));
        f.Bytes(kShow, Lay(fear_light::kShow, v));
        f.Bytes(kUnlinked, Lay(fear_light::kUnlinked, v));
        // CClientFXInstance's TypeDescriptor, locator and vtable, OnLinkBroken in its second slot.
        f.Text(kRtti + 8, ".?AVCClientFXInstance@@");
        f.Word(kRtti + 0x10C, f.At(kRtti));
        f.Word(kRtti + 0x200, f.At(kRtti + 0x100));
        f.Word(kRtti + 0x204, f.At(kShow));
        f.Word(kRtti + 0x208, f.At(kUnlinked));
    }
};

void FearLightLayout() {
    {
        FearLightCode c;
        const FearLightFound found = FindFearLight({c.f.m});
        CHECK(found.light && found.why.empty());
        if (found.light) {
            const FearLight& l = *found.light;
            CHECK(l.follows == 0x14 && l.on == 0x2C && l.lights == 0x34 && l.stride == 0x5C && l.count == 0x1A8 && l.max == 3);
            CHECK(l.sequence == 0x2A0 && l.link == 0x20 && l.effectList == 0xC && l.module == "fake.dll");
            CHECK(l.turnOn == c.f.At(c.kTurnOn) && l.turnOff == c.f.At(c.kTurnOff) && l.loop == c.f.At(c.kLoop));
        }
    }
    const auto why = [](FearLightCode& c) { return FindFearLight({c.f.m}).why; };
    {
        // TurnOn and TurnOff that walk the lights at different strides are no light.
        FearLightCode c;
        c.v["stride"] = 0x58;
        c.f.Bytes(c.kTurnOff, Lay(fear_light::kTurnOff, c.v));
        CHECK(why(c).find("read stride differently") != std::string::npos);
    }
    {
        // A second TurnOff is refused.
        FearLightCode c;
        c.f.Bytes(0x2000, Lay(fear_light::kTurnOff, c.v));
        CHECK(why(c).find("2 turn one off") != std::string::npos);
    }
    {
        // No End state within TurnOff's reach.
        FearLightCode c;
        c.f.Bytes(c.kEnd, std::vector<std::uint8_t>(16, 0x90));
        c.f.Bytes(c.kTurnOff + fear_light::kTurnOffReach, Lay(fear_light::kSequenceEnd, c.v));
        CHECK(why(c).find("no ClientFX sequence(s) sent to their End state") != std::string::npos);
    }
    {
        // A TurnOn that does not update the light at once.
        FearLightCode c;
        c.f.Bytes(c.kNow, std::vector<std::uint8_t>(12, 0x90));
        CHECK(why(c).find("no update(s) of the carried light in its TurnOn") != std::string::npos);
    }
    {
        // An update whose first call is not a transform read off the followed object.
        FearLightCode c;
        c.f.Bytes(c.kTransform, std::vector<std::uint8_t>(16, 0x90));
        CHECK(why(c).find("not read off the object it follows") != std::string::npos);
    }
    {
        // "LoopFX" at the end of a longer string is not the name.
        FearLightCode c;
        c.f.Text(c.kText - 1, "xLoopFX");
        CHECK(why(c).find("no ClientFX sequence Loop state(s)") != std::string::npos);
    }
    {
        // A list walk that reads a next that is not the head's second word.
        FearLightCode c;
        c.v["next"] = 0x14;
        c.f.Bytes(c.kUnlinked, Lay(fear_light::kUnlinked, c.v));
        CHECK(why(c).find("walk its effect list") != std::string::npos);
    }
    {
        // The walk outside CClientFXInstance's vtable is not its OnLinkBroken.
        FearLightCode c;
        c.f.Word(c.kRtti + 0x208, 0);
        CHECK(why(c).find("no function(s) of the ClientFX instance") != std::string::npos);
    }
    {
        // A byte read sign-extended past 0x7F is a negative offset.
        FearLightCode c;
        c.v["follows"] = 0x90;
        c.f.Bytes(c.kTransform, Lay(fear_light::kGetTransform, c.v));
        CHECK(why(c).find("negative byte") != std::string::npos);
    }
    {
        // TurnOn and TurnOff that agree on a negative on.
        FearLightCode c;
        c.v["on"] = 0x90;
        c.f.Bytes(c.kTurnOff, Lay(fear_light::kTurnOff, c.v));
        c.f.Bytes(c.kTurnOn, Lay(fear_light::kTurnOn, c.v));
        CHECK(why(c).find("reads on as a negative byte") != std::string::npos);
    }
    {
        // An effect list whose next word sits past +0x7F.
        FearLightCode c;
        c.v["list"] = 0x7C;
        c.v["next"] = 0x80;
        c.f.Bytes(c.kUnlinked, Lay(fear_light::kUnlinked, c.v));
        CHECK(why(c).find("negative byte") != std::string::npos);
    }
    {
        // A Loop state whose show call sets nothing on the instance.
        FearLightCode c;
        c.f.Bytes(c.kShow, std::vector<std::uint8_t>(5, 0x90));
        CHECK(why(c).find("does not set a byte on the instance") != std::string::npos);
    }
    {
        // TurnOn in one module and TurnOff in another.
        FearLightCode c;
        FearLightCode other;
        c.f.Bytes(c.kTurnOn, std::vector<std::uint8_t>(16, 0x90));
        other.f.Bytes(other.kTurnOff, std::vector<std::uint8_t>(16, 0x90));
        CHECK(FindFearLight({c.f.m, other.f.m}).why.find("in different modules") != std::string::npos);
    }
}

// The effect module's fxDelete, effect table, light effect constructor and
// vtable as FindEffectLayout reads them, in one game's shapes: five cases,
// the fourth ("DynaLight") type 4. The offsets are this test's own.
struct EffectCode {
    FakeModule f;
    const fx_light::Code& code;
    static constexpr std::size_t kDelete = 0x100, kCases = 0x200, kCase = 0x300, kCreate = 0x400, kConstructor = 0x500,
                                 kVtable = 0x600, kOther = 0x700, kEnumerate = 0x720, kText = 0x7100, kBanks = 0x9100,
                                 kEntry = 0x9800;
    static constexpr std::uint32_t kTypes = 5;
    std::map<std::string, std::uint32_t> v = {{"type", 0x24}, {"last", kTypes - 1}};
    explicit EffectCode(const fx_light::Code& game = fx_light::kCode[0]) : code(game) {
        v["light"] = code.lightDword ? 0xA4 : 0x6C;
        v["table"] = f.At(kCases);
        f.Bytes(kDelete, Lay(code.remove, v));
        for (std::uint32_t i = 0; i < kTypes; ++i) {
            f.Word(kCases + i * 4, f.At(kCase + i * 0x10));
            f.Bytes(kCase + i * 0x10, Lay(code.removeCase, {{"bank", f.At(kBanks + i * 0x10)}}));
        }
        f.Text(kText, "DynaLight");
        f.Word(kEntry, f.At(kText));
        f.Word(kEntry + 4, f.At(kCreate));
        f.Bytes(kCreate, {0x6A, 0x01, 0x6A, 0x00, 0xB9});  // push 1; push 0; mov ecx, the bank
        f.Word(kCreate + 5, f.At(kBanks + 3 * 0x10));
        f.Bytes(kCreate + 9, {0xC3});
        v["vtable"] = f.At(kVtable);
        v["type"] = 4;
        f.Bytes(kConstructor, Lay(code.constructor, v));
        v["type"] = 0x24;
        f.Word(kVtable, f.At(kOther));
        f.Word(kVtable + 4, f.At(kEnumerate));
        f.Bytes(kOther, {0xC3});
        f.Bytes(kEnumerate, Lay(code.enumerate, v));
    }
    // The constructor and EnumerateObjects with the light at `light`.
    void Light(std::uint32_t light) {
        v["light"] = light;
        v["type"] = 4;
        f.Bytes(kConstructor, Lay(code.constructor, v));
        f.Bytes(kEnumerate, Lay(code.enumerate, v));
        v["type"] = 0x24;
    }
};

void EffectLayouts() {
    for (const fx_light::Code& game : fx_light::kCode) {
        EffectCode c(game);
        const EffectLayoutFound found = FindEffectLayout({c.f.m});
        CHECK(found.layout && found.why.empty());
        if (found.layout)
            CHECK(found.layout->typeOffset == 0x24 && found.layout->type == 4 && found.layout->light == c.v["light"] &&
                  found.layout->remove == c.f.At(c.kDelete) && found.layout->constructor == c.f.At(c.kConstructor));
    }
    const auto why = [](EffectCode& c) { return FindEffectLayout({c.f.m}).why; };
    {
        // Two effect tables naming "DynaLight" are refused.
        EffectCode c;
        c.f.Word(c.kEntry + 0x40, c.f.At(c.kText));
        c.f.Word(c.kEntry + 0x44, c.f.At(c.kCreate));
        CHECK(why(c).find("2 entries of the effect table") != std::string::npos);
    }
    {
        // A create function naming no bank of fxDelete's cases.
        EffectCode c;
        c.f.Word(c.kCreate + 5, c.f.At(0x9F00));
        CHECK(why(c).find("no effect type(s) whose bank") != std::string::npos);
    }
    {
        // No constructor hands that type to the base.
        EffectCode c;
        c.v["type"] = 5;
        c.f.Bytes(c.kConstructor, Lay(c.code.constructor, c.v));
        CHECK(why(c).find("no constructor(s) of an effect of type 4") != std::string::npos);
    }
    {
        // A vtable that hands another member to the callback.
        EffectCode c;
        c.v["light"] = 0x78;
        c.f.Bytes(c.kEnumerate, Lay(c.code.enumerate, c.v));
        CHECK(why(c).find("no function(s) of the light effect's vtable") != std::string::npos);
    }
    {
        // No fxDelete.
        EffectCode c;
        c.f.Bytes(c.kDelete, std::vector<std::uint8_t>(24, 0x90));
        CHECK(why(c).find("no function(s) delete a ClientFX effect") != std::string::npos);
    }
    {
        // An fxDelete in each game's shape.
        EffectCode c;
        std::map<std::string, std::uint32_t> other = c.v;
        c.f.Bytes(0x800, Lay(fx_light::kCode[1].remove, other));
        CHECK(why(c).find("2 function(s) delete a ClientFX effect") != std::string::npos);
    }
    {
        // A create function that reads its bank with mov eax, [bank].
        EffectCode c;
        c.f.Bytes(c.kCreate, std::vector<std::uint8_t>(10, 0x90));
        c.f.Bytes(c.kCreate, {0xA1});
        c.f.Word(c.kCreate + 1, c.f.At(c.kBanks + 3 * 0x10));
        c.f.Bytes(c.kCreate + 5, {0xC3});
        const EffectLayoutFound found = FindEffectLayout({c.f.m});
        CHECK(found.layout && found.layout->type == 4);
    }
    {
        // Two cases handing their effects to one bank.
        EffectCode c;
        c.f.Bytes(c.kCase + 4 * 0x10, Lay(c.code.removeCase, {{"bank", c.f.At(c.kBanks + 3 * 0x10)}}));
        CHECK(why(c).find("2 effect type(s)") != std::string::npos);
    }
    {
        // fxDelete reading the type at a negative byte.
        EffectCode c;
        c.v["type"] = 0x90;
        c.f.Bytes(c.kDelete, Lay(c.code.remove, c.v));
        CHECK(why(c).find("as a negative byte") != std::string::npos);
    }
    {
        // A light effect whose light is at a negative byte, or in F.E.A.R. 2's
        // shapes a negative four-byte displacement.
        EffectCode c;
        c.Light(0x90);
        CHECK(why(c).find("clears its light at a negative offset") != std::string::npos);
        EffectCode c2(fx_light::kCode[1]);
        c2.Light(0xFFFFFF70);
        CHECK(why(c2).find("clears its light at a negative offset") != std::string::npos);
        // Above 0x7F is a member, not a negative byte, in F.E.A.R. 2's shapes.
        EffectCode c3(fx_light::kCode[1]);
        c3.Light(0x90);
        const EffectLayoutFound found = FindEffectLayout({c3.f.m});
        CHECK(found.layout && found.layout->light == 0x90);
    }
}

// A module file as Windows would map it, without running any of it: headers
// and sections at their virtual addresses, relocated to wherever this process
// put it.
struct MappedFile {
    void* base = nullptr;
    Module m;
    std::uint32_t timestamp = 0;
    MappedFile() = default;
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    ~MappedFile() {
        if (base) VirtualFree(base, 0, MEM_RELEASE);
    }
};
bool MapFile(const std::string& path, MappedFile& out) {
    std::ifstream in(path, std::ios::binary);
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (file.size() < 0x1000) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file.data() + dos->e_lfanew);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return false;
    auto* const base =
        static_cast<std::uint8_t*>(VirtualAlloc(nullptr, nt->OptionalHeader.SizeOfImage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!base) return false;
    out.base = base;
    std::memcpy(base, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s)
        std::memcpy(base + s->VirtualAddress, file.data() + s->PointerToRawData,
                    std::min<std::uint32_t>(s->SizeOfRawData, s->Misc.VirtualSize));
    const auto delta = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(base)) - nt->OptionalHeader.ImageBase;
    const IMAGE_DATA_DIRECTORY& relocs = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (std::uint32_t at = 0; at < relocs.Size;) {
        const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(base + relocs.VirtualAddress + at);
        if (block->SizeOfBlock < sizeof *block) return false;
        const auto* entries = reinterpret_cast<const std::uint16_t*>(block + 1);
        for (std::size_t i = 0; i < (block->SizeOfBlock - sizeof *block) / 2; ++i) {
            if (entries[i] >> 12 == IMAGE_REL_BASED_ABSOLUTE) continue;
            if (entries[i] >> 12 != IMAGE_REL_BASED_HIGHLOW) return false;
            *reinterpret_cast<std::uint32_t*>(base + block->VirtualAddress + (entries[i] & 0xFFF)) += delta;
        }
        at += block->SizeOfBlock;
    }
    out.m = MapModule(reinterpret_cast<HMODULE>(base));
    out.m.name = path.substr(path.find_last_of("\\/") + 1);
    out.timestamp = nt->FileHeader.TimeDateStamp;
    return true;
}

// Each folder in LITHTECH_FEAR_MODULES holds a F.E.A.R. build's GameClient.dll,
// GameServer.dll and ClientFx.fxd as its archive keeps them (FEARE_8.Arch00
// for 1.08, FEARE_XP.Arch00 of Extraction Point and of Perseus Mandate). Read
// together, as the backend reads the game modules, each build must give the
// carried light's layout the profiles held as keys before it was read off the
// code.
void FearModuleFiles() {
    const char* list = std::getenv("LITHTECH_FEAR_MODULES");
    if (!list || !*list) {
        std::printf("LITHTECH_FEAR_MODULES not set: no F.E.A.R. module file read\n");
        return;
    }
    std::stringstream ss(list);
    std::string dir;
    while (std::getline(ss, dir, ';')) {
        MappedFile client, server, fx;
        const bool mapped = MapFile(dir + "\\GameClient.dll", client) && MapFile(dir + "\\GameServer.dll", server) &&
                            MapFile(dir + "\\ClientFx.fxd", fx);
        CHECK(mapped);
        if (!mapped) {
            std::printf("%s: no GameClient.dll, GameServer.dll and ClientFx.fxd to map\n", dir.c_str());
            continue;
        }
        const std::vector<Module> modules = {client.m, server.m, fx.m};
        const FearLightFound light = FindFearLight(modules);
        CHECK(light.light);
        if (light.light) {
            const FearLight& l = *light.light;
            CHECK(l.follows == 16 && l.on == 24 && l.lights == 28 && l.stride == 112 && l.count == 252 && l.max == 2);
            CHECK(l.sequence + l.link == 0x1C8 && l.effectList == 4 && l.module == client.m.name);
            std::printf("%s GameClient.dll (PE timestamp 0x%08X): follows +0x%X, on +0x%X, %u light(s) from +0x%X 0x%X apart "
                        "counted at +0x%X, effect instance +0x%X (sequence +0x%X, link +0x%X), list +0x%X; TurnOn RVA 0x%X, "
                        "TurnOff RVA 0x%X, Loop RVA 0x%X\n",
                        dir.c_str(), static_cast<unsigned>(client.timestamp), l.follows, l.on, l.max, l.lights, l.stride, l.count,
                        l.sequence + l.link, l.sequence, l.link, l.effectList, static_cast<unsigned>(l.turnOn - client.m.base),
                        static_cast<unsigned>(l.turnOff - client.m.base), static_cast<unsigned>(l.loop - client.m.base));
        } else {
            std::printf("%s GameClient.dll: %s\n", dir.c_str(), light.why.c_str());
        }
        const EffectLayoutFound effect = FindEffectLayout(modules);
        CHECK(effect.layout);
        if (effect.layout) {
            const EffectLayout& e = *effect.layout;
            CHECK(e.typeOffset == 0x1C && e.type == 4 && e.light == 0x7C && e.module == fx.m.name);
            std::printf("%s ClientFx.fxd (PE timestamp 0x%08X): type at +0x%X, the light effect's %u, its light at +0x%X; "
                        "fxDelete RVA 0x%X, constructor RVA 0x%X\n",
                        dir.c_str(), static_cast<unsigned>(fx.timestamp), e.typeOffset, e.type, e.light,
                        static_cast<unsigned>(e.remove - fx.m.base), static_cast<unsigned>(e.constructor - fx.m.base));
        } else {
            std::printf("%s ClientFx.fxd: %s\n", dir.c_str(), effect.why.c_str());
        }
    }
}

// Each path in LITHTECH_FEAR2_FX is a F.E.A.R. 2 ClientFx.fxd as it is
// installed (Steam, PE timestamp 0x4A9701D0). Each must give the light
// effect's layout read in the game: type at 0x1C, the light effect's 4, its
// light at 0x88.
void Fear2EffectFiles() {
    const char* list = std::getenv("LITHTECH_FEAR2_FX");
    if (!list || !*list) {
        std::printf("LITHTECH_FEAR2_FX not set: no F.E.A.R. 2 effect module read\n");
        return;
    }
    std::stringstream ss(list);
    std::string path;
    while (std::getline(ss, path, ';')) {
        MappedFile fx;
        const bool mapped = MapFile(path, fx);
        CHECK(mapped);
        if (!mapped) {
            std::printf("%s: not a 32-bit module to map\n", path.c_str());
            continue;
        }
        const EffectLayoutFound effect = FindEffectLayout({fx.m});
        CHECK(effect.layout);
        if (!effect.layout) {
            std::printf("%s: %s\n", path.c_str(), effect.why.c_str());
            continue;
        }
        const EffectLayout& e = *effect.layout;
        CHECK(e.typeOffset == 0x1C && e.type == 4 && e.light == 0x88);
        std::printf("%s (PE timestamp 0x%08X): type at +0x%X, the light effect's %u, its light at +0x%X; fxDelete RVA 0x%X, "
                    "constructor RVA 0x%X\n",
                    path.c_str(), static_cast<unsigned>(fx.timestamp), e.typeOffset, e.type, e.light,
                    static_cast<unsigned>(e.remove - fx.m.base), static_cast<unsigned>(e.constructor - fx.m.base));
    }
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "lithtech_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("Frame", [] { Frame(); });
    uht::test::Run("Fear2CrosshairAtEveryShape", [] { Fear2CrosshairAtEveryShape(); });
    uht::test::Run("Paths", [] { Paths(); });
    uht::test::Run("ProfileReads", [] { ProfileReads(); });
    uht::test::Run("ZoomState", [] { ZoomState(); });
    uht::test::Run("Profiles", [] { Profiles(); });
    uht::test::Run("Holders", [] { Holders(); });
    uht::test::Run("Shapes", [] { Shapes(); });
    uht::test::Run("Fear2Discovery", [] { Fear2Discovery(); });
    uht::test::Run("InterfaceDiscovery", [] { InterfaceDiscovery(); });
    uht::test::Run("Rtti", [] { Rtti(); });
    uht::test::Run("Objects", [] { Objects(); });
    uht::test::Run("LightUpdateLoop", [] { LightUpdateLoop(); });
    uht::test::Run("EffectLists", [] { EffectLists(); });
    uht::test::Run("CodeShapes", [] { CodeShapes(); });
    uht::test::Run("Fear2LightLayout", [] { Fear2LightLayout(); });
    uht::test::Run("FearLightLayout", [] { FearLightLayout(); });
    uht::test::Run("EffectLayouts", [] { EffectLayouts(); });
    uht::test::Run("FearModuleFiles", [] { FearModuleFiles(); });
    uht::test::Run("Fear2EffectFiles", [] { Fear2EffectFiles(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return test::Tally();
}
