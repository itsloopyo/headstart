// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Bugbear backend without a game: the frame conversion against the fleet
// mods' own pose maths, the shipped profiles, discovery on synthetic images
// (discovery_fixture.h) laid out every which way and broken one piece at a
// time, and, for every exe named in BUGBEAR_GAME_EXES (semicolon separated),
// discovery on the installed game mapped as the loader maps it, compared value
// for value on a build it has been checked against.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <cameraunlock/math/quat4.h>
#include <cameraunlock/math/vec3.h>

#include "camera_frame.h"
#include "discovery.h"
#include "discovery_fixture.h"
#include "pose.h"
#include "profile.h"
#include "rig_turn.h"
#include "test_support.h"

namespace head_bones = ::cameraunlock::camera::head_bones;

using namespace uht::bugbear;
using bb_test::Check;

namespace {

// ---- the fleet mods' maths, as the oracle --------------------------------

// wreckfest-headtracking src/camera_transform.cpp ApplyHeadPose, the same
// maths (and identical in wreckfest-2-headtracking): the signs were settled
// in a running game on 2026-09-01.
void OracleApplyHeadPose(float transform[16], const uht::pose::HeadPose& pose) {
    using cameraunlock::math::Quat4;
    using cameraunlock::math::Vec3;
    float clean[16];
    std::memcpy(clean, transform, sizeof(clean));
    const Quat4 q = Quat4::FromYawPitchRoll(pose.yaw, -pose.pitch, pose.roll);
    const Vec3 basis[3] = {Vec3(1, 0, 0), Vec3(0, 1, 0), Vec3(0, 0, 1)};
    for (int r = 0; r < 3; ++r) {
        const Vec3 w = q.Rotate(basis[r]);
        for (int c = 0; c < 4; ++c) transform[r * 4 + c] = w.x * clean[0 * 4 + c] + w.y * clean[1 * 4 + c] + w.z * clean[2 * 4 + c];
    }
    for (int c = 0; c < 4; ++c) transform[12 + c] = clean[12 + c];
    const float dx = -pose.x, dy = pose.y, dz = -pose.z;
    for (int c = 0; c < 3; ++c) transform[12 + c] += dx * clean[c] + dy * clean[4 + c] + dz * clean[8 + c];
}

// The backend's path: into the shared frame, the shared pose maths with yaw on
// the camera and the lean along the full view, and back.
void BackendApplyHeadPose(float transform[16], const uht::pose::HeadPose& pose) {
    const SharedView clean = FromTransform(transform);
    SharedView v = clean;
    v.rotation = uht::pose::ApplyRotation(clean.rotation, pose, false);
    const uht::Vec3 off = uht::pose::PositionOffset(clean.rotation, pose, false);
    v.location = {clean.location.x + off.x, clean.location.y + off.y, clean.location.z + off.z};
    ToTransform(v, transform);
}

// A camera-to-world transform with the basis of `q` applied to the identity
// axes, at a position in metres.
void Basis(const cameraunlock::math::Quat4& q, float px, float py, float pz, float m[16]) {
    using cameraunlock::math::Vec3;
    const Vec3 axes[3] = {q.Rotate(Vec3(1, 0, 0)), q.Rotate(Vec3(0, 1, 0)), q.Rotate(Vec3(0, 0, 1))};
    for (int r = 0; r < 3; ++r) {
        m[r * 4 + 0] = axes[r].x, m[r * 4 + 1] = axes[r].y, m[r * 4 + 2] = axes[r].z, m[r * 4 + 3] = 0;
    }
    m[12] = px, m[13] = py, m[14] = pz, m[15] = 1;
}

float MaxDiff(const float a[16], const float b[16]) {
    float d = 0;
    for (int i = 0; i < 16; ++i) d = std::fmax(d, std::fabs(a[i] - b[i]));
    return d;
}

struct NamedBasis {
    const char* name;
    float m[16];
};

std::vector<NamedBasis> Bases() {
    using cameraunlock::math::Quat4;
    std::vector<NamedBasis> out;
    // A real in-race transform (wreckfest-2-headtracking's notes, "Camera basis, measured live").
    NamedBasis live{"the basis measured in a race", {0.4174f, 0.0000f, -0.9087f, 0, 0.4577f, 0.8639f, 0.2102f, 0,
                                                       0.7850f, -0.5037f, 0.3606f, 0, 812.5f, 31.25f, -406.0f, 1}};
    out.push_back(live);
    const struct {
        const char* name;
        float yaw, pitch, roll;
    } cases[] = {{"level, facing +Z", 0, 0, 0},       {"banked 40 degrees", 25, 5, 40},
                 {"upside down", 120, 10, 180},       {"nose 80 degrees down", -60, 80, 0},
                 {"rolled and pitched up", 200, -35, -70}};
    for (const auto& c : cases) {
        NamedBasis b{c.name, {}};
        Basis(Quat4::FromYawPitchRoll(c.yaw, c.pitch, c.roll), 10.0f, -3.5f, 250.0f, b.m);
        out.push_back(b);
    }
    return out;
}

void FrameRoundTrip() {
    std::printf("The camera transform survives the trip through the shared frame\n");
    for (const NamedBasis& b : Bases()) {
        float m[16];
        std::memcpy(m, b.m, sizeof(m));
        ToTransform(FromTransform(m), m);
        // The measured basis is printed to four places, so it is orthonormal
        // only to about 1e-4 and comes back squared up by that much.
        const float tolerance = b.m[12] == 812.5f ? 1e-4f : 1e-5f;
        char what[160];
        std::snprintf(what, sizeof(what), "%s comes back within %.0g (max diff %.2g)", b.name, tolerance, MaxDiff(m, b.m));
        Check(MaxDiff(m, b.m) < tolerance, what);
    }
}

void PoseMatchesFleetMods() {
    std::printf("The head pose moves the camera as the Wreckfest mods do\n");
    const struct {
        const char* name;
        uht::pose::HeadPose pose;
    } poses[] = {
        {"yaw 30", {30, 0, 0, 0, 0, 0}},
        {"pitch 20", {0, 20, 0, 0, 0, 0}},
        {"roll 15", {0, 0, 15, 0, 0, 0}},
        {"lean right 10 cm", {0, 0, 0, 0.10f, 0, 0}},
        {"rise 5 cm", {0, 0, 0, 0, 0.05f, 0}},
        {"lean forward 20 cm", {0, 0, 0, 0, 0, -0.20f}},
        {"everything at once", {-40, 12, -8, -0.07f, 0.03f, -0.15f}},
    };
    for (const NamedBasis& b : Bases()) {
        for (const auto& p : poses) {
            float want[16], got[16];
            std::memcpy(want, b.m, sizeof(want));
            std::memcpy(got, b.m, sizeof(got));
            OracleApplyHeadPose(want, p.pose);
            BackendApplyHeadPose(got, p.pose);
            char what[200];
            std::snprintf(what, sizeof(what), "%s, %s (max diff %.2g)", b.name, p.name, MaxDiff(got, want));
            Check(MaxDiff(got, want) < 1e-4f, what);
        }
    }
}

// ---- profiles --------------------------------------------------------------

std::string ReadText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

profile::Profile Shipped(const char* file) {
    return profile::Parse(ReadText(std::string(UHT_BUGBEAR_PROFILES_DIR) + "/" + file), file);
}

void ShippedProfiles() {
    std::printf("The shipped profiles\n");
    const profile::Profile wf2 = Shipped("Wreckfest2.toml");
    Check(wf2.exes.size() == 1 && wf2.exes[0] == "Wreckfest2.exe", "Wreckfest 2 is for Wreckfest2.exe");
    Check(wf2.worldSpaceYaw == false && !wf2.position.horizon && !wf2.zoom.enabled, "with yaw and lean on the car's own axes and no zoom");
    Check(wf2.gameplayCameras.size() == 5 && wf2.menuCameras.size() == 2, "five race cameras and two menu cameras");
    Check(wf2.recipes.size() == 2, "both values by recipe");
    Check(!wf2.heldCameras, "its view manager building its cameras in place");
    Check(wf2.gates.size() == 1 && wf2.gates[0].path == "race_running", "one gate, on the race running");
    Check(wf2.head && wf2.head->driver == "BGAME::Driver" && wf2.head->neck == "bone_neck" && wf2.head->head == "bone_head",
          "the driver's head, through BGAME::Driver and the bone_neck and bone_head names");
    Check(wf2.head && wf2.head->forward == profile::Head::Axis{1, 1} && wf2.head->right == profile::Head::Axis{0, -1} &&
              wf2.head->up == profile::Head::Axis{2, 1},
          "in a rig with forward +y, right -x and up +z");

    const profile::Profile wf1 = Shipped("Wreckfest.toml");
    Check(wf1.recipes.size() == 4, "Wreckfest finds all four values by recipe");
    Check(wf1.heldCameras, "its view manager holding its cameras by pointer");
    Check(wf1.recipes.count("race_session") && wf1.recipes.at("race_session").kind == profile::Recipe::Kind::TeardownFlag &&
              wf1.recipes.at("race_session").assertion == "c->bgIsRaceStarted()",
          "the race session byte, beside the started flag its assert names");
    Check(wf1.gates.size() == 3 && wf1.gates[0].path == "race_session" && wf1.gates[0].kind == profile::Gate::Kind::WhileFalse &&
              wf1.gates[0].unreadable == profile::Gate::Unreadable::Block,
          "and a race session gate that holds the pose off where it does not read");
    Check(wf1.pausedGate && wf1.recipes.count("paused") && wf1.recipes.at("paused").kind == profile::Recipe::Kind::PauseEvents &&
              wf1.recipes.at("paused").events == std::vector<std::string>{"PAUSE_ALL", "RESUME_ALL"},
          "the pause byte, through the function naming PAUSE_ALL and RESUME_ALL");
    Check(wf1.pausedPassesUnread && Shipped("Wreckfest2.toml").pausedPassesUnread,
          "and in both games a pause that does not read is not a pause, as in their fleet mods");
    Check(wf1.recipes.count("front_end") && wf1.recipes.at("front_end").kind == profile::Recipe::Kind::EventFlag &&
              wf1.recipes.at("front_end").event == 0x082B3A63,
          "and found by the case for its event on any build");
    Check(!wf1.recipes.count("car_count"), "and no car count, which cannot tell a race with no opponents from the menus");
    Check(wf1.gates.size() == 3 && wf1.gates[1].path == "front_end" && wf1.gates[1].kind == profile::Gate::Kind::WhileTrue &&
              wf1.gates[1].unreadable == profile::Gate::Unreadable::Pass,
          "and a front end gate, off on the results after a race, that stands aside where it does not read");
    const std::vector<std::string> inEvent = {"PRERACE_STATE", "RACE_STATE", "RESPAWN_STATE"};
    Check(wf1.recipes.count("flow_state") && wf1.recipes.at("flow_state").kind == profile::Recipe::Kind::MachineState &&
              wf1.recipes.at("flow_state").machine == "data/machine/gameflow.mchc" && wf1.recipes.at("flow_state").states == inEvent,
          "and the game flow machine's state, found by its registration and dispatch, truthy in the states an event is driven in");
    Check(wf1.gates.size() == 3 && wf1.gates[2].path == "flow_state" && wf1.gates[2].kind == profile::Gate::Kind::WhileFalse &&
              wf1.gates[2].unreadable == profile::Gate::Unreadable::Pass,
          "and a gate on it, off outside those states, that stands aside where it does not read");
}

void RejectsProfile(const char* title, const std::string& text, const std::string& expect) {
    std::printf("%s\n", title);
    try {
        profile::Parse(text, "test.toml");
        Check(false, "the profile is refused");
    } catch (const std::runtime_error& e) {
        std::printf("  error: %s\n", e.what());
        Check(std::string(e.what()) == "profile test.toml: " + expect, "with an error naming what is wrong");
    }
}

const char* kMinimal = R"(schema = 1
[game]
name = "Test"
exe = "Test.exe"
engine = "bugbear"
[view]
cameras = ["ns::Cam"]
[zoom]
enabled = false
[collision]
enabled = false
[gates]
paused = false
)";

