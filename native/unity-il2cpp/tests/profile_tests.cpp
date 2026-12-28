// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>

#include "check.h"
#include "profile.h"
#include "profile_shared.h"
#include "trailmakers_switch.h"
#include "../../common/tests/profile_dirs.h"

namespace {

namespace p = uht::unity::profile;

const std::string kGame = "schema = 1\n[game]\nname = \"Test\"\nexe = \"test.exe\"\nengine = \"unity-il2cpp\"\n";

// Parse must throw, and the message must name the file and what is wrong.
void Refuses(const std::string& text, const std::string& needle) {
    std::string error;
    try {
        p::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        error = e.what();
    }
    ++uht::test::g_checks;
    if (error.find("test.toml") == std::string::npos || error.find(needle) == std::string::npos) {
        ++uht::test::g_failures;
        std::printf("FAIL: refused naming '%s', got: %s\n", needle.c_str(), error.empty() ? "no error" : error.c_str());
    }
}

void Defaults() {
    const p::Profile d = p::Parse(kGame, "test.toml");
    CHECK(d.name == "Test" && d.exes.size() == 1 && d.cursorGate && d.pausedGate && d.scenes.size() == 7);
    CHECK(!d.apply && d.collision.enabled && d.collision.radiusCm == 15 && d.zoom.enabled && d.positionOnHorizon);
    CHECK(!d.reticle && !d.ads && !d.worldSpaceYaw && d.cameraYaw.empty() && !d.head.present);
    CHECK(d.adsAbsent.empty());
    CHECK(p::Parse(kGame + "[absent]\nads = \"no gun\"\n", "test.toml").adsAbsent == "no gun");
    CHECK(d.keepGameFov.empty());
    CHECK(p::Parse(kGame + "[view]\nkeep_game_fov = \"shot by shot\"\n", "test.toml").keepGameFov == "shot by shot");
}

void Sections() {
    const p::Profile x = p::Parse(kGame +
                                      "[gates]\ncursor = false\nscenes = [\"Menu\"]\n"
                                      "[[gate]]\nkind = \"unless_equals\"\npath = \"GameStateManager.Instance.CurrentState\"\n"
                                      "value = [\"Game\", 3]\nreason = \"not in game\"\n"
                                      "[[gate]]\nkind = \"while_above\"\npath = \"UI.Active.OpenScreenCount\"\nvalue = 0\n"
                                      "unreadable = \"pass_if_missing\"\n"
                                      "[camera]\npath = \"find(PlayerCharacter).WorldCamera\"\nelse_main = true\nmin_near_clip_m = 0.05\n"
                                      "[apply]\nmode = \"transform\"\n"
                                      "[ads]\naiming = \"$camera.enabled\"\n"
                                      "[position]\nbasis = \"view\"\nlimit_x_m = 0.2\n"
                                      "[view]\nyaw_mode = \"camera\"\n"
                                      "[zoom]\nbase = \"Settings.Fov\"\n"
                                      "[reticle]\nelements = [\"Hud.Instance.crosshair\"]\n"
                                      "[collision]\nradius_cm = 20\nexclude_layers = [\"Player\"]\n",
                                  "test.toml");
    CHECK(!x.cursorGate && x.scenes.size() == 1 && x.gates.size() == 2);
    // scenes = [] turns the scene gate off, so the backend never needs to name the scene.
    const p::Profile none = p::Parse(kGame + "[gates]\nscenes = []\n", "test.toml");
    CHECK(none.scenes.empty());
    CHECK(x.gates[0].kind == p::Gate::Kind::UnlessEquals && x.gates[0].values.size() == 2 &&
          std::get<std::string>(x.gates[0].values[0]) == "Game" && std::get<double>(x.gates[0].values[1]) == 3);
    CHECK(x.gates[1].kind == p::Gate::Kind::WhileAbove && x.gates[1].number == 0 &&
          x.gates[1].unreadable == p::Gate::Unreadable::PassIfMissing && x.gates[1].reason == "UI.Active.OpenScreenCount");
    CHECK(x.camera.path && x.camera.elseMain && x.camera.minNearClip == 0.05);
    CHECK(x.apply == p::ApplyMode::Transform && x.ads && x.ads->aiming.size() == 1);
    CHECK(!x.positionOnHorizon && x.limits.x == 0.2 && !x.limits.up && x.worldSpaceYaw == false && x.zoom.base);
    CHECK(x.reticle && x.reticle->elements.size() == 1 && x.collision.radiusCm == 20 && x.collision.excludeLayers.size() == 1);
    CHECK(!x.reticle->pointer && x.aim.mask.empty());

    const p::Profile pointer = p::Parse(kGame +
                                            "[reticle]\npointer = \"Game.UI.CursorRenderer._mousePos\"\npointer_method = \"ProcessVertex\"\n"
                                            "[aim]\nmask = [\"Raycaster.Active.RaycastMask\", \"Raycaster.Active.BlockerMask\"]\n"
                                            "target = \"Raycaster.Active._targetHit\"\n"
                                            "[collision]\nmask = \"Raycaster.Active.BlockerMask\"\n",
                                        "test.toml");
    CHECK(pointer.reticle && pointer.reticle->elements.empty() && pointer.reticle->pointer);
    CHECK(pointer.reticle->pointer->type == "Game.UI.CursorRenderer" && pointer.reticle->pointer->field == "_mousePos" &&
          pointer.reticle->pointer->method == "ProcessVertex");
    CHECK(pointer.aim.mask.size() == 2 && pointer.collision.mask.size() == 1 && p::Unsupported(pointer).empty());
    CHECK(pointer.aim.target && pointer.aim.target->text == "Raycaster.Active._targetHit" && !x.aim.target);
}

void Refusals() {
    Refuses(kGame + "[camera]\npathh = \"a.b\"\n", "pathh");
    Refuses(kGame + "[camra]\npath = \"a.b\"\n", "camra");
    Refuses("schema = 1\n[game]\nengine = \"unity\"\n", "engine is unity");
    Refuses("schema = 2\n", "schema must be 1");
    Refuses(kGame + "[[gate]]\nkind = \"sometimes\"\npath = \"a.b\"\n", "sometimes");
    Refuses(kGame + "[[gate]]\nkind = \"while_equals\"\npath = \"a.b\"\n", "needs a value");
    Refuses(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\nvalue = 1\n", "takes no value");
    Refuses(kGame + "[[gate]]\nkind = \"class\"\npath = \"a.b\"\n", "forbid or require");
    Refuses(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"lonely\"\n", "names no member");
    Refuses(kGame + "[apply]\nmode = \"sideways\"\n", "sideways");
    Refuses(kGame + "[camera]\nelse_main = true\n", "else_main needs a path");
    Refuses(kGame + "[reticle]\ndot = false\n", "needs elements");
    Refuses(kGame + "[aim]\nlayers = [\"A\"]\nmask = \"a.b\"\n", "layers or mask");
    Refuses(kGame + "[aim]\ntarget = \"Raycaster.Active._targetHit\"\n", "target needs [reticle] or [ads]");
    Refuses(kGame + "[ads]\naiming = \"a.b\"\n[absent]\nads = \"no gun\"\n", "the profile has [ads]");
    Refuses(kGame + "[absent]\ncrosshair = \"none\"\n", "no key 'crosshair'");
    Refuses(kGame + "[weapon]\ncameras = []\n", "[weapon] needs cameras or pass");
    Refuses(kGame + "[weapon]\ncameras = \"Gun.Camera\"\npass = \"A.Execute\"\n", "[weapon] needs cameras or pass");
    Refuses(kGame + "[weapon]\npass = \"Execute\"\n", "[weapon] pass must be Type.Method");
    Refuses(kGame + "[weapon]\ncameras = \"Gun.Camera\"\nfov = 50\n", "no key 'fov'");
    Refuses(kGame + "[reticle]\npointer = \"Cursor\"\npointer_method = \"Draw\"\n", "pointer must be Type.field");
    Refuses(kGame + "[reticle]\npointer = \"Cursor._pos\"\n", "needs pointer_method");
    Refuses(kGame + "[reticle]\npointer = \"Cursor._pos\"\npointer_method = \"Cursor.Draw\"\n", "needs pointer_method");
    Refuses(kGame + "[reticle]\npointer_method = \"Draw\"\n", "pointer must be Type.field");
    Refuses(kGame + "[position]\nlimit_up_m = -1\n", "limit_up_m");
    Refuses(kGame + "[hotkeys]\nfirst_person = \"F9\"\n", "needs a [first_person]");
    Refuses(kGame + "[[scope]]\nmethod = \"A.B\"\nview = \"sideways\"\n", "clean, tracked or head_direction");
    Refuses(kGame + "[[scope]]\nmethod = \"A.B\"\nview = \"clean\"\nunless = [\"a.b\"]\n", "unless is for");
    const std::string vrising = "[[module]]\nname = \"unity.vrising.camera\"\n";
    Refuses(kGame + "[first_person]\neye = \"head\"\n", "eye must be");
    Refuses(kGame + "[first_person]\neye = \"game\"\nbody = \"Player.Instance\"\n" + vrising, "not read");
    Refuses(kGame + "[first_person]\neye = \"game\"\neye_offset_m = [0, 0.1, 0.1]\n" + vrising, "not read");
    Refuses(kGame + "[first_person]\neye = \"game\"\n", "needs a [[module]]");
    const std::string trailmakers = "[[module]]\nname = \"unity.trailmakers.camera\"\n";
    const p::Profile t = p::Parse(kGame + "[first_person]\neye = \"game\"\n" + trailmakers + "eye_up_m = 0.05\n", "trailmakers.toml");
    CHECK(t.trailmakersCamera && t.trailmakersCamera->eyeUpM == 0.05 && t.trailmakersCamera->eyeForwardM == 0.1 && t.modules.empty());
    Refuses(kGame + trailmakers, "needs that section");
    Refuses(kGame + "[first_person]\neye = \"game\"\n" + trailmakers + vrising, "one of them");
    Refuses(kGame + "[first_person]\neye = \"game\"\n" + trailmakers + trailmakers, "given twice");
    Refuses(kGame + "[first_person]\neye = \"game\"\n" + trailmakers + "eye_up_m = 1\n", "eye_up_m");
    Refuses(kGame + "[first_person]\neye = \"game\"\n" + trailmakers + "eye_forward_m = -1\n", "eye_forward_m");
    Refuses(kGame + vrising, "needs that section");
    Refuses(kGame + "[first_person]\neye = \"game\"\n" + vrising + "look_at_up_m = -1\n", "look_at_up_m");
    Refuses(kGame + "[first_person]\neye = \"game\"\n" + vrising + "look_at_forward_m = 9\n", "look_at_forward_m");
    Refuses(kGame + "[first_person]\neye = \"game\"\n" + vrising + vrising, "given twice");
    Refuses(kGame + "[first_person]\neye = \"game\"\n" + vrising + "speed = 2\n", "speed");
}

// A gate holds in a headset too unless it says flat_only, and one that keeps head tracking out of PvP cannot say it.
void FlatOnlyGates() {
    const std::string gate = "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n";
    const p::Gate flat = p::Parse(kGame + gate + "flat_only = true\n", "test.toml").gates[0];
    const p::Gate plain = p::Parse(kGame + gate, "test.toml").gates[0];
    CHECK(p::StandsAside(flat, true) && !p::StandsAside(flat, false) && !p::StandsAside(plain, true));
    Refuses(kGame + gate + "flat_only = true\npvp = true\n", "so it is not marked flat_only too");
    Refuses(kGame + "[players]\ncameras = \"Character.ActiveCharacters\"\nindex = \"$item.LocalGameId\"\ncount = 2\n" + gate + "flat_only = true\n",
            "[[gate]] a.b: flat_only is not for a game with [players]");
    Refuses(kGame + "[[camera_yaw]]\nkind = \"while_true\"\npath = \"a.b\"\nflat_only = true\n", "[[camera_yaw]] a.b: pvp, cutscene and flat_only");
    Refuses(kGame + "[[put_away]]\nunder = \"c.d\"\nkind = \"while_true\"\npath = \"a.b\"\nflat_only = true\n", "[[put_away]] c.d: pvp, cutscene and flat_only");
}

// Every key the sections above leave out, read once.
void Keys() {
    const p::Profile x = p::Parse(kGame +
                                      "[gates]\npaused = false\ncursor_unless = [\"Hud.Instance.radial\"]\n"
                                      "[[gate]]\nkind = \"view_near\"\npath = \"Player.Instance.head\"\nmax_cm = 40\nmax_deg = 20\n"
                                      "unless = [\"a.b\"]\nunless_any = [\"c.d\", \"e.f\"]\ncutscene = true\nconversation = true\n"
                                      "unreadable = \"pass\"\n"
                                      "[[gate]]\nkind = \"class\"\npath = \"$camera.gameObject\"\nrequire = [\"FpsCamera\"]\n"
                                      "forbid = [\"Cinematic\"]\npvp = true\n"
                                      "[[gate]]\nkind = \"while_below\"\npath = \"Player.Instance.health\"\nvalue = 0.5\n"
                                      "[[gate]]\nkind = \"while_equals\"\npath = \"Game.State\"\nvalue = 2\n"
                                      "[camera]\npath = \"Rig.Instance.eye\"\nmirror = [\"Rig.Instance.left\"]\nchildren = true\n"
                                      "[apply]\nmode = \"view_matrix\"\n"
                                      "[aim]\nlayers = [\"Default\"]\nexclude_layers = [\"UI\"]\ntriggers = true\nmin_distance_m = 1\n"
                                      "max_distance_m = 50\nskip = \"Player.Instance.body\"\n"
                                      "[reticle]\nelements = [\"Hud.Instance.cross\"]\nhide = [\"Hud.Instance.dot\"]\ndot = true\ndistance_m = 40\n"
                                      "[collision]\nenabled = false\nlayers = [\"Default\"]\nskip = \"Player.Instance.body\"\n"
                                      "[zoom]\nenabled = false\n"
                                      "[[follow]]\ncomponent = \"Torch.Instance.light\"\nmultiplier = 1.2\n"
                                      "[[follow]]\ncomponent = \"Lamp.Instance.light\"\n"
                                      "[position]\nlimit_up_m = 0.1\nlimit_down_m = 0.2\nlimit_forward_m = 0.3\nlimit_back_m = 0\n"
                                      "[view]\nyaw_mode = \"world\"\n"
                                      "[axes]\npivot_forward_m = 0.05\n"
                                      "[hotkeys]\ntoggle = \"F7\"\ncycle_tracking_mode = \"F8\"\nyaw_mode = \"F9\"\nfirst_person = \"F10\"\n"
                                      "[head]\nenabled = false\nanimator = \"Player.Instance.animator\"\nbone = \"$player.neck\"\nmultiplier = 0.5\n"
                                      "[[scope]]\nmethod = \"Game.Gun.Fire\"\nview = \"clean\"\n"
                                      "[[scope]]\nmethod = \"Hud.Draw\"\nview = \"tracked\"\n"
                                      "[first_person]\nbody = \"Player.Instance\"\nbone = \"Skeleton.Instance.head\"\neye_offset_m = [0.1, 0.2, 0.3]\n"
                                      "fov = 75\nnear_clip_m = 0.02\nstart_on = false\n"
                                      "[[module]]\nname = \"Foo\"\nspeed = 2\n",
                                  "test.toml");
    CHECK(!x.pausedGate && x.cursorGate && x.cursorUnless.size() == 1 && x.scenes.size() == 7 && x.gates.size() == 4);
    const p::Gate& view = x.gates[0];
    CHECK(view.kind == p::Gate::Kind::ViewNear && view.maxCm == 40 && view.maxDeg == 20 && view.unless.size() == 1 &&
          view.unlessAny.size() == 2 && view.cutscene && view.conversation && !view.pvp && view.unreadable == p::Gate::Unreadable::Pass);
    CHECK(view.reason == "Player.Instance.head" && view.values.empty() && !view.perPlayer);
    const p::Gate& klass = x.gates[1];
    CHECK(klass.kind == p::Gate::Kind::Class && klass.require.size() == 1 && klass.forbid.size() == 1 && klass.pvp && !klass.cutscene &&
          klass.maxCm == 60 && klass.maxDeg == 35 && klass.unreadable == p::Gate::Unreadable::Block);
    CHECK(x.gates[2].kind == p::Gate::Kind::WhileBelow && x.gates[2].number == 0.5 && x.pvpGatesLifted == 0);
    CHECK(x.gates[3].kind == p::Gate::Kind::WhileEquals && x.gates[3].values.size() == 1 && std::get<double>(x.gates[3].values[0]) == 2);
    CHECK(x.camera.path && !x.camera.elseMain && x.camera.mirror.size() == 1 && x.camera.children && x.camera.minNearClip == 0);
    CHECK(x.apply == p::ApplyMode::ViewMatrix);
    CHECK(x.aim.layers.size() == 1 && x.aim.excludeLayers.size() == 1 && x.aim.mask.empty() && x.aim.triggers &&
          x.aim.minDistanceM == 1 && x.aim.maxDistanceM == 50 && x.aim.skip && !x.aim.target);
    CHECK(x.reticle && x.reticle->elements.size() == 1 && x.reticle->hide.size() == 1 && x.reticle->dot && x.reticle->distanceM == 40);
    CHECK(!x.collision.enabled && x.collision.radiusCm == 15 && x.collision.layers.size() == 1 && x.collision.excludeLayers.empty() &&
          x.collision.mask.empty() && x.collision.skip);
    CHECK(!x.zoom.enabled && !x.zoom.base);
    CHECK(x.follows.size() == 2 && x.follows[0].component.text == "Torch.Instance.light" && x.lightMultiplier == 1.2);
    CHECK(x.positionOnHorizon && !x.limits.x && x.limits.up == 0.1 && x.limits.down == 0.2 && x.limits.forward == 0.3 && x.limits.back == 0);
    CHECK(x.worldSpaceYaw == true);
    CHECK(x.axes.pivotForwardM == 0.05);
    CHECK(x.hotkeys.toggle == "F7" && x.hotkeys.cycleTrackingMode == "F8" && x.hotkeys.yawMode == "F9" && x.hotkeys.firstPerson == "F10");
    CHECK(x.head.present && !x.head.enabled && x.head.animator && x.head.bone.empty() && x.head.bonePath &&
          x.head.bonePath->text == "$player.neck" && x.head.multiplier == 0.5);
    CHECK(x.scopes.size() == 2 && x.scopes[0].type == "Game.Gun" && x.scopes[0].method == "Fire" &&
          x.scopes[0].view == p::Scope::View::Clean && x.scopes[1].type == "Hud" && x.scopes[1].view == p::Scope::View::Tracked);
    CHECK(x.firstPerson && x.firstPerson->body.text == "Player.Instance" && x.firstPerson->bone.empty() && x.firstPerson->bonePath &&
          x.firstPerson->eyeOffsetM[0] == 0.1 && x.firstPerson->eyeOffsetM[1] == 0.2 && x.firstPerson->eyeOffsetM[2] == 0.3 &&
          x.firstPerson->fov == 75 && x.firstPerson->nearClipM == 0.02 && !x.firstPerson->startOn);
    CHECK(x.modules.size() == 1 && x.modules[0] == "Foo" && !x.vrisingCamera);

    const p::Profile d = p::Parse(kGame + "[head]\n[first_person]\nbody = \"Player.Instance\"\n[reticle]\ndot = true\n[aim]\n[collision]\n",
                                  "test.toml");
    CHECK(d.head.present && d.head.enabled && d.head.bone == "Head" && !d.head.bonePath && !d.head.animator && d.head.multiplier == 1);
    CHECK(d.firstPerson->bone == "Head" && !d.firstPerson->bonePath && d.firstPerson->eyeOffsetM[0] == 0 &&
          d.firstPerson->eyeOffsetM[1] == 0.1 && d.firstPerson->eyeOffsetM[2] == 0.1 && d.firstPerson->fov == 0 &&
          d.firstPerson->nearClipM == 0.05 && d.firstPerson->startOn);
    CHECK(d.reticle->distanceM == 100 && d.aim.minDistanceM == 0.5 && d.aim.maxDistanceM == 1000 && !d.aim.triggers &&
          d.collision.enabled && d.collision.radiusCm == 15);
    // A gate marked pvp is taken out for a game recorded as having no anti-cheat.
    const p::Profile lifted = p::Parse(kGame + "anticheat = []\n[[gate]]\nkind = \"while_true\"\npath = \"Net.Session.versus\"\npvp = true\n",
                                       "test.toml");
    CHECK(lifted.gates.empty() && lifted.pvpGatesLifted == 1);
}

// The refusals of each section's own checks, in the words the profile's author reads.
void SectionRefusals() {
    const std::string gate = "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n";
    Refuses(kGame + "[[gate]]\nkind = \"while_true\"\n", "a while_true gate needs a path");
    Refuses(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"a.b(\"\n", "[[gate]] path: 'a.b('");
    Refuses(kGame + "[[gate]]\nkind = \"while_above\"\npath = \"a.b\"\n", "a while_above gate needs a number value");
    Refuses(kGame + "[[gate]]\nkind = \"while_below\"\npath = \"a.b\"\nvalue = \"low\"\n", "a while_below gate needs a number value");
    Refuses(kGame + "[[gate]]\nkind = \"while_equals\"\npath = \"a.b\"\nvalue = true\n", "a while_equals gate needs a value");
    Refuses(kGame + "[[gate]]\nkind = \"unless_equals\"\npath = \"a.b\"\nvalue = []\n", "a unless_equals gate needs a value");
    Refuses(kGame + "[[gate]]\nkind = \"class\"\npath = \"a.b\"\nforbid = [\"X\"]\nvalue = 1\n", "a class gate takes no value");
    Refuses(kGame + gate + "max_cm = 0\n", "max_cm and max_deg must be above 0");
    Refuses(kGame + gate + "max_deg = -1\n", "max_cm and max_deg must be above 0");
    Refuses(kGame + gate + "unreadable = \"maybe\"\n", "unreadable must be block, pass or pass_if_missing, not maybe");
    Refuses(kGame + gate + "conversation = true\n", "marked conversation");
    Refuses(kGame + gate + "pvp = true\ncutscene = true\n", "marked pvp");
    Refuses(kGame + gate + "unless = [\"lonely\"]\n", "unless: 'lonely'");
    Refuses(kGame + "[gates]\ncursor_unless = [\"lonely\"]\n", "cursor_unless: 'lonely'");
    Refuses(kGame + "[view]\nyaw_mode = \"up\"\n", "[view] yaw_mode must be camera or world, not up");
    Refuses(kGame + "[camera]\npath = \"lonely\"\n", "path: 'lonely' names no member");
    Refuses(kGame + "[camera]\nmin_near_clip_m = -1\n", "[camera] min_near_clip_m must not be below 0");
    Refuses(kGame + "[aim]\nmin_distance_m = 5\nmax_distance_m = 1\n", "[aim] needs 0 <= min_distance_m < max_distance_m");
    Refuses(kGame + "[aim]\nmin_distance_m = -1\n", "[aim] needs 0 <= min_distance_m < max_distance_m");
    Refuses(kGame + "[reticle]\ndot = true\ndistance_m = 0\n", "[reticle] distance_m must be above 0");
    Refuses(kGame + "[collision]\nradius_cm = 0\n", "[collision] radius_cm must be above 0");
    Refuses(kGame + "[collision]\nlayers = [\"A\"]\nmask = \"a.b\"\n", "[collision] takes layers or mask, not both");
    Refuses(kGame + "[[follow]]\nmultiplier = 1\n", "[[follow]] needs a component path");
    Refuses(kGame + "[ads]\naiming = []\n", "[ads] needs aiming");
    Refuses(kGame + "[position]\nbasis = \"sky\"\n", "[position] basis must be horizon or view, not sky");
    Refuses(kGame + "[position]\nlimit_back_m = -0.1\n", "[position] limit_back_m must be 0 or above");
    Refuses(kGame + "[head]\nbone = \"$player.neck(\"\n", "[head] bone: '$player.neck('");
    Refuses(kGame + "[[scope]]\nmethod = \"Fire\"\nview = \"clean\"\n", "[[scope]] method must be Type.Method");
    Refuses(kGame + "[[scope]]\nmethod = \".Fire\"\nview = \"clean\"\n", "[[scope]] method must be Type.Method");
    Refuses(kGame + "[[scope]]\nmethod = \"Gun.\"\nview = \"clean\"\n", "[[scope]] method must be Type.Method");
    Refuses(kGame + "[[scope]]\nview = \"clean\"\n", "[[scope]] method must be Type.Method");
    Refuses(kGame + "[reticle]\npointer = \".pos\"\npointer_method = \"Draw\"\n", "pointer must be Type.field");
    Refuses(kGame + "[reticle]\npointer = \"Cursor.\"\npointer_method = \"Draw\"\n", "pointer must be Type.field");
    Refuses(kGame + "[hide]\nnames = [\"Head\"]\n", "[hide] needs under");
    Refuses(kGame + "[hide]\nunder = \"Player.Instance\"\nnames = []\n", "[hide] names is an empty list");
    const p::Profile all = p::Parse(kGame + "[hide]\nunder = [\"Player.Head\", \"Player.Hat\"]\n", "hide.toml");
    CHECK(all.hide && all.hide->under.size() == 2 && all.hide->names.empty());
    Refuses(kGame + "[[put_away]]\nkind = \"while_true\"\npath = \"Player.idle\"\n", "a [[put_away]] needs under");
    Refuses(kGame + "[[put_away]]\nkind = \"while_true\"\npath = \"Player.idle\"\nunder = \"Player.gun\"\npvp = true\n", "[[put_away]] Player.gun: pvp, cutscene");
    const p::Profile away = p::Parse(kGame + "[[put_away]]\nkind = \"while_true\"\npath = \"Player.idle\"\nunder = \"Player.gun\"\n", "put_away.toml");
    CHECK(away.putAway.size() == 1 && away.putAway[0].under.text == "Player.gun" && away.gates.empty() && p::Unsupported(away).empty());
    Refuses(kGame + "[first_person]\nbone = \"Neck\"\n", "[first_person] needs body, the path to the character");
    Refuses(kGame + "[first_person]\nbody = \"Player.Instance\"\nbone = \"a.b(\"\n", "[first_person] bone: 'a.b('");
    Refuses(kGame + "[first_person]\nbody = \"Player.Instance\"\neye_offset_m = [1, 2]\n", "eye_offset_m must be [right, up, forward]");
    Refuses(kGame + "[first_person]\nbody = \"Player.Instance\"\neye_offset_m = [1, \"a\", 3]\n", "eye_offset_m must be [right, up, forward]");
    Refuses(kGame + "[first_person]\nbody = \"Player.Instance\"\neye_offset_m = 1\n", "eye_offset_m must be [right, up, forward]");
    Refuses(kGame + "[first_person]\nbody = \"Player.Instance\"\nfov = 180\n", "[first_person] fov must be above 0 and below 180");
    Refuses(kGame + "[first_person]\nbody = \"Player.Instance\"\nnear_clip_m = 0\n", "[first_person] near_clip_m must be above 0");
    Refuses(kGame + "[[module]]\nspeed = 2\n", "[[module]] needs a name");
    Refuses(kGame + "[reticle]\ndot = true\n[aim]\ntriggerz = true\n", "no key 'triggerz'");
}

// [first_person] eye = "game" with V Rising's camera module: the game's camera is the eye.
void GameEye() {
    const p::Profile g = p::Parse(kGame + "[first_person]\neye = \"game\"\nnear_clip_m = 0.04\n[[module]]\nname = \"unity.vrising.camera\"\n"
                                          "look_at_up_m = 1.2\n",
                                  "test.toml");
    CHECK(g.firstPerson && g.firstPerson->gameEye && g.firstPerson->nearClipM == 0.04 && g.vrisingCamera);
    CHECK(g.vrisingCamera->lookAtUpM == 1.2 && g.vrisingCamera->lookAtForwardM == 1.65);
    CHECK(g.modules.empty() && p::Unsupported(g).empty());
    const p::Profile b = p::Parse(kGame + "[first_person]\nbody = \"Player.Instance\"\n", "test.toml");
    CHECK(b.firstPerson && !b.firstPerson->gameEye && !b.vrisingCamera);
}

// What parses but the backend does not do is named, so Start refuses it at load.
void Unsupported() {
    CHECK(p::Unsupported(p::Parse(kGame, "test.toml")).empty());
    CHECK(p::Unsupported(p::Parse(kGame + "[collision]\nskip = \"a.b\"\n", "test.toml")).find("[collision] skip") != std::string::npos);
    CHECK(p::Unsupported(p::Parse(kGame + "[reticle]\ndot = true\nhide = [\"Hud.cross\"]\n", "test.toml")).find("[reticle] hide") !=
          std::string::npos);
    const p::Profile dot = p::Parse(kGame + "[reticle]\ndot = true\n", "test.toml");
    CHECK(dot.reticle && dot.reticle->dot && dot.reticle->elements.empty() && p::Unsupported(dot).empty());
    CHECK(p::Unsupported(p::Parse(kGame + "[[module]]\nname = \"Foo\"\n", "test.toml")).find("module Foo") != std::string::npos);
    // Done by the backend: follow, head, scope, hide, first person and the axes.
    const p::Profile done = p::Parse(kGame +
                                         "[[follow]]\ncomponent = \"Torch.light\"\n[head]\nbone = \"Neck\"\n"
                                         "[[scope]]\nmethod = \"Scanner.GetDirection\"\nview = \"head_direction\"\nunless = [\"Scanner.zoomed\"]\n"
                                         "[hide]\nunder = \"$camera_root\"\nnames = [\"Head\"]\n"
                                         "[first_person]\nbody = \"Player.Instance\"\n[axes]\npivot_forward_m = 0.1\n",
                                     "test.toml");
    CHECK(p::Unsupported(done).empty());
    CHECK(done.scopes.size() == 1 && done.scopes[0].view == p::Scope::View::HeadDirection && done.scopes[0].unless.size() == 1);
    CHECK(done.follows.size() == 1 && !done.lightMultiplier && done.head.bone == "Neck" && done.firstPerson && done.hide);
    CHECK(done.axes.pivotForwardM == 0.1);
    const p::Profile weapon = p::Parse(kGame + "[weapon]\ncameras = [\"Gun.Camera\", '$camera.transform.Find(\"Gun\")']\n", "test.toml");
    CHECK(weapon.weapon && weapon.weapon->cameras.size() == 2 && weapon.weapon->cameras[1].root == uht::unity::MemberPath::Root::Backend);
    CHECK(p::Unsupported(weapon).empty());
    const p::Profile pass = p::Parse(kGame + "[weapon]\npass = \"Some.Name.HudPass.Execute\"\n", "test.toml");
    CHECK(pass.weapon && pass.weapon->cameras.empty() && pass.weapon->passType == "Some.Name.HudPass" && pass.weapon->passMethod == "Execute");
    CHECK(weapon.weapon->passType.empty() && p::Unsupported(pass).empty());
    CHECK(p::Parse(kGame + "[weapon]\ncameras = \"Gun.Camera\"\n", "test.toml").weapon->cameras.size() == 1);
}

std::string Read(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

void StereoSection() {
    const p::Profile none = p::Parse(kGame, "test.toml");
    CHECK(none.stereo.screenM == 1 && !none.stereo.off);
    const p::Profile set = p::Parse(kGame + "[stereo]\nscreen_m = 2.5\noff = \"a 2D game\"\n", "test.toml");
    CHECK(set.stereo.screenM == 2.5 && set.stereo.off == "a 2D game");
    CHECK(set.stereo.ScreenAt(false) == 2.5 && set.stereo.ScreenAt(true) == 1);
    CHECK(p::Unsupported(set).empty());
    Refuses(kGame + "[stereo]\nscreen_m = 0\n", "[stereo] screen_m must be above 0");
    Refuses(kGame + "[stereo]\nscreen_m = -1\n", "[stereo] screen_m must be above 0");
    Refuses(kGame + "[stereo]\nscreen_m = \"far\"\n", "screen_m");
    Refuses(kGame + "[stereo]\noff = \" \"\n", "[stereo] off must say why 3D is not drawn in this game");
    Refuses(kGame + "[stereo]\ndepth = 2\n", "has no key 'depth'");
}

void VrSection() {
    using Up = p::Vr::Up;
    const p::Profile none = p::Parse(kGame, "test.toml");
    CHECK(none.vr.scale == 1 && !none.vr.scalePath && none.vr.up == Up::World && !none.vr.upGiven);
    const auto of = [](const std::string& lines) { return p::Parse(kGame + "[vr]\n" + lines + "\n", "test.toml").vr; };
    CHECK(of("scale = 100").scale == 100 && !of("scale = 100").scalePath);
    const p::Vr path = of("scale = \"Game.Player.size\"\nup = \"Game.Player.transform.up\"");
    CHECK(path.scalePath && path.scalePath->text == "Game.Player.size");
    CHECK(path.up == Up::Path && path.upGiven && path.upPath && path.upPath->text == "Game.Player.transform.up");
    CHECK(of("up = \"world\"").up == Up::World && of("up = \"world\"").upGiven);
    CHECK(of("up = \"camera\"").up == Up::Camera && of("up = \"camera\"").upGiven && !of("up = \"camera\"").upPath);
    CHECK(!none.vr.centred && of("centred = true").centred && !of("centred = false").centred);
    CHECK(none.vr.glass.empty());
    const p::Vr scoped = of("glass = [\"Game.Gun.scoped\", \"Game.Player.aims\"]");
    CHECK(scoped.glass.size() == 2 && scoped.glass[0].text == "Game.Gun.scoped" && scoped.glass[1].text == "Game.Player.aims");
    Refuses(kGame + "[vr]\nglass = 3\n", "glass");
    // What [vr] up says goes before a [[camera_yaw]] gate.
    CHECK(!p::CameraSaysUp(none.vr, false) && p::CameraSaysUp(none.vr, true));
    CHECK(!p::CameraSaysUp(of("up = \"world\""), true) && !p::CameraSaysUp(path, true));
    CHECK(p::CameraSaysUp(of("up = \"camera\""), false));
    Refuses(kGame + "[vr]\nscale = 0\n", "[vr] scale must be above 0");
    Refuses(kGame + "[vr]\nscale = -1\n", "[vr] scale must be above 0");
    Refuses(kGame + "[vr]\nscale = true\n", "scale");
    Refuses(kGame + "[vr]\nup = 2\n", "up");
    Refuses(kGame + "[vr]\nunits = 2\n", "has no key 'units'");
}

void EachEyeScopes() {
    const auto of = [](const std::string& more) {
        return p::Parse(kGame + "[[scope]]\nmethod = \"Portals.LateUpdate\"\nview = \"tracked\"\n" + more, "test.toml").scopes.at(0);
    };
    CHECK(!of("").eachEye);
    CHECK(of("each_eye = true\n").eachEye && !of("each_eye = true\n").fillsView);
    CHECK(of("each_eye = true\nfills_view = true\n").fillsView);
    Refuses(kGame + "[[scope]]\nmethod = \"A.B\"\nview = \"tracked\"\nfills_view = true\n", "[[scope]] fills_view goes with each_eye = true");
    CHECK(!of("").onHud && of("on_hud = true\n").onHud);
    Refuses(kGame + "[[scope]]\nmethod = \"A.B\"\nview = \"tracked\"\neach_eye = true\non_hud = true\n", "[[scope]] on_hud is for view = \"tracked\", without each_eye");
    Refuses(kGame + "[[scope]]\nmethod = \"A.B\"\nview = \"clean\"\non_hud = true\n", "[[scope]] on_hud");
    // The game's own view is the same for both eyes.
    Refuses(kGame + "[[scope]]\nmethod = \"A.B\"\nview = \"clean\"\neach_eye = true\n", "[[scope]] each_eye is for view = \"tracked\"");
}

void WhereNobodyIsInside() {
    CHECK(p::NoInside(p::Parse(kGame, "test.toml")).empty());
    // One of several players is inside while nobody else has a view on the screen.
    CHECK(p::NoInside(p::Parse(kGame + "[players]\ncameras = \"PlayerRig.All\"\nindex = \"$item.Index\"\ncount = 2\n", "test.toml")).empty());
    const std::string yaw = kGame + "[view]\nyaw_mode = \"camera\"\n";
    CHECK(p::NoInside(p::Parse(yaw, "test.toml")).find("[vr] up") != std::string::npos);
    CHECK(p::NoInside(p::Parse(yaw + "[vr]\nup = \"camera\"\n", "test.toml")).empty());
    CHECK(p::NoInside(p::Parse(kGame + "[weapon]\npass = \"Hud.Pass.Execute\"\n", "test.toml")).empty());
    CHECK(p::NoInside(p::Parse(kGame + "[weapon]\ncameras = [\"Gun.Camera\"]\n", "test.toml")).empty());
    CHECK(p::NoInside(p::Parse(kGame + "local_players = \"one: single player\"\n", "test.toml")).empty());
    CHECK(p::NoInside(p::Parse(kGame + "local_players = \"split: a pane each\"\n", "test.toml")).empty());
    CHECK(p::NoInside(p::Parse(kGame + "local_players = \"shared: one camera\"\n", "test.toml")) == "it draws one picture for all the players on this PC");
}

// Every shipped profile parses and is named for an exe its [game] lists.
void Shipped() {
    int files = 0;
    for (const std::filesystem::path& folder : ShippedProfileDirs(std::wstring(UHT_IL2CPP_PROFILES))) {
        const std::wstring dir = folder.wstring();
        WIN32_FIND_DATAW found{};
        HANDLE search = FindFirstFileW((dir + L"\\*.toml").c_str(), &found);
        if (search != INVALID_HANDLE_VALUE) {
            do {
                ++files;
                const std::wstring path = dir + L"\\" + found.cFileName;
                const std::string name = uht::profile::Narrow(found.cFileName);
                try {
                    const p::Profile profile = p::Parse(Read(path), name);
                    const std::string stem = name.substr(0, name.size() - 5);
                    bool named = false;
                    for (const std::string& exe : profile.exes)
                        named = named || _stricmp(exe.substr(0, exe.find_last_of('.')).c_str(), stem.c_str()) == 0;
                    CHECK(named && !profile.name.empty());
                    const std::string no = p::Unsupported(profile);
                    if (!no.empty()) std::printf("FAIL: %s: %s\n", name.c_str(), no.c_str());
                    CHECK(no.empty());
                    const p::Profile loaded = p::Load(dir, std::wstring(profile.exes[0].begin(), profile.exes[0].end()));
                    CHECK(loaded.name == profile.name);
                } catch (const std::exception& e) {
                    ++uht::test::g_checks;
                    ++uht::test::g_failures;
                    std::printf("FAIL: %s\n", e.what());
                }
            } while (FindNextFileW(search, &found));
            FindClose(search);
        }
    }
    CHECK(files > 0);
    CHECK(std::distance(std::filesystem::directory_iterator(UHT_IL2CPP_PROFILES), {}) == 5);
}

// [players]: local split screen, one tracker per player.
void Players() {
    const std::string pl = "[players]\ncameras = \"Character.ActiveCharacters\"\nindex = \"$item.LocalGameId\"\n";
    const p::Profile x = p::Parse(kGame + pl + "count = 4\ncamera = [\"$item.cameras.current\", \"$item.cameras.Camera\"]\nfirst = 1\n"
                                              "reticle = \"$item.PlayerHUD.reticle\"\n",
                                  "test.toml");
    CHECK(x.players && x.players->count == 4 && x.players->first == 1 && x.players->camera.size() == 2);
    CHECK(x.players->reticle && x.players->reticle->text == "$item.PlayerHUD.reticle");
    CHECK(x.players->cameras.text == "Character.ActiveCharacters" && x.players->index.text == "$item.LocalGameId");
    CHECK(p::Unsupported(x).empty());
    const p::Profile bare = p::Parse(kGame + pl + "count = 2\n", "test.toml");
    CHECK(bare.players && bare.players->camera.empty() && bare.players->first == 0 && !bare.players->reticle);
    Refuses(kGame + "[players]\ncameras = \"a.b\"\ncount = 2\n", "needs cameras and index");
    Refuses(kGame + pl + "count = 5\n", "count must be a whole number from 2 to 4");
    Refuses(kGame + pl + "count = 1\n", "count must be a whole number from 2 to 4");
    Refuses(kGame + pl + "count = 2.5\n", "count must be a whole number from 2 to 4");
    Refuses(kGame + pl, "count must be a whole number from 2 to 4");
    Refuses(kGame + pl + "count = 2\nfirst = 2\n", "first must be 0 or 1");
    Refuses(kGame + pl + "count = 2\ncamera = []\n", "camera is an empty list");
    const std::string two = pl + "count = 2\n";
    CHECK(p::Unsupported(p::Parse(kGame + two + "[first_person]\nbody = \"Player.Instance\"\n", "test.toml")).find("[first_person]") !=
          std::string::npos);
    CHECK(p::Unsupported(p::Parse(kGame + two + "[camera]\npath = \"a.b\"\n", "test.toml")).find("[camera] path") != std::string::npos);
    CHECK(p::Unsupported(p::Parse(kGame + two + "[camera]\nmirror = [\"a.b\"]\n", "test.toml")).find("mirror") != std::string::npos);
    CHECK(p::Unsupported(p::Parse(kGame + two + "[weapon]\ncameras = \"a.b\"\n", "test.toml")).find("[weapon]") != std::string::npos);
    // A gate on $item holds only the player whose item reads it; any other gate holds everyone.
    const std::string gates = "[[gate]]\nkind = \"while_equals\"\npath = \"$item.cameras.mode\"\nvalue = \"Deathcam\"\n"
                              "[[gate]]\nkind = \"while_true\"\npath = \"Game.paused\"\n"
                              "[[gate]]\nkind = \"while_true\"\npath = \"$itemized.x\"\n";
    const p::Profile g = p::Parse(kGame + gates + two, "test.toml");
    CHECK(g.gates.size() == 3 && g.gates[0].perPlayer && !g.gates[1].perPlayer && !g.gates[2].perPlayer);
    Refuses(kGame + gates, "$item is a [players] item, so a gate on it needs [players]");
    Refuses(kGame + "[[gate]]\nkind = \"view_near\"\npath = \"$item.head\"\n" + two, "a view_near gate measures player one's view");
    Refuses(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"Game.paused\"\nunless = [\"$item.alive\"]\n" + two,
            "reads a [players] item, which only a gate whose path starts at $item has");
    CHECK(p::Parse(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"$item.dead\"\nunless = [\"$item.alive\"]\n" + two, "test.toml")
              .gates[0]
              .perPlayer);
    Refuses(kGame + pl + "count = 2\nreticle = \"$item.hud\"\n[aim]\ntarget = \"Game.target\"\n",
            "[aim] target reads player one's state");
    CHECK(p::Unsupported(p::Parse(kGame + two + "[hide]\nunder = \"Player.Instance\"\nnames = [\"Head\"]\n", "test.toml")).find("[hide]") !=
          std::string::npos);
}

// [[camera_yaw]]: read like a [[gate]], but marks nothing that holds the pose.
void CameraYaw() {
    const std::string scanner = "[[camera_yaw]]\nkind = \"while_equals\"\npath = \"Player.Instance.State.Kind\"\nvalue = [\"Scanner\", 4]\n"
                                "reason = \"the scanner looks straight down\"\nunreadable = \"pass\"\n"
                                "[[camera_yaw]]\nkind = \"while_true\"\npath = \"Player.Instance.OnWall\"\n";
    const p::Profile x = p::Parse(kGame + scanner, "test.toml");
    CHECK(x.cameraYaw.size() == 2 && x.gates.empty() && p::Unsupported(x).empty());
    CHECK(x.cameraYaw[0].kind == p::Gate::Kind::WhileEquals && x.cameraYaw[0].values.size() == 2 &&
          x.cameraYaw[0].reason == "the scanner looks straight down" && x.cameraYaw[0].unreadable == p::Gate::Unreadable::Pass);
    CHECK(x.cameraYaw[1].kind == p::Gate::Kind::WhileTrue && x.cameraYaw[1].reason == "Player.Instance.OnWall" &&
          x.cameraYaw[1].unreadable == p::Gate::Unreadable::Block);
    const std::string head = "[[camera_yaw]]\nkind = \"while_true\"\npath = \"a.b\"\n";
    Refuses(kGame + head + "cutscene = true\n", "[[camera_yaw]] a.b: pvp, cutscene");
    Refuses(kGame + head + "pvp = true\n", "[[camera_yaw]] a.b: pvp, cutscene");
    Refuses(kGame + head + "speed = 2\n", "speed");
    Refuses(kGame + head + "unless_any = [\"$item.alive\"]\n", "$item is a [players] item, which camera yaw does not read");
    Refuses(kGame + "[[camera_yaw]]\nkind = \"while_equals\"\npath = \"a.b\"\n", "a while_equals gate needs a value");
    Refuses(kGame + "[[camera_yaw]]\nkind = \"while_true\"\npath = \"$item.b\"\n", "$item is a [players] item, which camera yaw does not read");
    const std::string two = "[players]\ncameras = \"Character.ActiveCharacters\"\nindex = \"$item.LocalGameId\"\ncount = 2\n";
    CHECK(p::Unsupported(p::Parse(kGame + two + scanner, "test.toml")).find("[[camera_yaw]]") != std::string::npos);
}

// [widescreen] bars: a path to the game's own bars or a list of them; nothing else in the section.
void WidescreenSection() {
    CHECK(!p::Parse(kGame, "test.toml").widescreen);
    const p::Profile one =
        p::Parse(kGame + "[widescreen]\nbars = \"find(LetterboxCameraBars).GetComponent(typeof(UnityEngine.Canvas))\"\n", "test.toml");
    CHECK(one.widescreen && one.widescreen->bars.size() == 1);
    CHECK(one.widescreen && one.widescreen->bars[0].root == uht::unity::MemberPath::Root::Find);
    CHECK(p::Unsupported(one).empty());
    const p::Profile two = p::Parse(kGame + "[widescreen]\nbars = [\"Bars.Active.left\", \"Bars.Active.right\"]\n", "test.toml");
    CHECK(two.widescreen && two.widescreen->bars.size() == 2 && two.widescreen->bars[1].text == "Bars.Active.right");
    Refuses(kGame + "[widescreen]\n", "[widescreen] needs bars");
    Refuses(kGame + "[widescreen]\nbars = []\n", "[widescreen] needs bars");
    Refuses(kGame + "[widescreen]\nbars = \"Bars.Active\"\nfill = true\n", "has no key 'fill'");
    Refuses(kGame + "[widescreen]\nbars = 3\n", "bars must be a list");
    Refuses(kGame + "[widescreen]\nbars = \"find(Bars\"\n", "bars");
    Refuses(kGame + "[wide_screen]\nbars = \"Bars.Active\"\n", "has no key 'wide_screen'");
}

// Viewfinder: the scene gate holds the build's menu, attract and credits scenes and none of its
// play levels, every one listed here from StreamingAssets/aa/catalog.json; "Intro" is in nine.
void ViewfinderScenes() {
    const p::Profile vf = p::Load(UHT_IL2CPP_PROFILES, L"Viewfinder.exe");
    const auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const auto held = [&](const std::string& scene) {
        for (const std::string& pattern : vf.scenes)
            if (lower(scene).find(lower(pattern)) != std::string::npos) return true;
        return false;
    };
    // The camera, the photos and the generic item: each is drawn in every state that shows it, and never while
    // the player holds nothing.
    CHECK(vf.putAway.size() == 3);
    const auto drawnIn = [&](std::size_t item, const std::string& state) {
        const auto& values = vf.putAway.at(item).gate.values;
        return std::find(values.begin(), values.end(), std::variant<double, std::string>(state)) != values.end();
    };
    const char* const states[] = {
        "None", "Camera", "Photos", "Generic", "NoneToCamera", "NoneToPhotos", "CameraToNone", "PhotosToNone", "CameraToPhotos",
        "PhotosToCamera", "NoneToCameraReceive", "PhotosToCameraReceive", "CameraToCameraAim", "CameraAim", "CameraAimToCamera",
        "CameraFire", "NoneToPhotosReceive", "PhotosToPhotosReceive", "CameraToPhotosReceive", "PhotosToPhotosAim", "PhotosAim",
        "PhotosAimToPhotos", "PhotosFire", "PhotosSwitch", "NoneToGenericReceive", "NoneToGeneric", "GenericToNone",
        "GenericToGenericAim", "GenericAim", "GenericAimToGeneric"};
    const char* const items[] = {"Camera", "Photos", "Generic"};
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(vf.putAway.at(i).gate.kind == p::Gate::Kind::UnlessEquals);
        for (const char* state : states) CHECK(drawnIn(i, state) == (std::string(state).find(items[i]) != std::string::npos));
    }
    const char* const levels[] = {
        "FG Battery Column Polish", "FG Battery Intro v2 Polish", "FG Battery Plate Flip Polish",
        "FG Boss Fight Polish", "FG Bridges Polish", "FG Broken Wire Alternate Polish",
        "FG Camera Intro Alternate Polish", "FG Cloud Machine Polish", "FG Construction Polish", "FG DEMO Far6",
        "FG Enclosures Polish", "FG Ending Red World Polish", "FG Far Polish", "FG Flip Polish",
        "FG Holo Mural Intro Polish", "FG Hub World 1 Polish", "FG Hub World 2 Polish",
        "FG Hub World 3 Architecture 2nd Pass", "FG Hub World 4 Polish Pass Rain", "FG Hub World 5 Props Pass",
        "FG Hub World Tunnel Transition0", "FG Lever Drop Polish", "FG Lever Flip Polish",
        "FG Lever Wall Polish Rain", "FG Limited Film 1 Polish", "FG Limited Film 3 Polish",
        "FG Limited Film 4 Polish", "FG Limited Film Intro Polish", "FG Maze 2 Polish", "FG Maze Polish",
        "FG Milestone Level Polish", "FG Mounted Camera M1 Polish", "FG Mounted Camera M2 Polish",
        "FG Mounted Camera M3 Polish", "FG Mounted Camera notimer 5 Polish",
        "FG Mounted Camera Timer M1 Polish Pass", "FG Mounted Camera Timer M2 Polish",
        "FG Mounted Camera Timer M3 Architecture Pass V2 Chaos", "FG Mounted Camera Timer M4 Polish",
        "FG Mounted Camera Timer purple 1b Polish Pass", "FG Mural Battery Drop Polish", "FG Mural Blocked Polish",
        "FG Mural Intro Polish", "FG Orientation Edge", "FG Photo Intro Rewind Polish", "FG Photocopier M1 Polish",
        "FG Photocopier M2 Polish", "FG Photocopier M3 Polish", "FG Portals 2 Polish",
        "FG Portals 3 Simplified Polish", "FG Portals v3 Polish", "FG Purple Blind Polish",
        "FG Purple Bridges Polish Pass", "FG Purple Catch Polish", "FG Purple Escape Polish",
        "FG Purple Impossible Polish", "FG Purple Intro Polish", "FG Purple Reach Polish", "FG Radios Polish",
        "FG Real World - Vista", "FG Real World Ending", "FG Roll 1 Polish", "FG Rotation Intro EgdeDamage",
        "FG Speaker Fold Polish", "FG Speaker Link 1 Polish", "FG Speaker Link 2 Polish",
        "FG Speaker Photocopy Polish", "FG Speaker Rearrange Polish", "FG Steps Polish", "FG Timer M1 Polish",
        "FG Timer M2 Polish", "FG Timer M3 Polish", "FG Timer M4 Polish", "FG Timer M5 Polish", "FG Void 10 Polish",
        "FG Void Intro Polish Pass", "FG Void M1 Polish", "FG Void M3 Prop Polish", "FG Void Selfies 1 Polish",
        "FG Void Selfies 2 Polish", "FG WEC Drop Polish", "FG WEC Map Polish", "FG WEC Split Polish",
        "FG Zipper Polish Pass"
    };
    CHECK(std::size(levels) == 84);
    for (const char* level : levels) CHECK(!held(level));
    for (const char* menu : {"Main Menu", "Attract", "Credits"}) CHECK(held(menu));
}

// Jump Space: the head's yaw turns about the camera's own up only while the ship's scanner,
// which looks straight down, is the player's state.
void JumpSpaceScanner() {
    const p::Profile js = p::Load(UHT_IL2CPP_PROFILES, L"Jump Space.exe");
    CHECK(!js.worldSpaceYaw && js.cameraYaw.size() == 1);
    const p::Gate& scan = js.cameraYaw[0];
    CHECK(scan.kind == p::Gate::Kind::WhileEquals && scan.values.size() == 1 &&
          std::get<std::string>(scan.values[0]) == "Scanner" && scan.unreadable == p::Gate::Unreadable::Pass);
    CHECK(scan.path.text == "PlayerHandler.GetPlayerHandler.localPlayerController.StateMachine.TopmostState.PlayerStateType");
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "profile_tests.prerelease.inc"
#endif

// What first person does to Trailmakers' own cameras.
void TrailmakersSwitch() {
    using uht::unity::trailmakers::Act;
    using uht::unity::trailmakers::Native;
    using uht::unity::trailmakers::Switch;
    const int walker = 0, car = 0;
    const auto foot = [&walker](bool on) { return Native{&walker, false, on}; };
    // Camera 0 of the seat's list is the first-person one.
    const auto seat = [&car](int index, bool picked = false, bool locked = false) { return Native{&car, true, index == 0, index, picked, locked}; };

    Switch s;
    // Off, the game is left as it is, on foot and in a seat, the player's own first person included.
    CHECK(!s.Step(foot(false), false, false).set);
    CHECK(!s.Step(foot(true), false, false).set);
    CHECK(!s.Step(foot(false), false, false).left);
    CHECK(!s.Step(seat(0), false, false).set);
    CHECK(!s.Step(seat(2, true), false, false).set);
    // Switched on in the seat, held by a menu, let go: the player's camera comes back each time.
    CHECK(s.Step(seat(2), true, false).set == true);
    CHECK(s.PlayersCamera() == 2);
    Act a = s.Step(seat(0), true, true);
    CHECK(a.set == false && a.index == 2 && !a.left && s.PlayersCamera() == -1);
    CHECK(s.Step(seat(2), true, false).set == true);
    CHECK(!s.Step(seat(0), true, false).set);
    // Out of the seat first person goes on on foot, and off there.
    s.LeftSeat();
    CHECK(s.Step(foot(false), true, false).set == true);
    CHECK(!s.Step(foot(true), true, false).set);
    CHECK(s.Step(foot(true), false, false).set == false);
    CHECK(!s.Step(seat(2), false, false).set);

    // Leaving it with the game's own key switches first person off and keeps what the player picked.
    Switch key;
    CHECK(key.Step(foot(false), true, false).set == true);
    a = key.Step(foot(false), true, false);
    CHECK(a.left && !a.set);
    CHECK(key.Step(seat(3), true, false).set == true);
    a = key.Step(seat(1, true), true, false);
    CHECK(a.left && !a.set && key.PlayersCamera() == -1);
    // Cycling past other cameras while a menu holds first person is not leaving it.
    CHECK(!key.Step(seat(2, true), true, true).left);

    // Over the player's own first-person camera: put on again in a seat just taken, left through
    // a menu, and switched off with no camera known to go back to.
    Switch saved;
    CHECK(saved.Step(seat(0), true, false).set == true);
    CHECK(saved.PlayersCamera() == -1);
    CHECK(!saved.Step(seat(0), true, true).set);
    a = saved.Step(seat(0), false, false);
    CHECK(a.set == false && a.index == -1);

    // A camera the game forces stays, and one it changed itself is not the player's key.
    Switch forced;
    CHECK(!forced.Step(seat(2, false, true), true, false).set);
    a = forced.Step(seat(3), true, false);
    CHECK(a.set == true && !a.left);
    CHECK(!forced.Step(Native{}, true, false).set);
}

void RunProfileTests() {
    Defaults();
    Sections();
    Refusals();
    FlatOnlyGates();
    Keys();
    SectionRefusals();
    GameEye();
    TrailmakersSwitch();
    Unsupported();
    Players();
    CameraYaw();
    WidescreenSection();
    StereoSection();
    VrSection();
    EachEyeScopes();
    WhereNobodyIsInside();
    Shipped();
    ViewfinderScenes();
    JumpSpaceScanner();
#ifdef UHT_PRERELEASE_PROFILES_DIR
    PrereleaseTests();
#endif
}
