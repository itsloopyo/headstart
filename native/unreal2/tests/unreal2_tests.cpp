// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "calibrate.h"
#include "check.h"
#include "frame.h"
#include "path.h"
#include "path_reader.h"
#include "profile.h"
#include "reflection.h"
#include "scene_frame.h"
#include "swf_root.h"
#include "../../common/tests/profile_dirs.h"

using namespace uht;
using namespace uht::ue2;
using test::Near;
using test::Throws;

namespace {

void Frame() {
    const Vec3 v = ToShared(FVector{10, -20, 30}, 1.905);
    CHECK(Near(v.x, 19.05) && Near(v.y, -38.1) && Near(v.z, 57.15));
    const FVector back = FromShared(v, 1.905);
    CHECK(Near(back.x, 10, 1e-4) && Near(back.y, -20, 1e-4) && Near(back.z, 30, 1e-4));

    const Rot r = ToShared(FRotator{16384, -8192, 0});
    CHECK(Near(r.pitch, 90) && Near(r.yaw, -45) && Near(r.roll, 0));

    // A yaw the game has wound to three turns and a bit stays three turns on.
    const FRotator clean{0, 3 * 65536 + 100, 0};
    const FRotator turned = FromShared(Rot{0, 100 / kUnitsPerDegree + 10, 0}, clean);
    CHECK(turned.yaw == 3 * 65536 + 100 + static_cast<std::int32_t>(std::lround(10 * kUnitsPerDegree)));
    // Pitch below the horizon is written near the game's own 65536-based value.
    CHECK(FromShared(Rot{-10, 0, 0}, FRotator{65000, 0, 0}).pitch == 65536 - static_cast<std::int32_t>(std::lround(10 * kUnitsPerDegree)));

    // Axes and back, for a rotator with every angle set.
    const FRotator any{3000, -12000, 1500};
    float axes[3][4];
    Axes(any, axes);
    CHECK(Near(axes[0][0] * axes[0][0] + axes[0][1] * axes[0][1] + axes[0][2] * axes[0][2], 1, 1e-5));
    CHECK(Near(axes[0][0] * axes[1][0] + axes[0][1] * axes[1][1] + axes[0][2] * axes[1][2], 0, 1e-5));
    const FRotator round = FromAxes(axes, any);
    CHECK(std::abs(round.pitch - any.pitch) <= 1 && std::abs(round.yaw - any.yaw) <= 1 && std::abs(round.roll - any.roll) <= 1);
    // At yaw 90 degrees forward is +Y and right is -X.
    Axes(FRotator{0, 16384, 0}, axes);
    CHECK(Near(axes[0][1], 1, 1e-6) && Near(axes[1][0], -1, 1e-6));

    // A light aimed by the clean view turns 1.5 times the head's 20 degrees of
    // yaw, from wherever the game has the rotator now.
    const auto deg = [](double d) { return static_cast<std::int32_t>(std::lround(d * kUnitsPerDegree)); };
    const FRotator carried = Carry(FRotator{0, deg(35), 0}, FRotator{0, deg(30), 0}, FRotator{0, deg(50), 0}, 1.5);
    CHECK(std::abs(carried.yaw - deg(65)) <= 2 && std::abs(carried.pitch) <= 2);
    const FRotator up = Carry(FRotator{0, deg(90), 0}, FRotator{0, deg(90), 0}, FRotator{deg(10), deg(90), 0}, 1.5);
    CHECK(std::abs(up.pitch - deg(15)) <= 2 && std::abs(up.yaw - deg(90)) <= 2);
    // The clean aim 100 units ahead lands in the middle of an unturned view,
    // and right of the middle once the head has turned the view 10 degrees left.
    const auto mid = Project(FVector{100, 0, 0}, FVector{}, FRotator{}, 90, 4.0 / 3.0);
    CHECK(mid && Near(mid->x, 0.5) && Near(mid->y, 0.5));
    const auto right = Project(FVector{100, 0, 0}, FVector{}, FRotator{0, deg(-10), 0}, 90, 4.0 / 3.0);
    CHECK(right && Near(right->x, 0.5 + 0.5 * std::tan(10 / 57.29577951308232), 1e-3) && Near(right->y, 0.5, 1e-6));
    // Looking up puts it below the middle; behind the eye it has no place.
    const auto below = Project(FVector{100, 0, 0}, FVector{}, FRotator{deg(10), 0, 0}, 90, 1.0);
    CHECK(below && below->y > 0.5 && Near(below->x, 0.5, 1e-6));
    CHECK(!Project(FVector{-100, 0, 0}, FVector{}, FRotator{}, 90, 1.0));
    // 32:9 (5120x1440) at 110 degrees across: a point at the right edge's slope lands on
    // the right edge, and one at the top edge's slope (the half-width's tangent over the
    // aspect) on the top edge.
    const double edge = 100 * std::tan(55 / 57.29577951308232);
    const auto rightEdge = Project(FVector{100, static_cast<float>(edge), 0}, FVector{}, FRotator{}, 110, 32.0 / 9.0);
    CHECK(rightEdge && Near(rightEdge->x, 1, 1e-4) && Near(rightEdge->y, 0.5, 1e-6));
    const auto topEdge = Project(FVector{100, 0, static_cast<float>(edge * 9 / 32)}, FVector{}, FRotator{}, 110, 32.0 / 9.0);
    CHECK(topEdge && Near(topEdge->y, 0, 1e-4) && Near(topEdge->x, 0.5, 1e-6));

    // No head turn leaves it where it was.
    const FRotator still = Carry(FRotator{deg(-5), deg(200), 0}, FRotator{0, 0, 0}, FRotator{0, 0, 0}, 1.5);
    CHECK(still.pitch == deg(-5) && still.yaw == deg(200));

    // A helmet 10 units ahead of the clean eye, which looks along +X, keeps
    // its place in a view turned 90 degrees right and moved 5 units up: it
    // ends 10 units along +Y of the drawn eye, turned with it.
    const Placement worn = Wear(FVector{10, 0, 0}, FRotator{0, deg(3), 0}, FVector{}, FRotator{}, FVector{0, 0, 5}, FRotator{0, deg(90), 0});
    CHECK(Near(worn.location.x, 0, 1e-4) && Near(worn.location.y, 10, 1e-4) && Near(worn.location.z, 5, 1e-4));
    CHECK(std::abs(worn.rotation.yaw - deg(93)) <= 2 && std::abs(worn.rotation.pitch) <= 2);
    // Looking 90 degrees up from an eye away from the origin, it ends above that eye.
    const Placement above = Wear(FVector{11, 2, 3}, FRotator{}, FVector{1, 2, 3}, FRotator{}, FVector{1, 2, 3}, FRotator{deg(90), 0, 0});
    CHECK(Near(above.location.x, 1, 1e-3) && Near(above.location.y, 2, 1e-3) && Near(above.location.z, 13, 1e-3));
    CHECK(std::abs(above.rotation.pitch - deg(90)) <= 2);
    const Placement kept = Wear(FVector{3, 4, 5}, FRotator{deg(1), deg(2), 0}, FVector{1, 1, 1}, FRotator{0, deg(40), 0}, FVector{1, 1, 1},
                                FRotator{0, deg(40), 0});
    CHECK(Near(kept.location.x, 3, 1e-4) && Near(kept.location.y, 4, 1e-4) && Near(kept.location.z, 5, 1e-4) && kept.rotation.yaw == deg(2));

    // The held weapon's own pass at 67 degrees: the clean aim, drawn through
    // it, lands where the world's 90-degree projection of the turned view puts
    // the aim, for a yaw, a pitch and both with a roll.
    for (const FRotator drawn : {FRotator{0, deg(-25), 0}, FRotator{deg(15), 0, 0}, FRotator{deg(-12), deg(20), deg(8)}}) {
        const FRotator aimed{deg(5), deg(30), 0};
        const FRotator head = Carry(aimed, FRotator{}, drawn, 1.0);
        const double ratio = std::tan(45 / 57.29577951308232) / std::tan(33.5 / 57.29577951308232);
        const FRotator weapon = WeaponPass(aimed, head, ratio);
        float aimAxes[3][4];
        Axes(aimed, aimAxes);
        const FVector aim{aimAxes[0][0] * 1000, aimAxes[0][1] * 1000, aimAxes[0][2] * 1000};
        const auto world = Project(aim, FVector{}, head, 90, 4.0 / 3.0);
        const auto held = Project(aim, FVector{}, weapon, 67, 4.0 / 3.0);
        CHECK(world && held && Near(world->x, held->x, 2e-4) && Near(world->y, held->y, 2e-4));
        CHECK(world && std::abs(world->x - 0.5) + std::abs(world->y - 0.5) > 0.05);
    }
    // Zoomed past the weapon's FOV (a ratio under 1) it lines up the same way.
    {
        const FRotator zoomed{deg(-3), deg(10), 0};
        const FRotator head{deg(2), deg(-8), 0};
        const double ratio = std::tan(10 / 57.29577951308232) / std::tan(33.5 / 57.29577951308232);
        const FRotator weapon = WeaponPass(zoomed, head, ratio);
        float aimAxes[3][4];
        Axes(zoomed, aimAxes);
        const FVector aim{aimAxes[0][0] * 1000, aimAxes[0][1] * 1000, aimAxes[0][2] * 1000};
        const auto world = Project(aim, FVector{}, head, 20, 16.0 / 9.0);
        const auto held = Project(aim, FVector{}, weapon, 67, 16.0 / 9.0);
        CHECK(world && held && Near(world->x, held->x, 2e-4) && Near(world->y, held->y, 2e-4));
    }
    // The aim point is `reach` units along the rotator's forward axis from the eye.
    const FVector ahead = AimPoint(FVector{1, 2, 3}, FRotator{0, deg(90), 0}, 100);
    CHECK(Near(ahead.x, 1, 1e-4) && Near(ahead.y, 102, 1e-4) && Near(ahead.z, 3, 1e-4));
    const FVector raised = AimPoint(FVector{}, FRotator{deg(30), 0, 0}, 10);
    CHECK(Near(raised.x, 10 * std::cos(30 / 57.29577951308232), 1e-3) && Near(raised.z, 5, 1e-3));
    // The clean aim in the drawn view is that point projected from the drawn eye: the same
    // numbers as Project gives the point by hand, and the middle for a view the head left alone.
    for (const FRotator drawn : {FRotator{0, deg(-25), 0}, FRotator{deg(15), deg(4), 0}, FRotator{deg(-12), deg(20), deg(8)}}) {
        const PosedView posed{FVector{10, 20, 30}, FVector{12, 19, 31}, FRotator{deg(5), deg(30), 0}, drawn, 85.0f};
        const auto byHand = Project(AimPoint(posed.cleanEye, posed.clean, 5000), posed.eye, posed.drawn, posed.fov, 16.0 / 9.0);
        const auto aimed = AimOnScreen(posed, 5000, 16.0 / 9.0);
        CHECK(byHand && aimed && aimed->x == byHand->x && aimed->y == byHand->y);
    }
    const auto centre = AimOnScreen(PosedView{FVector{1, 2, 3}, FVector{1, 2, 3}, FRotator{deg(7), deg(-40), 0}, FRotator{deg(7), deg(-40), 0}, 90.0f},
                                    3000, 4.0 / 3.0);
    CHECK(centre && Near(centre->x, 0.5, 1e-6) && Near(centre->y, 0.5, 1e-6));
    CHECK(!AimOnScreen(PosedView{FVector{}, FVector{}, FRotator{}, FRotator{0, deg(180), 0}, 90.0f}, 3000, 1.0));

    // An angle wraps to within half a turn of zero, and the turn between two
    // views is taken angle by angle that way.
    CHECK(Wrapped(0) == 0 && Wrapped(32767) == 32767 && Wrapped(32768) == -32768 && Wrapped(65536 + 5) == 5 && Wrapped(-65536 - 5) == -5);
    CHECK(Wrapped(-40000) == 25536);
    CHECK((TurnFrom(FRotator{100, 65000, 0}, FRotator{-200, 300, 40}) == FRotator{-300, 836, 40}));
    CHECK((TurnFrom(FRotator{0, 3 * 65536 + 10, 0}, FRotator{0, 3 * 65536 + 50, 0}) == FRotator{0, 40, 0}));
    CHECK((FVector{1, 2, 3} == FVector{1, 2, 3} && !(FVector{1, 2, 3} == FVector{1, 2, 4})));
    CHECK((FRotator{1, 2, 3} != FRotator{1, 2, 4}));

    // A profile's [head] axes: the bone's own pitch, yaw and roll each take one
    // of the turn's, maybe the other way.
    const int straight[3] = {1, 2, 3}, mixed[3] = {3, -1, 2};
    CHECK((OnAxes(FRotator{10, 20, 30}, straight) == FRotator{10, 20, 30}));
    CHECK((OnAxes(FRotator{10, 20, 30}, mixed) == FRotator{30, -10, 20}));

    // No head turn leaves the weapon's view the player's.
    const FRotator same = WeaponPass(FRotator{deg(4), deg(70), 0}, FRotator{deg(4), deg(70), 0}, 1.5);
    CHECK(std::abs(same.pitch - deg(4)) <= 1 && std::abs(same.yaw - deg(70)) <= 1 && std::abs(same.roll) <= 1);
    // At the world's own FOV the weapon's view is the turned view.
    const FRotator one = WeaponPass(FRotator{}, FRotator{deg(5), deg(-20), deg(3)}, 1.0);
    CHECK(std::abs(one.pitch - deg(5)) <= 2 && std::abs(one.yaw - deg(-20)) <= 2 && std::abs(one.roll - deg(3)) <= 2);
}

void Paths() {
    const Path p = ParsePath("pawn.Weapon.{bZoomed|bAiming}");
    CHECK(p.root == "pawn");
    CHECK(p.segments.size() == 2);
    CHECK(p.segments[0].names == std::vector<std::string>{"Weapon"});
    CHECK((p.segments[1].names == std::vector<std::string>{"bZoomed", "bAiming"}));

    const Path call = ParsePath("controller.IsDead()");
    CHECK(call.segments.size() == 1 && call.segments[0].call && call.segments[0].out.empty());
    const Path out = ParsePath("controller.GetAxes(X)");
    CHECK(out.segments.size() == 1 && out.segments[0].call && out.segments[0].out == "X");

    CHECK(Throws([] { ParsePath("world.Pauser"); }));
    CHECK(Throws([] { ParsePath("pawn"); }));
    CHECK(!Throws([] { ParsePath("pawn", true); }));
    CHECK(Throws([] { ParsePath("pawn..Weapon"); }));
    CHECK(Throws([] { ParsePath("pawn.{a|}"); }));

    Value v;
    v.kind = Value::Kind::Real;
    v.real = 0.5;
    CHECK(v.Truthy() && Near(v.Number(), 0.5));
    v.kind = Value::Kind::Object;
    v.object = 0;
    CHECK(!v.Truthy());
}

void Profiles() {
    const Profile d = Parse("schema = 1\n", "t");
    CHECK(d.pausedGate && d.viewTargetGate);
    CHECK(Near(d.cmPerUnit, 1.905));

    const Profile p = Parse(R"(
schema = 1
[game]
name = "Example"
engine = "unreal2"
exe = "Example.exe"
[gates]
paused = false
[view]
cm_per_unit = 1.0
[[gate]]
kind = "while_true"
path = "level.Pauser"
reason = "paused by script"
)",
                            "t");
    CHECK(p.name == "Example");
    CHECK(!p.pausedGate && p.viewTargetGate);
    CHECK(Near(p.cmPerUnit, 1.0));
    CHECK(p.gates.size() == 1 && p.gates[0].path.root == "level");
    CHECK(!p.cameraSceneNode);
    CHECK(Parse("schema = 1\n[view]\nscene_node = \"camera\"\n", "t").cameraSceneNode);
    CHECK(!Parse("schema = 1\n[view]\nscene_node = \"player\"\n", "t").cameraSceneNode);
    CHECK(Throws([] { Parse("schema = 1\n[view]\nscene_node = \"Camera\"\n", "t"); }));

