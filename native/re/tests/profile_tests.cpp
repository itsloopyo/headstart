// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.h"
#include "profile_dirs.h"
#include "profile.h"

namespace {

void Check(bool ok, const std::string& what) {
    ++uht::test::g_checks;
    if (!ok) {
        ++uht::test::g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

using uht::re::profile::Parse;

const std::string kGame = "schema = 2\n[game]\nname = \"Test\"\nexe = \"test.exe\"\nengine = \"re-engine\"\n";

// Parse must throw, and the message must name what is wrong.
void Refuses(const std::string& text, const std::string& needle) {
    std::string error;
    try {
        Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        error = e.what();
    }
    Check(error.find("test.toml") != std::string::npos && error.find(needle) != std::string::npos,
          "refused naming '" + needle + "', got: " + (error.empty() ? "no error" : error));
}

void TestRequiem() {
    const auto p = uht::re::profile::Load(UHT_RE_PROFILES, L"RE9.EXE");
    Check(p.name == "Resident Evil Requiem" && p.exes == std::vector<std::string>{"re9.exe"}, "re9: [game], found for RE9.EXE without regard to case");
    using When = uht::re::profile::GateCheck::HoldsWhen;
    Check(p.gate.size() == 5 && p.gate[0].singleton == "app.GuiManager" && p.gate[0].method == "get_CurrentSituationType" &&
              p.gate[0].holdsWhen == When::ZeroOrMore && p.gate[1].holdsWhen == When::True && p.gate[2].holdsWhen == When::Null &&
              p.gate[2].method == "getPlayerContextRef" && p.gate[3].singleton == "app.PauseManager" &&
              p.gate[3].field == "_CurrentPauseTypeBits" && p.gate[3].method.empty() && p.gate[3].holdsWhen == When::NotZero &&
              p.gate[4].method == "getPlayerContextRef" && p.gate[4].then == std::vector<std::string>{"get_HitPoint", "get_IsDead"} &&
              p.gate[4].holdsWhen == When::True && p.gate[0].then.empty(),
          "re9: [[gate]]");
    Check(p.player && p.player->component == "app.PlayerCameraPositionSetting", "re9: [player]");
    Check(p.ads && p.ads->aiming == "_IsHold" && !p.ads->check && p.ads->forwardStopMetres == 0.15f, "re9: [ads]");
    Check(p.collision && p.collision->filterComponent == "via.physics.CharacterController", "re9: [collision]");
    Check(p.reticle && p.reticle->gui == "Gui_ui2020" && p.reticle->node == "layout" &&
              p.reticle->blockLayers == std::vector<std::string>{"Terrain", "Press", "Effect"},
          "re9: [reticle]");
    Check(p.markers && p.markers->gui == "Gui_ui2010" && p.markers->node == "main", "re9: [markers]");
    Check(p.light && p.light->component == "FlashLightController" && p.light->field == "_CurrentLightObject" &&
              !p.light->multiplier,
          "re9: [light]");
    Check(p.light && p.light->arm && p.light->arm->joints == std::vector<std::string>{"L_Arm_Upper", "L_Arm_Lower", "L_Arm_Hand"} &&
              p.light->arm->after == "LateUpdateBehavior",
          "re9: [light.arm] turns Grace's left arm after LateUpdateBehavior");
    Check(p.light && p.light->arm && p.light->arm->held && p.light->arm->held->singleton == "app.FlashLightController" &&
              p.light->arm->held->method == "get_CurrentMeshObject" && p.light->arm->held->then == std::vector<std::string>{"get_Draw"} &&
              p.light->arm->held->holdsWhen == uht::re::profile::GateCheck::HoldsWhen::True,
          "re9: [light.arm.held] turns the arm only while the torch model is drawn");
    Check(p.head && p.head->neck == "Neck_0" && p.head->head == "Head_0" && p.head->after == "LateUpdateBehavior" &&
              p.head->shadowChild == "ShadowBody" && p.head->shadowAfter == "UpdateJointExpression",
          "re9: [head]");
}

void TestPlayerObject() {
    const auto p = Parse(kGame + "[player]\ncomponent = \"P\"\nsingleton = \"S\"\nmethod = \"getPlayer\"\nthen = [\"get_BodyGameObject\"]\n", "test.toml");
    Check(p.player && p.player->component == "P" && p.player->object && p.player->object->singleton == "S" &&
              p.player->object->method == "getPlayer" && p.player->object->then == std::vector<std::string>{"get_BodyGameObject"},
          "[player] singleton, method and then name the player's GameObject");
}

void TestNotNullGate() {
    const auto p = Parse(kGame + "[[gate]]\nsingleton = \"S\"\nmethod = \"get_Loading\"\nholds_when = \"not_null\"\nreason = \"loading\"\n", "test.toml");
    Check(p.gate.size() == 1 && p.gate[0].holdsWhen == uht::re::profile::GateCheck::HoldsWhen::NotNull, "holds_when = \"not_null\"");
}

void TestReticleByComponent() {
    const auto p = Parse(kGame + "[reticle]\ncomponent = \"ReticleGuiBehavior\"\ngui_field = \"_GUI\"\nblock_layers = [\"Terrain\"]\n"
                                 "[markers]\ngui = \"Gui_FloatIcon\"\n",
                         "test.toml");
    Check(p.reticle && p.reticle->gui.empty() && p.reticle->component == "ReticleGuiBehavior" && p.reticle->guiField == "_GUI" &&
              p.reticle->node.empty(),
          "[reticle] component and gui_field name the GUI, and no node means its view");
    Check(!p.reticle->lensDistortion, "[reticle] lens_distortion is off unless a profile turns it on");
    const auto lens = Parse(kGame + "[reticle]\ngui = \"G\"\nblock_layers = [\"L\"]\nlens_distortion = true\n", "test.toml");
    Check(lens.reticle && lens.reticle->lensDistortion, "[reticle] lens_distortion = true turns the lens mapping on");
    Refuses(kGame + "[reticle]\ngui = \"G\"\nblock_layers = [\"L\"]\nlens_distortion = 1\n", "lens_distortion must be true or false");
    Check(p.markers && p.markers->gui == "Gui_FloatIcon" && p.markers->node.empty(), "[markers] with no node means the GUI's view");
    Refuses(kGame + "[reticle]\ngui = \"G\"\ncomponent = \"C\"\ngui_field = \"_GUI\"\nblock_layers = [\"L\"]\n", "one of gui, component or panels");
    Refuses(kGame + "[reticle]\ncomponent = \"C\"\nblock_layers = [\"L\"]\n", "[reticle] needs gui_field");
    Refuses(kGame + "[reticle]\ngui = \"G\"\ngui_field = \"_GUI\"\nblock_layers = [\"L\"]\n", "gui_field is the component's field");
    Refuses(kGame + "[reticle]\nnode = \"n\"\nblock_layers = [\"L\"]\n", "one of gui, component or panels");
    Refuses(kGame + "[reticle]\ngui = \"G\"\nnode = \"\"\nblock_layers = [\"L\"]\n", "[reticle] node must be a name");
}

void TestReticleBeside() {
    const std::string layers = "block_layers = [\"L\"]\n";
    const auto none = Parse(kGame + "[reticle]\ngui = \"G\"\n" + layers, "test.toml");
    Check(none.reticle && none.reticle->beside.empty(), "[reticle] with no beside moves the reticle alone");
    const auto p = Parse(kGame + "[reticle]\ngui = \"G\"\nbeside = [\"A\", \"B\"]\n" + layers, "test.toml");
    Check(p.reticle && p.reticle->beside == std::vector<std::string>{"A", "B"}, "[reticle] beside is read in order");
    Refuses(kGame + "[reticle]\ngui = \"G\"\nbeside = []\n" + layers, "beside names no GUI");
    Refuses(kGame + "[reticle]\ngui = \"G\"\nbeside = [\"A\", \"A\"]\n" + layers, "beside names A twice");
    Refuses(kGame + "[reticle]\ngui = \"G\"\nbeside = [\"G\"]\n" + layers, "beside names the reticle's own GUI G");
    Refuses(kGame + "[reticle]\ngui = \"G\"\nbeside = [\"\"]\n" + layers, "beside must be GUI GameObject names");
    Refuses(kGame + "[reticle]\ngui = \"G\"\nbeside = [2]\n" + layers, "beside must be GUI GameObject names");
    Refuses(kGame + "[reticle]\ngui = \"G\"\nbeside = \"A\"\n" + layers, "[reticle] beside must be a list");
}

void TestReticlePanels() {
    const auto p = Parse(kGame + "[reticle]\npanels = [\"GuiHud_A.pnl_Aim\", \"snow.gui.GuiHud_B._Aim\"]\nblock_layers = [\"Terrain\"]\n", "test.toml");
    Check(p.reticle && p.reticle->panels == std::vector<std::string>{"GuiHud_A.pnl_Aim", "snow.gui.GuiHud_B._Aim"} && p.reticle->gui.empty() &&
              p.reticle->component.empty() && p.reticle->node.empty(),
          "[reticle] panels are read in order, as Type.field names");
    const std::string layers = "block_layers = [\"L\"]\n";
    Refuses(kGame + "[reticle]\npanels = [\"A.b\"]\ngui = \"G\"\n" + layers, "one of gui, component or panels");
    Refuses(kGame + "[reticle]\npanels = [\"A.b\"]\nnode = \"n\"\n" + layers, "take no gui_field or node");
    Refuses(kGame + "[reticle]\npanels = [\"A.b\"]\ngui_field = \"_GUI\"\n" + layers, "take no gui_field or node");
    Refuses(kGame + "[reticle]\npanels = []\n" + layers, "panels names no panel");
    Refuses(kGame + "[reticle]\npanels = [\"A.b\", \"A.b\"]\n" + layers, "panels names A.b twice");
    for (const char* bad : {"\"Ab\"", "\".b\"", "\"A.\"", "2"})
        Refuses(kGame + "[reticle]\npanels = [" + bad + "]\n" + layers, "panels must be \"Type.field\" names");
    Refuses(kGame + "[reticle]\npanels = [\"A.b\\u00e9\"]\n" + layers, "[reticle] panels must be printable ASCII");
}

void TestReticleCastFilters() {
    const std::string reticle = "[reticle]\ngui = \"G\"\nblock_layers = [\"Terrain\"]\n";
    const auto none = Parse(kGame + reticle, "test.toml");
    Check(none.reticle && none.reticle->castFilters.empty(), "[reticle] with no cast_filters casts with the query's own filter");
    const auto p = Parse(kGame + reticle + "cast_filters = [{ layer = \"A\", mask = 0 }, { layer = \"B\", mask = 0xffffffff }]\n", "test.toml");
    Check(p.reticle && p.reticle->castFilters.size() == 2 && p.reticle->castFilters[0].layer == "A" && p.reticle->castFilters[0].mask == 0 &&
              p.reticle->castFilters[1].layer == "B" && p.reticle->castFilters[1].mask == 0xffffffffu,
          "[reticle] cast_filters are read in order, each a layer and a mask");
    Refuses(kGame + reticle + "cast_filters = []\n", "cast_filters names no filter");
    Refuses(kGame + reticle + "cast_filters = [\"A\"]\n", "cast_filters must be tables of layer and mask");
    Refuses(kGame + reticle + "cast_filters = [{ layer = \"A\" }]\n", "mask must be a whole number from 0 to 0xffffffff");
    Refuses(kGame + reticle + "cast_filters = [{ layer = \"A\", mask = -1 }]\n", "mask must be a whole number from 0 to 0xffffffff");
    Refuses(kGame + reticle + "cast_filters = [{ layer = \"A\", mask = 0x100000000 }]\n", "mask must be a whole number from 0 to 0xffffffff");
    Refuses(kGame + reticle + "cast_filters = [{ layer = \"A\", mask = 1.5 }]\n", "mask must be a whole number from 0 to 0xffffffff");
    Refuses(kGame + reticle + "cast_filters = [{ mask = 1 }]\n", "[reticle] cast_filters needs layer");
    Refuses(kGame + reticle + "cast_filters = [{ layer = \"A\", mask = 1, group = 0 }]\n", "[reticle] cast_filters has no key 'group'");
    Refuses(kGame + reticle + "cast_filters = [{ layer = \"A\", mask = \"1\" }]\n", "mask must be a whole number from 0 to 0xffffffff");
    Refuses(kGame + reticle + "cast_filters = [{ layer = \"A\", mask = true }]\n", "mask must be a whole number from 0 to 0xffffffff");
    Refuses(kGame + reticle + "cast_filters = 1\n", "cast_filters");
    Refuses(kGame + reticle + "cast_filters = [{ layer = \"\", mask = 1 }]\n", "[reticle] cast_filters");
    Refuses(kGame + reticle + "cast_filters = [{ layer = \"T\\u00e9\", mask = 1 }]\n", "cast_filters layer must be printable ASCII");
    Refuses(kGame + reticle + "cast_filters = [{ layer = \"A\", mask = 1 }, { layer = \"A\", mask = 1 }]\n",
            "cast_filters names A with mask 1 twice");
    const auto hex = Parse(kGame + reticle + "cast_filters = [{ layer = \"A\", mask = 0x2000 }, { layer = \"A\", mask = 1 }]\n", "test.toml");
    Check(hex.reticle && hex.reticle->castFilters.size() == 2 && hex.reticle->castFilters[0].mask == 0x2000u,
          "[reticle] cast_filters takes a hex mask, and one layer with two masks");
}

void TestStereo() {
    Check(!Parse(kGame, "test.toml").stereo, "no [stereo]: the game's ray tracing is left alone");
    const auto p = Parse(kGame + "[stereo]\nray_tracing = \"a.b.Manager.get_On\"\nray_tracing_update = \"look\"\n", "test.toml");
    Check(p.stereo && p.stereo->rayTracing == "a.b.Manager.get_On" && p.stereo->rayTracingUpdate == "look", "[stereo] ray_tracing is read");
    Refuses(kGame + "[stereo]\n", "[stereo] needs ray_tracing");
    Refuses(kGame + "[stereo]\nray_tracing = \"a.b\"\n", "[stereo] needs ray_tracing_update");
    for (const char* bad : {"get_On", ".get_On", "a."}) Refuses(kGame + "[stereo]\nray_tracing = \"" + bad + "\"\nray_tracing_update = \"look\"\n", "must be a Type.member");
    for (const wchar_t* exe : {L"re2.exe", L"re3.exe"}) {
        const auto game = uht::re::profile::Load(UHT_RE_PROFILES, exe);
        Check(game.stereo && game.stereo->rayTracing == "hikako.raytracing.RayTracingManager.get_IsRayTracingOn" && game.stereo->rayTracingUpdate == "updateRayTracingStatus",
              "the question both eyes are answered no to is the one that does not write the player's option");
    }
    const auto seven = uht::re::profile::Load(UHT_RE_PROFILES, L"re7.exe");
    Check(seven.stereo && seven.stereo->rayTracing == "hikako.raytracing.RayTracingManager.IsRayTracingOn" &&
              seven.stereo->rayTracingUpdate == "updateRayTracingStatus",
          "re7: both eyes are drawn without ray tracing by the field the game switches its renderer by");
}

void TestReticleFire() {
    const std::string reticle = "[player]\ncomponent = \"app.P\"\n[reticle]\ngui = \"G\"\nblock_layers = [\"Terrain\"]\n[reticle.fire]\n";
    const std::string keys = "from = [\"get_E\", \"get_W\"]\ngun = \"app.Gun\"\nmatrix = \"getFireMatrix\"\n";
    const auto p = Parse(kGame + reticle + keys + "forward = \"-z\"\n", "test.toml");
    Check(p.reticle && p.reticle->fire && p.reticle->fire->from == std::vector<std::string>{"get_E", "get_W"} && p.reticle->fire->gun == "app.Gun" &&
              p.reticle->fire->matrix == "getFireMatrix" && p.reticle->fire->forward == -1.f,
          "[reticle.fire] reads the getters to the weapon, the gun type, its matrix getter and the way along row 2");
    Check(Parse(kGame + reticle + keys + "forward = \"+z\"\n", "test.toml").reticle->fire->forward == 1.f, "[reticle.fire] forward +z");
    Check(p.reticle->fire->cameraShot.empty() &&
              Parse(kGame + reticle + keys + "forward = \"+z\"\ncamera_shot = \"Camera\"\n", "test.toml").reticle->fire->cameraShot == "Camera",
          "[reticle.fire] camera_shot names the shots first person moves onto the view's line");
    Check(!Parse(kGame + "[reticle]\ngui = \"G\"\nblock_layers = [\"T\"]\n", "test.toml").reticle->fire, "[reticle] with no fire casts from the camera");
    Refuses(kGame + reticle + keys + "forward = \"z\"\n", "forward must be \"+z\" or \"-z\"");
    Refuses(kGame + reticle + keys, "[reticle.fire] needs forward");
    Refuses(kGame + reticle + "from = []\ngun = \"G\"\nmatrix = \"m\"\nforward = \"+z\"\n", "from must name the getters");
    Refuses(kGame + reticle + keys + "forward = \"+z\"\nmuzzle = \"m\"\n", "[reticle.fire] has no key 'muzzle'");
    Refuses(kGame + "[reticle]\ngui = \"G\"\nblock_layers = [\"T\"]\n[reticle.fire]\n" + keys + "forward = \"+z\"\n", "it needs [player]");

    const std::string chain = "singleton = \"app.Chars\"\nmethod = \"getPlayer\"\nthen = [\"get_Head\", \"app.PlayerHead.get_Weapon\"]\n";
    const std::string transform = "gun = \"app.Gun\"\ntransform = \"getShellTransform\"\ntransform_arg = \"Bullet\"\nforward = \"+z\"\n";
    const auto t = Parse(kGame + "[reticle]\ngui = \"G\"\nblock_layers = [\"T\"]\n[reticle.fire]\n" + chain + transform, "test.toml");
    Check(t.reticle && t.reticle->fire && t.reticle->fire->from.empty() && t.reticle->fire->weapon &&
              t.reticle->fire->weapon->singleton == "app.Chars" && t.reticle->fire->weapon->method == "getPlayer" &&
              t.reticle->fire->weapon->then == std::vector<std::string>{"get_Head", "app.PlayerHead.get_Weapon"} &&
              t.reticle->fire->weapon->holdsWhen == uht::re::profile::GateCheck::HoldsWhen::Null && t.reticle->fire->matrix.empty() &&
              t.reticle->fire->transform == "getShellTransform" && t.reticle->fire->transformArg == "Bullet" && t.reticle->fire->forward == 1.f,
          "[reticle.fire] reads a getter chain from a singleton to the weapon, with no [player], and a transform method with its enum constant");
    Refuses(kGame + reticle + keys + chain + "forward = \"+z\"\n", "by one of from");
    Refuses(kGame + reticle + "gun = \"G\"\nmatrix = \"m\"\nforward = \"+z\"\n", "by one of from");
    Refuses(kGame + reticle + chain + transform + "matrix = \"m\"\n", "by one of matrix");
    Refuses(kGame + reticle + chain + "gun = \"G\"\nforward = \"+z\"\n", "by one of matrix");
    Refuses(kGame + reticle + chain + "gun = \"G\"\ntransform = \"t\"\nforward = \"+z\"\n", "transform and transform_arg go together");
    Refuses(kGame + reticle + keys + "transform_arg = \"Bullet\"\nforward = \"+z\"\n", "transform and transform_arg go together");
    Refuses(kGame + reticle + "singleton = \"app.Chars\"\n" + transform, "[reticle.fire] needs method");
}

// First person that puts the game's camera at the eye ([first_person.controls])
// does not move where the game's guns fire from: Resident Evil 2 fires from
// beside the eye, and Resident Evil 4's shots landed right of a reticle cast
// from the camera there (owner, 2026-12-06). Every profile with both names the
// gun's own line in [reticle.fire], so the reticle sits on the shot. A
// profile without [reticle] places no reticle and is not held to it.
void TestControlledFirstPersonAimsFromTheGun() {
    [[maybe_unused]] int controlled = 0;
    for (const auto& entry : ShippedProfiles(UHT_RE_PROFILES)) {
        if (entry.path().extension() != ".toml") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        const std::string name = entry.path().filename().string();
        const auto p = Parse(text.str(), name);
        if (!p.firstPerson || !p.firstPerson->controls || !p.reticle) continue;
        ++controlled;
        Check(p.reticle->fire.has_value(),
              name + ": [first_person.controls] puts the game's camera at the eye, which does not move where its guns fire from, so [reticle] "
                     "needs [reticle.fire] naming the gun's own line");
    }
#ifdef UHT_PRERELEASE_PROFILES_DIR
    Check(controlled > 0, "some RE Engine profile has [first_person.controls] and a [reticle]");
#endif
}

void TestMarkersThrough() {
    const auto p = Parse(kGame + "[markers]\nthrough = [\"via.math.worldPos2ScreenPos\", \"app.Icon.toScreen\"]\n", "test.toml");
    Check(p.markers && p.markers->gui.empty() && p.markers->through == std::vector<std::string>{"via.math.worldPos2ScreenPos", "app.Icon.toScreen"},
          "[markers] through alone names the methods the HUD projects with");
    const auto both = Parse(kGame + "[markers]\ngui = \"G\"\nnode = \"n\"\nthrough = [\"a.b\"]\n", "test.toml");
    Check(both.markers && both.markers->gui == "G" && both.markers->node == "n" && both.markers->through.size() == 1,
          "[markers] takes gui and through together");
    const auto gui = Parse(kGame + "[markers]\ngui = \"G\"\n", "test.toml");
    Check(gui.markers && gui.markers->through.empty(), "[markers] with gui alone hooks nothing");
    Refuses(kGame + "[markers]\n", "[markers] needs gui, through or drawn_view_for");
    Refuses(kGame + "[markers]\nnode = \"n\"\nthrough = [\"a.b\"]\n", "[markers] node is a node of the gui, so needs gui");
    Refuses(kGame + "[markers]\nthrough = []\n", "[markers] through names no method");
    Refuses(kGame + "[markers]\nthrough = [\"method\"]\n", "[markers] through must be methods written Type.method");
    Refuses(kGame + "[markers]\nthrough = [\"a.\"]\n", "[markers] through must be methods written Type.method");
    Refuses(kGame + "[markers]\nthrough = [\".b\"]\n", "[markers] through must be methods written Type.method");
    Refuses(kGame + "[markers]\nthrough = [1]\n", "[markers] through must be methods written Type.method");
    Refuses(kGame + "[markers]\nthrough = [\"a.b\", \"a.b\"]\n", "[markers] through names a.b twice");
    Refuses(kGame + "[markers]\nthrough = [\"a.\\u00e9\"]\n", "[markers] through must be printable ASCII");
    Refuses(kGame + "[markers]\nthrough = [\"a.b\"]\nlayer = 1\n", "[markers] has no key 'layer'");
}

void TestMarkersDrawnView() {
    const auto p = Parse(kGame + "[markers]\ndrawn_view_for = [\"snow.gui\", \"app.Icon\"]\n", "test.toml");
    Check(p.markers && p.markers->gui.empty() && p.markers->through.empty() &&
              p.markers->drawnViewFor == std::vector<std::string>{"snow.gui", "app.Icon"},
          "[markers] drawn_view_for alone names the types handed the drawn view");
    Refuses(kGame + "[markers]\ndrawn_view_for = []\n", "[markers] drawn_view_for names no type");
    Refuses(kGame + "[markers]\ndrawn_view_for = [\"snow.gui.\"]\n", "[markers] drawn_view_for must be type or namespace names");
    Refuses(kGame + "[markers]\ndrawn_view_for = [\".gui\"]\n", "[markers] drawn_view_for must be type or namespace names");
    Refuses(kGame + "[markers]\ndrawn_view_for = [\"snow..gui\"]\n", "[markers] drawn_view_for must be type or namespace names");
    Refuses(kGame + "[markers]\ndrawn_view_for = [\"snow gui\"]\n", "[markers] drawn_view_for must be type or namespace names");
    Refuses(kGame + "[markers]\ndrawn_view_for = [\"\"]\n", "[markers] drawn_view_for must be type or namespace names");
    Refuses(kGame + "[markers]\ndrawn_view_for = [2]\n", "[markers] drawn_view_for must be type or namespace names");
    Refuses(kGame + "[markers]\ndrawn_view_for = [\"a\", \"a\"]\n", "[markers] drawn_view_for names a twice");
}

void TestMarkersCamera() {
    const std::string camera = "[markers.camera]\nsingleton = \"app.CameraSystem\"\nmethod = \"get_Main\"\nthen = [\"get_Status\"]\nmatrix = \"_World\"\n";
    const auto p = Parse(kGame + "[markers]\nthrough = [\"a.b\"]\n" + camera, "test.toml");
    Check(p.markers && p.markers->camera && p.markers->camera->singleton == "app.CameraSystem" && p.markers->camera->method == "get_Main" &&
              p.markers->camera->then == std::vector<std::string>{"get_Status"} && p.markers->cameraMatrix == "_World" &&
              p.markers->drawnViewGetter.empty(),
          "[markers.camera] names the getter chain and the matrix of the camera the HUD projects from");
    const auto getter =
        Parse(kGame + "[markers]\ndrawn_view_for = [\"app.Icon\"]\ndrawn_view_getter = \"app.Status.get_ViewProj\"\n" + camera, "test.toml");
    Check(getter.markers && getter.markers->drawnViewGetter == "app.Status.get_ViewProj" && getter.markers->camera,
          "[markers] drawn_view_getter names the camera's view-projection getter");
    const auto plain = Parse(kGame + "[markers]\nthrough = [\"a.b\"]\n", "test.toml");
    Check(plain.markers && !plain.markers->camera, "without [markers.camera] the HUD projects from the game's camera");
    Refuses(kGame + "[markers]\ndrawn_view_for = [\"app.Icon\"]\n" + camera,
            "[markers.camera] is the camera the HUD projects from, so needs through or drawn_view_getter");
    Refuses(kGame + "[markers]\nthrough = [\"a.b\"]\ndrawn_view_for = [\"app.Icon\"]\n" + camera,
            "[markers.camera] with drawn_view_for needs drawn_view_getter");
    Refuses(kGame + "[markers]\nthrough = [\"a.b\"]\n[markers.camera]\nsingleton = \"S\"\nmethod = \"m\"\n", "[markers.camera] needs matrix");
    Refuses(kGame + "[markers]\nthrough = [\"a.b\"]\n" + camera + "field = \"f\"\n", "[markers.camera] has no key 'field'");
    Refuses(kGame + "[markers]\nthrough = [\"a.b\"]\ncamera = \"S\"\n", "[markers.camera] must be a table");
    Refuses(kGame + "[markers]\nthrough = [\"a.b\"]\ndrawn_view_getter = \"a.b\"\n" + camera,
            "[markers] drawn_view_getter is hooked for the drawn_view_for types, so needs drawn_view_for");
    Refuses(kGame + "[markers]\ndrawn_view_for = [\"app.Icon\"]\ndrawn_view_getter = \"a.b\"\n",
            "[markers] drawn_view_getter is a getter of the camera [markers.camera] names, so needs it");
    Refuses(kGame + "[markers]\ndrawn_view_for = [\"app.Icon\"]\ndrawn_view_getter = \"getter\"\n" + camera,
            "[markers] drawn_view_getter must be a method written Type.method");
}

void TestOtherThanGate() {
    const std::string gate = "[[gate]]\nsingleton = \"snow.CameraManager\"\nmethod = \"get_NowCameraType\"\nreason = \"r\"\n";
    const auto p = Parse(kGame + gate + "holds_when = \"other_than\"\nvalue = \"PlayerCamera\"\n", "test.toml");
    Check(p.gate.size() == 1 && p.gate[0].holdsWhen == uht::re::profile::GateCheck::HoldsWhen::OtherThan &&
              p.gate[0].values == std::vector<std::string>{"PlayerCamera"},
          "[[gate]] holds_when = \"other_than\" reads its value");
    const auto list = Parse(kGame + gate + "holds_when = \"other_than\"\nvalue = [\"Village\", \"Quest\"]\n", "test.toml");
    Check(list.gate.size() == 1 && list.gate[0].values == std::vector<std::string>{"Village", "Quest"},
          "[[gate]] holds_when = \"other_than\" reads a list of values");
    Refuses(kGame + gate + "holds_when = \"other_than\"\n", "[[gate]] needs value");
    Refuses(kGame + gate + "holds_when = \"other_than\"\nvalue = []\n", "must name at least one enum constant");
    Refuses(kGame + gate + "holds_when = \"other_than\"\nvalue = [\"A\", \"A\"]\n", "names A twice");
    Refuses(kGame + gate + "holds_when = \"other_than\"\nvalue = [\"A\", 2]\n", "or a list of them");
    Refuses(kGame + gate + "holds_when = \"other_than\"\nvalue = 3\n", "or a list of them");
    Refuses(kGame + gate + "holds_when = \"true\"\nvalue = \"PlayerCamera\"\n", "goes only with that");
    Refuses(kGame + "[[gate]]\nsingleton = \"S\"\nfield = \"_B\"\nvalue = \"V\"\nreason = \"r\"\n", "which a field does not take");
}

void TestAskedGate() {
    const std::string gate = "[[gate]]\nsingleton = \"snow.player.PlayerManager\"\nmethod = \"findMasterPlayer\"\nthen = [\"isActionStatusTag\"]\n"
                             "reason = \"r\"\n";
    const std::string asked = "arg_enum = \"snow.player.ActStatus\"\n";
    const auto p = Parse(kGame + gate + "holds_when = \"true\"\n" + asked + "arg = [\"WireJump\", \"Ride\"]\n", "test.toml");
    Check(p.gate.size() == 1 && p.gate[0].argEnum == "snow.player.ActStatus" && p.gate[0].args == std::vector<std::string>{"WireJump", "Ride"},
          "[[gate]] reads arg_enum and a list of arg constants");
    const auto one = Parse(kGame + gate + "holds_when = \"true\"\n" + asked + "arg = \"Ride\"\n", "test.toml");
    Check(one.gate.size() == 1 && one.gate[0].args == std::vector<std::string>{"Ride"}, "[[gate]] reads one arg constant");
    Check(Parse(kGame + gate + "holds_when = \"true\"\n", "test.toml").gate[0].args.empty(), "[[gate]] asks its getters with nothing by default");
    Refuses(kGame + gate + "holds_when = \"true\"\n" + asked, "arg_enum and arg go together");
    Refuses(kGame + gate + "holds_when = \"true\"\narg = \"Ride\"\n", "arg_enum and arg go together");
    Refuses(kGame + gate + "holds_when = \"not_null\"\n" + asked + "arg = \"Ride\"\n", "so it goes with holds_when \"true\"");
    Refuses(kGame + gate + "holds_when = \"true\"\n" + asked + "arg = []\n", "arg must name at least one enum constant");
    Refuses(kGame + gate + "holds_when = \"true\"\n" + asked + "arg = [\"A\", \"A\"]\n", "arg names A twice");
    Refuses(kGame + gate + "holds_when = \"true\"\n" + asked + "arg = 3\n", "or a list of them");
    Refuses(kGame + "[[gate]]\nsingleton = \"S\"\nfield = \"_B\"\narg_enum = \"E\"\narg = \"V\"\nreason = \"r\"\n", "which a field does not take");
}

void TestTurnBodyUnless() {
    const std::string player = kGame + "[player]\ncomponent = \"P\"\n[first_person]\nbone = \"Head_00\"\n";
    const std::string turn = "turn_body = \"Root\"\nturn_body_after = \"LateUpdateBehavior\"\n";
    const std::string unless = "[[first_person.turn_body_unless]]\nsingleton = \"app.M\"\nmethod = \"get_Player\"\n";
    const auto p = Parse(player + turn + unless + "then = [\"get_IsLadder\"]\nholds_when = \"true\"\nreason = \"on a ladder\"\n" + unless +
                             "then = [\"isTag\"]\nholds_when = \"true\"\narg_enum = \"app.Tag\"\narg = [\"Ride\"]\nreason = \"riding\"\n",
                         "test.toml");
    const auto& checks = p.firstPerson->turnBodyUnless;
    Check(checks.size() == 2 && checks[0].singleton == "app.M" && checks[0].method == "get_Player" &&
              checks[0].then == std::vector<std::string>{"get_IsLadder"} && checks[0].holdsWhen == uht::re::profile::GateCheck::HoldsWhen::True &&
              checks[0].reason == "on a ladder" && checks[1].argEnum == "app.Tag" && checks[1].args == std::vector<std::string>{"Ride"} &&
              checks[1].reason == "riding",
          "[[first_person.turn_body_unless]] reads each check as a [[gate]] is read, with its reason");
    Check(Parse(player + turn, "test.toml").firstPerson->turnBodyUnless.empty(), "[first_person] turn_body has no unless checks by default");
    Refuses(player + turn + unless + "holds_when = \"true\"\n", "[[first_person.turn_body_unless]] needs reason");
    Refuses(player + turn + unless + "holds_when = \"true\"\nreason = \"r\"\ncutscene = true\n",
            "[[first_person.turn_body_unless]] has no key 'cutscene'");
    Refuses(player + turn + "turn_body_unless = \"get_IsLadder\"\n", "turn_body_unless must be a list of [[first_person.turn_body_unless]] tables");
    Refuses(player + turn + "turn_body_unless = []\n", "turn_body_unless must be a list of [[first_person.turn_body_unless]] tables");
    Refuses(player + unless + "holds_when = \"true\"\nreason = \"r\"\n", "so it needs [first_person] turn_body or [first_person.controls]");
}

void TestFirstPersonTurnBody() {
    const std::string player = kGame + "[player]\ncomponent = \"P\"\n[first_person]\nbone = \"Head_00\"\n";
    const auto p = Parse(player + "hide = [\"face*\", \"m_helm*\", \"helm\"]\nturn_body = \"Root\"\nturn_body_after = \"LateUpdateBehavior\"\n", "test.toml");
    Check(p.firstPerson && p.firstPerson->hide == std::vector<std::string>{"face*", "m_helm*", "helm"} && p.firstPerson->turnBody == "Root" &&
              p.firstPerson->turnBodyAfter == "LateUpdateBehavior",
          "[first_person] hide takes prefixes ending in *, and turn_body with turn_body_after");
    Check(Parse(player, "test.toml").firstPerson->turnBody.empty(), "[first_person] turns no body by default");
    Refuses(player + "turn_body = \"Root\"\n", "turn_body and turn_body_after go together");
    Refuses(player + "turn_body_after = \"LateUpdateBehavior\"\n", "turn_body and turn_body_after go together");
    for (const char* bad : {"\"*\"", "\"*face\"", "\"fa*ce\"", "\"face**\""})
        Refuses(player + "hide = [" + bad + "]\n", "takes a * only at the end of a name");
}

void TestFirstPersonHideFields() {
    const std::string player = kGame + "[player]\ncomponent = \"P\"\n[first_person]\nbone = \"head\"\n";
    using Path = std::vector<std::string>;
    const auto p = Parse(player + "hide_component = \"Cond\"\nhide_fields = [\"_Parts _Face\", \"_Hat\", \"_Item @app.Held _Mesh\"]\n", "test.toml");
    Check(p.firstPerson && p.firstPerson->hideComponent == "Cond" &&
              p.firstPerson->hideFields == std::vector<Path>{Path{"_Parts", "_Face"}, Path{"_Hat"}, Path{"_Item", "@app.Held", "_Mesh"}},
          "[first_person] hide_fields splits each path at its spaces, keeping @Type steps");
    Check(Parse(player, "test.toml").firstPerson->hideFields.empty(), "[first_person] hides no fields by default");
    Refuses(player + "hide_component = \"Cond\"\n", "hide_component and hide_fields go together");
    Refuses(player + "hide_fields = [\"_Face\"]\n", "hide_component and hide_fields go together");
    Refuses(player + "hide_component = \"Cond\"\nhide_fields = []\n", "at least one field path");
    for (const char* bad : {"\"\"", "\" _Face\"", "\"_Face \"", "\"_Parts  _Face\""})
        Refuses(player + "hide_component = \"Cond\"\nhide_fields = [" + bad + "]\n", "separates fields by one space");
    Refuses(player + "hide_component = \"Cond\"\nhide_fields = [\"_Item @\"]\n", "an @ with no type name");
    Refuses(player + "hide_component = \"Cond\"\nhide_fields = [3]\n", "must be field paths");
}

void TestHeadCopies() {
    const std::string head = kGame + "[player]\ncomponent = \"P\"\n[head]\nneck = \"N\"\nhead = \"H\"\nafter = \"LateUpdateBehavior\"\n";
    using Path = std::vector<std::string>;
    const auto p = Parse(head + "copies_component = \"Cond\"\ncopies_fields = [\"_Parts _Face\", \"_Hair\"]\n", "test.toml");
    Check(p.head && p.head->copiesComponent == "Cond" && p.head->copiesFields == std::vector<Path>{Path{"_Parts", "_Face"}, Path{"_Hair"}},
          "[head] copies_fields splits each path at its spaces");
    Check(Parse(head, "test.toml").head->copiesFields.empty() && !Parse(head, "test.toml").head->copiesUnderRoot,
          "[head] names no copies by default");
    Check(Parse(head + "copies_under_root = true\n", "test.toml").head->copiesUnderRoot, "[head] copies_under_root");
    Refuses(head + "copies_under_root = 1\n", "copies_under_root must be true or false");
    Refuses(head + "copies_component = \"Cond\"\n", "copies_component and copies_fields go together");
    Refuses(head + "copies_fields = [\"_Face\"]\n", "copies_component and copies_fields go together");
    Refuses(head + "copies_component = \"Cond\"\ncopies_fields = []\n", "at least one field path");
}

void TestLightComponentStep() {
    const std::string light = kGame + "[light]\ncomponent = \"C\"\nfield = \"_Light\"\n";
    Check(Parse(light + "then = [\"@app.Lamp\", \"_Beam\"]\n", "test.toml").light->then == std::vector<std::string>{"@app.Lamp", "_Beam"},
          "[light] then takes an @Type step");
    Refuses(light + "then = [\"@\"]\n", "an @ with no type name");
    Refuses(light + "then = [\"_A _B\"]\n", "with no spaces");
    Check(Parse(light, "test.toml").light->also.empty(), "[light] turns nothing else by default");
    Check(Parse(light + "also = [\"_Light @app.Lamp _Shaft\", \"_Glow\"]\n", "test.toml").light->also ==
              std::vector<std::vector<std::string>>{{"_Light", "@app.Lamp", "_Shaft"}, {"_Glow"}},
          "[light] also takes field paths split at their spaces");
    Refuses(light + "also = []\n", "at least one field path");
    Refuses(light + "also = [\"_Light  _Shaft\"]\n", "separates fields by one space");
}

void TestLightArm() {
    const std::string light = "[light]\ncomponent = \"C\"\nfield = \"_Light\"\n";
    const std::string player = "[player]\ncomponent = \"P\"\n[ads]\naiming = \"_IsHold\"\n";
    const std::string arm = "[light.arm]\njoints = [\"upper\", \"fore\", \"hand\"]\nafter = \"LateUpdateBehavior\"\n";
    const auto p = Parse(kGame + player + light + arm, "test.toml");
    Check(p.light->arm && p.light->arm->joints == std::vector<std::string>{"upper", "fore", "hand"} &&
              p.light->arm->after == "LateUpdateBehavior",
          "[light.arm] names the joints shoulder to hand and the stage they turn after");
    Check(!Parse(kGame + player + light, "test.toml").light->arm, "[light.arm] is optional");
    Refuses(kGame + "[player]\ncomponent = \"P\"\n" + light + arm, "it needs [ads]");
    Refuses(kGame + light + arm, "it needs [player]");
    Refuses(kGame + player + light + "[light.arm]\njoints = []\nafter = \"LateUpdateBehavior\"\n", "shoulder to hand");
    Refuses(kGame + player + light + "[light.arm]\njoints = [\"a\", \"a\"]\nafter = \"LateUpdateBehavior\"\n", "names a twice");
    Refuses(kGame + player + light + "[light.arm]\njoints = [\"\"]\nafter = \"LateUpdateBehavior\"\n", "must be joint names");
    Refuses(kGame + player + light + "[light.arm]\njoints = [\"a\"]\n", "[light.arm] needs after");
    Refuses(kGame + player + light + "[light.arm]\njoints = [\"a\"]\nafter = \"L\"\nshare = 1\n", "has no key 'share'");
    Refuses(kGame + player + light + "arm = \"a\"\n", "[light.arm] must be a table");

    Check(!p.light->arm->held, "[light.arm] turns whenever the beam does without held");
    const auto method = Parse(kGame + player + light + arm +
                                  "[light.arm.held]\nsingleton = \"app.C\"\nmethod = \"get_Owner\"\nthen = [\"get_Hand\"]\nholds_when = \"not_null\"\n",
                              "test.toml")
                            .light->arm->held;
    Check(method && method->singleton == "app.C" && method->method == "get_Owner" && method->then == std::vector<std::string>{"get_Hand"} &&
              method->field.empty() && method->holdsWhen == uht::re::profile::GateCheck::HoldsWhen::NotNull,
          "[light.arm.held] reads a getter chain as a [[gate]] does");
    const auto field = Parse(kGame + player + light + arm + "[light.arm.held]\nsingleton = \"app.C\"\nfield = \"_IsHolding\"\n", "test.toml")
                           .light->arm->held;
    Check(field && field->field == "_IsHolding" && field->method.empty() && field->holdsWhen == uht::re::profile::GateCheck::HoldsWhen::NotZero,
          "[light.arm.held] reads a field that holds while it is not zero");
    const std::string held = kGame + player + light + arm + "[light.arm.held]\nsingleton = \"app.C\"\n";
    Refuses(held + "method = \"m\"\nholds_when = \"true\"\nreason = \"r\"\n", "[light.arm.held] has no key 'reason'");
    Refuses(held + "method = \"m\"\nholds_when = \"true\"\ncutscene = true\n", "has no key 'cutscene'");
    Refuses(held + "method = \"m\"\nfield = \"f\"\n", "[light.arm.held] needs a method or a field, not both");
    Refuses(held, "[light.arm.held] needs a method or a field, not both");
    Refuses(held + "method = \"m\"\n", "[light.arm.held] needs holds_when");
    Refuses(held + "method = \"m\"\nholds_when = \"maybe\"\n", "[light.arm.held] holds_when must be");
    Refuses(held + "field = \"f\"\nholds_when = \"true\"\n", "[light.arm.held] with a field holds while it is not zero");
    Refuses(kGame + player + light + arm + "[light.arm.held]\nmethod = \"m\"\nholds_when = \"true\"\n", "[light.arm.held] needs singleton");
    Refuses(kGame + player + light + "[light.arm]\njoints = [\"a\"]\nafter = \"L\"\nheld = \"app.C\"\n", "[light.arm.held] must be a table");
}

void TestEngineDefaults() {
    const auto p = uht::re::profile::Load(UHT_RE_PROFILES, L"nogame.exe");
    Check(p.name.empty() && p.source.rfind("engine defaults", 0) == 0 && !p.player && !p.head && !p.light,
          "a game with no profile gets the engine defaults: " + p.source);
}

void TestGameOnly() {
    const auto p = Parse(kGame, "test.toml");
    Check(p.name == "Test" && !p.player && !p.ads && !p.reticle && !p.head && p.gate.empty(),
          "[game] alone is a profile");
}

void TestRefusals() {
    Refuses("schema = 1\n[game]\nname = \"T\"\nexe = \"t.exe\"\nengine = \"re-engine\"\n", "schema must be 2");
    Refuses("schema = 2\n[game]\nname = \"T\"\nexe = \"t.exe\"\nengine = \"unreal\"\n", "engine must be");
    Refuses("schema = 2\n[game]\nname = \"T\"\nengine = \"re-engine\"\n", "[game] needs exe");
    Refuses(kGame + "[gmae]\n", "has no key 'gmae'");
    Refuses(kGame + "[player]\ncomponent = \"P\"\nsingleton = \"S\"\n", "[player] singleton and method go together");
    Refuses(kGame + "[player]\ncomponent = \"P\"\nthen = [\"get_X\"]\n", "[player] then follows singleton and method");
    Refuses(kGame + "files = [\"../..\"]\n", "[game] files must be");
    Refuses(kGame + "[player]\ncomponent = \"app.P\"\ntype = \"x\"\n", "[player] has no key 'type'");
    Refuses(kGame + "[ads]\naiming = \"_IsHold\"\n", "needs [player]");
    Refuses(kGame + "[collision]\nfilter_component = \"via.physics.CharacterController\"\n", "needs [player]");
    Refuses(kGame + "[head]\nneck = \"N\"\nhead = \"H\"\nafter = \"LateUpdateBehavior\"\n", "needs [player]");
    const std::string player = kGame + "[player]\ncomponent = \"app.P\"\n";
    Refuses(player + "[ads]\naiming = \"_IsHold\"\nforward_stop_m = 2.0\n", "forward_stop_m must be");
    Refuses(player + "[ads]\naiming = \"_IsHold\"\nsingleton = \"app.C\"\nmethod = \"get_X\"\n", "not both");
    Refuses(player + "[ads]\nforward_stop_m = 0.1\n", "needs aiming");
    Refuses(player + "[ads]\naiming = \"_IsHold\"\nthen = [\"get_Y\"]\n", "go with singleton");
    Refuses(player + "[ads]\nsingleton = \"app.C\"\n", "[ads] needs method");
    {
        const auto chained = Parse(player + "[ads]\nsingleton = \"app.C\"\nmethod = \"get_P\"\nthen = [\"get_IsHolding\"]\n", "test.toml");
        Check(chained.ads && chained.ads->aiming.empty() && chained.ads->check && chained.ads->check->singleton == "app.C" &&
                  chained.ads->check->method == "get_P" && chained.ads->check->then == std::vector<std::string>{"get_IsHolding"} &&
                  chained.ads->check->holdsWhen == uht::re::profile::GateCheck::HoldsWhen::True,
              "[ads] reads a getter chain that answers true while the sights are up");
    }
    Refuses(kGame + "[first_person]\nbone = \"head\"\n", "[first_person] puts the eye on the player's skeleton, so it needs [player]");
    Refuses(player + "[first_person]\neye_offset_m = [0, 0.1, 0.1]\n", "[first_person] needs bone");
    Refuses(player + "[first_person]\nbone = \"head\"\neye_offset_m = [0, 0.1]\n", "eye_offset_m must be [right, up, ahead]");
    Refuses(player + "[first_person]\nbone = \"head\"\neye_offset_m = [0, nan, 0.1]\n", "each within 1");
    Refuses(player + "[first_person]\nbone = \"head\"\nfov = nan\n", "fov must be above 0");
    Refuses(player + "[first_person]\nbone = \"head\"\neye_offset_m = [0, 2, 0]\n", "each within 1");
    Refuses(player + "[first_person]\nbone = \"head\"\nfov = 180\n", "fov must be above 0 and below 180");
    Refuses(player + "[first_person]\nbone = \"head\"\nnear_clip_m = 0\n", "near_clip_m must be above 0");
    Refuses(player + "[first_person]\nbone = \"head\"\nstart_on = 1\n", "start_on must be true or false");
    Refuses(player + "[first_person]\nbone = \"head\"\nhide = [\"\"]\n", "hide must be GameObject names");
    Refuses(player + "[first_person]\nbone = \"head\"\nbody = \"x\"\n", "[first_person] has no key 'body'");
    {
        const std::string fp = player + "[first_person]\nbone = \"head\"\n[first_person.controls]\n";
        const std::string fields = "yaw = \"Y\"\npitch = \"P\"\npositions = [\"Pos\"]\nrotations = [\"Rot\", \"Rot2\"]\n";
        const std::string full = fp + "singleton = \"app.C\"\nmethod = \"get_Busy\"\ncontrollers = [\"app.P\"]\n" + fields;
        const auto k = Parse(full, "test.toml").firstPerson->controls;
        Check(k && k->controller.singleton == "app.C" && k->controller.method == "get_Busy" &&
                  k->controller.holdsWhen == uht::re::profile::GateCheck::HoldsWhen::Null && k->controllers == std::vector<std::string>{"app.P"} &&
                  k->yaw == "Y" && k->pitch == "P" && k->positions == std::vector<std::string>{"Pos"} &&
                  k->rotations == std::vector<std::string>{"Rot", "Rot2"} && k->controllable.empty() && k->main.empty() &&
                  k->mainPositions.empty() && k->mainRotations.empty() && k->switching.empty() && k->heldComponent.empty() &&
                  k->heldMethod.empty(),
              "[first_person.controls] reads the controller getter, its types and fields, with no main camera, flag or grab by default");
        Check(!Parse(player + "[first_person]\nbone = \"head\"\n", "test.toml").firstPerson->controls,
              "[first_person] leaves the view to the game's camera without [first_person.controls]");
        const auto chained = Parse(full + "then = [\"get_Main\"]\nheld_component = \"app.J\"\nheld_method = \"get_Jacked\"\n"
                                          "controllable = \"Ctl\"\nmain = \"M\"\nmain_positions = [\"MP\"]\nmain_rotations = [\"MR\"]\n"
                                          "switching = \"get_Switching\"\n",
                                   "test.toml");
        const auto& ck = chained.firstPerson->controls;
        Check(ck->controller.then == std::vector<std::string>{"get_Main"} && ck->heldComponent == "app.J" && ck->heldMethod == "get_Jacked" &&
                  ck->controllable == "Ctl" && ck->main == "M" && ck->mainPositions == std::vector<std::string>{"MP"} &&
                  ck->mainRotations == std::vector<std::string>{"MR"} && ck->switching == "get_Switching",
              "[first_person.controls] reads a getter chain, the controllable flag, the main camera and the grab check");
        Refuses(full + "speed = 2\n", "[first_person.controls] has no key 'speed'");
        Refuses(full + "held_component = \"app.J\"\n", "held_component and held_method go together");
        Refuses(full + "main = \"M\"\nmain_positions = [\"MP\"]\n", "main, main_positions and main_rotations go together");
        Refuses(full + "main_rotations = [\"MR\"]\n", "main, main_positions and main_rotations go together");
        Refuses(full + "then = []\n", "then must be a list of getter names");
        Refuses(full + "switching = \"get_Switching\"\n", "switching is a getter of the main camera controller, so it needs main");
        Refuses(fp + "singleton = \"app.C\"\nmethod = \"get_Busy\"\ncontrollers = []\n" + fields,
                "controllers must name the player camera controller's type");
        Refuses(fp + "singleton = \"app.C\"\nmethod = \"get_Busy\"\ncontrollers = [\"\"]\n" + fields, "controllers must be type names");
        Refuses(fp + "singleton = \"app.C\"\nmethod = \"get_Busy\"\ncontrollers = [\"app.P\"]\npitch = \"P\"\npositions = [\"Pos\"]\n"
                     "rotations = [\"Rot\"]\n",
                "[first_person.controls] needs yaw");
        Refuses(fp + "method = \"get_Busy\"\ncontrollers = [\"app.P\"]\n" + fields, "[first_person.controls] needs singleton");
        Refuses(fp + "singleton = \"app.C\"\nmethod = \"get_Busy\"\ncontrollers = [\"app.P\"]\nyaw = \"Y\"\npitch = \"P\"\npositions = []\n"
                     "rotations = [\"Rot\"]\n",
                "positions must name at least one field");
        Refuses(fp + "singleton = \"app.C\"\nmethod = \"get_Busy\"\ncontrollers = [\"app.P\"]\nyaw = \"Y\"\npitch = \"P\"\npositions = [\"Pos\"]\n"
                     "rotation = \"Rot\"\n",
                "has no key 'rotation'");
        const auto both = Parse(player + "[first_person]\nbone = \"head\"\nturn_body = \"root\"\nturn_body_after = \"LateUpdateBehavior\"\n"
                                         "[first_person.controls]\nsingleton = \"app.C\"\nmethod = \"get_Busy\"\ncontrollers = [\"app.P\"]\n" + fields +
                                         "[[first_person.turn_body_unless]]\nsingleton = \"app.M\"\nmethod = \"get_IsLadder\"\nholds_when = \"true\"\n"
                                         "reason = \"on a ladder\"\n",
                                "test.toml");
        Check(both.firstPerson->controls && both.firstPerson->turnBody == "root" && both.firstPerson->turnBodyUnless.size() == 1,
              "[first_person.controls] goes with turn_body, which draws the body facing the view while it moves, and with turn_body_unless");
        const auto bare = Parse(player + "[first_person]\nbone = \"head\"\n[first_person.controls]\nsingleton = \"app.C\"\nmethod = \"get_Busy\"\n"
                                         "controllers = [\"app.P\"]\n" + fields +
                                         "[[first_person.turn_body_unless]]\nsingleton = \"app.M\"\nmethod = \"get_IsLadder\"\nholds_when = \"true\"\n"
                                         "reason = \"on a ladder\"\n",
                                "test.toml");
        Check(bare.firstPerson->turnBody.empty() && bare.firstPerson->turnBodyUnless.size() == 1,
              "[[first_person.turn_body_unless]] goes with [first_person.controls] alone, whose own turn of the body it holds off");
        Refuses(player + "[first_person]\nbone = \"head\"\ncontrols = 1\n", "[first_person.controls] must be a table");
    }
    {
        const auto fp = Parse(player + "[first_person]\nbone = \"head\"\n", "test.toml");
        Check(fp.firstPerson && fp.firstPerson->bone == "head" && fp.firstPerson->eyeOffsetM == std::array<double, 3>{0, 0.1, 0.1} &&
                  fp.firstPerson->fov == 0 && fp.firstPerson->nearClipM == 0.05 && fp.firstPerson->startOn && fp.firstPerson->hide.empty(),
              "[first_person] defaults: 10 cm up and ahead, the game's fov, 5 cm near clip, on at start, nothing hidden");
        const auto set = Parse(player + "[first_person]\nbone = \"head\"\neye_offset_m = [0.01, 0.05, 0.12]\nfov = 70\n"
                                        "near_clip_m = 0.02\nstart_on = false\nhide = [\"Head\", \"Hair\"]\n",
                               "test.toml");
        Check(set.firstPerson && set.firstPerson->eyeOffsetM == std::array<double, 3>{0.01, 0.05, 0.12} && set.firstPerson->fov == 70 &&
                  set.firstPerson->nearClipM == 0.02 && !set.firstPerson->startOn &&
                  set.firstPerson->hide == std::vector<std::string>{"Head", "Hair"},
              "[first_person] reads every key");
    }
    Refuses(player + "[head]\nneck = \"N\"\nhead = \"H\"\nafter = \"A\"\nsigns = [1, 1, 1]\n", "has no key 'signs'");
    Refuses(player + "[head]\nneck = \"N\"\nhead = \"H\"\nafter = \"A\"\nshadow_child = \"S\"\n", "go together");
    for (const char* path : {"/S", "S/", "A//S", "/"})
        Refuses(player + "[head]\nneck = \"N\"\nhead = \"H\"\nafter = \"A\"\nshadow_child = \"" + path + "\"\nshadow_after = \"B\"\n",
                "separated by single '/'");
    Check(Parse(player + "[head]\nneck = \"N\"\nhead = \"H\"\nafter = \"A\"\nshadow_child = \"A/B/C\"\nshadow_after = \"B\"\n", "test.toml")
                  .head->shadowChild == "A/B/C",
          "[head] shadow_child takes a path through children");
    Refuses(player + "[head]\nneck = \"N\\u00e9\"\nhead = \"H\"\nafter = \"A\"\n", "[head] neck must be printable ASCII");
    Refuses(kGame + "[reticle]\ngui = \"Gui_x\"\nnode = \"n\"\nblock_layers = []\n", "names no layer");
    Refuses(kGame + "[reticle]\ngui = \"Gui_x\"\nnode = 2\nblock_layers = [\"L\"]\n", "node must be a name");
    Refuses(kGame + "[reticle]\ngui = \"Gui_x\"\nnode = \"n\"\nblock_layers = [1]\n", "must be collision layer names");
    Refuses(kGame + "[markers]\ngui = \"Gui_x\"\nnode = 1\n", "[markers] node must be a name");
    Refuses(kGame + "[markers]\ngui = \"Gui_x\"\nnode = \"\"\n", "[markers] node must be a name");
    Refuses(kGame + "[reticle]\ngui = \"Gui_x\"\nnode = \"n\"\nblock_layers = [\"\"]\n", "must be collision layer names");
    Refuses(kGame + "[reticle]\ngui = \"Gui_x\"\nnode = \"n\"\nblock_layers = [\"T\\u00e9rrain\"]\n", "block_layers must be printable ASCII");
    Refuses(kGame + "[markers]\ngui = \"Gui_\\u00e9\"\nnode = \"main\"\n", "[markers] gui must be printable ASCII");
    Refuses(kGame + "[light]\ncomponent = \"Torch\"\n", "[light] needs field");
    Refuses(kGame + "[light]\ncomponent = \"T\"\nfield = \"f\"\nmultiplier = 6\n", "multiplier must be");
    Refuses(kGame + "[light]\ncomponent = \"T\"\nfield = \"f\"\nthen = []\n", "[light] then must be a list of field names");
    Refuses(kGame + "[light]\ncomponent = \"T\"\nfield = \"f\"\nthen = \"g\"\n", "[light] then must be a list of field names");
    Refuses(kGame + "[light]\ncomponent = \"T\"\nfield = \"f\"\nthen = [1]\n", "[light] then must be a list of field names");
    Refuses(kGame + "[light]\ncomponent = \"T\"\nfield = \"f\"\nthen = [\"\"]\n", "[light] then must be a list of field names");
    Check(Parse(kGame + "[light]\ncomponent = \"T\"\nfield = \"f\"\n", "test.toml").light->then.empty(), "[light] then is optional");
    Check(Parse(kGame + "[light]\ncomponent = \"T\"\nfield = \"f\"\nthen = [\"g\", \"h\"]\n", "test.toml").light->then ==
              std::vector<std::string>{"g", "h"},
          "[light] then keeps its fields in order");
    Check(Parse(kGame + "[light]\ncomponent = \"T\"\nfield = \"f\"\nmultiplier = 2\n", "test.toml").light->multiplier == 2.0,
          "[light] multiplier");
    const std::string check = "[[gate]]\nsingleton = \"app.G\"\nmethod = \"get_X\"\n";
    Refuses(kGame + check + "holds_when = \"maybe\"\nreason = \"r\"\n", "holds_when must be");
    Refuses(kGame + check + "holds_when = \"true\"\n", "[[gate]] needs reason");
    Refuses(kGame + "[gate]\nsingleton = \"app.G\"\n", "gate must be a list");
    const std::string field = "[[gate]]\nsingleton = \"app.G\"\nfield = \"_Bits\"\nreason = \"r\"\n";
    Check(Parse(kGame + field, "test.toml").gate[0].holdsWhen == uht::re::profile::GateCheck::HoldsWhen::NotZero, "[[gate]] field holds while not zero");
    Refuses(kGame + field + "method = \"get_X\"\n", "a method or a field, not both");
    Refuses(kGame + "[[gate]]\nsingleton = \"app.G\"\nreason = \"r\"\n", "a method or a field, not both");
    Refuses(kGame + field + "holds_when = \"true\"\n", "takes no holds_when");
    Refuses(kGame + field + "then = [\"get_Y\"]\n", "then follows a method, not a field");
    const std::string method = check + "holds_when = \"true\"\nreason = \"r\"\n";
    Refuses(kGame + method + "then = []\n", "then must be a list of getter names");
    Refuses(kGame + method + "then = [\"get_Y\", 3]\n", "then must be a list of getter names");
    Refuses(kGame + method + "then = \"get_Y\"\n", "then must be a list of getter names");
    Refuses(kGame + method + "then = [\"\"]\n", "then must be a list of getter names");
    Check(Parse(kGame + method + "then = [\"get_Y\", \"get_Z\"]\n", "test.toml").gate[0].then == std::vector<std::string>{"get_Y", "get_Z"},
          "[[gate]] then is read in order");
    Refuses(kGame + "[camera]\ncontroller_types = [\"a\"]\n", "has no key 'camera'");
    Refuses(kGame + "name = ", "at line");
}

// [game] anticheat and [[gate]] pvp: a pvp gate holds unless the list is empty.
void TestPvpGates() {
    const std::string gates =
        "[[gate]]\nsingleton = \"app.Net\"\nmethod = \"get_IsVersus\"\nholds_when = \"true\"\nreason = \"versus\"\npvp = true\n"
        "[[gate]]\nsingleton = \"app.Gui\"\nmethod = \"get_Menu\"\nholds_when = \"true\"\nreason = \"menu\"\n";
    const auto none = Parse(kGame + "anticheat = []\n" + gates, "test.toml");
    Check(none.anticheat && none.anticheat->empty() && none.gate.size() == 1 && none.gate[0].reason == "menu",
          "anticheat = [] takes the pvp gate out");
    const auto missing = Parse(kGame + gates, "test.toml");
    Check(!missing.anticheat && missing.gate.size() == 2 && missing.gate[0].pvp && !missing.gate[1].pvp,
          "no anticheat key keeps the pvp gate");
    const auto eac = Parse(kGame + "anticheat = [\"eac\"]\n" + gates, "test.toml");
    Check(eac.anticheat && *eac.anticheat == std::vector<std::string>{"eac"} && eac.gate.size() == 2,
          "anticheat = [\"eac\"] keeps it");
    Refuses(kGame + "[[gate]]\nsingleton = \"app.Net\"\nmethod = \"get_IsVersus\"\nholds_when = \"true\"\nreason = \"versus\"\npvp = true\ncutscene = true\n",
            "is not marked cutscene too");
    Refuses(kGame + "[[gate]]\nsingleton = \"app.Talk\"\nmethod = \"get_IsTalking\"\nholds_when = \"true\"\nreason = \"talking\"\nconversation = true\n",
            "so it is marked cutscene too");
    Check(Parse(kGame + "[[gate]]\nsingleton = \"app.Talk\"\nmethod = \"get_IsTalking\"\nholds_when = \"true\"\nreason = \"talking\"\ncutscene = true\nconversation = true\n",
                "test.toml")
              .gate[0]
              .conversation,
          "a gate marked cutscene and conversation reads both");
    Refuses(kGame + "anticheat = [\"warden\"]\n", "is not one of");
    Refuses(kGame + "anticheat = [\"vac\", \"vac\"]\n", "twice");
    Refuses(kGame + "anticheat = [2]\n", "anticheat must be a list of names");
    Parse(kGame + "crosshair = \"none: the game draws no crosshair\"\n", "test.toml");
    Refuses(kGame + "crosshair = \"centre\"\n", "[game] crosshair must be");
    Parse(kGame + "culling = \"unproven: nobody has looked\"\n", "test.toml");
    Refuses(kGame + "culling = \"fine\"\n", "[game] culling must be");
    Parse(kGame + "weapon = \"none: third person\"\n", "test.toml");
    Refuses(kGame + "weapon = \"drifts\"\n", "[game] weapon must be");
    Parse(kGame + "prerelease = \"the gun swings\"\n", "test.toml");
    Refuses(kGame + "prerelease = \" \"\n", "[game] prerelease must say");
    Refuses(kGame + "prerelease = \"\"\n", "[game] prerelease must say");
    Refuses(kGame + "prerelease = true\n", "[game] prerelease must say");
    Refuses(kGame + "[[gate]]\nsingleton = \"app.G\"\nfield = \"_B\"\nreason = \"r\"\npvp = 1\n", "pvp must be true or false");
}

void TestResidentEvil2() {
    const auto p = uht::re::profile::Load(UHT_RE_PROFILES, L"re2.exe");
    using When = uht::re::profile::GateCheck::HoldsWhen;
    Check(p.name == "Resident Evil 2" && p.exes == std::vector<std::string>{"re2.exe"}, "re2: [game]");
    Check(p.gate.size() == 5 && p.gate[0].singleton == "app.ropeway.PlayerManager" && p.gate[0].holdsWhen == When::Null &&
              p.gate[1].then == std::vector<std::string>{"get_IsEvent"} && p.gate[3].method == "get_IsGuiOpen" &&
              p.gate[4].then == std::vector<std::string>{"get_IsDead"},
          "re2: [[gate]]");
    Check(p.player && p.player->component == "app.ropeway.camera.PlayerCameraPositionSetting" && !p.player->object, "re2: [player]");
    Check(p.ads && p.ads->check && p.ads->check->then == std::vector<std::string>{"get_IsHold"}, "re2: [ads]");
    Check(p.reticle && p.reticle->gui == "GUI_Reticle" && p.reticle->node == "main", "re2: [reticle]");
    Check(p.reticle && p.reticle->beside == std::vector<std::string>{"GUI_RemainingBullet"}, "re2: the ammo count moves beside the reticle");
    Check(p.reticle && p.reticle->castFilters.size() == 2 && p.reticle->castFilters[0].layer == "Bullet" &&
              p.reticle->castFilters[0].mask == 0xA && p.reticle->castFilters[1].layer == "Attack" && p.reticle->castFilters[1].mask == 2 &&
              p.reticle->blockLayers == std::vector<std::string>{"Terrain", "Press", "Effect", "Damage"},
          "re2: the aim is cast as the game's bullet, at walls and at enemies' Damage colliders, and not at the AimTarget volumes no bullet stops on");
    Check(p.reticle && p.reticle->fire && p.reticle->fire->from == std::vector<std::string>{"get_Equipment", "get_EquipWeapon"} &&
              p.reticle->fire->gun == "app.ropeway.implement.Gun" && p.reticle->fire->matrix == "getFireMatrix",
          "re2: [reticle.fire] reads the equipped gun's fire matrix");
    Check(p.reticle && p.reticle->fire && p.reticle->fire->forward == 1.f, "re2: the shot goes along the fire matrix's row 2");
    Check(p.reticle && p.reticle->fire && p.reticle->fire->cameraShot == "Camera", "re2: in first person the shot starts on the view's line");
    Check(p.markers && p.markers->gui.empty() &&
              p.markers->through == std::vector<std::string>{"app.ropeway.gui.FloatIconBehavior.transformWorldToScreen"},
          "re2: [markers] hands the float icons' projection the point the drawn view sees");
    {
        const auto& cam = p.markers->camera;
        Check(cam && cam->singleton == "app.ropeway.camera.CameraSystem" && cam->method == "get_MainCameraStatus" &&
                  p.markers->cameraMatrix == "<WorldMatrix>k__BackingField",
              "re2: the icons are projected from the main camera's status, not from the eye");
    }
    Check(p.head && p.head->copiesComponent == "app.ropeway.survivor.player.PlayerCondition" && p.head->copiesFields.size() == 2 &&
              p.head->copiesFields[0] == std::vector<std::string>{"<CostumeChanger>k__BackingField", "<Face>k__BackingField"} &&
              p.head->copiesFields[1] == std::vector<std::string>{"<CostumeChanger>k__BackingField", "<Hair>k__BackingField"},
          "re2: [head] turns the face and hair the costume changer holds");
    Check(p.light && p.light->component == "PlayerCondition" && p.light->field == "<FlashLight>k__BackingField" &&
              p.light->then == std::vector<std::string>{"@app.ropeway.FlashLight", "<IESLight>k__BackingField"} &&
              p.light->also == std::vector<std::vector<std::string>>{{"<FlashLight>k__BackingField", "@app.ropeway.FlashLight",
                                                                      "<LightShaft>k__BackingField"}},
          "re2: [light] reaches the IES light on the flashlight, not the torch model, and turns the light shaft with it");
    Check(p.light && p.light->arm && p.light->arm->joints == std::vector<std::string>{"l_arm_humerus", "l_arm_radius", "l_arm_wrist"} &&
              p.light->arm->after == "LateUpdateBehavior",
          "re2: [light.arm] turns Leon's left arm, the one holding the torch");
    Check(p.head && p.head->neck == "neck_0" && p.head->head == "head", "re2: [head]");
    using Path = std::vector<std::string>;
    Check(p.firstPerson && p.firstPerson->bone == "head" && p.firstPerson->hide.empty() &&
              p.firstPerson->hideComponent == "app.ropeway.survivor.player.PlayerCondition" &&
              p.firstPerson->hideFields == std::vector<Path>{Path{"<CostumeChanger>k__BackingField", "<Face>k__BackingField"},
                                                             Path{"<CostumeChanger>k__BackingField", "<Hair>k__BackingField"}},
          "re2: [first_person] hides the face and hair the costume changer holds");
    Check(p.firstPerson->turnBody == "root" && p.firstPerson->turnBodyAfter == "LateUpdateBehavior" && p.firstPerson->turnBodyUnless.empty(),
          "re2: [first_person] draws the body facing the view from root, held off by the controls' own checks alone");
    {
        const auto& k = p.firstPerson->controls;
        Check(k && k->controller.singleton == "app.ropeway.camera.CameraSystem" && k->controller.method == "get_BusyCameraController" &&
                  k->controller.then.empty() && k->controller.holdsWhen == uht::re::profile::GateCheck::HoldsWhen::Null &&
                  k->controllers == std::vector<std::string>{"app.ropeway.camera.PlayerCameraController",
                                                             "app.ropeway.camera.PlayerSightCameraController"} &&
                  k->yaw == "<Yaw>k__BackingField" && k->pitch == "<Pitch>k__BackingField" &&
                  k->positions == std::vector<std::string>{"<CameraObjectPosition>k__BackingField", "<CameraPosition>k__BackingField"} &&
                  k->rotations == std::vector<std::string>{"<CameraRotation>k__BackingField", "<CameraObjectRotation>k__BackingField"} &&
                  k->controllable == "<IsControllable>k__BackingField" && k->main == "MainCameraController" &&
                  k->mainPositions == k->positions &&
                  k->mainRotations == std::vector<std::string>{"<CameraObjectRotation>k__BackingField", "<CameraRotation>k__BackingField"} &&
                  k->switching == "get_SwitchingCamera" && k->heldComponent == "app.ropeway.JackDominator" && k->heldMethod == "get_Jacked",
              "re2: [first_person.controls] turns the player and sight cameras and the main camera with the mouse and leaves a grabbed body "
              "to the game");
    }
}

void TestResidentEvil3() {
    const auto p = uht::re::profile::Load(UHT_RE_PROFILES, L"re3.exe");
    using When = uht::re::profile::GateCheck::HoldsWhen;
    Check(p.name == "Resident Evil 3" && p.exes == std::vector<std::string>{"re3.exe"}, "re3: [game]");
    Check(p.gate.size() == 5 && p.gate[0].singleton == "offline.PlayerManager" && p.gate[0].holdsWhen == When::Null &&
              p.gate[1].then == std::vector<std::string>{"get_IsEvent"} && p.gate[2].method == "get_IsOpenPause" &&
              p.gate[3].method == "get_IsGuiOpen" && p.gate[4].then == std::vector<std::string>{"get_IsDead"},
          "re3: [[gate]]");
    Check(p.player && p.player->component == "offline.camera.PlayerCameraPositionSetting" && p.player->object &&
              p.player->object->singleton == "offline.PlayerManager" && p.player->object->method == "get_CurrentPlayer",
          "re3: [player]");
    Check(p.ads && p.ads->check && p.ads->check->singleton == "offline.camera.CameraSystem" &&
              p.ads->check->method == "get_IsHoldWeaponCamera",
          "re3: [ads]");
    Check(p.reticle && p.reticle->gui == "GUI_Reticle" && p.reticle->node == "main", "re3: [reticle]");
    Check(p.reticle && p.reticle->beside == std::vector<std::string>{"GUI_RemainingBullet"}, "re3: the ammo count moves beside the reticle");
    Check(p.markers && p.markers->gui.empty() &&
              p.markers->through == std::vector<std::string>{"offline.gui.FloatIconBehavior.transformWorldToScreen"},
          "re3: [markers] hands the float icons' projection the point the drawn view sees");
    {
        const auto& cam = p.markers->camera;
        Check(cam && cam->singleton == "offline.camera.CameraSystem" && cam->method == "get_MainCameraStatus" &&
                  p.markers->cameraMatrix == "<WorldMatrix>k__BackingField",
              "re3: the icons are projected from the main camera's status, not from the eye");
    }
    Check(p.reticle && p.reticle->castFilters.size() == 2 && p.reticle->castFilters[0].layer == "Bullet" &&
              p.reticle->castFilters[0].mask == 0xA && p.reticle->castFilters[1].layer == "Attack" && p.reticle->castFilters[1].mask == 2 &&
              p.reticle->blockLayers == std::vector<std::string>{"Terrain", "Press", "Effect", "Damage"},
          "re3: the aim is cast as the game casts its bullets, which go past the walls that only stop the player and the AimTarget volumes round enemies");
    Check(p.reticle && p.reticle->fire && p.reticle->fire->gun == "offline.implement.Gun" && p.reticle->fire->matrix == "getFireMatrix" &&
              p.reticle->fire->forward == 1.f,
          "re3: [reticle.fire] reads the equipped gun's fire matrix as Resident Evil 2 does");
    Check(p.reticle && p.reticle->fire && p.reticle->fire->cameraShot == "Camera", "re3: in first person the shot starts on the view's line");
    Check(p.light && p.light->component == "PlayerCondition" && p.light->field == "<FlashLight>k__BackingField" &&
              p.light->then == std::vector<std::string>{"@offline.FlashLight", "<IESLight>k__BackingField"} &&
              p.light->also == std::vector<std::vector<std::string>>{{"<FlashLight>k__BackingField", "@offline.FlashLight",
                                                                      "<LightShaft>k__BackingField"}},
          "re3: [light] reaches the IES light on the flashlight, not the flashlight's GameObject, and turns the light shaft with it");
    Check(p.head && p.head->neck == "neck_0" && p.head->head == "head" && p.head->copiesUnderRoot, "re3: [head] turns Body, Face and Hair too");
    using Path = std::vector<std::string>;
    Check(p.firstPerson && p.firstPerson->bone == "head" && p.firstPerson->hide.empty() &&
              p.firstPerson->hideComponent == "offline.survivor.player.PlayerCondition" &&
              p.firstPerson->hideFields == std::vector<Path>{Path{"<CostumeChanger>k__BackingField", "<Face>k__BackingField"},
                                                             Path{"<CostumeChanger>k__BackingField", "<Hair>k__BackingField"}},
          "re3: [first_person] hides the face and hair the costume changer holds");
    {
        const auto& unless = p.firstPerson->turnBodyUnless;
        Check(p.firstPerson->turnBody == "root" && p.firstPerson->turnBodyAfter == "LateUpdateBehavior" && unless.size() == 2 &&
                  unless[0].singleton == "offline.PlayerManager" && unless[0].method == "get_CurrentPlayerCondition" &&
                  unless[0].then == std::vector<std::string>{"get_IsDodge"} && unless[1].then == std::vector<std::string>{"get_IsPunch"} &&
                  unless[1].holdsWhen == uht::re::profile::GateCheck::HoldsWhen::True,
              "re3: [first_person] draws the body facing the view from root, but not through a dodge or a punch");
    }
    {
        using Names = std::vector<std::string>;
        const auto& k = p.firstPerson->controls;
        Check(k && k->controller.singleton == "offline.camera.CameraSystem" && k->controller.method == "get_BusyCameraController" &&
                  k->controller.then.empty() &&
                  k->controllers == Names{"offline.camera.PlayerCameraController", "offline.camera.PlayerSightCameraController"} &&
                  k->yaw == "<Yaw>k__BackingField" && k->pitch == "<Pitch>k__BackingField" &&
                  k->positions == Names{"<CameraObjectPosition>k__BackingField", "<CameraPosition>k__BackingField",
                                        "<CameraDampingCameraPosition>k__BackingField"} &&
                  k->rotations == Names{"<CameraRotation>k__BackingField", "<CameraObjectRotation>k__BackingField"} &&
                  k->controllable == "<IsControllable>k__BackingField" && k->main == "MainCameraController" &&
                  k->mainPositions == k->positions &&
                  k->mainRotations == Names{"<CameraObjectRotation>k__BackingField", "<CameraRotation>k__BackingField"} &&
                  k->switching == "get_SwitchingCamera" && k->heldComponent == "offline.JackDominator" && k->heldMethod == "get_Jacked",
              "re3: [first_person.controls] turns the player and sight cameras and the main camera with the mouse and leaves a grabbed body "
              "to the game");
    }
}

void TestResidentEvil7() {
    const auto p = uht::re::profile::Load(UHT_RE_PROFILES, L"re7.exe");
    using When = uht::re::profile::GateCheck::HoldsWhen;
    Check(p.name == "Resident Evil 7 biohazard" && p.exes == std::vector<std::string>{"re7.exe"}, "re7: [game]");
    Check(p.gate.size() == 8 && p.gate[0].singleton == "app.GameManager" && p.gate[0].method == "getPlayer" &&
              p.gate[0].holdsWhen == When::Null && p.gate[5].singleton == "app.PlayerStatus" && p.gate[5].method == "get_IsDead" &&
              p.gate[7].method == "get_playerCamera" && p.gate[7].then == std::vector<std::string>{"get_IsControlledByAnimation"} &&
              p.gate[7].holdsWhen == When::True,
          "re7: [[gate]]");
    Check(p.player && p.player->component == "app.MovementController" && p.player->object &&
              p.player->object->singleton == "app.GameManager" && p.player->object->method == "getPlayer" &&
              p.player->object->then.empty(),
          "re7: [player]");
    Check(p.ads && p.ads->check && p.ads->check->singleton == "app.CameraManager" && p.ads->check->method == "get_playerCamera" &&
              p.ads->check->then == std::vector<std::string>{"get_isGunAim"},
          "re7: [ads]");
    Check(p.reticle && p.reticle->gui == "ReticleGUI" && p.reticle->node == "main", "re7: [reticle]");
    Check(p.light && p.light->component == "PlayerHandLight" && p.light->field == "HandLightPowerController" &&
              p.light->then == std::vector<std::string>{"_Light"},
          "re7: [light]");
    Check(p.head && p.head->neck == "Neck" && p.head->head == "Head" && p.head->shadowChild == "ShadowBody/ShadowHead" &&
              p.head->shadowAfter == "LateUpdateBehavior",
          "re7: [head]");
    Check(p.markers && p.markers->gui.empty() && p.markers->through == std::vector<std::string>{"app.UIWorldPosAttach.getUiPos"} &&
              !p.markers->camera && p.markers->drawnViewFor.empty(),
          "re7: [markers] hands the interact markers' projection the point the drawn view sees");
    Check(!p.firstPerson, "re7: first person by the game itself, no [first_person]");
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "profile_tests.prerelease.inc"
#endif

void RunProfileTests() {
    TestPvpGates();
    TestRequiem();
    TestPlayerObject();
    TestNotNullGate();
    TestReticleByComponent();
    TestReticlePanels();
    TestReticleBeside();
    TestReticleCastFilters();
    TestStereo();
    TestReticleFire();
    TestControlledFirstPersonAimsFromTheGun();
    TestMarkersThrough();
    TestMarkersDrawnView();
    TestMarkersCamera();
    TestOtherThanGate();
    TestAskedGate();
    TestFirstPersonTurnBody();
    TestTurnBodyUnless();
    TestFirstPersonHideFields();
    TestHeadCopies();
    TestLightComponentStep();
    TestLightArm();
    TestEngineDefaults();
    TestGameOnly();
    TestRefusals();
    TestResidentEvil2();
    TestResidentEvil3();
    TestResidentEvil7();
#ifdef UHT_PRERELEASE_PROFILES_DIR
    PrereleaseTests();
#endif
}