void ProfileRefusals() {
    Check([] {
        std::printf("A minimal profile\n");
        return profile::Parse(kMinimal, "test.toml").gameplayCameras.size() == 1;
    }(), "parses");
    RejectsProfile("Zoom left on", std::string(kMinimal).replace(std::string(kMinimal).find("[zoom]\nenabled = false"), 22, ""),
                   "Bugbear reads no FOV yet: set [zoom] enabled = false");
    RejectsProfile("Collision left at its default",
                   std::string(kMinimal).replace(std::string(kMinimal).find("[collision]\nenabled = false"), 27, ""),
                   "Bugbear has no lean collision yet: set [collision] enabled = false");
    RejectsProfile("A key the backend does not know", std::string(kMinimal) + "[position]\nbasis = \"view\"\nlevel = 1\n",
                   "[position] has no key 'level'");
    RejectsProfile("A gate on a value nothing finds",
                   std::string(kMinimal) + "[[gate]]\nkind = \"while_false\"\npath = \"race\"\nreason = \"r\"\n",
                   "value 'race' has no recipe in [values]");
    Check(!profile::Parse(kMinimal, "minimal").pausedPassesUnread, "a pause gate holds where it does not read unless the profile says pass");
    RejectsProfile("A pause gate's unreadable that is neither block nor pass", std::string(kMinimal) + "paused_unreadable = \"maybe\"\n",
                   "[gates] paused_unreadable must be block or pass, not maybe");
    RejectsProfile("The pause gate with no paused value", std::string(kMinimal).replace(std::string(kMinimal).find("paused = false"), 14, "paused = true"),
                   "value 'paused' has no recipe in [values]");
    RejectsProfile("A class name with an empty part", std::string(kMinimal).replace(std::string(kMinimal).find("ns::Cam"), 7, "ns::"),
                   "[view] cameras: class name 'ns::' has an empty part");
    RejectsProfile("Another engine's profile", std::string(kMinimal).replace(std::string(kMinimal).find("\"bugbear\""), 9, "\"unreal\""),
                   "[game] engine is unreal, and this is the bugbear backend");
    RejectsProfile("A light to follow the head", std::string(kMinimal) + "[[follow]]\ncomponent = \"lamp\"\n",
                   "Bugbear has no [[follow]] yet");
    RejectsProfile("Aiming down sights", std::string(kMinimal) + "[ads]\naiming = \"aim\"\n", "Bugbear has no [ads] yet");
    RejectsProfile("A class gate", std::string(kMinimal) + "[[gate]]\nkind = \"class\"\npath = \"a.b\"\nforbid = [\"X\"]\n",
                   "class and view_near gates read a game object, and Bugbear gates read values");
    RejectsProfile("A per-build pin row", std::string(kMinimal) + "[[build]]\nname = \"b\"\n", "the file has no key 'build'");
    RejectsProfile("An event flag with no event", std::string(kMinimal) + "[values.n]\nrecipe = \"event_flag\"\n",
                   "[values.n] needs event as a number from 0 to 0xFFFFFFFF");
    RejectsProfile("A context getter with no assert", std::string(kMinimal) + "[values.n]\nrecipe = \"context_getter\"\n",
                   "[values.n] needs assert as a string");
    RejectsProfile("A teardown flag with no assert", std::string(kMinimal) + "[values.n]\nrecipe = \"teardown_flag\"\n",
                   "[values.n] needs assert as a string");
    RejectsProfile("A recipe the backend does not know", std::string(kMinimal) + "[values.n]\nrecipe = \"pinned\"\n",
                   "[values.n] recipe 'pinned' is not countdown_phase, pause_events, context_getter, teardown_flag, event_flag or "
                   "machine_state");
    RejectsProfile("A machine state with no machine",
                   std::string(kMinimal) + "[values.n]\nrecipe = \"machine_state\"\nstates = [\"A\"]\n",
                   "[values.n] needs machine as a string");
    RejectsProfile("A machine state with no states",
                   std::string(kMinimal) + "[values.n]\nrecipe = \"machine_state\"\nmachine = \"m.mchc\"\nstates = []\n",
                   "[values.n] states names no state");
    const std::string head = "[head]\ndriver = \"ns::Driver\"\nneck = \"n\"\nhead = \"h\"\n";
    Check([&] {
        std::printf("A head in a rig with forward +y, right -x and up +z\n");
        const profile::Profile p =
            profile::Parse(std::string(kMinimal) + head + "forward = \"+y\"\nright = \"-x\"\nup = \"+z\"\n", "test.toml");
        return p.head && p.head->right == profile::Head::Axis{0, -1};
    }(), "parses");
    RejectsProfile("A head in a mirrored rig", std::string(kMinimal) + head + "forward = \"+y\"\nright = \"+x\"\nup = \"+z\"\n",
                   "[head] forward, right and up make a mirrored frame, which a rotation cannot be carried into");
    RejectsProfile("A head with one axis twice", std::string(kMinimal) + head + "forward = \"+y\"\nright = \"-y\"\nup = \"+z\"\n",
                   "[head] forward, right and up must be three different axes");
    RejectsProfile("A head axis with no sign", std::string(kMinimal) + head + "forward = \"y\"\nright = \"-x\"\nup = \"+z\"\n",
                   "[head] forward 'y' is not a signed rig axis such as +y or -x");
    RejectsProfile("A head with no driver class",
                   std::string(kMinimal) + "[head]\nneck = \"n\"\nhead = \"h\"\nforward = \"+y\"\nright = \"-x\"\nup = \"+z\"\n",
                   "[head] needs driver as a string");
    RejectsProfile("A value with a key its recipe does not take",
                   std::string(kMinimal).replace(std::string(kMinimal).find("paused = false"), 14, "paused = true") +
                       "[values.paused]\nrecipe = \"pause_events\"\nevents = [\"a\", \"b\"]\nsingleton = \"x::Y\"\n",
                   "[values.paused] has no key 'singleton'");
}