    CHECK(Throws([] { Parse("schema = 1\n[view]\ncm_per_unit = 0\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[gates]\npaused_ = true\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[game]\nengine = \"unreal\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 2\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"world.x\"\n", "t"); }));

    const Profile light = Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.ViewRotation\"\nhook = \"AugLight.Tick\"\nmultiplier = 1.5\n", "t");
    CHECK(light.follows.size() == 1 && light.followHooks.size() == 1);
    CHECK(light.followHooks[0].cls == "AugLight" && light.followHooks[0].function == "Tick");
    CHECK(light.lightMultiplier && *light.lightMultiplier == 1.5);
    CHECK(Throws([] { Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.ViewRotation\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.ViewRotation\"\nhook = \"Tick\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.Aim()\"\nhook = \"AugLight.Tick\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[[follow]]\ncomponent = \"pawn\"\nhook = \"AugLight.Tick\"\n", "t"); }));

    const Profile head = Parse("schema = 1\n[head]\nbone = \"Bip01 Head\"\nneck = \"Bip01 Neck\"\nspace = 1\n", "t");
    CHECK(head.head && head.head->bone == "Bip01 Head" && head.head->neck == "Bip01 Neck" && head.head->space == 1);
    const Profile bare = Parse("schema = 1\n[head]\nbone = \"MALE01 neck\"\n", "t");
    CHECK(bare.head && bare.head->neck.empty() && bare.head->space == 0);
    CHECK(!d.head);
    CHECK(Throws([] { Parse("schema = 1\n[head]\nneck = \"Bip01 Neck\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[head]\nbone = \"Bip01 Head\"\nspace = 3\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[head]\nbone = \"Bip01 Head\"\nneck = \"Bip01 Head\"\n", "t"); }));
    const Profile attached = Parse("schema = 1\n[head]\nactor = \"pawn.myHead\"\naxes = \"roll -pitch yaw\"\n", "t");
    CHECK(attached.head && attached.head->actor && attached.head->bone.empty() && attached.head->axes[0] == 3 && attached.head->axes[1] == -1 &&
          attached.head->axes[2] == 2);
    CHECK(head.head->axes[0] == 1 && head.head->axes[1] == 2 && head.head->axes[2] == 3);
    CHECK(Throws([] { Parse("schema = 1\n[head]\nactor = \"pawn.myHead\"\nbone = \"Bip01 Head\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[head]\nactor = \"pawn.myHead\"\nneck = \"Bip01 Neck\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[head]\nactor = \"pawn.myHead\"\naxes = \"roll roll yaw\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[head]\nactor = \"pawn.myHead\"\naxes = \"roll pitch\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[head]\nactor = \"pawn.myHead\"\naxes = \"roll pitch yaw tilt\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\nflash_movie = \"HUD\"\nflash_clip = \"\"\nflash_x = 1\nflash_y = 1\n", "t"); }));
    const Profile cross = Parse("schema = 1\n[reticle]\nwindow = \"pawn.rootWindow.hud.cross\"\ndistance_m = 50\n", "t");
    CHECK(cross.reticle && cross.reticle->window && cross.reticle->window->segments.size() == 3 && !cross.reticle->material);
    CHECK(Near(cross.reticle->shared.distanceCm, 5000));
    const Profile tile = Parse("schema = 1\n[reticle]\nmaterial = \"pawn.Weapon.ReticleTexture\"\n", "t");
    CHECK(tile.reticle && tile.reticle->material && tile.reticle->material->segments.size() == 2 && !tile.reticle->window);
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\nwindow = \"pawn.a\"\nmaterial = \"pawn.b\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\ndistance_m = 50\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\nwindow = \"world.cross\"\n", "t"); }));
    const Profile flash =
        Parse("schema = 1\n[reticle]\nflash_movie = \"HUD\"\nflash_clip = \"_root.c.R\"\nflash_x = 480\nflash_y = 360\nflash_height = 480\n", "t");
    CHECK(flash.reticle && flash.reticle->flash && flash.reticle->flash->clip == "_root.c.R" && flash.reticle->flash->movie == "HUD" &&
          Near(flash.reticle->flash->x, 480) && Near(flash.reticle->flash->y, 360) && Near(flash.reticle->flash->height, 480));
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\nflash_clip = \"_root.R\"\nflash_x = 1\nflash_y = 1\nflash_height = 1\n", "t"); }));
    // Without flash_height the movie's display report places the clip; given, it is above 0, and no width.
    const Profile shown = Parse("schema = 1\n[reticle]\nflash_movie = \"HUD\"\nflash_clip = \"_root.R\"\nflash_x = 1\nflash_y = 1\n", "t");
    CHECK(shown.reticle && shown.reticle->flash && shown.reticle->flash->height == 0);
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\nflash_movie = \"HUD\"\nflash_clip = \"_root.R\"\nflash_x = 1\nflash_y = 1\nflash_height = 0\n",
                            "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\nflash_movie = \"HUD\"\nflash_clip = \"_root.R\"\nflash_x = 1\nflash_y = 1\nflash_width = 1\n"
                            "flash_height = 1\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\nflash_movie = \"HUD\"\nflash_clip = \"_root.R\"\nflash_y = 1\nflash_height = 1\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\nmaterial = \"pawn.b\"\nflash_movie = \"HUD\"\nflash_clip = \"_root.R\"\nflash_x = 1\nflash_y = 1\n",
                            "t"); }));
    CHECK(Parse("schema = 1\n[view]\nweapon_matrices = \"apart\"\n", "t").weaponApart && !shown.weaponApart);
    CHECK(Throws([] { Parse("schema = 1\n[view]\nweapon_matrices = \"together\"\n", "t"); }));
    const Profile camera = Parse("schema = 1\n[reticle]\nflash_movie = \"HUD\"\nflash_clip = \"_root.R\"\nflash_x = 1\nflash_y = 1\n"
                                 "flash_also = \"_root.C\"\nflash_also_x = 3\nflash_also_y = 4\n", "t");
    CHECK(camera.reticle->flash->also == "_root.C" && Near(camera.reticle->flash->alsoX, 3) && Near(camera.reticle->flash->alsoY, 4) &&
          shown.reticle->flash->also.empty());
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\nflash_movie = \"HUD\"\nflash_clip = \"_root.R\"\nflash_x = 1\nflash_y = 1\nflash_also = \"_root.C\"\n",
                            "t"); }));
    // BioShock 2's zoom level: -1 at the hip, 0 with the sights up; nothing but a number is compared.
    const Profile zoomed = Parse("schema = 1\n[ads]\naiming = \"pawn.CrtWeapon.CurrentZoomLevel\"\nabove = -1\n", "t");
    CHECK(zoomed.ads && zoomed.adsAbove && *zoomed.adsAbove == -1 && !shown.adsAbove);
    const auto level = [](std::int64_t i) {
        Value v;
        v.i = i;
        return v;
    };
    CHECK(!SightsUp(level(-1), zoomed.adsAbove) && SightsUp(level(0), zoomed.adsAbove) && SightsUp(level(1), zoomed.adsAbove));
    CHECK(SightsUp(level(-1), std::nullopt) && !SightsUp(level(0), std::nullopt));
    Value none;
    none.kind = Value::Kind::Object;
    CHECK(!SightsUp(none, zoomed.adsAbove));
    CHECK(Throws([] { Parse("schema = 1\n[ads]\naiming = \"pawn.a\"\nabove = \"hip\"\n", "t"); }));
    const Profile helmet = Parse("schema = 1\n[[worn]]\nactor = \"pawn.Helmet\"\n", "t");
    CHECK(helmet.worn.size() == 1 && helmet.worn[0].actor.root == "pawn" && helmet.worn[0].actor.segments.size() == 1 && !helmet.worn[0].weaponPass);
    const Profile inPass =
        Parse("schema = 1\n[[worn]]\nactor = \"pawn.Helmet\"\npass = \"weapon\"\n[[worn]]\nactor = \"pawn.A\"\npass = \"world\"\n", "t");
    CHECK(inPass.worn.size() == 2 && inPass.worn[0].weaponPass && !inPass.worn[1].weaponPass);
    CHECK(Throws([] { Parse("schema = 1\n[[worn]]\nactor = \"pawn.Helmet\"\npass = \"hud\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[[worn]]\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[[worn]]\nactor = \"world.Helmet\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[[worn]]\nactor = \"pawn.Helmet\"\nbone = \"x\"\n", "t"); }));

    const std::wstring dir = L"" UHT_PROFILES_DIR;
    const Profile bs1 = Load(dir, L"BioshockHD.exe");
    CHECK(bs1.cameraSceneNode && bs1.reticle && bs1.reticle->flash && bs1.reticle->flash->height == 0 && bs1.worn.size() == 1 &&
          bs1.worn[0].weaponPass);
    const Profile bs2hd = Load(L"" UHT_PROFILES_DIR, L"Bioshock2HD.exe");
    CHECK(bs2hd.name == "BioShock 2 Remastered" && bs2hd.reticle && bs2hd.reticle->flash && bs2hd.reticle->flash->clip == "_root.centerBox.ReticleHolder" &&
          bs2hd.reticle->flash->height == 0 && bs2hd.worn.size() == 1 && bs2hd.worn[0].weaponPass && !bs2hd.weaponApart);
    const Profile bs2 = Load(L"" UHT_PROFILES_DIR, L"Bioshock2.exe");
    CHECK(bs2.name == "BioShock 2" && bs2.reticle && bs2.reticle->flash && bs2.worn.size() == 1 && bs2.worn[0].weaponPass && bs2.weaponApart);
    for (const Profile* own : {&bs2hd, &bs2}) CHECK(own->ads && own->adsAbove == -1.0 && own->weapon.rfind("backend:", 0) == 0);
    CHECK(Load(dir, L"NoSuchGame.exe").source.starts_with("engine defaults"));

    int shipped = 0;
    for (const auto& entry : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (entry.path().extension() != ".toml") continue;
        ++shipped;
        std::ifstream in(entry.path(), std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        const std::string name = entry.path().filename().string();
        try {
            CHECK(!Parse(text.str(), name).name.empty());
        } catch (const std::exception& e) {
            CHECK(!"a shipped profile parses");
            std::printf("   %s\n", e.what());
        }
    }
    CHECK(shipped > 0);
}

// A names array and two objects laid out as BioShock's engine keeps them: an
// FName of index and number, text in UTF-16 at +0x8 of the entry.
void Names() {
    struct Entry {
        std::uint32_t index, flags;
        wchar_t text[32];
    };
    std::vector<Entry> entries(3);
    const wchar_t* texts[] = {L"None", L"Object", L"PlayerController"};
    for (std::uint32_t i = 0; i < 3; ++i) {
        entries[i].index = i;
        wcscpy_s(entries[i].text, texts[i]);
    }
    std::vector<std::uintptr_t> table;
    for (Entry& e : entries) table.push_back(reinterpret_cast<std::uintptr_t>(&e));
    struct TArray {
        std::uintptr_t data;
        std::int32_t num, max;
    } names{reinterpret_cast<std::uintptr_t>(table.data()), static_cast<std::int32_t>(table.size()), static_cast<std::int32_t>(table.size())};

    Layout l;
    l.names = reinterpret_cast<std::uintptr_t>(&names);
    l.nameText = offsetof(Entry, text);
    l.wideNames = true;
    l.nameSize = 8;
    l.outer = 0x8;
    l.name = 0xC;
    l.cls = 0x14;
    const Reflection refl(l);

    CHECK(refl.NameCount() == 3);
    CHECK(refl.NameOf(2) == "PlayerController");
    CHECK(refl.FindName("playercontroller") == 2);
    CHECK(refl.FindName("Pawn") == -1);

    alignas(4) std::uint8_t package[0x20] = {}, obj[0x20] = {};
    const std::int32_t packageName[2] = {1, 0}, objName[2] = {2, 4};
    std::memcpy(package + 0xC, packageName, 8);
    std::memcpy(obj + 0xC, objName, 8);
    const auto outer = reinterpret_cast<std::uintptr_t>(package);
    std::memcpy(obj + 0x8, &outer, 4);
    CHECK(refl.Name(reinterpret_cast<std::uintptr_t>(obj)) == "PlayerController_3");
    CHECK(refl.PathName(reinterpret_cast<std::uintptr_t>(obj)) == "Object.PlayerController_3");

    CHECK(Ptr(0x100) == 0);
    CHECK(Wide(reinterpret_cast<std::uintptr_t>(entries[1].text)) == "Object");
}

// A small object world laid out as an engine would: a name array and an
// object array of 1000 slots each, the classes calibration reads, and
// Core.Object's script properties and IsA function. `nameSize` is 4 for
// stock UE2's FName or 8 for BioShock's, which moves Class along.
class World {
public:
    static constexpr std::int32_t kOuter = 0x10, kName = 0x18, kNext = 0x2C, kSuper = 0x34, kChildren = 0x38, kArrayDim = 0x40,
                                  kElementSize = 0x44, kFlags = 0x48, kOffset = 0x4C, kExtra = 0x58;
    // The bit of its dword IsA's bool ReturnValue is kept in.
    static constexpr std::uint32_t kAnswerBit = 0x4;
    std::int32_t nameSize, cls;
    std::uintptr_t core = 0, classClass = 0, object = 0, isA = 0;