// ---- discovery on synthetic images -----------------------------------------

using bb_fixture::Faults;
using bb_fixture::Fixture;
using bb_fixture::Layout;

const profile::Profile& Wf2() {
    static const profile::Profile p = Shipped("Wreckfest2.toml");
    return p;
}

// Wreckfest 2's profile, saying its view manager holds its cameras.
const profile::Profile& Wf2Held() {
    static const profile::Profile p = [] {
        profile::Profile held = Wf2();
        held.heldCameras = true;
        return held;
    }();
    return p;
}

// The profile that expects the layout's view manager.
const profile::Profile& For(const Layout& layout) { return layout.held ? Wf2Held() : Wf2(); }

Resolution ResolveFixture(const Fixture& fx, const profile::Profile& prof) {
    return Resolve({fx.image.data(), fx.image.size(), fx.PointerBase()}, prof);
}

void CheckResolved(const Resolved& got, const Fixture& fx, bool withPause) {
    Check(got.pipeline == fx.expected, "the camera pipeline is the one laid out");
    Check(got.vtables == fx.vtables, "every camera class resolves to its vtable");
    Check(got.values.count("race_running") && got.values.at("race_running") == fx.raceRunning, "race_running reads the race phase");
    if (withPause) Check(got.values.count("paused") && got.values.at("paused") == fx.paused, "paused reads the pause byte");
    else Check(!got.values.count("paused"), "paused is left out");
    Check(got.driverRig && *got.driverRig == fx.driverRig, "the driver rig is the one laid out");
}

void Resolves(const char* title, const Layout& layout, const Faults& faults = {}) {
    std::printf("%s\n", title);
    const Fixture fx(layout, faults, false);
    const Resolution r = ResolveFixture(fx, For(layout));
    if (!r.found) std::printf("  failed: %s\n", r.why.c_str());
    if (!Check(r.found.has_value(), "it resolves")) return;
    CheckResolved(*r.found, fx, true);
}

void ResolvesWithoutPause(const char* title, const Faults& faults, const std::string& expectNote) {
    std::printf("%s\n", title);
    const Fixture fx({}, faults, false);
    const Resolution r = ResolveFixture(fx, Wf2());
    if (!Check(r.found.has_value(), "it still resolves")) return;
    CheckResolved(*r.found, fx, false);
    bool noted = false;
    for (const std::string& n : r.found->notes) noted = noted || n == expectNote;
    Check(noted, "and the log says the pause gate stands aside, and why");
}

Layout Relocated() {
    Layout l;
    l.pad = 0x40;
    l.rdata_pad = 0x180;
    l.reverse_order = true;
    l.camera_near = 0x90;
    l.render_camera = 0x1460;
    l.camera_stride = 0x320;
    l.transform = 0x20;
    l.view_matrix = 0xB0;
    l.active_controller = 0x30;
    l.controller_base = 0x480;
    l.gameplay_size = 0x1800;
    l.race_phase = 0x1700;
    l.countdown = 0x16A0;
    l.phase_countdown = 5;
    l.pause_object = 0x78;
    l.pause_flag = 0x61;
    l.vm_static = 0x1008;
    l.gameplay_static = 0x1018;
    l.pause_static = 0x2C8;
    l.race_flag = 0x1068;
    l.front_end_flag = 0x10F0;
    l.driver_rig = 0x1600;
    l.driver_node = 0xD00;
    l.node_matrix = 0xC0;
    l.rig_bones = 0x180;
    l.rig_binds = 0x1C0;
    l.rig_count = 0x1B0;
    l.bone_model = 0x40;
    l.bone_shift = 6;
    l.rig_neck = 0xD0;
    l.rig_head = 0xD4;
    return l;
}

// The held layout the finders take: the view manager holds five
// cameras by pointer from +0x68, and its controllers, and its update calls the
// view matrix derivation, a leaf with no unwind data, on the first.
Layout Held() {
    Layout l;
    l.held = true;
    l.render_camera = 0x68;
    l.controller_base = 0x100;
    l.active_controller = 0x30;
    return l;
}

void Refused(const char* title, const Layout& layout, const Faults& faults, const profile::Profile& prof, const std::string& expect) {
    std::printf("%s\n", title);
    const Fixture fx(layout, faults, false);
    const Resolution r = ResolveFixture(fx, prof);
    std::printf("  failure: %s\n", r.why.c_str());
    Check(!r.found, "it is refused");
    Check(r.why == expect, "naming the check that failed");
}

void Rejects(const char* title, const Faults& faults, const std::string& expect, const Layout& layout = {}) {
    std::printf("%s\n", title);
    const Fixture fx(layout, faults, false);
    const Resolution r = ResolveFixture(fx, For(layout));
    std::printf("  failure: %s\n", r.why.c_str());
    Check(!r.found, "it is refused");
    Check(r.why == expect, "naming the check that failed");
}