    explicit World(std::int32_t size) : nameSize(size), cls(kName + size) {
        for (const char* n : {"None", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty", "ObjectProperty"}) Name(n);
        core = New("Core", 0);
        classClass = New("Class", core);
        Set(classClass, cls, classClass);
        const auto cl = [&](const char* n) {
            const std::uintptr_t c = New(n, core);
            Set(c, cls, classClass);
            return c;
        };
        Set(core, cls, cl("Package"));
        object = cl("Object");
        const std::uintptr_t field = cl("Field"), strct = cl("Struct"), state = cl("State"), function = cl("Function");
        Set(field, kSuper, object);
        Set(strct, kSuper, field);
        Set(state, kSuper, strct);
        Set(classClass, kSuper, state);
        Set(function, kSuper, strct);
        const std::uintptr_t objectProperty = cl("ObjectProperty"), classProperty = cl("ClassProperty"), nameProperty = cl("NameProperty"),
                             boolProperty = cl("BoolProperty"), structClass = cl("ScriptStruct");

        const std::uintptr_t outerP = Property("Outer", object, objectProperty, 4, kOuter, 0, object);
        const std::uintptr_t nameP = Property("Name", object, nameProperty, nameSize, kName, 0, 0);
        const std::uintptr_t classP = Property("Class", object, classProperty, 4, cls, 0, classClass);
        const std::uintptr_t vector = New("Vector", object);
        Set(vector, cls, structClass);
        isA = New("IsA", object);
        Set(isA, cls, function);
        Chain(object, {outerP, nameP, classP, vector, isA});
        const std::uintptr_t param = Property("ClassName", isA, nameProperty, nameSize, 0, CPF_Parm, 0);
        const std::uintptr_t result = Property("ReturnValue", isA, boolProperty, 4, nameSize, CPF_Parm | CPF_OutParm | CPF_ReturnParm, kAnswerBit);
        Chain(isA, {param, result});

        globals_.names = {reinterpret_cast<std::uintptr_t>(names_.data()), 1000, 1000};
        globals_.objects = {reinterpret_cast<std::uintptr_t>(objects_.data()), 1000, 1000};
    }

    std::vector<Span> Writable() const {
        const auto at = reinterpret_cast<std::uintptr_t>(&globals_);
        return {{at, at + sizeof(globals_)}};
    }

    Layout Expected() const {
        Layout l;
        l.names = reinterpret_cast<std::uintptr_t>(&globals_.names);
        l.nameText = offsetof(NameEntry, text);
        l.objects = reinterpret_cast<std::uintptr_t>(&globals_.objects);
        l.outer = kOuter;
        l.name = kName;
        l.cls = cls;
        l.nameSize = nameSize;
        l.next = kNext;
        l.super = kSuper;
        l.children = kChildren;
        l.arrayDim = kArrayDim;
        l.elementSize = kElementSize;
        l.flags = kFlags;
        l.offset = kOffset;
        l.propertyExtra = kExtra;
        return l;
    }

private:
    struct NameEntry {
        std::int32_t index = 0, flags = 0;
        wchar_t text[32] = {};
    };
    struct TArray {
        std::uintptr_t data;
        std::int32_t num, max;
    };
    struct Globals {
        std::uint32_t before[8] = {};
        TArray names{}, objects{};
        std::uint32_t after[8] = {};
    };
    using Block = std::array<std::uint8_t, 0x100>;

    std::int32_t Name(const char* text) {
        for (std::int32_t i = 0; i < nameCount_; ++i)
            if (Wide(names_[i] + offsetof(NameEntry, text)) == text) return i;
        auto e = std::make_unique<NameEntry>();
        e->index = nameCount_;
        for (int i = 0; text[i]; ++i) e->text[i] = static_cast<wchar_t>(text[i]);
        names_[nameCount_] = reinterpret_cast<std::uintptr_t>(e.get());
        entries_.push_back(std::move(e));
        return nameCount_++;
    }
    std::uintptr_t New(const char* name, std::uintptr_t outer) {
        auto o = std::make_unique<Block>();
        o->fill(0);
        const auto at = reinterpret_cast<std::uintptr_t>(o->data());
        const std::int32_t id = Name(name);
        std::memcpy(o->data() + kName, &id, 4);
        std::memcpy(o->data() + kOuter, &outer, 4);
        objects_[objectCount_++] = at;
        blocks_.push_back(std::move(o));
        return at;
    }
    static void Set(std::uintptr_t obj, std::int32_t at, std::uintptr_t value) { std::memcpy(reinterpret_cast<void*>(obj + at), &value, 4); }
    std::uintptr_t Property(const char* name, std::uintptr_t outer, std::uintptr_t type, std::int32_t size, std::int32_t offset,
                            std::uint32_t flags, std::uintptr_t extra) {
        const std::uintptr_t p = New(name, outer);
        Set(p, cls, type);
        Set(p, kArrayDim, 1);
        Set(p, kElementSize, static_cast<std::uintptr_t>(size));
        Set(p, kFlags, flags);
        Set(p, kOffset, static_cast<std::uintptr_t>(offset));
        Set(p, kExtra, extra);
        return p;
    }
    static void Chain(std::uintptr_t owner, std::initializer_list<std::uintptr_t> fields) {
        std::uintptr_t prev = 0;
        for (const std::uintptr_t f : fields) {
            Set(prev ? prev : owner, prev ? kNext : kChildren, f);
            prev = f;
        }
    }

    std::array<std::uintptr_t, 1000> names_{};
    std::array<std::uintptr_t, 1000> objects_{};
    std::int32_t nameCount_ = 0, objectCount_ = 0;
    std::vector<std::unique_ptr<NameEntry>> entries_;
    std::vector<std::unique_ptr<Block>> blocks_;
    Globals globals_;
};

// gameswf objects as SwfRoot reads them, never run: a vtable is an array of
// pointers to bytes, and set_variable is told by its address alone.
void SwfRoots() {
    alignas(4) static const std::uint8_t setVariable[16] = {
        0x55,              // push ebp
        0x8B, 0xEC,        // mov ebp, esp
        0x83, 0xEC, 0x10,  // sub esp, 0x10
    };
    alignas(4) static const std::uint8_t other[16] = {
        0x56,        // push esi
        0x8B, 0xF1,  // mov esi, ecx
        0xC3,        // ret
    };
    const auto at = [](const void* p) { return reinterpret_cast<std::uintptr_t>(p); };
    // The same function reached through a jump thunk, the kind incremental linking makes.
    alignas(4) static std::uint8_t jump[16] = {0xE9};  // jmp rel32, the offset written below
    const std::int32_t rel = static_cast<std::int32_t>(at(setVariable) - (at(jump) + 5));
    std::memcpy(jump + 1, &rel, 4);

    // A movie_root whose set_variable loads its member at +0x10 and jumps
    // through that object's vtable slot +8.
    alignas(4) static const std::uint8_t forward[16] = {
        0x55,              // push ebp
        0x8B, 0xEC,        // mov ebp, esp
        0x8B, 0x49, 0x10,  // mov ecx, [ecx+0x10]
        0x8B, 0x01,        // mov eax, [ecx]
        0x5D,              // pop ebp
        0xFF, 0x60, 0x08,  // jmp [eax+8]
    };
    const std::uintptr_t spriteTable[4] = {at(other), at(other), at(jump), 0};
    std::uintptr_t sprite[2] = {at(spriteTable), 0};
    const std::uintptr_t rootTable[4] = {at(other), at(forward), 0, 0};
    std::uintptr_t movieRoot[16] = {at(rootTable), 0, 0, 0, at(sprite)};
    CHECK(SwfRoot(at(movieRoot), at(setVariable)) == at(sprite));
    // The thunk's member answers another function there: no root by that way, and none by its own table.
    CHECK(SwfRoot(at(movieRoot), at(other) + 1) == 0);

    // No such thunk: the movie_interface answers set_variable through its own vtable.
    const std::uintptr_t ownTable[4] = {at(other), at(setVariable), 0, 0};
    std::uintptr_t own[16] = {at(ownTable)};
    CHECK(SwfRoot(at(own), at(setVariable)) == at(own));
    // Or one of its first members does.
    const std::uintptr_t plainTable[2] = {at(other), 0};
    std::uintptr_t holder[16] = {at(plainTable), 0, 0, at(own)};
    CHECK(SwfRoot(at(holder), at(setVariable)) == at(own));
    // Past the first 0x40 bytes a member is not looked at.
    std::uintptr_t distant[20] = {at(plainTable)};
    distant[16] = at(own);
    CHECK(SwfRoot(at(distant), at(setVariable)) == 0);
    CHECK(SwfRoot(0, at(setVariable)) == 0);
}

// The screens the aim is held to: the back buffer, and the width over the
// height of the 3D picture in it, which sits centred between bars when narrower.
struct Screen {
    double width, height, picture;
};
const Screen kScreens[] = {{1920, 1080, 16.0 / 9.0}, {3440, 1440, 3440.0 / 1440.0}, {5120, 1440, 32.0 / 9.0}, {5120, 1440, 16.0 / 9.0}};

constexpr double kDegree = 0.017453292519943295;
std::int32_t Units(double degrees) { return static_cast<std::int32_t>(std::lround(degrees * kUnitsPerDegree)); }

struct Picture {
    double x, y, width, height;
};
Picture PictureOn(const Screen& s) {
    const double width = std::min(s.width, s.height * s.picture);
    return {(s.width - width) / 2, 0, width, s.height};
}

// A D3D view matrix as the game builds one: view x right, y up, z forward.
scene::Mat4 ViewMatrix(const FVector& eye, const FRotator& r) {
    float axes[3][4];
    Axes(r, axes);
    const int column[3] = {2, 0, 1};
    scene::Mat4 v;
    for (int a = 0; a < 3; ++a) {
        const int c = column[a];
        for (int i = 0; i < 3; ++i) v.m[i][c] = axes[a][i];
        v.m[3][c] = -(eye.x * axes[a][0] + eye.y * axes[a][1] + eye.z * axes[a][2]);
    }
    v.m[3][3] = 1;
    return v;
}

scene::Mat4 PerspectiveMatrix(double tanX, double tanY) {
    constexpr double nearZ = 5, farZ = 65536;
    scene::Mat4 p;
    p.m[0][0] = 1 / tanX;
    p.m[1][1] = 1 / tanY;
    p.m[2][2] = farZ / (farZ - nearZ);
    p.m[2][3] = 1;
    p.m[3][2] = -nearZ * farZ / (farZ - nearZ);
    return p;
}

// A world point through a view-projection, in back-buffer pixels of the picture.
std::pair<double, double> Pixel(const scene::Mat4& viewProjection, const FVector& p, const Picture& at) {
    double clip[4] = {};
    const double row[4] = {p.x, p.y, p.z, 1};
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) clip[j] += row[i] * viewProjection.m[i][j];
    return {at.x + (clip[0] / clip[3] + 1) / 2 * at.width, at.y + (1 - clip[1] / clip[3]) / 2 * at.height};
}

// The independent pinhole: the point along the drawn view's own axes, divided by depth.
std::pair<double, double> Pinhole(const FVector& p, const FVector& eye, const FRotator& view, double tanX, double tanY, const Picture& at) {
    float axes[3][4];
    Axes(view, axes);
    const double d[3] = {double(p.x) - eye.x, double(p.y) - eye.y, double(p.z) - eye.z};
    const auto along = [&](int a) { return d[0] * axes[a][0] + d[1] * axes[a][1] + d[2] * axes[a][2]; };
    const double x = along(1) / along(0) / tanX, y = along(2) / along(0) / tanY;
    return {at.x + (x + 1) / 2 * at.width, at.y + (1 - y) / 2 * at.height};
}

const FRotator kClean{Units(-6), Units(37), 0};
const FVector kEye{1200, -3400, 250};
const FRotator kHeads[] = {{0, Units(20), 0},  {0, Units(-20), 0},         {Units(10), 0, 0},         {Units(-10), 0, 0},
                           {Units(10), Units(20), 0}, {Units(-10), Units(-20), 0}, {0, 0, Units(15)}, {Units(10), 0, Units(15)}};

FRotator Turned(const FRotator& head) { return {kClean.pitch + head.pitch, kClean.yaw + head.yaw, kClean.roll + head.roll}; }

// The tangents a game drawing Hor+ at a 59 degree vertical FOV draws the picture with.
scene::Tangents WorldTangents(const Screen& s) {
    const double y = std::tan(59 * kDegree / 2);
    return {y * s.picture, y};
}

// A scene node's bytes as BioShock Remastered lays them out, with every other
// matrix it keeps (src/scene_frame.h), and filler around them.
std::vector<std::uint8_t> SceneNode(const scene::Mat4& view, const scene::Mat4& world, const scene::Mat4& weapon) {
    std::vector<std::uint8_t> node(0x500);
    for (std::size_t i = 0; i < node.size(); ++i) node[i] = static_cast<std::uint8_t>(i * 37 + 11);
    scene::WriteMat(view, node.data() + 0x150);
    scene::WriteMat(*scene::Inverse(view), node.data() + 0x190);
    scene::WriteMat(world, node.data() + 0x1d0);
    scene::WriteMat(*scene::Inverse(world), node.data() + 0x210);
    scene::WriteMat(scene::Mul(view, world), node.data() + 0x250);
    scene::WriteMat(scene::Mul(view, weapon), node.data() + 0x290);
    scene::WriteMat(weapon, node.data() + 0x380);
    return node;
}

// How far a pixel lies off the line through two others.
double OffLine(const std::pair<double, double>& p, const std::pair<double, double>& a, const std::pair<double, double>& b) {
    const double dx = b.first - a.first, dy = b.second - a.second;
    return std::abs((p.first - a.first) * dy - (p.second - a.second) * dx) / std::hypot(dx, dy);
}

// The held gun is drawn at a FOV of its own; turned by the backend, the clean
// aim lands through its pass on the same pixel as through the world's, at every
// screen shape, head pose and weapon FOV either side of the world's. With a
// lean the gun's barrel, near the clean eye, still lies along the aim's line as
// the world draws it.
void WeaponOnTheAim() {
    for (const Screen& s : kScreens) {
        const Picture at = PictureOn(s);
        const scene::Tangents world = WorldTangents(s);
        for (const double share : {0.6, 1.4}) {
            const scene::Mat4 worldP = PerspectiveMatrix(world.x, world.y);
            const scene::Mat4 weaponP = PerspectiveMatrix(world.x * share, world.y * share);
            const float fov = static_cast<float>(2 * std::atan(world.x) / kDegree), weaponFov = static_cast<float>(2 * std::atan(world.x * share) / kDegree);
            for (const FRotator& head : kHeads) {
                const FRotator drawn = Turned(head);
                float axes[3][4];
                Axes(drawn, axes);
                for (const double lean : {0.0, -25.0, 25.0}) {
                    const FVector eye{static_cast<float>(kEye.x + lean * axes[1][0] + 0.4 * lean * axes[2][0]),
                                      static_cast<float>(kEye.y + lean * axes[1][1] + 0.4 * lean * axes[2][1]),
                                      static_cast<float>(kEye.z + lean * axes[1][2] + 0.4 * lean * axes[2][2])};
                    const scene::Mat4 view = ViewMatrix(eye, drawn);
                    const std::vector<std::uint8_t> node = SceneNode(view, worldP, weaponP);
                    const scene::Found found = scene::Find(node.data(), node.size(), eye, drawn, fov, weaponFov, false);
                    CHECK(found.world && found.weaponProjection == 0x380u && found.weaponViewProjection == 0x290u && found.worldWhy.empty() &&
                          found.weaponWhy.empty());
                    if (!found.world || !found.weaponProjection) {
                        std::printf("   the node is not read at %.0fx%.0f, weapon share %.1f, head (%d, %d, %d), lean %.0f: %s\n", s.width, s.height,
                                    share, head.pitch, head.yaw, head.roll, lean, found.weaponWhy.c_str());
                        continue;
                    }
                    CHECK(Near(found.world->x, world.x, 1e-6) && Near(found.world->y, world.y, 1e-6));
                    const scene::WeaponPass pass = scene::TurnWeapon(*found.world, scene::ReadMat(node.data() + 0x380),
                                                                     found.weaponView, kEye, kClean, eye, drawn);
                    // The 2010 BioShock 2's node keeps no view times projection for the weapon: it is turned the same without.
                    std::vector<std::uint8_t> apart = node;
                    std::fill_n(apart.begin() + 0x290, 64, std::uint8_t{0});
                    const scene::Found split = scene::Find(apart.data(), apart.size(), eye, drawn, fov, weaponFov, true);
                    CHECK(split.world && split.weaponProjection == 0x380u && !split.weaponViewProjection && split.weaponWhy.empty());
                    const scene::WeaponPass splitPass = scene::TurnWeapon(*split.world, scene::ReadMat(apart.data() + 0x380), split.weaponView,
                                                                          kEye, kClean, eye, drawn);
                    const FVector distant = AimPoint(kEye, kClean, 100000), barrel = AimPoint(kEye, kClean, 60);
                    const auto worldFar = Pixel(scene::Mul(view, worldP), distant, at);
                    const auto worldNear = Pixel(scene::Mul(view, worldP), AimPoint(kEye, kClean, 60), at);
                    const auto gunFar = Pixel(pass.viewProjection, distant, at);
                    const auto splitFar = Pixel(scene::Mul(view, pass.projection), distant, at);
                    CHECK(Near(gunFar.first, worldFar.first, 0.5) && Near(gunFar.second, worldFar.second, 0.5));
                    CHECK(Near(splitFar.first, worldFar.first, 0.5) && Near(splitFar.second, worldFar.second, 0.5));
                    const auto apartFar = Pixel(scene::Mul(view, splitPass.projection), distant, at);
                    CHECK(Near(apartFar.first, worldFar.first, 0.5) && Near(apartFar.second, worldFar.second, 0.5));
                    CHECK(OffLine(Pixel(scene::Mul(view, splitPass.projection), barrel, at), worldNear, worldFar) < 0.5);
                    CHECK(OffLine(Pixel(pass.viewProjection, barrel, at), worldNear, worldFar) < 0.5);
                    // Untouched, the gun lands off the aim by more than a pixel wherever the head pitches or yaws; a roll turns about the aim line.
                    const auto untouched = Pixel(scene::Mul(view, weaponP), distant, at);
                    CHECK((head.pitch == 0 && head.yaw == 0) || std::hypot(untouched.first - worldFar.first, untouched.second - worldFar.second) > 1);
                    // A helmet worn in this pass (BioShock 2's), moved with the head and then by keep, is drawn by the turned pass
                    // where the untouched pass drew it, each of its own axes too; without keep it swims off by over a pixel.
                    float cleanAxes[3][4];
                    Axes(kClean, cleanAxes);
                    const FVector base{kEye.x + 14 * cleanAxes[0][0] - 6 * cleanAxes[1][0] - 4 * cleanAxes[2][0],
                                       kEye.y + 14 * cleanAxes[0][1] - 6 * cleanAxes[1][1] - 4 * cleanAxes[2][1],
                                       kEye.z + 14 * cleanAxes[0][2] - 6 * cleanAxes[1][2] - 4 * cleanAxes[2][2]};
                    const Placement worn = Wear(base, FRotator{Units(5), kClean.yaw + Units(170), Units(-3)}, kEye, kClean, eye, drawn);
                    const Placement kept = scene::Keep(worn, pass.keep);
                    const auto tip = [](const Placement& p, int axis) {
                        float a[3][4];
                        Axes(p.rotation, a);
                        return FVector{p.location.x + 3 * a[axis][0], p.location.y + 3 * a[axis][1], p.location.z + 3 * a[axis][2]};
                    };
                    const scene::Mat4 gamePass = scene::Mul(view, weaponP);
                    const auto was = Pixel(gamePass, worn.location, at);
                    const auto now = Pixel(pass.viewProjection, kept.location, at);
                    CHECK(Near(now.first, was.first, 0.5) && Near(now.second, was.second, 0.5));
                    for (int axis = 0; axis < 3; ++axis) {
                        const auto wasTip = Pixel(gamePass, tip(worn, axis), at), nowTip = Pixel(pass.viewProjection, tip(kept, axis), at);
                        CHECK(Near(nowTip.first, wasTip.first, 0.5) && Near(nowTip.second, wasTip.second, 0.5));
                    }
                    const auto splitNow = Pixel(scene::Mul(view, splitPass.projection), scene::Keep(worn, splitPass.keep).location, at);
                    CHECK(Near(splitNow.first, was.first, 0.5) && Near(splitNow.second, was.second, 0.5));
                    const auto swum = Pixel(pass.viewProjection, worn.location, at);
                    CHECK((head.pitch == 0 && head.yaw == 0) || std::hypot(swum.first - was.first, swum.second - was.second) > 1);
                }
            }
            // With the head centred the pass is the game's own.
            const scene::Mat4 view = ViewMatrix(kEye, kClean);
            const scene::WeaponPass still = scene::TurnWeapon(world, weaponP, view, kEye, kClean, kEye, kClean);
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) CHECK(Near(still.projection.m[i][j], weaponP.m[i][j], 1e-5 * (1 + std::abs(weaponP.m[i][j]))));
        }
    }
    // At one FOV for both there is no weapon pass to turn, and the world is still read.
    const scene::Mat4 worldP = PerspectiveMatrix(1.2, 0.675);
    const std::vector<std::uint8_t> same = SceneNode(ViewMatrix(kEye, kClean), worldP, worldP);
    const scene::Found one = scene::Find(same.data(), same.size(), kEye, kClean, 80, 80, false);
    CHECK(one.world && !one.weaponProjection && Near(one.world->x, 1.2, 1e-6) && one.worldWhy.empty() && !one.weaponWhy.empty());
    // One FOV handed for both and two projections in the node: the world is twice as wide as the weapon (BioShock 2
    // at 32:9, zoomed), and both are read.
    const std::vector<std::uint8_t> wide = SceneNode(ViewMatrix(kEye, kClean), PerspectiveMatrix(1.0688, 0.3006), PerspectiveMatrix(0.5344, 0.1503));
    const scene::Found sameFov = scene::Find(wide.data(), wide.size(), kEye, kClean, 56.2f, 56.2f, false);
    CHECK(sameFov.world && Near(sameFov.world->x, 1.0688, 1e-4) && sameFov.weaponOwnFov && sameFov.weaponProjection == 0x380u);
    // A zoom crossing the weapon's FOV, its two projections a hair apart (BioShock 2 at 4:3): the world is read, and
    // the weapon is at its FOV rather than missing.
    const std::vector<std::uint8_t> crossing = SceneNode(ViewMatrix(kEye, kClean), PerspectiveMatrix(0.5263, 0.3948), PerspectiveMatrix(0.5264, 0.3948));
    for (const float worldFov : {59.0f, 59.1f}) {
        const scene::Found cross = scene::Find(crossing.data(), crossing.size(), kEye, kClean, worldFov, 59.0f, false);
        CHECK(cross.world && Near(cross.world->x, 0.5263, 2e-4) && !cross.weaponOwnFov && cross.weaponWhy == "the weapon is drawn at the world's FOV");
    }
    // A weapon FOV the node does not hold leaves both unread.
    const scene::Found missing = scene::Find(same.data(), same.size(), kEye, kClean, 80, 60, false);
    CHECK(!missing.world && !missing.weaponProjection && !missing.worldWhy.empty());
    // A node built from another view still gives the world's projection, but not the weapon's matrices.
    const std::vector<std::uint8_t> other = SceneNode(ViewMatrix(kEye, Turned(kHeads[0])), worldP, PerspectiveMatrix(0.8, 0.45));
    const scene::Found elsewhere = scene::Find(other.data(), other.size(), kEye, kClean, 80, 60, false);
    CHECK(elsewhere.world && Near(elsewhere.world->x, 1.2, 1e-6) && !elsewhere.weaponProjection && !elsewhere.weaponWhy.empty());
    CHECK(scene::Find(other.data(), other.size(), kEye, Turned(kHeads[0]), 80, 60, false).weaponProjection == 0x380u);
    // Neither the weapon's view times its projection nor the view itself: the weapon's projection is not taken.
    std::vector<std::uint8_t> viewless = SceneNode(ViewMatrix(kEye, kClean), worldP, PerspectiveMatrix(0.8, 0.45));
    std::fill_n(viewless.begin() + 0x150, 64, std::uint8_t{0});
    std::fill_n(viewless.begin() + 0x290, 64, std::uint8_t{0});
    const scene::Found noView = scene::Find(viewless.data(), viewless.size(), kEye, kClean, 80, 60, true);
    CHECK(noView.world && !noView.weaponProjection && !noView.weaponWhy.empty());
    // A game not said to keep the two apart is missed without the product, so its pose is held and its gun is not left to drift;
    // one said to is missed with it.
    std::vector<std::uint8_t> productless = SceneNode(ViewMatrix(kEye, kClean), worldP, PerspectiveMatrix(0.8, 0.45));
    CHECK(!scene::Find(productless.data(), productless.size(), kEye, kClean, 80, 60, true).weaponProjection);
    std::fill_n(productless.begin() + 0x290, 64, std::uint8_t{0});
    const scene::Found undeclared = scene::Find(productless.data(), productless.size(), kEye, kClean, 80, 60, false);
    CHECK(undeclared.weaponOwnFov && !undeclared.weaponProjection && !undeclared.weaponWhy.empty());
    CHECK(scene::Find(productless.data(), productless.size(), kEye, kClean, 80, 60, true).weaponProjection == 0x380u);
    // The view kept twice, read and never written, is no miss.
    scene::WriteMat(ViewMatrix(kEye, kClean), productless.data() + 0x440);
    CHECK(scene::Find(productless.data(), productless.size(), kEye, kClean, 80, 60, true).weaponProjection == 0x380u);
    // A weapon projection stored twice is not written.
    std::vector<std::uint8_t> twice = SceneNode(ViewMatrix(kEye, kClean), worldP, PerspectiveMatrix(0.8, 0.45));
    scene::WriteMat(PerspectiveMatrix(0.8, 0.45), twice.data() + 0x440);
    const scene::Found doubled = scene::Find(twice.data(), twice.size(), kEye, kClean, 80, 60, false);
    CHECK(doubled.world && !doubled.weaponProjection);
    // Neither projection kept inverted: neither is taken for the world's.
    std::vector<std::uint8_t> unknown = SceneNode(ViewMatrix(kEye, kClean), worldP, PerspectiveMatrix(0.8, 0.45));
    scene::WriteMat(scene::Mat4{}, unknown.data() + 0x210);
    const scene::Found neither = scene::Find(unknown.data(), unknown.size(), kEye, kClean, 80, 60, false);
    CHECK(!neither.world && !neither.weaponProjection && !neither.worldWhy.empty() && !neither.weaponWhy.empty());
    CHECK(neither.projections.size() == 2 && Near(neither.projections[0].x, 1.2, 1e-6) && Near(neither.projections[1].x, 0.8, 1e-6));
    // Both kept inverted: neither is taken for the world's either.
    std::vector<std::uint8_t> twin = SceneNode(ViewMatrix(kEye, kClean), worldP, PerspectiveMatrix(0.8, 0.45));
    scene::WriteMat(*scene::Inverse(PerspectiveMatrix(0.8, 0.45)), twin.data() + 0x440);
    const scene::Found both = scene::Find(twin.data(), twin.size(), kEye, kClean, 80, 60, false);
    CHECK(!both.world && !both.weaponProjection && both.worldWhy.starts_with("both"));
}

// BioShock Remastered's scene node at 1280x720 and 1280x360 as the rig read it
// (run bs1-compass d2, 2026-12-03), and 1280x548 worked out the same way: the
// world drawn 1.1918 across, and the weapon's pass at 60 degrees across a 4:3
// screen widened to this one (0.4330 down), the wider of the two at 32:9. The
// weapon's pass is told from the world's at each, and the compass, worn in
// that pass, is drawn where the game's own pass draws it from the clean view.
void BioShockShapes() {
    struct Shape {
        double width, height, worldX, worldY;
    };
    const Shape shapes[] = {{1280, 720, 1.1918, 0.6704}, {1280, 548, 1.1918, 0.5102}, {1280, 360, 1.1918, 0.3352}};
    const double weaponY = 0.75 * std::tan(30 * kDegree);
    float c[3][4];
    Axes(kClean, c);
    // About where the game puts it: 29 units ahead of the clean eye and 7.8 up, near the top of the picture.
    const FVector compass{kEye.x + 29 * c[0][0] + 7.8f * c[2][0], kEye.y + 29 * c[0][1] + 7.8f * c[2][1], kEye.z + 29 * c[0][2] + 7.8f * c[2][2]};
    const FRotator compassTurn{Units(-9), kClean.yaw + Units(135), Units(-10)};
    for (const Shape& s : shapes) {
        const Picture at{0, 0, s.width, s.height};
        const scene::Mat4 worldP = PerspectiveMatrix(s.worldX, s.worldY);
        const scene::Mat4 weaponP = PerspectiveMatrix(weaponY * s.width / s.height, weaponY);
        const auto unmodded = Pixel(scene::Mul(ViewMatrix(kEye, kClean), weaponP), compass, at);
        CHECK(Near(unmodded.first, s.width / 2, 1) && unmodded.second < s.height / 4);
        for (const FRotator& head : kHeads) {
            const FRotator drawn = Turned(head);
            float axes[3][4];
            Axes(drawn, axes);
            for (const double lean : {0.0, 25.0}) {
                const FVector eye{static_cast<float>(kEye.x + lean * axes[1][0]), static_cast<float>(kEye.y + lean * axes[1][1]),
                                  static_cast<float>(kEye.z + lean * axes[1][2])};
                const std::vector<std::uint8_t> node = SceneNode(ViewMatrix(eye, drawn), worldP, weaponP);
                const scene::Found found = scene::Find(node.data(), node.size(), eye, drawn, 75, 60, false);
                CHECK(found.world && Near(found.world->x, s.worldX, 1e-4) && Near(found.world->y, s.worldY, 1e-4) && found.weaponProjection == 0x380u &&
                      found.weaponViewProjection == 0x290u);
                if (!found.world || !found.weaponProjection) {
                    std::printf("   BioShock Remastered's node is not read at %.0fx%.0f: %s\n", s.width, s.height, found.worldWhy.c_str());
                    continue;
                }
                const scene::WeaponPass pass = scene::TurnWeapon(*found.world, scene::ReadMat(node.data() + 0x380),
                                                                 found.weaponView, kEye, kClean, eye, drawn);
                const Placement worn = scene::Keep(Wear(compass, compassTurn, kEye, kClean, eye, drawn), pass.keep);
                const auto now = Pixel(pass.viewProjection, worn.location, at);
                CHECK(Near(now.first, unmodded.first, 0.5) && Near(now.second, unmodded.second, 0.5));
            }
        }
    }
}