void RejectsBrokenImages() {
    std::printf("Images that are not whole\n");
    const Fixture fx({}, {}, false);
    const auto throws = [](auto read) {
        try {
            read();
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    Check(throws([&] { Image(fx.image.data(), 0x2000, fx.PointerBase()); }), "an image cut short of its SizeOfImage is refused");
    Check(throws([&] { Image(fx.image.data(), 0x100, fx.PointerBase()); }), "an image cut short of its headers is refused");
    std::vector<std::uint8_t> notPe(0x1000, 0);
    Check(throws([&] { Image(notPe.data(), notPe.size(), 0); }), "a buffer with no PE header is refused");
    const Resolution moved = Resolve({fx.image.data(), fx.image.size(), fx.PointerBase() + 0x10000}, Wf2());
    Check(!moved.found && moved.why.find("rtti") == 0, "RTTI pointers against the wrong base find no vtables");
}

profile::Profile WithCarCount() {
    profile::Profile p = Wf2();
    profile::Recipe recipe;
    recipe.kind = profile::Recipe::Kind::ContextGetter;
    recipe.assertion = "c->bgCarCount()";
    p.recipes["car_count"] = recipe;
    profile::Gate gate;
    gate.kind = profile::Gate::Kind::WhileBelow;
    gate.path = "car_count";
    gate.value = 2;
    gate.unreadable = profile::Gate::Unreadable::Pass;
    p.gates.push_back(gate);
    return p;
}

void CarCountByContextGetter(const char* title, const Layout& layout, const Faults& faults, const std::string& expectNote) {
    std::printf("%s\n", title);
    const Fixture fx(layout, faults, false);
    const Resolution r = ResolveFixture(fx, WithCarCount());
    if (!r.found) std::printf("  failed: %s\n", r.why.c_str());
    if (!Check(r.found.has_value(), "it resolves")) return;
    if (expectNote.empty()) {
        Check(r.found->values.count("car_count") && r.found->values.at("car_count") == fx.carCount,
              "car_count reads the static the getter in the asserted slot returns");
        return;
    }
    Check(!r.found->values.count("car_count"), "without the car count");
    bool noted = false;
    for (const std::string& n : r.found->notes) noted = noted || n == expectNote;
    if (!noted)
        for (const std::string& n : r.found->notes) std::printf("  note: %s\n", n.c_str());
    Check(noted, "and the log says its gate stands aside, and why");
}

profile::Profile WithRaceSession() {
    profile::Profile p = Wf2();
    profile::Recipe recipe;
    recipe.kind = profile::Recipe::Kind::TeardownFlag;
    recipe.assertion = "c->bgIsRaceStarted()";
    p.recipes["race_session"] = recipe;
    profile::Gate gate;
    gate.kind = profile::Gate::Kind::WhileFalse;
    gate.path = "race_session";
    p.gates.push_back(gate);
    return p;
}

// The gate on the race session blocks where it does not read, so a session
// byte not found refuses the build.
void RaceSessionByTeardown(const char* title, const Layout& layout, const Faults& faults, const std::string& expectWhy) {
    std::printf("%s\n", title);
    const Fixture fx(layout, faults, false);
    const Resolution r = ResolveFixture(fx, WithRaceSession());
    if (expectWhy.empty()) {
        if (!r.found) std::printf("  failed: %s\n", r.why.c_str());
        if (!Check(r.found.has_value(), "it resolves")) return;
        Check(r.found->values.count("race_session") && r.found->values.at("race_session") == fx.raceSession,
              "race_session reads the byte the teardown clears and one other function sets");
        return;
    }
    std::printf("  failure: %s\n", r.why.c_str());
    Check(!r.found, "it is refused");
    Check(r.why == "value race_session: teardown flag c->bgIsRaceStarted(): " + expectWhy, "naming the check that failed");
}

void RaceSessions() {
    RaceSessionByTeardown("The race session byte the teardown clears beside the started flag", Layout{}, {}, "");
    {
        Layout l = Relocated();
        l.started_slot = 0x720;
        l.started_flag = 0x1080;
        l.session_flag = 0x1090;
        RaceSessionByTeardown("The race session byte, the started flag and its slot moved", l, {}, "");
    }
    const std::uint32_t started = Fixture::kData + Layout{}.started_flag, session = Fixture::kData + Layout{}.session_flag;
    const std::uint32_t teardown = Fixture({}, {}, false).Label("race_teardown");
    char want[192];
    std::snprintf(want, sizeof(want), "the started flag 0x%X is not a byte", started);
    RaceSessionByTeardown("A started getter returning a dword", Layout{}, [] { Faults f; f.started_u32 = true; return f; }(), want);
    std::snprintf(want, sizeof(want), "expected one function clearing the started flag 0x%X, found 2", started);
    RaceSessionByTeardown("Two functions clearing the started flag", Layout{}, [] { Faults f; f.second_started_clear = true; return f; }(),
                          want);
    std::snprintf(want, sizeof(want),
                  "expected one byte the teardown 0x%X clears that one other function sets and the rest only read, found 0 of 3", teardown);
    RaceSessionByTeardown("A second function setting the session byte", Layout{},
                          [] { Faults f; f.second_session_setter = true; return f; }(), want);
    RaceSessionByTeardown("A register stored into the session byte", Layout{},
                          [] { Faults f; f.session_stored_from_reg = true; return f; }(), want);
    RaceSessionByTeardown("A leaf with no unwind data clearing the session byte", Layout{},
                          [] { Faults f; f.session_cleared_in_leaf = true; return f; }(), want);
    std::snprintf(want, sizeof(want),
                  "expected one byte the teardown 0x%X clears that one other function sets and the rest only read, found 2 of 4", teardown);
    RaceSessionByTeardown("Two bytes the teardown clears that one function sets", Layout{},
                          [] { Faults f; f.second_session = true; return f; }(), want);
    {
        Faults f;
        f.session_read_past_decode = true;
        const Fixture fx({}, f, false);
        std::snprintf(want, sizeof(want), "a reference to 0x%X at 0x%X lies past where 0x%X decodes", session,
                      fx.Label("session_past_decode"), fx.Label("session_reader"));
        RaceSessionByTeardown("A read of the session byte after an EVEX instruction", Layout{}, f, want);
    }
    {
        Faults f;
        f.teardown_past_decode = true;
        const Fixture fx({}, f, false);
        std::snprintf(want, sizeof(want), "a reference to 0x%X at 0x%X lies past where 0x%X decodes", session,
                      fx.Label("teardown_past_decode"), fx.Label("race_teardown"));
        RaceSessionByTeardown("The teardown clearing the session byte after an EVEX instruction, and another byte before it", Layout{},
                              f, want);
    }
    {
        Faults f;
        f.started_cleared_in_leaf = true;
        const Fixture fx({}, f, false);
        std::snprintf(want, sizeof(want), "the started flag 0x%X is cleared at 0x%X, in code with no unwind data", started,
                      fx.Label("started_clear_leaf"));
        RaceSessionByTeardown("The started flag cleared only in a leaf with no unwind data", Layout{}, f, want);
    }
}

struct Clobber {
    const char* name;
    std::vector<std::uint8_t> bytes;
};

// Each puts `bytes` where one step follows a register, and checks that the
// step refuses the image or still resolves it.
void RegisterClobbers() {
    const std::string noHeld = "view manager: expected one constructor holding four or more cameras by pointer at a stride of 8, found 0";
    const std::string noHandoff = "view matrix: expected one call handing a held camera to the view matrix derivation, found 0";
    // A derivation that inverts nothing takes no hand-off of the embedded render camera.
    const std::string noEmbedded =
        "view matrix: expected one tail jump or call into a transform-to-view inversion with rcx at the render camera (+0x1350), found 0";
    const std::vector<Clobber> raxWrites = {
        {"xor eax, eax in its r/m form", {0x31, 0xC0}},
        {"cmove eax, ecx", {0x0F, 0x44, 0xC1}},
        {"sete ah", {0x0F, 0x94, 0xC4}},
        {"xchg rcx, rax", {0x48, 0x87, 0xC1}},
        {"cdqe", {0x48, 0x98}},
        {"popcnt rax, rcx", {0xF3, 0x48, 0x0F, 0xB8, 0xC1}},
        {"movd eax, xmm0", {0x66, 0x0F, 0x7E, 0xC0}},
        {"vmovd eax, xmm0", {0xC5, 0xF9, 0x7E, 0xC0}},
        {"blsr eax, ecx", {0xC4, 0xE2, 0x78, 0xF3, 0xC9}},
        {"cpuid", {0x0F, 0xA2}},
        {"call rdx", {0xFF, 0xD2}},
    };
    for (const Clobber& c : raxWrites)
        Rejects((std::string("Each camera constructor's result overwritten by ") + c.name).c_str(),
                [&] { Faults f; f.camera_result_clobber = c.bytes; return f; }(), noHeld, Held());
    const std::vector<Clobber> raxLeaves = {
        {"jmp rax", {0xFF, 0xE0}},
        {"je to the next instruction", {0x74, 0x00}},
        {"int 0x29", {0xCD, 0x29}},
    };
    for (const Clobber& c : raxLeaves)
        Rejects((std::string("Each camera constructor's result followed past ") + c.name).c_str(),
                [&] { Faults f; f.camera_result_clobber = c.bytes; return f; }(), noHeld, Held());
    const std::vector<Clobber> raxKept = {
        {"test rax, rax", {0x48, 0x85, 0xC0}},
        {"mov rcx, rax", {0x48, 0x89, 0xC1}},
        {"nop dword [rax]", {0x0F, 0x1F, 0x40, 0x00}},
        {"vmovaps xmm0, xmm1", {0xC5, 0xF8, 0x28, 0xC1}},
    };
    for (const Clobber& c : raxKept)
        Resolves((std::string("Each camera constructor's result kept past ") + c.name).c_str(), Held(),
                 [&] { Faults f; f.camera_result_clobber = c.bytes; return f; }());

    const std::vector<Clobber> rcxWrites = {
        {"mov rcx, [rcx+8]", {0x48, 0x8B, 0x49, 0x08}},
        {"xor ecx, ecx", {0x31, 0xC9}},
        {"mov cl, ch", {0x8A, 0xCD}},
        {"mov ch, 0", {0xB5, 0x00}},
        {"sete cl", {0x0F, 0x94, 0xC1}},
        {"bswap rcx", {0x48, 0x0F, 0xC9}},
        {"rep stosq", {0xF3, 0x48, 0xAB}},
        {"cpuid", {0x0F, 0xA2}},
        {"syscall", {0x0F, 0x05}},
        {"pcmpistri xmm0, xmm1, 0", {0x66, 0x0F, 0x3A, 0x63, 0xC1, 0x00}},
        {"vmovd ecx, xmm0", {0xC5, 0xF9, 0x7E, 0xC1}},
        {"blsr ecx, eax", {0xC4, 0xE2, 0x70, 0xF3, 0xC8}},
        {"call rax", {0xFF, 0xD0}},
        {"int 0x29, a trap that ends the path", {0xCD, 0x29}},
    };
    for (const Clobber& c : rcxWrites)
        Rejects((std::string("The derivation's rcx overwritten by ") + c.name + " before its inversion").c_str(),
                [&] { Faults f; f.held_rcx_clobber = c.bytes; return f; }(), noHandoff, Held());
    const std::vector<Clobber> rcxKept = {
        {"test rcx, rcx", {0x48, 0x85, 0xC9}},
        {"mov rax, [rcx+8]", {0x48, 0x8B, 0x41, 0x08}},
        {"cmp byte [rcx], 0", {0x80, 0x39, 0x00}},
        {"movaps xmm1, [rcx]", {0x0F, 0x28, 0x09}},
    };
    for (const Clobber& c : rcxKept)
        Resolves((std::string("The derivation's rcx read by ") + c.name + " before its inversion").c_str(), Held(),
                 [&] { Faults f; f.held_rcx_clobber = c.bytes; return f; }());

    // The view matrix derivation's copy of rcx, and the held update's.
    const std::vector<std::uint8_t> loadRcx = {0x48, 0x8B, 0x49, 0x08};   // mov rcx, [rcx+8]
    const std::vector<std::uint8_t> loadRbx = {0x48, 0x8B, 0x5B, 0x08};   // mov rbx, [rbx+8]
    const std::vector<std::uint8_t> readRbx = {0x48, 0x8B, 0x43, 0x08};   // mov rax, [rbx+8]
    {
        Faults f;
        f.entry_rcx_clobber = loadRcx;
        Rejects("rcx overwritten ahead of the derivation's copy of it", f, noEmbedded);
        Rejects("rcx overwritten ahead of the held update's copy of it", f, noHandoff, Held());
    }
    {
        Faults f;
        f.self_clobber = loadRbx;
        Rejects("The derivation's copy of rcx overwritten ahead of its inversion", f, noEmbedded);
        Rejects("The held update's copy of rcx overwritten ahead of its handoff", f, noHandoff, Held());
    }
    {
        Faults f;
        f.self_clobber = readRbx;
        Resolves("The derivation's copy of rcx read ahead of its inversion", Layout{}, f);
        Resolves("The held update's copy of rcx read ahead of its handoff", Held(), f);
    }

    // Paths, not the order of the bytes, decide what the copy holds at its use.
    const auto flow = [](const char* shape) { Faults f; f.self_flow = shape; return f; };
    for (const char* shape : {"loop_back", "switch_clobber", "switch_other_register", "switch_reloaded", "switch_and_address", "mid_branch", "evex_path",
                              "xbegin"}) {
        Rejects((std::string("The derivation's copy of rcx overwritten on a path through ") + shape).c_str(), flow(shape), noEmbedded);
        Rejects((std::string("The held update's copy of rcx overwritten on a path through ") + shape).c_str(), flow(shape), noHandoff,
                Held());
    }
    for (const char* shape : {"early_return", "loop_back_kept", "switch_between", "switch_bytes", "switch_after"}) {
        Resolves((std::string("The derivation's copy of rcx past ") + shape).c_str(), Layout{}, flow(shape));
        Resolves((std::string("The held update's copy of rcx past ") + shape).c_str(), Held(), flow(shape));
    }
    Resolves("The inversion placed after the leaf that tail-jumps to it", Held(), [] { Faults f; f.invert_after_leaf = true; return f; }());
    Rejects("The leaf branching into the middle of a function after it", [] { Faults f; f.leaf_branch = "ahead"; return f; }(), noHandoff,
            Held());
    Rejects("The leaf branching into the middle of a function before it", [] { Faults f; f.leaf_branch = "back"; return f; }(), noHandoff,
            Held());
    Rejects("Each camera constructor called with another field in rcx on another path",
            [] { Faults f; f.merged_rcx = "cameras"; return f; }(),
            "view manager: expected one constructor building four evenly spaced cameras, found 0");
    Rejects("Each controller constructor called with another field in rcx on another path",
            [] { Faults f; f.merged_rcx = "controllers"; return f; }(),
            "view manager: only 0 controller sub-objects identified in its constructor");

    {
        Faults f;
        f.pause_owner_clobber = loadRcx;
        char want[192];
        std::snprintf(want, sizeof(want),
                      "value paused: pause: rcx does not hold the owner getter's result on every path to the state getter at 0x%X; its "
                      "gate (unreadable = \"pass\") stands aside on this build",
                      Fixture({}, f, false).Label("pause_state_call"));
        ResolvesWithoutPause("The pause owner overwritten before the state getter", f, want);
        f.pause_owner_clobber = {0x48, 0x85, 0xC9};  // test rcx, rcx
        Resolves("The pause owner tested before the state getter", Layout{}, f);
    }
    {
        Faults f;
        f.context_clobber = {0x31, 0xC9};  // xor ecx, ecx
        CarCountByContextGetter("The car count getter overwritten between its lea and its store", Layout{}, f,
                                "value car_count: context getter c->bgCarCount(): expected one static getter stored in context "
                                "slot +0x6F0, found 0; its gate (unreadable = \"pass\") stands aside on this build");
        f.context_clobber = {0x48, 0x85, 0xC9};  // test rcx, rcx
        CarCountByContextGetter("The car count getter tested between its lea and its store", Layout{}, f, "");
    }
}

void HeldViewManagers() {
    Resolves("A view manager holding its cameras and controllers by pointer", Held());
    {
        Layout l = Held();
        l.pad = 0x40;
        l.rdata_pad = 0x180;
        l.reverse_order = true;
        l.render_camera = 0x98;
        l.controller_base = 0x180;
        l.active_controller = 0x48;
        l.vm_size = 0x300;
        l.transform = 0x20;
        l.view_matrix = 0xB0;
        Resolves("Every held camera, controller and field moved", l);
    }
    const std::string noHeld = "view manager: expected one constructor holding four or more cameras by pointer at a stride of 8, found 0";
    Rejects("A view manager holding three cameras", [] { Faults f; f.three_cameras = true; return f; }(), noHeld, Held());
    Rejects("Cameras held at a stride of 16", [] { Faults f; f.held_stride_16 = true; return f; }(), noHeld, Held());
    Refused("A held view manager under a profile expecting cameras in place", Held(), {}, Wf2(),
            "view manager: expected one constructor building four evenly spaced cameras, found 0");
    Refused("Cameras in place under a profile expecting them held", Layout{}, {}, Wf2Held(), noHeld);
    Rejects("Another call to the view matrix derivation", [] { Faults f; f.second_vmx_caller = true; return f; }(),
            "view matrix: expected the update to be its only caller, found 2", Held());
    Resolves("Controller copies found only inside other instructions' bytes", Held(),
             [] { Faults f; f.misaligned_copies = true; return f; }());
    Rejects("Two held cameras handed to the view matrix derivation", [] { Faults f; f.second_handoff = true; return f; }(),
            "view matrix: expected one call handing a held camera to the view matrix derivation, found 2", Held());
    Rejects("Two calls to the held view manager's update", [] { Faults f; f.second_update_caller = true; return f; }(),
            "view manager update: expected one caller, found 2", Held());
    {
        Layout l = Held();
        l.vm_size = 0x70;
        Rejects("A view manager allocation too small for its cameras", {}, "view manager: the camera at +0x88 does not fit a view manager of 0x70 bytes", l);
    }
    Rejects("Two fields set from every held controller", [] { Faults f; f.second_active_field = true; return f; }(),
            "view manager: expected one field set from three or more held controllers, found 2", Held());
    {
        Layout l = Held();
        l.active_controller = 0x70;
        Rejects("The active controller field on a held camera", {},
                "view manager: the active controller field +0x70 is a controller or camera, or past the view manager's 0x400 bytes", l);
    }
    {
        const Fixture fx(Held(), {}, false);
        char want[160];
        std::snprintf(want, sizeof(want), "view manager: controller vtable 0x%X constructed at both +0x100 and +0x138",
                      fx.vtables.at("romu::GarageCamera"));
        Rejects("One held controller constructed twice", [] { Faults f; f.controller_twice = true; return f; }(), want, Held());
    }
}

profile::Profile WithFrontEnd() {
    profile::Profile p = Wf2();
    profile::Recipe recipe;
    recipe.kind = profile::Recipe::Kind::EventFlag;
    recipe.event = Fixture::kFrontEndEvent;
    p.recipes["front_end"] = recipe;
    profile::Gate gate;
    gate.kind = profile::Gate::Kind::WhileTrue;
    gate.path = "front_end";
    gate.unreadable = profile::Gate::Unreadable::Pass;
    p.gates.push_back(gate);
    return p;
}

void FrontEndByEventFlag(const char* title, const Layout& layout, const Faults& faults, const std::string& expectNote) {
    std::printf("%s\n", title);
    const Fixture fx(layout, faults, false);
    const Resolution r = ResolveFixture(fx, WithFrontEnd());
    if (!r.found) std::printf("  failed: %s\n", r.why.c_str());
    if (!Check(r.found.has_value(), "it resolves")) return;
    if (expectNote.empty()) {
        Check(r.found->values.count("front_end") && r.found->values.at("front_end") == fx.frontEnd,
              "front_end reads the byte the event's case sets, not the sender's hash");
        return;
    }
    Check(!r.found->values.count("front_end"), "without the front end flag");
    bool noted = false;
    for (const std::string& n : r.found->notes) noted = noted || n == expectNote;
    if (!noted)
        for (const std::string& n : r.found->notes) std::printf("  note: %s\n", n.c_str());
    Check(noted, "and the log says its gate stands aside, and why");
}

profile::Profile WithFlowState() {
    profile::Profile p = Wf2();
    profile::Recipe recipe;
    recipe.kind = profile::Recipe::Kind::MachineState;
    recipe.machine = Fixture::kFlowMachine;
    recipe.states = {Fixture::kFlowStates[0], Fixture::kFlowStates[1]};
    p.recipes["flow_state"] = recipe;
    profile::Gate gate;
    gate.kind = profile::Gate::Kind::WhileTrue;
    gate.path = "flow_state";
    gate.unreadable = profile::Gate::Unreadable::Pass;
    p.gates.push_back(gate);
    return p;
}

void FlowStateByMachine(const char* title, const Layout& layout, const std::string& machineBreak, const std::string& expectWhy,
                        int byte = -1, std::uint8_t value = 0) {
    std::printf("%s\n", title);
    Faults faults;
    faults.machine_break = machineBreak;
    faults.machine_byte = byte;
    faults.machine_byte_value = value;
    const Fixture fx(layout, faults, false);
    const Resolution r = ResolveFixture(fx, WithFlowState());
    if (!r.found) std::printf("  failed: %s\n", r.why.c_str());
    if (!Check(r.found.has_value(), "it resolves")) return;
    if (expectWhy.empty()) {
        Check(r.found->values.count("flow_state") && r.found->values.at("flow_state") == fx.flowState,
              "flow_state reads the field the dispatch passes, in the machine the registered function runs");
        return;
    }
    Check(!r.found->values.count("flow_state"), "without the flow state");
    const std::string expectNote = "value flow_state: machine state data/machine/gameflow.mchc: " + expectWhy +
                                   "; its gate (unreadable = \"pass\") stands aside on this build";
    bool noted = false;
    for (const std::string& n : r.found->notes) noted = noted || n == expectNote;
    if (!noted)
        for (const std::string& n : r.found->notes) std::printf("  note: %s\n", n.c_str());
    Check(noted, "and the log says its gate stands aside, and why");
}

void ManyFlowStates() {
    std::printf("A flow state value with eighty states\n");
    profile::Profile p = WithFlowState();
    std::vector<std::string>& states = p.recipes.at("flow_state").states;
    for (int i = 0; i < 39; ++i) {
        states.push_back(Fixture::kFlowStates[0]);
        states.push_back(Fixture::kFlowStates[1]);
    }
    const Fixture fx(Layout{}, Faults{}, false);
    const Resolution r = ResolveFixture(fx, p);
    if (!r.found) std::printf("  failed: %s\n", r.why.c_str());
    if (!Check(r.found.has_value(), "it resolves")) return;
    std::size_t listed = 0;
    for (const std::string& n : r.found->notes) {
        if (n.rfind("value flow_state: ", 0) != 0) continue;
        for (std::size_t at = n.find(", truthy at"); (at = n.find(" 0x", at)) != std::string::npos; ++at) ++listed;
    }
    Check(listed == 80, "its note lists every state");
}

void FlowStates() {
    ManyFlowStates();
    FlowStateByMachine("The flow state through the machine's registration and dispatch", Layout{}, "", "");
    {
        Layout l = Relocated();
        l.machine_state = 0x18;
        l.machine_context = 0x1200;
        FlowStateByMachine("The flow state with its field and context moved", l, "", "");
    }
    const std::string noFn = "expected one function registered under the name, found 0";
    FlowStateByMachine("The name loaded into rcx", Layout{}, "name_lea", noFn);
    FlowStateByMachine("The name stored past the function's slot", Layout{}, "name_store", noFn);
    FlowStateByMachine("The function loaded into rcx", Layout{}, "fn_lea", noFn);
    FlowStateByMachine("The function stored into another slot", Layout{}, "fn_store", noFn);
    FlowStateByMachine("The name only inside a longer name", Layout{}, "name_tail", "no such name in .rdata");
    FlowStateByMachine("Two functions registered under the name", Layout{}, "second_fn",
                       "expected one function registered under the name, found 2");
    {
        char want[96];
        std::snprintf(want, sizeof(want), "the registered function 0x%X is not in .text", Fixture::kData + 0x300);
        FlowStateByMachine("The registered function outside .text", Layout{}, "fn_outside_text", want);
    }
    const std::string noDispatch = "expected the dispatch calls to agree on one state field and one context, found 0 fields and 0 "
                                   "contexts in 0 calls";
    FlowStateByMachine("The state loaded into r8d", Layout{}, "state_load", noDispatch);
    FlowStateByMachine("The event pointer off rsi", Layout{}, "event_lea", noDispatch);
    FlowStateByMachine("Another register handed over as the machine", Layout{}, "machine_move", noDispatch);
    FlowStateByMachine("The context off a register", Layout{}, "context_lea", noDispatch);
    FlowStateByMachine("A call through another register", Layout{}, "call", noDispatch);
    struct ByteChange {
        int at;
        std::uint8_t value;
    };
    // Every other byte the search compares, one at a time. In the registration:
    // each lea's rex.w and opcode, and each store's rex.w, opcode, modrm and sib.
    for (const auto [at, value] : std::initializer_list<ByteChange>{
             {0, 0x4C}, {1, 0x8B}, {7, 0x4C}, {8, 0x8B}, {9, 0x4C}, {10, 0x25},
             {12, 0x4C}, {13, 0x8B}, {19, 0x4C}, {20, 0x8B}, {21, 0x4C}, {22, 0x25}}) {
        char title[96];
        std::snprintf(title, sizeof(title), "The registration's byte %d changed to 0x%02X", at, value);
        FlowStateByMachine(title, Layout{}, "registration_byte", noFn, at, value);
    }
    // In the dispatch: the load's rex and opcode, the event lea's rex.w and
    // opcode, the move's opcode, the context lea's rex.w and opcode, and the
    // call's opcode.
    for (const auto [at, value] : std::initializer_list<ByteChange>{
             {0, 0x40}, {1, 0x89}, {4, 0x48}, {5, 0x8B}, {9, 0x89}, {11, 0x4C}, {12, 0x8B}, {18, 0xFE}}) {
        char title[96];
        std::snprintf(title, sizeof(title), "Every dispatch's byte %d changed to 0x%02X", at, value);
        FlowStateByMachine(title, Layout{}, "dispatch_byte", noDispatch, at, value);
    }
    FlowStateByMachine("The machine in rsp, which a load from needs a sib byte for", Layout{}, "rsp", noDispatch);
    FlowStateByMachine("The machine in r8, which the event pointer's lea overwrites", Layout{}, "machine_r8", noDispatch);
    FlowStateByMachine("The machine in r9, which the state load overwrites", Layout{}, "machine_r9", noDispatch);
    FlowStateByMachine("The state from +0", Layout{}, "field_zero", "the dispatch passes the state from +0x0");
    FlowStateByMachine("The state from past a byte displacement", Layout{}, "field_high", "the dispatch passes the state from +0x80");
    FlowStateByMachine("Two dispatches passing different fields", Layout{}, "second_field",
                       "expected the dispatch calls to agree on one state field and one context, found 2 fields and 1 contexts in 3 "
                       "calls");
    FlowStateByMachine("A context outside .data", Layout{}, "context_rdata", "the dispatch's context is not in .data");
    FlowStateByMachine("A state the build does not name", Layout{}, "no_state", "this build names no state RESULTS_STATE");
}

void HeadStandsAside(const char* title, const Faults& faults, const std::string& expectNote) {
    std::printf("%s\n", title);
    const Fixture fx({}, faults, false);
    const Resolution r = ResolveFixture(fx, Wf2());
    if (!r.found) std::printf("  failed: %s\n", r.why.c_str());
    if (!Check(r.found.has_value(), "it still resolves")) return;
    Check(!r.found->driverRig, "without the driver rig");
    bool noted = false;
    for (const std::string& n : r.found->notes) noted = noted || n == expectNote;
    if (!noted)
        for (const std::string& n : r.found->notes) std::printf("  note: %s\n", n.c_str());
    Check(noted, "and the log says the head does not turn, and why");
}

void DriverRigs() {
    {
        std::printf("A profile with no [head]\n");
        profile::Profile p = Wf2();
        p.head.reset();
        const Fixture fx({}, {}, false);
        const Resolution r = ResolveFixture(fx, p);
        Check(r.found && !r.found->driverRig, "looks for no driver rig");
    }
    HeadStandsAside("No driver class in the RTTI", [] { Faults f; f.no_driver_rtti = true; return f; }(),
                    "head: rtti: expected one primary vtable for .?AVDriver@BGAME@@, found 0; the driver's head does not turn on this build");
    HeadStandsAside("Two driver vtable slots that build the skin", [] { Faults f; f.second_skin_slot = true; return f; }(),
                    "head: BGAME::Driver rig: expected one vtable slot that builds the skin, found 2; the driver's head does not turn "
                    "on this build");
    HeadStandsAside("The two skin builds handed different driver fields", [] { Faults f; f.skin_rig_mismatch = true; return f; }(),
                    "head: BGAME::Driver rig: the skin builds are handed 2 different fields; the driver's head does not turn on this "
                    "build");
    HeadStandsAside("No setup compares the neck's name", [] { Faults f; f.no_neck_name = true; return f; }(),
                    "head: BGAME::Driver rig: expected one setup storing the 'bone_neck' and 'bone_head' bone indices, found 0; the "
                    "driver's head does not turn on this build");
}

// Wreckfest 2's rig, turned in game about its own axes with these signs, moved
// the driver's head the way the view turns: +yaw about +z to the driver's
// right, +pitch about +x up, +roll about +y over to the left.
void TurnsAsSeenInGame() {
    std::printf("The tracked head's turn in Wreckfest 2's rig\n");
    const profile::Head frame = *Wf2().head;
    const auto axisAngle = [](int axis, double degrees) {
        double v[3] = {0, 0, 0};
        v[axis] = std::sin(degrees * 3.14159265358979 / 360.0);
        return ::cameraunlock::unreal::FQuat4d{v[0], v[1], v[2], std::cos(degrees * 3.14159265358979 / 360.0)};
    };
    const auto same = [](const ::cameraunlock::unreal::FQuat4d& a, const ::cameraunlock::unreal::FQuat4d& b) {
        return std::fabs(a.X - b.X) < 1e-9 && std::fabs(a.Y - b.Y) < 1e-9 && std::fabs(a.Z - b.Z) < 1e-9 && std::fabs(a.W - b.W) < 1e-9;
    };
    Check(same(uht::bugbear::head::RigTurn(frame, {70, 0, 0}), axisAngle(2, 70)), "yaw turns about +z");
    Check(same(uht::bugbear::head::RigTurn(frame, {0, 40, 0}), axisAngle(0, 40)), "pitch turns about +x");
    Check(same(uht::bugbear::head::RigTurn(frame, {0, 0, 30}), axisAngle(1, 30)), "roll turns about +y");
    Check(same(uht::bugbear::head::RigTurn(frame, {120, 0, 0}), axisAngle(2, head_bones::kYawLimit)), "and a turn past a neck's reach stops at it");
}

void SyntheticImages() {
    Resolves("The baseline synthetic image", Layout{});
    CarCountByContextGetter("The car count through the context slot an assert calls", Layout{}, {}, "");
    {
        Layout l = Relocated();
        l.context_slot = 0x710;
        l.context_static = 0x2D0;
        l.car_count_static = 0x2E8;
        CarCountByContextGetter("The car count with its slot and statics moved", l, {}, "");
    }
    {
        Faults f;
        f.no_car_count_assert = true;
        CarCountByContextGetter("No assert names the car count", Layout{}, f,
                                "value car_count: context getter c->bgCarCount(): expected one context slot called ahead of the "
                                "assert, found 0; its gate (unreadable = \"pass\") stands aside on this build");
    }
    {
        Faults f;
        f.second_car_count_getter = true;
        CarCountByContextGetter("Two getters stored in the asserted slot", Layout{}, f,
                                "value car_count: context getter c->bgCarCount(): expected one static getter stored in context "
                                "slot +0x6F0, found 2; its gate (unreadable = \"pass\") stands aside on this build");
    }
    FrontEndByEventFlag("The front end flag through the event's case", Layout{}, {}, "");
    FrontEndByEventFlag("The front end flag moved", Relocated(), {}, "");
    {
        Faults f;
        f.no_front_end_case = true;
        FrontEndByEventFlag("The event is only sent", Layout{}, f,
                            "value front_end: event flag 0x082B3A63: expected one setne into a static in the case for the event, "
                            "found 0; its gate (unreadable = \"pass\") stands aside on this build");
    }
    {
        Faults f;
        f.second_front_end_case = true;
        FrontEndByEventFlag("Two handlers set a static from the event", Layout{}, f,
                            "value front_end: event flag 0x082B3A63: expected one setne into a static in the case for the event, "
                            "found 2; its gate (unreadable = \"pass\") stands aside on this build");
    }
    Resolves("Every address, static, vtable and field moved", Relocated());
    {
        Faults f;
        f.r9d_before_ctor = true;
        Resolves("mov r9d, imm between the allocation and the constructor", Layout{}, f);
    }
    {
        Faults f;
        f.pause_rax_reused = true;
        Resolves("SetPaused reloading rax and comparing another byte through it", Layout{}, f);
    }
    Resolves("The resume event named by a second function too", Layout{}, [] { Faults f; f.resume_named_elsewhere = true; return f; }());
    Resolves("The pause state getter spilling rcx", Layout{}, [] { Faults f; f.pause_state_spilled = true; return f; }());
    {
        Faults f;
        f.no_pause_strings = true;
        ResolvesWithoutPause("No function names the pause events", f,
                             "value paused: pause: expected one function naming both pause events, found 0 (0 name GameState_PauseEnter, 0 "
                             "name GameState_PauseExit); its gate (unreadable = \"pass\") stands aside on this build");
        profile::Profile holds = Wf2();
        holds.pausedPassesUnread = false;
        const Resolution r = ResolveFixture(Fixture({}, f, false), holds);
        Check(!r.found && r.why.rfind("value paused: pause: expected one function naming both pause events, found 0", 0) == 0,
              "and a profile whose pause gate does not pass unread stops discovery there");
    }
    {
        Faults f;
        f.second_pause_function = true;
        ResolvesWithoutPause("Two functions name the pause events", f,
                             "value paused: pause: expected one function naming both pause events, found 2 (2 name GameState_PauseEnter, 2 "
                             "name GameState_PauseExit); its gate (unreadable = \"pass\") stands aside on this build");
    }
    {
        Faults f;
        f.second_tail_jump = true;
        Rejects("Two tail jumps into the view matrix derivation", f,
                "view matrix: expected one tail jump or call into a transform-to-view inversion with rcx at the render camera "
                "(+0x1350), found 2");
    }
    // The build of 2026-12-10: the update calls the derivation and goes on to
    // more viewports, whose own cameras the derivation also runs on.
    const std::string handoffs = "view matrix: expected one tail jump or call into a transform-to-view inversion with rcx at the render camera "
                                 "(+0x1350), found ";
    Resolves("The update's tail jump into a derivation the viewports call and tail-jump to as well", Layout{},
             [] { Faults f; f.viewport_callers = true; return f; }());
    for (const char* shape : {"copy_backwards", "copy_32", "elsewhere"}) {
        Faults f;
        f.update_handoff = shape;
        Rejects((std::string("The update handing on something else than the render camera (") + shape + ")").c_str(), f, handoffs + "0");
    }
    for (const char* shape : {"call", "copy", "copy_out"}) {
        Faults f;
        f.update_handoff = shape;
        f.handoff_joined = true;
        Rejects((std::string("A branch landing on the update's call with rcx the view manager (") + shape + ")").c_str(), f,
                handoffs + "0");
    }
    for (const char* shape : {"call", "copy", "copy_out"}) {
        Faults f;
        f.update_handoff = shape;
        Resolves((std::string("The update calling the view matrix derivation on the render camera (") + shape + ")").c_str(), Layout{}, f);
        Resolves((std::string("The same, with every address, static, vtable and field moved (") + shape + ")").c_str(), Relocated(), f);
        f.second_tail_jump = true;
        Rejects((std::string("A tail jump and a call handing on the render camera (") + shape + ")").c_str(), f,
                "view matrix: expected one tail jump or call into a transform-to-view inversion with rcx at the render camera "
                "(+0x1350), found 2");
        f.second_tail_jump = false;
        f.entry_rcx_clobber = {0x31, 0xC9};  // xor ecx, ecx
        Rejects((std::string("The update calling a derivation that inverts nothing (") + shape + ")").c_str(), f,
                "view matrix: expected one tail jump or call into a transform-to-view inversion with rcx at the render camera "
                "(+0x1350), found 0");
    }
    {
        Faults f;
        f.second_update_caller = true;
        Rejects("Two calls to the view manager update", f, "view manager update: expected one caller, found 2");
    }
    {
        Faults f;
        f.hidden_update_caller = true;
        const Fixture fx({}, {}, false);
        char want[160];
        std::snprintf(want, sizeof(want), "view manager update: 2 rel32 references to 0x%X in .text but 1 decoded", fx.expected.viewManagerUpdate);
        Rejects("A second call to the view manager update after an EVEX instruction", f, want);
    }
    {
        Faults f;
        f.three_cameras = true;
        Rejects("A view manager constructor building three cameras", f,
                "view manager: expected one constructor building four evenly spaced cameras, found 0");
    }
    {
        Faults f;
        f.no_photo_mode_rtti = true;
        Rejects("A camera class missing from the RTTI", f, "rtti: expected one primary vtable for .?AVPhotoModeCamera@romu@@, found 0");
    }
    {
        Faults f;
        f.duplicate_vtable = true;
        Rejects("A camera class with two primary vtables", f, "rtti: expected one primary vtable for .?AVCarCamera@romu@@, found 2");
    }
    {
        Faults f;
        f.second_camera_ctor = true;
        Rejects("Two functions seeding a camera", f, "camera constructor: expected one function seeding near/far/fov, found 2");
    }
    {
        Faults f;
        f.controller_twice = true;
        const Fixture fx({}, {}, false);
        char want[160];
        std::snprintf(want, sizeof(want), "view manager: controller vtable 0x%X constructed at both +0x400 and +0xB00",
                      fx.vtables.at("romu::GarageCamera"));
        Rejects("One controller constructed at two offsets", f, want);
    }
    {
        Faults f;
        f.second_active_field = true;
        Rejects("Two fields pointed at every controller", f, "view manager: expected one field pointed at three or more controllers, found 2");
    }
    {
        Layout l;
        l.active_controller = l.controller_base + 0x10;
        Rejects("The active controller field inside a controller", {}, "view manager: the active controller field +0x410 is inside a controller", l);
    }
    {
        Faults f;
        f.second_countdown_tick = true;
        Rejects("Two countdown ticks", f, "value race_running: race phase: expected one countdown tick, found 2");
    }
    {
        Faults f;
        f.countdown_call = "corrected";
        Resolves("The countdown tick correcting the countdown in a call, as the build of 2026-12-10 does", Layout{}, f);
        Resolves("The same, with every address, static, vtable and field moved", Relocated(), f);
        f.second_countdown_tick = true;
        Rejects("A corrected countdown tick and a plain one", f, "value race_running: race phase: expected one countdown tick, found 2");
        f.second_countdown_tick = false;
        for (const char* shape : {"static_first", "no_cl"}) {
            f.countdown_call = shape;
            Resolves((std::string("The corrected countdown tick, ") + shape).c_str(), Layout{}, f);
        }
        for (const char* shape : {"unsigned", "joined", "short_js"}) {
            f.countdown_call = shape;
            Rejects((std::string("The corrected countdown tick broken, ") + shape).c_str(), f,
                    "value race_running: race phase: expected one countdown tick, found 0");
        }
    }
    {
        Faults f;
        f.no_gameplay_reader = true;
        Rejects("Nothing reads the race phase through the GameplayState static", f,
                "value race_running: race phase: nothing reads +0x15D0 through the romu::GameplayState static");
    }
    {
        Faults f;
        f.undersized_gameplay_state = true;
        Rejects("A GameplayState allocation too small for the race phase", f,
                "value race_running: race phase: +0x15D0 / +0x1574 do not fit a romu::GameplayState of 0x15D0 bytes");
    }
    {
        Faults f;
        f.second_gameplay_static = true;
        Rejects("GameplayState stored into two statics", f,
                "value race_running: romu::GameplayState: expected one static holding the singleton, found 2");
    }
    RejectsBrokenImages();
}

// ---- the installed games ---------------------------------------------------

struct Mapped {
    std::vector<std::uint8_t> bytes;
    std::uint64_t imageBase = 0;
};

std::uint32_t U32(const std::vector<std::uint8_t>& b, std::size_t at) {
    std::uint32_t x;
    std::memcpy(&x, b.data() + at, 4);
    return x;
}

bool MapFromFile(const std::string& path, Mapped& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::vector<std::uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (file.size() < 0x400) return false;
    const std::uint32_t nt = U32(file, 0x3C), opt = nt + 0x18;
    const std::uint32_t sizeOfImage = U32(file, opt + 0x38), sizeOfHeaders = U32(file, opt + 0x3C);
    std::memcpy(&out.imageBase, file.data() + opt + 0x18, 8);
    out.bytes.assign(sizeOfImage, 0);
    std::memcpy(out.bytes.data(), file.data(), sizeOfHeaders);
    std::uint16_t nsec, optSize;
    std::memcpy(&nsec, file.data() + nt + 6, 2);
    std::memcpy(&optSize, file.data() + nt + 0x14, 2);
    for (std::uint16_t i = 0; i < nsec; ++i) {
        const std::uint32_t s = opt + optSize + i * 40u;
        const std::uint32_t vsize = U32(file, s + 8), rva = U32(file, s + 12), rawSize = U32(file, s + 16), raw = U32(file, s + 20);
        const std::uint32_t n = rawSize < vsize ? rawSize : vsize;
        if (raw + n > file.size() || rva + n > sizeOfImage) return false;
        std::memcpy(out.bytes.data() + rva, file.data() + raw, n);
    }
    return true;
}

// What discovery has to find in each build it has been checked against, known
// by the PE header. The Wreckfest rows are what Wreckfest.toml pinned before
// these recipes: the pipeline, race session and pause as wreckfest-headtracking
// ships them (src/builds/steam_offsets.cpp and gdk_offsets.cpp), and the
// Steam build's car count, front end and flow state from the profile's own row
// (it pinned none of those for Game Pass). The Wreckfest 2 row is what
// discovery found in that build before Wreckfest's recipes joined it, so a
// change to a step the two share shows here.
struct Expected {
    const char* build;
    std::uint32_t timeDateStamp, sizeOfImage;
    profile::Pipeline pipeline;
    std::map<std::string, profile::Chain> values;
    std::optional<DriverRig> driverRig;
};

const std::vector<Expected>& Expectations() {
    using W = profile::Chain::Width;
    static const std::vector<Expected> rows = {
        {"Wreckfest Steam",
         0x6509731D,
         0x0B43A000,
         {0x002E7FB0, 0x00F02040, 0x014FE040, 0x68, true, 0x10, 0x30},
         {{"race_session", {0x01854F67, {}, W::U8, {}}},
          {"front_end", {0x019DF782, {}, W::U8, {}}},
          {"paused", {0x014FDAF8, {0x30, 0x46}, W::U8, {}}},
          // The FNV-1a hashes of the profile's states, in its order, as the
          // exe compares them (its ENTER and EXIT events are 0xB57994AD and
          // 0x79836105 the same way).
          {"flow_state", {0xC, {}, W::U32, {0x0F956DA1, 0x2FED6156, 0xEF0851B5}, 0x0062A160}}},
         std::nullopt},
        {"Wreckfest Game Pass 1.4.3.0",
         0x6034C5CE,
         0x0B1F8000,
         {0x00289F20, 0x00E1C530, 0x0133A7D8, 0x68, true, 0x10, 0x30},
         {{"race_session", {0x0133C146, {}, W::U8, {}}}, {"paused", {0x0133A420, {0x30, 0x46}, W::U8, {}}}},
         std::nullopt},
        {"Wreckfest 2 Steam",
         0x6AE1DF2C,
         0x04F7F000,
         {0x000D1C00, 0x00B106F0, 0x015D3708, 0x1360, false, 0x10, 0x28},
         {{"paused", {0x015D33C8, {0x70, 0x59}, W::U8, {}}}, {"race_running", {0x015D3718, {0x15D0}, W::U32, {2, 3}}}},
         DriverRig{0x2C81C0, {0x457E70, 0x457F00}, 0x14E8, 0xCC8, 0xB0, 0x178, 0xA0, 0x30, 0x1A8, 0xC4, 0xC8}},
    };
    return rows;
}

void InstalledGame(const std::string& path) {
    std::printf("The installed %s\n", path.c_str());
    Mapped img;
    if (!Check(MapFromFile(path, img), "the exe maps")) return;
    const std::string exe = path.substr(path.find_last_of("\\/") + 1);
    const profile::Profile prof = Shipped(exe == "Wreckfest2.exe" ? "Wreckfest2.toml" : "Wreckfest.toml");
    const auto t0 = std::chrono::steady_clock::now();
    const Resolution r = Resolve({img.bytes.data(), img.bytes.size(), img.imageBase}, prof);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  resolved in %lld ms\n", static_cast<long long>(ms));
    if (!r.found) std::printf("  failed: %s\n", r.why.c_str());
    if (!Check(r.found.has_value(), "its profile resolves")) return;
    for (const auto& [cls, vt] : r.found->vtables) std::printf("  %s vtable 0x%X\n", cls.c_str(), vt);
    for (const std::string& n : r.found->notes) std::printf("  %s\n", n.c_str());
    for (const auto& [name, recipe] : prof.recipes) Check(r.found->values.count(name), ("the " + name + " recipe finds a value").c_str());
    if (prof.head) Check(r.found->driverRig.has_value(), "the driver rig is found");

    const Image header(img.bytes.data(), img.bytes.size(), img.imageBase);
    const std::uint32_t stamp = header.TimeDateStamp(), size = header.SizeOfImage();
    const Expected* row = nullptr;
    for (const Expected& e : Expectations())
        if (e.timeDateStamp == stamp && e.sizeOfImage == size) row = &e;
    if (row == nullptr) {
        std::printf("  no expectations for time_date_stamp 0x%08X size_of_image 0x%08X: only resolution is checked\n", stamp, size);
        return;
    }
    std::printf("  the %s build\n", row->build);
    Check(r.found->pipeline == row->pipeline, "the camera pipeline is the one expected");
    for (const auto& [name, chain] : row->values)
        Check(r.found->values.count(name) && r.found->values.at(name) == chain, ("the " + name + " value is the one expected").c_str());
    if (row->driverRig) Check(r.found->driverRig && *r.found->driverRig == *row->driverRig, "the driver rig is the one expected");
}

}  // namespace

// A step that throws is one failure, and the steps after it still run.
void Run(const char* name, void (*step)()) {
    try {
        step();
    } catch (const std::exception& e) {
        Check(false, (std::string(name) + " threw: " + e.what()).c_str());
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("Bugbear backend tests\n=====================\n");
    Run("FrameRoundTrip", FrameRoundTrip);
    Run("PoseMatchesFleetMods", PoseMatchesFleetMods);
    Run("ShippedProfiles", ShippedProfiles);
    Run("ProfileRefusals", ProfileRefusals);
    Run("SyntheticImages", SyntheticImages);
    Run("HeldViewManagers", HeldViewManagers);
    Run("RegisterClobbers", RegisterClobbers);
    Run("RaceSessions", RaceSessions);
    Run("FlowStates", FlowStates);
    Run("DriverRigs", DriverRigs);
    Run("TurnsAsSeenInGame", TurnsAsSeenInGame);

    const char* exes = std::getenv("BUGBEAR_GAME_EXES");
    if (exes == nullptr || *exes == '\0') {
        std::printf("No installed game named in BUGBEAR_GAME_EXES: the real-image check did not run.\n");
    } else {
        std::string list = exes;
        for (std::size_t start = 0; start <= list.size();) {
            const std::size_t end = list.find(';', start);
            const std::string one = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!one.empty()) {
                try {
                    InstalledGame(one);
                } catch (const std::exception& e) {
                    Check(false, ("InstalledGame " + one + " threw: " + e.what()).c_str());
                }
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    return bb_test::Summary("bugbear");
}