// BioShock 2 Remastered's clip is placed by the movie's display report: the
// clean aim's place in the picture the scene node draws, laid on the screen as
// the movie says its stage is, in stage pixels (20 twips each). The movie
// reported its 1280 by 720 stage across the whole screen at 1920x1080 and at
// 3840x1080, and the node drew at tangents 2.3835 across and 0.6704 down in
// play at 3840x1080 (owner logs, 2026-12-02 01:09 and 11:41).
void FlashDisplay() {
    constexpr double restX = 480, restY = 360, ty = 0.6704;
    const auto stage = [](double w, double h) { return scene::MovieDisplay{w, h, 0, 25600, 0, 14400}; };
    // A picture filling 16:9, 21:9 and 32:9 screens: the clip lands on an independent pinhole's pixel of the clean aim.
    for (const auto& [w, h] : std::vector<std::pair<double, double>>{{1920, 1080}, {2560, 1080}, {3440, 1440}, {3840, 1080}, {5120, 1440}}) {
        const scene::Tangents drawn{ty * w / h, ty};
        const scene::MovieDisplay movie = stage(w, h);
        CHECK(scene::FlashDisplayWhy(movie, drawn).empty());
        for (const FRotator& head : kHeads)
            for (const double lean : {0.0, 20.0}) {
                const FRotator turned = Turned(head);
                float axes[3][4];
                Axes(turned, axes);
                const FVector eye{static_cast<float>(kEye.x + lean * axes[1][0]), static_cast<float>(kEye.y + lean * axes[1][1]),
                                  static_cast<float>(kEye.z + lean * axes[1][2])};
                const std::optional<scene::ClipPlace> c =
                    scene::FlashDisplayPlace(PosedView{kEye, eye, kClean, turned, 75}, 5000, drawn, movie, restX, restY, 0);
                const auto aim = Pinhole(AimPoint(kEye, kClean, 5000), eye, turned, drawn.x, drawn.y, Picture{0, 0, w, h});
                CHECK(c && Near(w / 2 + (c->x - restX) * w / 1280, aim.first, 0.5) && Near(h / 2 + (c->y - restY) * h / 720, aim.second, 0.5));
            }
    }
    const FRotator level{0, Units(225), 0};
    // The owner's 32:9 pose of 01:09:37 (view 3.5 199.2 -2.1 off yaw 225): the build that day sent the clip to
    // 3083.8, 1212.4, its offset in twips; in stage pixels that is 610.2, 402.6, and worked out apart from this
    // code it is 609.4, 402.4.
    const std::optional<scene::ClipPlace> wide = scene::FlashDisplayPlace(
        PosedView{kEye, kEye, level, FRotator{Units(3.5), Units(199.2), Units(-2.1)}, 75}, 100000, {2.3835, ty}, stage(3840, 1080), restX, restY, 0);
    CHECK(wide && Near(wide->x, 609.4, 1) && Near(wide->y, 402.4, 1));
    // At 16:9 it is 3.4% from the place the owner saw stay on the aim (2026-12-01), 480 units at the view's 75
    // degrees, which puts this pose at 446.3, 285.8; 720 units there, 429.4, 248.8, overshoots it 1.55 times, as
    // run bs2-cal1920x1080 measured 1.5 (all worked out apart from this code).
    const PosedView a{kEye, kEye, level, FRotator{Units(-7.7), Units(228.2), Units(1.8)}, 75};
    const std::optional<scene::ClipPlace> byDisplay = scene::FlashDisplayPlace(a, 100000, {ty * 16 / 9, ty}, stage(1920, 1080), restX, restY, 0);
    CHECK(byDisplay && Near(byDisplay->x, 447.4, 0.5) && Near(byDisplay->y, 288.4, 0.5));
    CHECK(byDisplay && std::abs((byDisplay->y - restY) / (285.8 - restY) - 1) < 0.04 && std::abs((248.8 - restY) / (byDisplay->y - restY) - 1.5) < 0.1);
    // A 16:9 picture between bars on a 32:9 screen: the movie sits in the same centred box.
    {
        const scene::Tangents drawn{ty * 16 / 9, ty};
        const PosedView v{kEye, kEye, kClean, Turned(kHeads[4]), 75};
        const std::optional<scene::ClipPlace> c = scene::FlashDisplayPlace(v, 5000, drawn, stage(3840, 1080), restX, restY, 0);
        const auto aim = Pinhole(AimPoint(kEye, kClean, 5000), kEye, v.drawn, drawn.x, drawn.y, Picture{960, 0, 1920, 1080});
        CHECK(c && Near(1920 + (c->x - restX) * 1920 / 1280, aim.first, 0.5) && Near(540 + (c->y - restY) * 1080 / 720, aim.second, 0.5));
    }
    // The Remaster's build of December 2026 draws the movie in the largest 16:9 box centred in the screen, and the picture
    // across the whole screen: at 5120x1440 it reported the movie 2560 by 1440 at 1280, 0 (rig run hd-bug, 2026-12-11).
    struct Box {
        double w, h, boxW, boxH;
    };
    for (const Box& b : {Box{5120, 1440, 2560, 1440}, Box{3840, 1080, 1920, 1080}, Box{3440, 1440, 2560, 1440}, Box{1280, 720, 1280, 720},
                         Box{1024, 768, 1024, 576}}) {
        const scene::MovieDisplay movie{b.boxW, b.boxH, 0, 25600, 0, 14400, (b.w - b.boxW) / 2, (b.h - b.boxH) / 2};
        const scene::Tangents drawn{ty * b.w / b.h, ty};
        CHECK(scene::FlashDisplayWhy(movie, drawn).empty());
        for (const FRotator& head : kHeads) {
            const PosedView v{kEye, kEye, kClean, Turned(head), 75};
            const std::optional<scene::ClipPlace> c = scene::FlashDisplayPlace(v, 5000, drawn, movie, restX, restY, 0);
            const auto aim = Pinhole(AimPoint(kEye, kClean, 5000), kEye, v.drawn, drawn.x, drawn.y, Picture{0, 0, b.w, b.h});
            CHECK(c && Near(b.w / 2 + (c->x - restX) * b.boxW / 1280, aim.first, 0.5) &&
                  Near(b.h / 2 + (c->y - restY) * b.boxH / 720, aim.second, 0.5));
        }
    }
    // A picture the box's own shape fills the box; one of neither shape, or a box off the middle both ways, is not placed.
    const scene::MovieDisplay boxed{2560, 1440, 0, 25600, 0, 14400, 1280, 0};
    {
        const scene::Tangents drawn{ty * 16 / 9, ty};
        CHECK(scene::FlashDisplayWhy(boxed, drawn).empty());
        const PosedView v{kEye, kEye, kClean, Turned(kHeads[4]), 75};
        const std::optional<scene::ClipPlace> c = scene::FlashDisplayPlace(v, 5000, drawn, boxed, restX, restY, 0);
        const auto aim = Pinhole(AimPoint(kEye, kClean, 5000), kEye, v.drawn, drawn.x, drawn.y, Picture{1280, 0, 2560, 1440});
        CHECK(c && Near(2560 + (c->x - restX) * 2, aim.first, 0.5) && Near(720 + (c->y - restY) * 2, aim.second, 0.5));
    }
    CHECK(!scene::FlashDisplayWhy(boxed, {ty * 21 / 9, ty}).empty());
    CHECK(!scene::FlashDisplayWhy({1280, 720, 0, 25600, 0, 14400, 320, 180}, {ty * 16 / 9, ty}).empty());
    // An odd number of pixels left over: the offset is rounded down or up.
    for (const double y : {1.0, 2.0}) CHECK(scene::FlashDisplayWhy({1360, 765, 0, 25600, 0, 14400, 0, y}, {ty * 1360 / 768, ty}).empty());
    for (const double x : {154.0, 155.0})
        CHECK(scene::FlashDisplayWhy({973, 547, 0, 25600, 0, 14400, x, 0}, {ty * 1282 / 547, ty}).empty());
    CHECK(!scene::FlashDisplayWhy(stage(1920, 1080), {ty * 32 / 9, ty}).empty());
    CHECK(!scene::FlashDisplayWhy(stage(0, 0), {ty * 16 / 9, ty}).empty());
    CHECK(!scene::FlashDisplayPlace(PosedView{kEye, kEye, kClean, FRotator{0, kClean.yaw + Units(180), 0}, 75}, 5000, {ty * 16 / 9, ty},
                                    stage(1920, 1080), restX, restY, 0));

    // BioShock Remastered (rest 480, 363, clip units stage pixels): run bs1-drift a1 (2026-12-02) logged the clip's
    // place each frame and found the drawn crosshair within a pixel of that place laid on the window by the movie's
    // display report, twips stretched over the whole window, at each of these shapes with the scene node's tangents
    // there. Wherever the head turns, the clip lands on an independent pinhole's pixel of the clean aim.
    {
        struct Shape {
            double w, h, frameX1, tx, ty;
        };
        for (const Shape& sh : {Shape{1280, 720, 25600, 1.1918, 0.6704}, Shape{1280, 548, 25600, 1.1918, 0.5102},
                                Shape{1280, 360, 25600, 1.5396, 0.4330}, Shape{960, 720, 19200, 1.1918, 0.8938}}) {
            const scene::MovieDisplay movie{sh.w, sh.h, 0, sh.frameX1, 0, 14380};
            CHECK(scene::FlashDisplayWhy(movie, {sh.tx, sh.ty}).empty());
            for (const FRotator& head : kHeads) {
                const PosedView v{kEye, kEye, kClean, Turned(head), 75};
                const std::optional<scene::ClipPlace> c = scene::FlashDisplayPlace(v, 5000, {sh.tx, sh.ty}, movie, 480, 363, 0);
                const auto aim = Pinhole(AimPoint(kEye, kClean, 5000), kEye, v.drawn, sh.tx, sh.ty, Picture{0, 0, sh.w, sh.h});
                CHECK(c && Near(sh.w / 2 + (c->x - 480) * sh.w * 20 / sh.frameX1, aim.first, 0.5) &&
                      Near(sh.h / 2 + (c->y - 363) * sh.h * 20 / 14380, aim.second, 0.5));
            }
        }
        // The same run at 1280x720, the view at pitch -13.8, yaw 85.5 and the head yawed 25 (drawn yaw 110.4): the
        // shot's hole was at 400, 375 in the window, the crosshair with the head straight at 640, 364. Across, stage
        // pixels put the crosshair within 3 pixels of the hole; with 480 units down the movie (the old flash_height) it
        // was drawn at 479, 372.
        const PosedView y25{kEye, kEye, FRotator{Units(-13.8), Units(85.5), 0}, FRotator{Units(-13.8), Units(110.4), 0}, 75};
        const scene::MovieDisplay sixteenNine{1280, 720, 0, 25600, 0, 14380};
        const std::optional<scene::ClipPlace> c = scene::FlashDisplayPlace(y25, 100000, {1.1918, 0.6704}, sixteenNine, 480, 363, 0);
        CHECK(c && Near(640 + (c->x - 480), 400, 3) && Near(364 + (c->y - 363) * 720 / 719, 375, 3));
        const std::optional<scene::ClipPlace> old = scene::FlashDisplayPlace(y25, 100000, {1.1918, 0.6704}, sixteenNine, 480, 363, 480);
        CHECK(old && Near(640 + (old->x - 480), 479, 3) && Near(364 + (old->y - 363) * 720 / 719, 372, 3));
        // Run a2 at 1280x720 with the head pitched 10 (drawn pitch -3.9, yaw 85.7): the world point the straight crosshair
        // covers was found at 641, 458. Stage pixels put the crosshair there; 480 units left it near 426.
        const PosedView p10{kEye, kEye, FRotator{Units(-13.8), Units(85.5), 0}, FRotator{Units(-3.9), Units(85.7), 0}, 75};
        const std::optional<scene::ClipPlace> down = scene::FlashDisplayPlace(p10, 100000, {1.1918, 0.6704}, sixteenNine, 480, 363, 0);
        CHECK(down && Near(640 + (down->x - 480), 641, 3) && Near(364 + (down->y - 363) * 720 / 719, 458, 3));
        const std::optional<scene::ClipPlace> oldDown = scene::FlashDisplayPlace(p10, 100000, {1.1918, 0.6704}, sixteenNine, 480, 363, 480);
        CHECK(oldDown && Near(364 + (oldDown->y - 363) * 720 / 719, 426, 3));
    }
}

void __fastcall FakeDisplay(std::uintptr_t self, void*, std::int32_t* x, std::int32_t* y, std::int32_t* w, std::int32_t* h, std::int32_t* x0,
                            std::int32_t* x1, std::int32_t* y0, std::int32_t* y1) {
    const std::int32_t* v = reinterpret_cast<const std::int32_t*>(self);
    *x = v[1], *y = v[2], *w = v[3], *h = v[4], *x0 = v[5], *x1 = v[6], *y0 = v[7], *y1 = v[8];
}

// The movie_root's display is the one virtual whose code first returns popping 0x20 bytes.
void SwfDisplays() {
    std::uint8_t* code = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    CHECK(code != nullptr);
    if (!code) return;
    const std::uint8_t plain[] = {0x8B, 0xC1, 0xC3};                                // mov eax, ecx; ret
    const std::uint8_t four[] = {0x55, 0x8B, 0xEC, 0x5D, 0xC2, 0x04, 0x00};          // push ebp; mov ebp, esp; pop ebp; ret 4
    const std::uint8_t display[] = {0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x5D, 0xC2, 0x20, 0x00};  // ...; mov eax, [ebp+8]; ...; ret 0x20
    std::memcpy(code, plain, sizeof(plain));
    std::memcpy(code + 0x40, four, sizeof(four));
    std::memcpy(code + 0x80, display, sizeof(display));
    code[0xC0] = 0xE9;  // the display again, through an incremental-linking thunk
    const std::int32_t rel = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(code + 0x80) - reinterpret_cast<std::uintptr_t>(code + 0xC5));
    std::memcpy(code + 0xC1, &rel, 4);
    const auto at = [&](int offset) { return reinterpret_cast<std::uintptr_t>(code + offset); };
    static const int data = 0;
    const std::uintptr_t table[] = {at(0), at(0x40), at(0xC0), at(0), reinterpret_cast<std::uintptr_t>(&data), at(0x80)};
    const std::uintptr_t root[] = {reinterpret_cast<std::uintptr_t>(table)};
    CHECK(SwfDisplayRect(reinterpret_cast<std::uintptr_t>(root)) == at(0x80));
    // Past the first entry that is not code the table has ended: a second display there is not counted.
    const std::uintptr_t twice[] = {at(0), at(0x80), at(0x80)};
    const std::uintptr_t ambiguous[] = {reinterpret_cast<std::uintptr_t>(twice)};
    CHECK(SwfDisplayRect(reinterpret_cast<std::uintptr_t>(ambiguous)) == 0);
    const std::uintptr_t none[] = {at(0), at(0x40), 0};
    const std::uintptr_t without[] = {reinterpret_cast<std::uintptr_t>(none)};
    CHECK(SwfDisplayRect(reinterpret_cast<std::uintptr_t>(without)) == 0);
    VirtualFree(code, 0, MEM_RELEASE);

    // BioShock 2's 2010 build (0x10d71a00 in memory): no such virtual, and the viewport is the movie_root's own fields.
    code = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    CHECK(code != nullptr);
    if (!code) return;
    const std::uint8_t setViewport[] = {
        0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0xDB, 0x45, 0x10, 0x8B, 0x55, 0x0C, 0x89, 0x41, 0x10, 0x8B, 0x45, 0x10, 0x89, 0x51, 0x14,
        0x8B, 0x55, 0x14, 0x89, 0x41, 0x18, 0x8B, 0x41, 0x08, 0x89, 0x51, 0x1C, 0xD9, 0x40, 0x68, 0xD8, 0x60, 0x64, 0xD9, 0x5D, 0x10,
        0xD9, 0x40, 0x70, 0xD8, 0x60, 0x6C, 0xD9, 0x5D, 0x10, 0x5D, 0xC2, 0x10, 0x00};
    // Another function of four arguments, storing them in the definition (0x10d75c50).
    const std::uint8_t setFrame[] = {0x55, 0x8B, 0xEC, 0x8B, 0x41, 0x08, 0xF3, 0x0F, 0x2A, 0x45, 0x08, 0xF3, 0x0F, 0x11, 0x40, 0x64, 0x5D, 0xC2, 0x10, 0x00};
    std::memcpy(code, plain, sizeof(plain));
    std::memcpy(code + 0x40, setFrame, sizeof(setFrame));
    std::memcpy(code + 0x80, setViewport, sizeof(setViewport));
    float definition[0x84 / 4 + 1] = {};
    const auto root2010 = [&](const std::uintptr_t* vtable) {
        std::vector<std::uint32_t> r(8);
        r[0] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(vtable));
        r[2] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(definition));
        r[4] = 0, r[5] = 0, r[6] = 1280, r[7] = 360;
        return r;
    };
    const std::uintptr_t table2010[] = {at(0), at(0x40), at(0x80), 0};
    const std::vector<std::uint32_t> live = root2010(table2010);
    const std::uintptr_t liveAt = reinterpret_cast<std::uintptr_t>(live.data());
    CHECK(SwfDisplayRect(liveAt) == 0);
    const std::optional<SwfViewportFields> fields = FindSwfViewportFields(liveAt);
    CHECK(fields && fields->viewport == 0x10 && fields->definition == 8 && fields->frame == 0x64);
    if (fields) {
        const float frame[] = {0, 25600, 0, 14400, 1, 1, 0, 0};
        std::memcpy(reinterpret_cast<std::uint8_t*>(definition) + 0x64, frame, sizeof(frame));
        const SwfDisplay shown = ReadSwfDisplay(*fields, liveAt);
        CHECK(shown.x == 0 && shown.y == 0 && shown.width == 1280 && shown.height == 360);
        CHECK(shown.x0 == 0 && shown.x1 == 25600 && shown.y0 == 0 && shown.y1 == 14400);
        const float moved[] = {50, 25600, 30, 14400, 0.75f, 0.5f, 100, 200};
        std::memcpy(reinterpret_cast<std::uint8_t*>(definition) + 0x64, moved, sizeof(moved));
        const SwfDisplay scaled = ReadSwfDisplay(*fields, liveAt);
        CHECK(scaled.x0 == 150 && scaled.x1 == 19300 && scaled.y0 == 230 && scaled.y1 == 7400);
    }
    const std::uintptr_t both[] = {at(0x80), at(0x80), 0};
    const std::vector<std::uint32_t> twoOfThem = root2010(both);
    CHECK(!FindSwfViewportFields(reinterpret_cast<std::uintptr_t>(twoOfThem.data())));
    const std::uintptr_t neither[] = {at(0), at(0x40), 0};
    const std::vector<std::uint32_t> noneOfThem = root2010(neither);
    CHECK(!FindSwfViewportFields(reinterpret_cast<std::uintptr_t>(noneOfThem.data())));
    CHECK(!FindSwfViewportFields(0));
    VirtualFree(code, 0, MEM_RELEASE);

    const std::int32_t movie[] = {0, 10, 20, 1920, 1080, 53, 907, 120, 600};
    const SwfDisplay d = ReadSwfDisplay(reinterpret_cast<std::uintptr_t>(&FakeDisplay), reinterpret_cast<std::uintptr_t>(movie));
    CHECK(d.x == 10 && d.y == 20 && d.width == 1920 && d.height == 1080 && d.x0 == 53 && d.x1 == 907 && d.y0 == 120 && d.y1 == 600);
}

bool Same(const Layout& a, const Layout& b) {
    return a.names == b.names && a.nameText == b.nameText && a.wideNames == b.wideNames && a.objects == b.objects && a.outer == b.outer &&
           a.name == b.name && a.cls == b.cls && a.nameSize == b.nameSize && a.next == b.next && a.super == b.super &&
           a.children == b.children && a.arrayDim == b.arrayDim && a.elementSize == b.elementSize && a.flags == b.flags &&
           a.offset == b.offset && a.propertyExtra == b.propertyExtra;
}

void Calibrating() {
    for (const std::int32_t size : {4, 8}) {
        const World w(size);
        const Calibration c = Calibrate(w.Writable(), w.Writable());
        CHECK(c.layout.has_value());
        if (!c.layout) {
            std::printf("  calibration with a %d-byte FName: %s\n", size, c.why.c_str());
            continue;
        }
        CHECK(Same(*c.layout, w.Expected()));
        const Reflection r(*c.layout);
        CHECK(r.FindFunction(w.object, "IsA") == w.isA);
        CHECK(r.ParmsSize(w.isA) == size + 4);
        CHECK(r.PathName(w.object) == "Core.Object");
        CHECK(r.IsA(w.classClass, "Object"));
        // A bool property's bit is read from where an object property keeps its class.
        const auto parameters = r.Parameters(w.isA);
        CHECK(parameters.size() == 2 && parameters[1].first == "ReturnValue" && r.BoolMask(parameters[1].second) == World::kAnswerBit);
        // A parameter block is zeroed and runs kParmsSlack bytes past the parameters.
        const std::vector<std::uint8_t> block = ParmsBlock(r.ParmsSize(w.isA));
        CHECK(block.size() == static_cast<std::size_t>(size) + 4 + kParmsSlack && block == std::vector<std::uint8_t>(block.size(), 0));
        // A block kept between calls is zeroed again to the same size.
        std::vector<std::uint8_t> kept(block.size() * 2, 0xAB);
        ZeroParms(kept, r.ParmsSize(w.isA));
        CHECK(kept == block);
        // A lookup asked again answers what it answered first, from what it kept.
        CHECK(&r.Parameters(w.isA) == &r.Parameters(w.isA));
        const std::optional<Property> answerProp = r.FindProperty(w.isA, "ReturnValue");
        CHECK(answerProp && answerProp->at == parameters[1].second.at && r.FindProperty(w.isA, "ReturnValue")->at == answerProp->at);
        CHECK(!r.FindProperty(w.isA, "NoSuchProperty") && !r.FindProperty(w.isA, "NoSuchProperty"));
        // After Forget the same lookups are made again and answer the same.
        r.Forget();
        CHECK(r.FindProperty(w.isA, "ReturnValue")->at == answerProp->at && r.Parameters(w.isA).size() == 2 && r.ParmsSize(w.isA) == size + 4);
        // IsA(), run through a ProcessEvent that sets its ReturnValue's dword to `answer`: the path reads the
        // bool's own bit of it, and the block it hands over starts zeroed.
        std::uint32_t answer = 0;
        bool zeroed = false;
        PathReader reader(r, [&](std::uintptr_t, std::uintptr_t, std::uint8_t* params) {
            std::uint32_t before = 0xFFFFFFFF;
            std::memcpy(&before, params + size, 4);
            zeroed = before == 0;
            std::memcpy(params + size, &answer, 4);
        });
        std::string why;
        for (const auto& [dword, truth] : {std::pair{World::kAnswerBit, true}, {~World::kAnswerBit, false}, {0u, false}}) {
            answer = dword;
            const std::optional<Value> answered = reader.Read(ParsePath("controller.IsA()"), w.object, why);
            CHECK(answered && answered->kind == Value::Kind::Bool && answered->Truthy() == truth && zeroed);
        }
        // Core.dll exports both arrays, so a stock engine names them outright.
        const Layout e = w.Expected();
        const Calibration exported = Calibrate({{e.names, e.names + 12}}, {{e.objects, e.objects + 12}});
        CHECK(exported.layout && Same(*exported.layout, e));
        // An exported array that does not hold the names says what it holds.
        const Calibration wrong = Calibrate({{e.objects, e.objects + 12}}, {{e.objects, e.objects + 12}});
        CHECK(!wrong.layout && wrong.why.find("the exported array at") != std::string::npos);
    }
    // Before the engine has made its objects there is nothing to measure, and
    // calibration asks to be run again.
    std::uint32_t empty[16] = {};
    const auto at = reinterpret_cast<std::uintptr_t>(empty);
    const Calibration none = Calibrate({{at, at + sizeof(empty)}}, {{at, at + sizeof(empty)}});
    CHECK(!none.layout && none.retry);
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "unreal2_tests.prerelease.inc"
#endif

int main() {
    for (const auto& [name, run] : {std::pair{"frame", &Frame}, {"paths", &Paths}, {"profiles", &Profiles}, {"names", &Names},
                                    {"swf roots", &SwfRoots}, {"swf displays", &SwfDisplays}, {"weapon on the aim", &WeaponOnTheAim},
                                    {"bioshock shapes", &BioShockShapes},
                                    {"flash display", &FlashDisplay}, {"calibration", &Calibrating}}) {
        try {
            run();
        } catch (const std::exception& e) {
            ++test::g_checks;
            ++test::g_failures;
            std::printf("FAIL %s threw: %s\n", name, e.what());
        }
    }
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return test::Tally();
}
