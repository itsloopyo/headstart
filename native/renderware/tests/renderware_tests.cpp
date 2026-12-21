// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <fstream>
#include <sstream>
#include <vector>

#include <cameraunlock/camera/head_bones.h>

#include "check.h"
#include "rw_camera.h"
#include "rw_clip2d.h"
#include "rw_copies.h"
#include "rw_entity_cull.h"
#include "rw_first_person.h"
#include "rw_frame_rate.h"
#include "rw_fxaa_shader.h"
#include "rw_glow_math.h"
#include "rw_head.h"
#include "rw_live.h"
#include "rw_math.h"
#include "rw_packed.h"
#include "rw_profile.h"
#include "rw_reticle.h"
#include "rw_types.h"
#include "rw_view.h"
#include "rw_walk.h"
#include "rw_widescreen.h"
#include "../../common/tests/profile_dirs.h"
#include "../../common/tests/wine.h"

namespace head_bones = ::cameraunlock::camera::head_bones;

using namespace uht::rw;
using uht::kPi;
using uht::test::Near;
using uht::test::Throws;

namespace {

// The layout the fakes below are laid out by, set as the tests start. The
// offsets are none of the games' own, so a read that skips the layout for a
// fixed offset fails here.
constexpr std::size_t kModellingAt = 0x14, kLtmAt = 0x58, kRootAt = 0xA8, kChildAt = 0xA0, kNextAt = 0xA4;
constexpr std::size_t kViewWindowAt = 0x6C, kNearPlaneAt = 0x7C, kNormalAt = 0x14;
constexpr std::size_t kNodeSize = 0x18, kNodeFlags = 0x0C, kMatrixSize = 0x38;
constexpr std::size_t kHierarchyCount = 0x10, kHierarchyMatrices = 0x14, kHierarchyNodes = 0x1C, kHierarchyHeaderWords = 8;
constexpr std::size_t kHAnimFlags = 0x04, kHAnimCount = 0x08, kHAnimMatrices = 0x0C, kHAnimNodes = 0x14, kHAnimParentFrame = 0x18;
constexpr std::size_t kHAnimNodeSize = 0x18, kHAnimNodeFlags = 0x0C;
const std::map<std::string, std::uint32_t> kTestLayout{
    {"frame_modelling", kModellingAt}, {"frame_ltm", kLtmAt}, {"frame_root", kRootAt}, {"frame_child", kChildAt}, {"frame_next", kNextAt},
    {"camera_view_window", kViewWindowAt}, {"camera_near_plane", kNearPlaneAt}, {"col_point_normal", kNormalAt},
    {"hierarchy_count", kHierarchyCount}, {"hierarchy_matrices", kHierarchyMatrices}, {"hierarchy_nodes", kHierarchyNodes}, {"hierarchy_node_size", kNodeSize},
    {"hierarchy_node_flags", kNodeFlags}, {"hierarchy_matrix_size", kMatrixSize},
    {"hanim_flags", kHAnimFlags}, {"hanim_count", kHAnimCount}, {"hanim_matrices", kHAnimMatrices}, {"hanim_nodes", kHAnimNodes},
    {"hanim_parent_frame", kHAnimParentFrame}, {"hanim_node_size", kHAnimNodeSize}, {"hanim_node_flags", kHAnimNodeFlags},
};

// `text` with a [layout] naming the keys the rest of it needs, each a capture
// of a shape no fake image holds. Keys are added as the parser asks for them;
// a text that fails for any other reason comes back as it then stands.
std::string WithLayout(const std::string& text) {
    std::vector<std::string> keys{"frame_modelling", "frame_ltm"};
    for (;;) {
        std::string out = text + "\n[layout]\n";
        for (const std::string& k : keys) out += k + " = \"layout_" + k + "\"\n";
        out += "[[find]]\ncode = \"0F 0B 0F 0B 0F 0B";
        for (const auto& [k, v] : kTestLayout) out += " <layout_" + k + ":u8>";
        out += "\"\n";
        try {
            profile::Parse(out, "layout");
            return out;
        } catch (const std::exception& e) {
            const std::string why = e.what();
            const std::size_t at = why.find("[layout] needs ");
            if (at == std::string::npos) return out;
            const std::size_t from = at + std::strlen("[layout] needs ");
            const std::string key = why.substr(from, why.find(',', from) - from);
            if (std::find(keys.begin(), keys.end(), key) != keys.end()) return out;
            keys.push_back(key);
        }
    }
}

profile::Profile ParseT(const std::string& text, const std::string& source) { return profile::Parse(WithLayout(text), source); }

// live::Set with the [layout] captures WithLayout's shape names found at the test layout.
void SetLive(std::map<std::string, profile::ValueSpec> values, find::Names found) {
    for (const auto& [k, v] : kTestLayout) found["layout_" + k] = v;
    live::Set(std::move(values), std::move(found));
}

Layout TestLayout() {
    Layout l;
    l.frameModelling = kModellingAt, l.frameLtm = kLtmAt, l.frameRoot = kRootAt, l.frameChild = kChildAt, l.frameNext = kNextAt;
    l.cameraViewWindow = kViewWindowAt, l.cameraNearPlane = kNearPlaneAt, l.colPointNormal = kNormalAt;
    l.hierarchyCount = kHierarchyCount, l.hierarchyMatrices = kHierarchyMatrices, l.hierarchyNodes = kHierarchyNodes;
    l.hierarchyNodeSize = kNodeSize, l.hierarchyNodeFlags = kNodeFlags, l.hierarchyMatrixSize = kMatrixSize;
    l.hanimFlags = kHAnimFlags, l.hanimCount = kHAnimCount, l.hanimMatrices = kHAnimMatrices, l.hanimNodes = kHAnimNodes;
    l.hanimParentFrame = kHAnimParentFrame, l.hanimNodeSize = kHAnimNodeSize, l.hanimNodeFlags = kHAnimNodeFlags;
    return l;
}

bool NearV(const V3& a, const V3& b, double t = 1e-6) { return Near(a.x, b.x, t) && Near(a.y, b.y, t) && Near(a.z, b.z, t); }

// A RenderWare camera frame looking along `forward` with `up`, its right
// pointing to screen left as RenderWare's own cameras keep it.
Affine Frame(const V3& forward, const V3& up, const V3& eye) {
    const V3 f = Normalized(forward);
    const V3 u = Normalized(up - f * Dot(up, f));
    const V3 screenRight = Cross(f, u);  // right-handed world
    return {screenRight * -1.0, u, f, eye};
}

void FrameConversion() {
    // Looking north (+Y), Z up: the shared frame's yaw is -90 (Y is negated).
    const Affine north = Frame({0, 1, 0}, {0, 0, 1}, {10, 20, 3});
    CHECK(Handedness(north) == 1);
    const CameraAxes axes = Axes(north, Handedness(north));
    CHECK(NearV(axes.screenRight, {1, 0, 0}));
    uht::Vec3 eye{};
    uht::Rot rot{};
    ToShared(axes, 100.0, eye, rot);
    CHECK(Near(rot.yaw, -90, 1e-6) && Near(rot.pitch, 0, 1e-6) && Near(rot.roll, 0, 1e-6));
    CHECK(Near(eye.x, 1000) && Near(eye.y, -2000) && Near(eye.z, 300));

    // Round trip of a pitched, rolled, turned camera.
    const Affine tilted = Frame({0.3, 0.8, -0.4}, {0.1, -0.2, 1}, {-5, 7, 1.5});
    const CameraAxes t = Axes(tilted, 1);
    ToShared(t, 100.0, eye, rot);
    const CameraAxes back = FromShared(eye, rot, 100.0);
    CHECK(NearV(back.forward, t.forward, 1e-9) && NearV(back.up, t.up, 1e-9) && NearV(back.screenRight, t.screenRight, 1e-9));
    CHECK(NearV(back.eye, t.eye, 1e-9));
    const Affine rebuilt = FrameOf(back, 1);
    CHECK(NearV(rebuilt.x, tilted.x, 1e-9) && NearV(rebuilt.y, tilted.y, 1e-9) && NearV(rebuilt.z, tilted.z, 1e-9));

    // A camera whose `right` points to screen right converts the same way.
    const Affine mirrored{tilted.x * -1.0, tilted.y, tilted.z, tilted.t};
    CHECK(Handedness(mirrored) == -1);
    const CameraAxes m = Axes(mirrored, -1);
    CHECK(NearV(m.screenRight, t.screenRight, 1e-12));
    CHECK(NearV(FrameOf(m, -1).x, mirrored.x, 1e-12));

    // A yaw to the right in the shared frame turns a north-facing camera east.
    ToShared(axes, 100.0, eye, rot);
    rot.yaw += 90;
    CHECK(NearV(FromShared(eye, rot, 100.0).forward, {1, 0, 0}, 1e-9));
}

void CopiesFollowThePose() {
    const Affine clean = Frame({0, 1, 0}, {0, 0, 1}, {100, 200, 10});
    const Affine posed = Frame({0.5, 0.86, 0.1}, {0, 0, 1}, {100.2, 200, 10.1});
    const Affine delta = Compose(posed, InverseRigid(clean));
    CHECK(NearV(Compose(delta, clean).t, posed.t, 1e-9));
    CHECK(NearV(Compose(delta, clean).z, posed.z, 1e-9));
    // A camera-to-world copy with its own axis order (GTA's right, forward, up).
    const Affine gta{clean.x * -1.0, clean.z, clean.y, clean.t};
    const Affine gtaPosed = Compose(delta, gta);
    CHECK(NearV(gtaPosed.y, posed.z, 1e-9) && NearV(gtaPosed.z, posed.y, 1e-9) && NearV(gtaPosed.t, posed.t, 1e-9));
    // A world-to-camera copy takes the posed eye to the origin and the posed
    // forward to its own forward axis.
    const Affine view = InverseRigid(gta);
    const Affine viewPosed = Compose(view, InverseRigid(delta));
    CHECK(NearV(viewPosed.Point(posed.t), {0, 0, 0}, 1e-9));
    CHECK(NearV(viewPosed.Vector(posed.z), {0, 1, 0}, 1e-9));
    CHECK(OrthonormalError(viewPosed) < 1e-9);
    CHECK(CopyMatches(view, false, clean, 0.05) && !CopyMatches(view, false, posed, 0.05));
    CHECK(CopyMatches(gta, true, clean, 0.05) && !CopyMatches(gta, true, posed, 0.05));
    CHECK(NearV(PosedCopy(view, false, delta).Point(posed.t), {0, 0, 0}, 1e-9));
    CHECK(NearV(PosedCopy(gta, true, delta).t, posed.t, 1e-9));
}

// Bully's camera inverse (0x4F1F10): a matrix from the camera frame's world
// matrix with its at in the second row and its up in the third, inverted.
// IsSphereVisible takes a centre through it and reads depth from y. In first
// person the frame holds the view when the pose goes on, not the game's
// camera the inverse was made from, so the copy is moved from that camera.
void BullyCameraInverseFollowsThePose() {
    const Affine game = Frame({0, 1, 0}, {0, 0, 1}, {100, 200, 10});
    const Affine view = Frame({0.6, 0.8, 0}, {0, 0, 1}, {101, 201, 11.5});
    const Affine posed = Frame({0.9, 0.3, 0.2}, {0, 0, 1}, {101.05, 201, 11.5});
    const auto inverseOf = [](const Affine& frame) { return InverseRigid(Affine{frame.x, frame.z, frame.y, frame.t}); };
    const Affine copy = inverseOf(game);
    CHECK(CopyMatches(copy, false, game, 0.05) && !CopyMatches(copy, false, view, 0.05));
    const Affine moved = PosedCopy(copy, false, Compose(posed, InverseRigid(game)));
    const Affine wanted = inverseOf(posed);
    CHECK(NearV(moved.x, wanted.x, 1e-9) && NearV(moved.y, wanted.y, 1e-9) && NearV(moved.z, wanted.z, 1e-9) &&
          NearV(moved.t, wanted.t, 1e-9));
    const V3 ahead = posed.t + posed.z * 5.0;
    CHECK(NearV(moved.Point(ahead), {0, 5, 0}, 1e-9));

    // In memory: a copy standing at the reference is posed and the write kept
    // for the put back; one made from another camera is left as it is.
    Matrix held{}, other{};
    ToMatrix(copy, held);
    ToMatrix(inverseOf(view), other);
    held.flags = 0x1234;
    const Matrix heldBefore = held, otherBefore = other;
    const auto address = [](const Matrix& m) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m)); };
    profile::ValueSpec spec;
    spec.width = profile::Width::Matrix;
    spec.at = {"held"};
    std::map<std::string, profile::ValueSpec> values{{"held_copy", spec}};
    spec.at = {"other"};
    values["other_copy"] = spec;
    SetLive(values, {{"held", address(held)}, {"other", address(other)}});
    profile::CameraCopy a, b;
    a.value = "held_copy", a.toWorld = false;
    b.value = "other_copy", b.toWorld = false;
    copies::Poser poser;
    std::vector<copies::Write> writes;
    poser.Pose({a, b}, game, Compose(posed, InverseRigid(game)), 1.0, "game's camera", 0, 0, writes);
    CHECK(writes.size() == 1 && writes[0].at == &held);
    CHECK(std::memcmp(&writes[0].before, &heldBefore, sizeof(Matrix)) == 0 && std::memcmp(&writes[0].after, &held, sizeof(Matrix)) == 0);
    CHECK(held.flags == 0x1234 && NearV(FromMatrix(held).Point(ahead), {0, 5, 0}, 1e-4));
    CHECK(std::memcmp(&other, &otherBefore, sizeof(Matrix)) == 0);
    SetLive({}, {});
}

void Reticle() {
    const CameraAxes c = Axes(Frame({0, 1, 0}, {0, 0, 1}, {0, 0, 0}), 1);
    double fx = 0, fy = 0;
    // A point through a screen fraction projects back to that fraction.
    const V3 ray = RayThrough(c, 0.53, 0.4, 0.7, 0.525);
    CHECK(Project(c, ray * 50.0, 0.7, 0.525, fx, fy));
    CHECK(Near(fx, 0.53, 1e-9) && Near(fy, 0.4, 1e-9));
    // The centre is straight ahead; up the screen is up the world.
    CHECK(NearV(RayThrough(c, 0.5, 0.5, 0.7, 0.525), {0, 1, 0}, 1e-12));
    CHECK(RayThrough(c, 0.5, 0.2, 0.7, 0.525).z > 0);
    CHECK(RayThrough(c, 0.8, 0.5, 0.7, 0.525).x > 0);
    // Turned 10 degrees right, the aim point lands left of where it was drawn.
    const double a = 10 * 3.14159265358979323846 / 180;
    const CameraAxes turned = Axes(Frame({std::sin(a), std::cos(a), 0}, {0, 0, 1}, {0, 0, 0}), 1);
    CHECK(Project(turned, ray * 50.0, 0.7, 0.525, fx, fy));
    CHECK(fx < 0.53 && Near(fy, 0.4, 0.01));
    CHECK(!Project(c, {0, -10, 0}, 0.7, 0.525, fx, fy));
    CHECK(Near(HorizontalFovDeg(1.0), 90.0, 1e-9));
}

const char* kProfile = R"(schema = 1
[game]
name = "Test"
exe = "test.exe"
engine = "renderware"

[camera]
pointer = "scene_camera"

[render]
pose_at = "construct_render_list"

[[camera_copy]]
value = "camera_matrix"
kind = "to_camera"

[reticle]
x = "crosshair_x"
y = "crosshair_y"
distance_m = 80

[ads]
aiming = "cam_mode=SNIPER|7"

[collision]
enabled = false

[names.cam_mode]
FOLLOW_PED = 4
SNIPER = 7

[[gate]]
kind = "while_true"
path = "menu"
reason = "a menu is up"

[[gate]]
kind = "while_false"
path = "cam_mode=FOLLOW_PED|SNIPER"
reason = "a camera the player does not drive"

[[find]]
code = "A1 <scene_camera:abs> B9 <the_camera:abs> E8 <construct_render_list:rel>"

[[find]]
code = "0F B6 ?? <active_cam_field:u8> 69 ?? <cam_stride:u32> 66 8B ?? <cam_mode_field:u32>"

[[find]]
code = "D8 0D <crosshair_x:abs> D8 0D <crosshair_y:abs> 80 3D <menu:abs> 00 8D ?? <camera_matrix_field:u32>"

[values]
scene_camera = { at = "scene_camera", width = "ptr" }
camera_matrix = { at = "the_camera + camera_matrix_field", width = "matrix" }
crosshair_x = { at = "crosshair_x", width = "f32" }
crosshair_y = { at = "crosshair_y", width = "f32" }
menu = { at = "menu", width = "u8" }
active_cam = { at = "the_camera + active_cam_field", width = "u8" }
cam_mode = { at = "the_camera + cam_mode_field", index = "active_cam", stride = "cam_stride", width = "i16" }
)";

std::string Replace(std::string s, const std::string& from, const std::string& to) {
    const std::size_t at = s.find(from);
    if (at != std::string::npos) s.replace(at, from.size(), to);
    return s;
}

// Replace, but a pattern that is not there fails the test rather than leaving
// the text as it was (a Throws check on unchanged text would test nothing).
std::string Must(const std::string& s, const std::string& from, const std::string& to) {
    CHECK(s.find(from) != std::string::npos);
    return Replace(s, from, to);
}

// Whether f throws with `needle` in its message.
bool ThrowsWith(const std::function<void()>& f, const std::string& needle) {
    try {
        f();
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(needle) != std::string::npos) return true;
        std::printf("  threw, but with: %s\n", e.what());
    }
    return false;
}

void Profiles() {
    const profile::Profile p = ParseT(kProfile, "test.toml");
    CHECK(p.name == "Test" && p.poseAt == "construct_render_list" && p.cameraPointer == "scene_camera");
    CHECK(p.copies.size() == 1 && !p.copies[0].toWorld);
    CHECK(p.reticle && Near(p.reticle->shared.distanceCm, 8000));
    CHECK(p.gates.size() == 2 && p.gates[1].path.oneOf == std::vector<std::int64_t>({4, 7}));
    CHECK(p.ads && p.ads->aiming[0].oneOf == std::vector<std::int64_t>({7, 7}));
    CHECK(p.finds.size() == 4 && p.values.size() == 7);
    const profile::ValueSpec& mode = p.values.at("cam_mode");
    CHECK(mode.at == std::vector<std::string>({"the_camera", "cam_mode_field"}) && mode.index == "active_cam" && mode.stride == "cam_stride");
    CHECK(profile::FunctionsUsed(p) == std::vector<std::string>({"construct_render_list"}));
    const std::vector<std::string> used = profile::ValuesUsed(p);
    CHECK(std::find(used.begin(), used.end(), "active_cam") != used.end());

    // Each of these is refused at load.
    CHECK(Throws([] { ParseT(Replace(kProfile, "width = \"u8\" }", "widht = \"u8\" }"), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "menu = { at = \"menu\", width = \"u8\" }\n", ""), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "SNIPER|7", "SNIPR|7"), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "kind = \"to_camera\"", "kind = \"camera\""), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "width = \"matrix\"", "width = \"f32\""), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "[collision]\nenabled = false", "[collision]\nenabled = true"), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "stride = \"cam_stride\", ", ""), "t"); }));
    // An index that leads back to its own value, directly or through another.
    for (const char* index : {"active_cam", "cam_mode"})
        CHECK(ThrowsWith([index] {
            ParseT(Must(kProfile, "active_cam_field\", width", std::string("active_cam_field\", index = \"") + index + "\", stride = \"cam_stride\", width"), "t");
        }, "back to itself"));
    CHECK(Throws([] { ParseT(Replace(kProfile, "SNIPER = 7", "SNIPER = 7\nUNUSED_VALUE = 3\n[names.nothing]\nX = 1"), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "engine = \"renderware\"", "engine = \"unreal\""), "t"); }));
    // A value at a name no shape captures, a function no shape captures, a
    // value nothing reads, a name captured by two shapes, a shape that needs a
    // name only a later shape captures, and a shape that does not read.
    CHECK(Throws([] { ParseT(Replace(kProfile, "at = \"menu\"", "at = \"menus\""), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "pose_at = \"construct_render_list\"", "pose_at = \"construct\""), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "[values]\n", "[values]\nspare = { at = \"menu\", width = \"u8\" }\n"), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "<camera_matrix_field:u32>", "<camera_matrix_field:u32> <scene_camera:abs>"), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "B9 <the_camera:abs>", "B9 <the_camera:abs> {menu}"), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "0F B6 ?? <active_cam_field:u8>", "0F B6 ?? <active_cam_field:u9>"), "t"); }));
    CHECK(Throws([] { ParseT(Replace(kProfile, "code = \"A1 <scene_camera:abs>", "in = \"menu\"\nspan = 4\ncode = \"A1 <scene_camera:abs>"), "t"); }));
    // A profile that reads nothing needs no shape but the one finding its frame and view window.
    const std::string bareText = "schema = 1\n[game]\nname = \"B\"\nexe = \"b.exe\"\nengine = \"renderware\"\n[collision]\nenabled = false\n";
    const profile::Profile bare = ParseT(bareText, "b");
    CHECK(bare.finds.size() == 1 && bare.values.empty() && bare.layout.size() == 3);
    CHECK(Throws([&] { profile::Parse(bareText, "b"); }));

    // Every shipped profile loads, names its game, and places every value it
    // reads at names its shapes capture.
    int shipped = 0;
    for (const auto& entry : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (entry.path().extension() != ".toml") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        bool ok = false;
        try {
            const profile::Profile shippedProfile = profile::Parse(text.str(), entry.path().string());
            ok = !shippedProfile.name.empty() && !shippedProfile.exes.empty();
        } catch (const std::exception& e) {
            std::printf("%s\n", e.what());
        }
        CHECK(ok);
        ++shipped;
    }
    CHECK(shipped > 0 || ShippedProfileDirs(UHT_PROFILES_DIR).empty());
}

// Fake RenderWare objects in this process's memory: an RwCamera whose
// callbacks point into a pretend code range, its frame and its raster.
struct FakeCamera {
    alignas(4) std::uint8_t camera[0x188]{};
    alignas(4) std::uint8_t frame[0xA4]{};
    alignas(4) std::uint8_t raster[0x34]{};

    FakeCamera(int width, int height, std::uint8_t rasterType, std::uint32_t code) {
        camera[camera::kType] = kTypeCamera;
        Put(camera, camera::kFrame, Address(frame));
        Put(camera, camera::kSync, code);
        Put(camera, camera::kProjection, 1);
        Put(camera, camera::kBeginUpdate, code + 0x10);
        Put(camera, camera::kEndUpdate, code + 0x20);
        Put(camera, camera::kFrameBuffer, Address(raster));
        frame[frame::kType] = kTypeFrame;
        Put(raster, raster::kWidth, static_cast<std::uint32_t>(width));
        Put(raster, raster::kHeight, static_cast<std::uint32_t>(height));
        raster[raster::kType] = rasterType;
    }
    static std::uint32_t Address(const void* p) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p)); }
    static void Put(std::uint8_t* at, std::size_t offset, std::uint32_t v) { std::memcpy(at + offset, &v, 4); }
};

void Discovery() {
    constexpr std::uint32_t kCode = 0x00401000;
    const discovery::IsReadable readable = [](std::uintptr_t a, std::size_t n) {
        return !IsBadReadPtr(reinterpret_cast<const void*>(a), n);
    };
    const discovery::IsCode code = [](std::uintptr_t a) { return a >= kCode && a < kCode + 0x1000; };
    auto* scene = new FakeCamera(2560, 1440, kRasterTypeCamera, kCode);
    auto* mirror = new FakeCamera(512, 256, kRasterTypeCameraTexture, kCode);
    auto* shadow = new FakeCamera(1024, 1024, kRasterTypeCamera, kCode);
    auto* broken = new FakeCamera(2560, 1440, kRasterTypeCamera, kCode);
    FakeCamera::Put(broken->camera, camera::kBeginUpdate, 0x12345678);  // not in code

    discovery::Camera c;
    CHECK(discovery::LooksLikeCamera(reinterpret_cast<std::uintptr_t>(scene->camera), readable, code, c));
    CHECK(c.width == 2560 && c.height == 1440 && c.rasterType == kRasterTypeCamera);
    CHECK(!discovery::LooksLikeCamera(reinterpret_cast<std::uintptr_t>(broken->camera), readable, code, c));
    CHECK(!discovery::LooksLikeCamera(reinterpret_cast<std::uintptr_t>(scene->frame), readable, code, c));

    // Globals: two pointers to the scene camera, one each to the others.
    std::vector<std::uint32_t> globals = {0, FakeCamera::Address(scene->camera), 7, FakeCamera::Address(mirror->camera),
                                          FakeCamera::Address(scene->camera), FakeCamera::Address(shadow->camera),
                                          FakeCamera::Address(broken->camera)};
    const std::vector<std::pair<std::uintptr_t, std::size_t>> spans = {
        {reinterpret_cast<std::uintptr_t>(globals.data()), globals.size() * 4}};
    const std::vector<discovery::Camera> found = discovery::FromPointers(spans, readable, code);
    CHECK(found.size() == 3);
    std::string why;
    CHECK(discovery::ChooseScene(found, 2560, 1440, why) == reinterpret_cast<std::uintptr_t>(scene->camera));
    for (const discovery::Camera& f : found)
        if (f.object == reinterpret_cast<std::uintptr_t>(scene->camera)) CHECK(f.globals.size() == 2);
    // With a window of another size, the largest camera raster.
    CHECK(discovery::ChooseScene(found, 1920, 1080, why) == reinterpret_cast<std::uintptr_t>(scene->camera));
    // A mirror alone is not a scene camera.
    std::vector<discovery::Camera> mirrors;
    for (const discovery::Camera& f : found)
        if (f.rasterType != kRasterTypeCamera) mirrors.push_back(f);
    CHECK(discovery::ChooseScene(mirrors, 2560, 1440, why) == 0 && !why.empty());
    // Two cameras the size of the window tie.
    auto* twin = new FakeCamera(2560, 1440, kRasterTypeCamera, kCode);
    std::vector<discovery::Camera> both = found;
    CHECK(discovery::LooksLikeCamera(reinterpret_cast<std::uintptr_t>(twin->camera), readable, code, c));
    both.push_back(c);
    CHECK(discovery::ChooseScene(both, 2560, 1440, why) == 0);

    // Objects found where they lie, not through a pointer.
    const std::vector<std::pair<std::uintptr_t, std::size_t>> heap = {
        {reinterpret_cast<std::uintptr_t>(scene), sizeof(FakeCamera)}};
    const std::vector<discovery::Camera> objects = discovery::FromObjects(heap, readable, code);
    CHECK(objects.size() == 1 && objects[0].object == reinterpret_cast<std::uintptr_t>(scene->camera));
}

// [collision] and [head] read on top of the test profile.
std::string WithWorld(std::string s) {
    s = Replace(s, "[collision]\nenabled = false\n",
                "[collision]\nradius_cm = 20\nline_of_sight = \"line\"\nignore_entity = \"ignore\"\nplayer = \"ped\"\n"
                "vehicle = \"car\"\nin_vehicle = \"in_car\"\n[head]\nhead = \"head_frame\"\n");
    s = Replace(s, "[values]\n",
                "[[find]]\ncode = \"A3 <ignore_entity:abs> E8 <line:rel> 8B 0D <players:abs> 8B 81 <vehicle_field:u32> 80 B9 <in_vehicle_field:u32>\"\n"
                "[[find]]\ncode = \"8B 81 <head_node_field:u32> 8B 70 <node_frame_field:u8>\"\n[values]\n"
                "ignore = { at = \"ignore_entity\", width = \"ptr\" }\nped = { at = \"players\", width = \"ptr\" }\n"
                "car = { at = \"players\", hops = [\"vehicle_field\"], width = \"ptr\" }\n"
                "in_car = { at = \"players\", hops = [\"in_vehicle_field\"], width = \"u8\" }\n"
                "head_frame = { at = \"players\", hops = [\"head_node_field\", \"node_frame_field\"], width = \"ptr\" }\n");
    return s;
}

void CollisionAndHeadProfiles() {
    const std::string text = WithWorld(kProfile);
    const profile::Profile p = ParseT(text, "t");
    CHECK(p.collision && p.collision->shared.enabled && Near(p.collision->shared.radiusCm, 20));
    CHECK(p.collision->lineOfSight == "line" && p.collision->inVehicle && p.collision->inVehicle->value == "in_car");
    CHECK(p.head && p.head->head == "head_frame" && p.head->neck.empty());
    CHECK(p.values.at("head_frame").hops == std::vector<std::string>({"head_node_field", "node_frame_field"}));
    const std::vector<std::string> fns = profile::FunctionsUsed(p);
    CHECK(std::find(fns.begin(), fns.end(), "line") != fns.end());
    const std::vector<std::string> used = profile::ValuesUsed(p);
    for (const char* v : {"ignore", "ped", "car", "in_car", "head_frame"}) CHECK(std::find(used.begin(), used.end(), v) != used.end());

    // A lean kept out of walls needs the game's line test, and the test needs to know whom it skips.
    CHECK(Throws([&] { ParseT(Replace(text, "line_of_sight = \"line\"\n", ""), "t"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "player = \"ped\"\n", ""), "t"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "in_vehicle = \"in_car\"\n", ""), "t"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "E8 <line:rel>", "E8 <lines:rel>"), "t"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "\"node_frame_field\"], width = \"ptr\"", "\"node_frame_field\"], width = \"u32\""), "t"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "head = \"head_frame\"", "neck = \"head_frame\""), "t"); }));
    // Off, it may still name the line test, which the crosshair then traces.
    const profile::Profile off = ParseT(Replace(text, "radius_cm = 20", "enabled = false"), "t");
    CHECK(off.collision && !off.collision->shared.enabled && off.collision->lineOfSight == "line");
}

// An RwFrame in this process's memory.
struct alignas(16) FakeFrame {
    std::uint8_t bytes[0xB0]{};
    FakeFrame() { bytes[frame::kType] = kTypeFrame; }
    Matrix& M(std::size_t at) { return *reinterpret_cast<Matrix*>(bytes + at); }
    void Link(std::size_t at, const FakeFrame* f) {
        const auto v = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(f));
        std::memcpy(bytes + at, &v, 4);
    }
};

Affine Ltm(FakeFrame& f) { return FromMatrix(f.M(kLtmAt)); }
Affine Modelling(FakeFrame& f) { return FromMatrix(f.M(kModellingAt)); }
bool SameAffine(const Affine& a, const Affine& b, double t = 1e-5) {
    return NearV(a.x, b.x, t) && NearV(a.y, b.y, t) && NearV(a.z, b.z, t) && NearV(a.t, b.t, t);
}

// A body facing +Y at (10, 20, 5): root, torso under it, neck and an arm
// under the torso, head under the neck and a hat under the head. Each frame's modelling
// is its place in its parent; each LTM its place in the world.
struct Skeleton {
    FakeFrame root, torso, neck, arm, head, hat;
    std::uint32_t headPointer = 0, neckPointer = 0;

    Skeleton() {
        const Affine body{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {10, 20, 5}};
        Place(root, nullptr, body);
        Place(torso, &root, Offset({0, 0, 0.3}));
        Place(neck, &torso, Offset({0, 0, 0.3}));
        Place(head, &neck, Offset({0, 0, 0.1}));
        Place(hat, &head, Offset({0, 0.05, 0.15}));
        Place(arm, &torso, Offset({0.2, 0, 0.25}));
        root.Link(kChildAt, &torso);
        torso.Link(kChildAt, &neck);
        neck.Link(kNextAt, &arm);
        neck.Link(kChildAt, &head);
        head.Link(kChildAt, &hat);
        headPointer = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&head));
        neckPointer = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&neck));
    }
    static Affine Offset(const V3& t) { return {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, t}; }
    void Place(FakeFrame& f, FakeFrame* parent, const Affine& modelling) {
        ToMatrix(modelling, f.M(kModellingAt));
        ToMatrix(parent ? Compose(Ltm(*parent), modelling) : modelling, f.M(kLtmAt));
        f.Link(frame::kParent, parent);
        f.Link(kRootAt, &root);
    }
};

std::uint32_t Addr(const void* p) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p)); }

void HeadTurns() {
    Skeleton s;
    const std::string text = "schema = 1\n[game]\nname = \"H\"\nexe = \"h.exe\"\nengine = \"renderware\"\n"
                             "[collision]\nenabled = false\n[head]\nhead = \"head\"\nneck = \"neck\"\n"
                             "[[find]]\ncode = \"A1 <head_at:abs> A1 <neck_at:abs>\"\n"
                             "[values]\nhead = { at = \"head_at\", width = \"ptr\" }\nneck = { at = \"neck_at\", width = \"ptr\" }\n";
    const profile::Profile p = ParseT(text, "h");
    SetLive(p.values, {{"head_at", Addr(&s.headPointer)}, {"neck_at", Addr(&s.neckPointer)}});
    head::Install(p);
    constexpr double kDeg = 3.14159265358979323846 / 180;

    const Affine head0 = Ltm(s.head), hat0 = Ltm(s.hat), neck0 = Ltm(s.neck);
    const Affine headModel0 = Modelling(s.head), torso0 = Ltm(s.torso);
    uht::pose::HeadPose pose;
    pose.yaw = 30;
    head::Turn(pose);
    const Affine head1 = Ltm(s.head), hat1 = Ltm(s.hat), neck1 = Ltm(s.neck);
    // The whole turn: the head's forward (its `up`) goes 30 degrees to the body's right, which is +X.
    CHECK(NearV(head1.y, {std::sin(30 * kDeg), std::cos(30 * kDeg), 0}, 1e-6));
    CHECK(NearV(head1.z, {0, 0, 1}, 1e-6));
    // The neck takes its share and stays where it was; the head stays on it.
    const double n = 30 * head_bones::kNeckShare * kDeg;
    CHECK(NearV(neck1.y, {std::sin(n), std::cos(n), 0}, 1e-6) && NearV(neck1.t, neck0.t));
    CHECK(NearV(head1.t, head0.t, 1e-6));
    // The hat is carried: the same place in the head as before.
    CHECK(SameAffine(Compose(InverseRigid(head1), hat1), Compose(InverseRigid(head0), hat0)));
    // The modelling matrices agree with the LTMs, so a sync of the tree draws the same.
    CHECK(SameAffine(Compose(Ltm(s.torso), Modelling(s.neck)), neck1));
    CHECK(SameAffine(Compose(neck1, Modelling(s.head)), head1));
    CHECK(SameAffine(Ltm(s.torso), torso0));

    head::Restore();
    CHECK(SameAffine(Ltm(s.head), head0) && SameAffine(Ltm(s.hat), hat0) && SameAffine(Modelling(s.head), headModel0));

    // Looking up tips the face up; a turn past a neck's reach stops at it.
    pose = {};
    pose.pitch = 20;
    head::Turn(pose);
    CHECK(Near(Ltm(s.head).y.z, std::sin(20 * kDeg), 1e-6));
    head::Restore();
    pose = {};
    pose.yaw = 170;
    head::Turn(pose);
    CHECK(NearV(Ltm(s.head).y, {std::sin(head_bones::kYawLimit * kDeg), std::cos(head_bones::kYawLimit * kDeg), 0}, 1e-6));
    head::Restore();
    CHECK(SameAffine(Ltm(s.head), head0));

    // The draw remakes the LTMs from the turned modelling, so they no longer
    // hold the bits the turn wrote; putting the head back still leaves them
    // clean, as the game's modelling makes them.
    pose = {};
    pose.yaw = 30;
    const Matrix armLtm = s.arm.M(kLtmAt), armModel = s.arm.M(kModellingAt);
    head::Turn(pose);
    const Affine neckTurned = Ltm(s.neck), headTurned = Ltm(s.head), hatTurned = Ltm(s.hat);
    for (FakeFrame* f : {&s.neck, &s.head, &s.hat}) f->M(kLtmAt).pos[0] += 1e-4f;
    const Matrix torsoLtm = s.torso.M(kLtmAt);
    head::Restore();
    CHECK(SameAffine(Ltm(s.head), head0) && SameAffine(Ltm(s.hat), hat0) && SameAffine(Ltm(s.neck), neck0));
    // Frames the turn did not move, the arm beside the neck among them, are left as they were.
    CHECK(std::memcmp(&s.torso.M(kLtmAt), &torsoLtm, sizeof(Matrix)) == 0);
    CHECK(std::memcmp(&s.arm.M(kLtmAt), &armLtm, sizeof(Matrix)) == 0);
    CHECK(std::memcmp(&s.arm.M(kModellingAt), &armModel, sizeof(Matrix)) == 0);

    // Before the camera begins its update the LTMs are last frame's, turned
    // head and all. The turn is made from this frame's modelling, so it is
    // one turn, not one more each frame.
    ToMatrix(neckTurned, s.neck.M(kLtmAt));
    ToMatrix(headTurned, s.head.M(kLtmAt));
    ToMatrix(hatTurned, s.hat.M(kLtmAt));
    head::Turn(pose);
    CHECK(SameAffine(Ltm(s.head), headTurned));
    CHECK(NearV(Ltm(s.head).y, {std::sin(30 * kDeg), std::cos(30 * kDeg), 0}, 1e-6));
    head::Restore();
    CHECK(SameAffine(Ltm(s.head), head0) && SameAffine(Modelling(s.head), headModel0));

    // A head value that leads to something other than an RwFrame (a skinned
    // ped's keyframe) is left alone.
    FakeFrame notAFrame;
    notAFrame.bytes[frame::kType] = 0x33;
    s.headPointer = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&notAFrame));
    const std::vector<std::uint8_t> before(reinterpret_cast<std::uint8_t*>(&notAFrame),
                                           reinterpret_cast<std::uint8_t*>(&notAFrame) + sizeof notAFrame);
    pose = {};
    pose.yaw = 30;
    head::Turn(pose);
    CHECK(std::memcmp(before.data(), &notAFrame, sizeof notAFrame) == 0);
    CHECK(SameAffine(Ltm(s.neck), neck0));
    head::Restore();
    SetLive({}, {});
}

}  // namespace

// A skinned ped's RpHAnimHierarchy, facing +X at (10, 20, 5): pelvis (1),
// spine (2) under it, an arm (31) and the neck (4) both under the spine, the
// head (5) under the neck and a little in front of it, its tip (6) under the
// head, a clavicle (21) under the neck as a biped has it, and a leg (41) under
// the pelvis. The spine, the arm and the head are pushed, so the neck hangs
// from the spine, the clavicle from the neck and the leg from the pelvis; the
// arm, the tip, the clavicle and the leg are leaves. The ped's clump is an
// RpClump only as far as its type.
struct Hierarchy {
    static constexpr int kNodes = 8;
    std::uint32_t object[8]{};
    alignas(16) Matrix matrices[kNodes]{};
    std::uint32_t nodes[kNodes][kHAnimNodeSize / 4]{};
    FakeFrame body;
    alignas(4) std::uint8_t clump[0x2C]{};
    std::uint32_t clumpPointer = 0;
    Affine bodyLtm{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}, {10, 20, 5}};

    // `flags` 0x4000 keeps the matrices relative to the body's frame.
    explicit Hierarchy(std::uint32_t flags) {
        const std::int32_t ids[kNodes] = {1, 2, 31, 4, 5, 6, 21, 41};
        const std::int32_t nodeFlags[kNodes] = {0, 0x2, 0x2 | 0x1, 0, 0x2, 0x1, 0x1, 0x1};
        const V3 at[kNodes] = {{0, 0, 0}, {0, 0, 0.3}, {0.2, 0, 0.5}, {0, 0, 0.6}, {0, 0.05, 0.7}, {0, 0.08, 0.85}, {-0.2, 0, 0.55}, {0.1, 0, -0.4}};
        ToMatrix(bodyLtm, body.M(kLtmAt));
        for (int i = 0; i < kNodes; ++i) {
            nodes[i][0] = static_cast<std::uint32_t>(ids[i]);
            nodes[i][kHAnimNodeFlags / 4] = static_cast<std::uint32_t>(nodeFlags[i]);
            const Affine local{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, at[i]};
            ToMatrix(flags & 0x4000 ? local : Compose(bodyLtm, local), matrices[i]);
        }
        object[kHAnimFlags / 4] = flags;
        object[kHAnimCount / 4] = kNodes;
        object[kHAnimMatrices / 4] = Addr(matrices);
        object[kHAnimNodes / 4] = Addr(nodes);
        object[kHAnimParentFrame / 4] = Addr(&body);
        clump[0] = kTypeClump;
        clumpPointer = Addr(clump);
    }
    Affine World(int i) {
        const Affine m = FromMatrix(matrices[i]);
        return object[kHAnimFlags / 4] & 0x4000 ? Compose(bodyLtm, m) : m;
    }
};

// The game's GetAnimHierarchyFromSkinClump, as the head calls it.
std::uint32_t g_hierarchyOfClump = 0, g_askedClump = 0;
std::uint32_t __cdecl HierarchyOfClump(std::uint32_t clump) {
    g_askedClump = clump;
    return g_hierarchyOfClump;
}

void HierarchyTurns() {
    constexpr double kDeg = 3.14159265358979323846 / 180;
    constexpr int kNeck = 3, kHead = 4, kTip = 5;
    for (const std::uint32_t flags : {0u, 0x4000u}) {
        Hierarchy h(flags);
        g_hierarchyOfClump = Addr(h.object);
        const std::string text = "schema = 1\n[game]\nname = \"H\"\nexe = \"h.exe\"\nengine = \"renderware\"\n"
                                 "[collision]\nenabled = false\n[head]\nclump = \"clump\"\nhierarchy_of_clump = \"hierarchy_of\"\n"
                                 "head_bone = 5\nneck_bone = 4\n"
                                 "[[find]]\ncode = \"A1 <clump_at:abs> E8 <hierarchy_of:rel>\"\n"
                                 "[values]\nclump = { at = \"clump_at\", width = \"ptr\" }\n";
        const find::Names found{{"clump_at", Addr(&h.clumpPointer)}, {"hierarchy_of", Addr(reinterpret_cast<const void*>(&HierarchyOfClump))}};
        const profile::Profile p = ParseT(text, "h");
        SetLive(p.values, found);
        head::Install(p);

        Affine before[Hierarchy::kNodes];
        for (int i = 0; i < Hierarchy::kNodes; ++i) before[i] = h.World(i);
        uht::pose::HeadPose pose;
        pose.yaw = 30;
        g_askedClump = 0;
        head::Turn(pose);
        CHECK(g_askedClump == Addr(h.clump));
        // The body faces +X, so a turn to the right swings the face towards -Y: the whole turn on the head.
        CHECK(NearV(h.World(kHead).y, {std::cos(30 * kDeg), -std::sin(30 * kDeg), 0}, 1e-6));
        // The neck takes its share about its own joint, and carries the head round with it.
        const double n = 30 * head_bones::kNeckShare * kDeg;
        CHECK(NearV(h.World(kNeck).y, {std::cos(n), -std::sin(n), 0}, 1e-6) && NearV(h.World(kNeck).t, before[kNeck].t, 1e-6));
        CHECK(NearV(h.World(kHead).t, before[kNeck].t + V3{0.05 * std::cos(n), -0.05 * std::sin(n), 0.1}, 1e-6));
        // The tip goes with the head; the pelvis, the spine, the arm beside the neck, the clavicle below it and the leg
        // stay put.
        CHECK(SameAffine(Compose(InverseRigid(h.World(kHead)), h.World(kTip)), Compose(InverseRigid(before[kHead]), before[kTip])));
        for (const int still : {0, 1, 2, 6, 7}) CHECK(SameAffine(h.World(still), before[still]));
        head::Restore();
        for (int i = 0; i < Hierarchy::kNodes; ++i) CHECK(SameAffine(h.World(i), before[i]));

        // Looking up tips the face up.
        pose = {};
        pose.pitch = 20;
        head::Turn(pose);
        CHECK(Near(h.World(kHead).y.z, std::sin(20 * kDeg), 1e-6));
        head::Restore();

        // With no neck named, the head takes the whole turn and the neck stays put.
        const profile::Profile noNeck = ParseT(Replace(text, "neck_bone = 4\n", ""), "h");
        SetLive(noNeck.values, found);
        head::Install(noNeck);
        pose = {};
        pose.yaw = 30;
        head::Turn(pose);
        CHECK(NearV(h.World(kHead).y, {std::cos(30 * kDeg), -std::sin(30 * kDeg), 0}, 1e-6));
        CHECK(NearV(h.World(kHead).t, before[kHead].t, 1e-6) && SameAffine(h.World(kNeck), before[kNeck]));
        head::Restore();

        // A bone ID the hierarchy does not have leaves it alone.
        const profile::Profile wrong = ParseT(Replace(text, "head_bone = 5", "head_bone = 7"), "h");
        SetLive(wrong.values, found);
        head::Install(wrong);
        head::Turn(pose);
        for (int i = 0; i < Hierarchy::kNodes; ++i) CHECK(SameAffine(h.World(i), before[i]));
        head::Restore();

        // Nor does a neck the head does not hang from.
        const profile::Profile notParent = ParseT(Replace(text, "neck_bone = 4", "neck_bone = 2"), "h");
        SetLive(notParent.values, found);
        head::Install(notParent);
        head::Turn(pose);
        for (int i = 0; i < Hierarchy::kNodes; ++i) CHECK(SameAffine(h.World(i), before[i]));
        head::Restore();

        // Nor does a clump value that leads to something other than an RpClump:
        // the game's function is not handed it.
        SetLive(p.values, found);
        head::Install(p);
        h.clump[0] = kTypeFrame;
        g_askedClump = 0;
        head::Turn(pose);
        CHECK(g_askedClump == 0);
        for (int i = 0; i < Hierarchy::kNodes; ++i) CHECK(SameAffine(h.World(i), before[i]));
        head::Restore();
        h.clump[0] = kTypeClump;

        // Nor does a hierarchy that keeps no node matrices.
        h.object[kHAnimFlags / 4] |= 0x2;
        head::Turn(pose);
        for (int i = 0; i < Hierarchy::kNodes; ++i) CHECK(SameAffine(h.World(i), before[i]));
        head::Restore();
        SetLive({}, {});
        head::Install(profile::Profile{});
    }
}

void HeadProfileShapes() {
    const std::string base = "schema = 1\n[game]\nname = \"H\"\nexe = \"h.exe\"\nengine = \"renderware\"\n"
                             "[collision]\nenabled = false\n[head]\nclump = \"player_clump\"\nhierarchy_of_clump = \"hierarchy_of\"\n"
                             "head_bone = 5\n"
                             "[[find]]\ncode = \"A1 <players:abs> 8B 4? <rw_object_field:u8> E8 <hierarchy_of:rel>\"\n"
                             "[values]\nplayer_clump = { at = \"players\", hops = [\"rw_object_field\"], width = \"ptr\" }\n";
    const profile::Profile p = ParseT(base, "h");
    CHECK(p.head && p.head->clump == "player_clump" && p.head->hierarchyOfClump == "hierarchy_of" && p.head->headBone == 5 &&
          p.head->neckBone == -1 && p.head->head.empty());
    const std::vector<std::string> used = profile::ValuesUsed(p);
    CHECK(std::find(used.begin(), used.end(), "player_clump") != used.end());
    const std::vector<std::string> fns = profile::FunctionsUsed(p);
    CHECK(std::find(fns.begin(), fns.end(), "hierarchy_of") != fns.end());
    // A clump needs the head's node ID and the function that finds its
    // hierarchy; frames and a clump do not mix; bone IDs need a clump.
    CHECK(Throws([&] { ParseT(Replace(base, "head_bone = 5\n", ""), "h"); }));
    CHECK(Throws([&] { ParseT(Replace(base, "hierarchy_of_clump = \"hierarchy_of\"\n", ""), "h"); }));
    CHECK(Throws([&] { ParseT(Replace(base, "hierarchy_of_clump = \"hierarchy_of\"", "hierarchy_of_clump = \"hierarchy\""), "h"); }));
    CHECK(Throws([&] { ParseT(Replace(base, "head_bone = 5\n", "head_bone = 5\nhead = \"player_clump\"\n"), "h"); }));
    CHECK(Throws([&] { ParseT(Replace(base, "clump = \"player_clump\"\nhierarchy_of_clump = \"hierarchy_of\"\n", "head = \"player_clump\"\n"), "h"); }));
    CHECK(Throws([&] { ParseT(Replace(base, "head_bone = 5", "head_bone = -1"), "h"); }));
    CHECK(Throws([&] { ParseT(Replace(base, "head_bone = 5\n", "head_bone = 5\nneck_bone = 5\n"), "h"); }));
    CHECK(Throws([&] { ParseT(Replace(base, "width = \"ptr\"", "width = \"u32\""), "h"); }));
}

// A mask keeps the bits an instruction tests of an integer read: San Andreas
// packs bInVehicle into bit 8 of CPed's flags.
void MaskedValues() {
    const std::uint32_t flags = 0x1034 | 0x100;
    const std::string text = "schema = 1\n[game]\nname = \"M\"\nexe = \"m.exe\"\nengine = \"renderware\"\n"
                             "[collision]\nenabled = false\n[[gate]]\nkind = \"while_true\"\npath = \"in_car\"\nreason = \"r\"\n"
                             "[[find]]\ncode = \"A1 <flags_at:abs> F7 05 ?? ?? ?? ?? <in_car_bit:u32>\"\n"
                             "[values]\nin_car = { at = \"flags_at\", width = \"u32\", mask = \"in_car_bit\" }\n";
    const profile::Profile p = ParseT(text, "m");
    CHECK(p.values.at("in_car").mask == "in_car_bit");
    SetLive(p.values, {{"flags_at", Addr(&flags)}, {"in_car_bit", 0x100}});
    CHECK(live::Number("in_car") == 0x100);
    SetLive(p.values, {{"flags_at", Addr(&flags)}, {"in_car_bit", 0x200}});
    CHECK(live::Number("in_car") == 0);
    // A mask of nothing, or of bits wider than the read, reads nothing.
    SetLive(p.values, {{"flags_at", Addr(&flags)}, {"in_car_bit", 0}});
    CHECK(!live::Number("in_car") && live::Missing("in_car") == "in_car_bit");
    // A mask that was not found reads nothing, not the whole word.
    SetLive(p.values, {{"flags_at", Addr(&flags)}});
    CHECK(!live::Number("in_car") && live::Missing("in_car") == "in_car_bit");
    SetLive({}, {});
    CHECK(Throws([&] { ParseT(Replace(text, "mask = \"in_car_bit\"", "mask = \"in_car_bits\""), "m"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "width = \"u32\", mask", "width = \"f32\", mask"), "m"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "width = \"u32\", mask", "width = \"i32\", mask"), "m"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "width = \"u32\", mask", "width = \"ptr\", mask"), "m"); }));
}

// [zoom] base_deg pins the zoom reference for a game with no FOV setting.
void ZoomBaseDeg() {
    const std::string text = "schema = 1\n[game]\nname = \"Z\"\nexe = \"z.exe\"\nengine = \"renderware\"\n"
                             "[collision]\nenabled = false\n[zoom]\nbase_deg = 70\n";
    CHECK(ParseT(text, "z").zoomBaseDeg == 70);
    CHECK(ParseT(Replace(text, "[zoom]\nbase_deg = 70\n", ""), "z").zoomBaseDeg == 0);
    CHECK(Throws([&] { ParseT(Replace(text, "base_deg = 70", "base_deg = 0"), "z"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "base_deg = 70", "base_deg = 180"), "z"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "base_deg = 70", "base_deg = 70\nenabled = false"), "z"); }));
}

void FrameRateProfile() {
    const std::string text = "schema = 1\n[game]\nname = \"F\"\nexe = \"f.exe\"\nengine = \"renderware\"\n"
                             "[collision]\nenabled = false\n[frame_rate]\nlimit = \"limit\"\nfps = \"display\"\nwhole_ms = true\n"
                             "[[find]]\ncode = \"B8 <limit:here> 1E 00 00 00\"\n[values]\nlimit = { at = \"limit\", width = \"u32\" }\n";
    const profile::Profile p = ParseT(text, "f");
    CHECK(p.frameRate && p.frameRate->limit == "limit" && p.frameRate->fps == 0 && p.frameRate->wholeMs);
    const std::vector<std::string> used = profile::ValuesUsed(p);
    CHECK(std::find(used.begin(), used.end(), "limit") != used.end());
    CHECK(ParseT(Replace(text, "fps = \"display\"", "fps = 144"), "f").frameRate->fps == 144);
    CHECK(!ParseT(Replace(text, "whole_ms = true\n", ""), "f").frameRate->wholeMs);
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "whole_ms = true", "whole_ms = true\non_by_default = true"), "f"); },
                     "has no key 'on_by_default'"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "fps = \"display\"", "fps = \"max\""), "f"); }, "\"display\" or a number"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "fps = \"display\"", "fps = 0"), "f"); }, "from 1 to 1000"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "fps = \"display\"", "fps = 60.5"), "f"); }, "whole number"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "fps = \"display\"", "fps = 60.0"), "f"); }, "whole number"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "fps = \"display\"", "fps = true"), "f"); }, "whole number"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "fps = \"display\"", "fps = 1001"), "f"); }, "from 1 to 1000"));
    CHECK(p.frameRate->stepFloors.empty());
    CHECK(Throws([&] { ParseT(Replace(text, "whole_ms = true", "whole_ms = true\nuncapped = true"), "f"); }));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "width = \"u32\" }", "width = \"u32\", mask = \"limit\" }"), "f"); },
                     "no hops, index or mask"));
    // Constants that hold only at the game's own rate: set while it is raised.
    const std::string slept = Replace(
        Replace(Replace(text, "whole_ms = true", "whole_ms = true\nwhile_raised = [{ value = \"nap\", set = 0 }, { value = \"chop\", set = 0 }]"),
                "1E 00 00 00\"", "1E 00 00 00 6A <nap:here> 01 0D <chop:here> 00 0C 00 00\""),
        "width = \"u32\" }\n", "width = \"u32\" }\nnap = { at = \"nap\", width = \"u8\" }\nchop = { at = \"chop\", width = \"u32\" }\n");
    {
        const profile::Profile sp = ParseT(slept, "f");
        CHECK(sp.frameRate->whileRaised.size() == 2 && sp.frameRate->whileRaised[0].value == "nap" && sp.frameRate->whileRaised[1].set == 0);
    }
    CHECK(ThrowsWith([&] { ParseT(Replace(slept, "\"nap\", set = 0", "\"nap\", set = 256"), "f"); }, "more than its width"));
    CHECK(ThrowsWith([&] { ParseT(Replace(slept, "\"nap\", set = 0", "\"nap\""), "f"); }, "needs set"));
    CHECK(ThrowsWith([&] { ParseT(Replace(slept, "\"chop\", set = 0 }", "\"chop\", set = 0 }, { value = \"nap\", set = 1 }"), "f"); }, "twice"));
    CHECK(Throws([&] { ParseT(Replace(slept, "\"nap\", set = 0", "\"nap\", set = 0, at = 1"), "f"); }));
    CHECK(ThrowsWith([&] { ParseT(Replace(slept, "width = \"u8\"", "width = \"f32\""), "f"); }, "u8, u16 or u32"));
    {
        // One the shapes did not find is left as the game has it; the rest and the limit stay.
        const profile::Profile sp = ParseT(slept, "f");
        std::map<std::string, std::string> o;
        SetLive(sp.values, {{"limit", 0x401000}, {"chop", 0x402000}});
        const profile::Profile u = live::Usable(sp, o);
        CHECK(u.frameRate && u.frameRate->whileRaised.size() == 1 && u.frameRate->whileRaised[0].value == "chop" && o.empty());
        SetLive({}, {});
    }
    // Floors on the time step: operands in the code, each pointing at an f32 or f64 floor.
    const std::string floored = Replace(
        Replace(Replace(text, "whole_ms = true", "whole_ms = true\nstep_floors = [{ value = \"floor\", holds = \"f32\" }, { value = \"test\", holds = \"f64\" }]"),
                "1E 00 00 00\"", "1E 00 00 00 D9 05 <floor:here> ?? ?? ?? ?? DC 15 <test:here> ?? ?? ?? ??\""),
        "width = \"u32\" }\n", "width = \"u32\" }\nfloor = { at = \"floor\", width = \"u32\" }\ntest = { at = \"test\", width = \"u32\" }\n");
    {
        const profile::Profile fp = ParseT(floored, "f");
        CHECK(fp.frameRate->stepFloors.size() == 2 && fp.frameRate->stepFloors[0].value == "floor" &&
              fp.frameRate->stepFloors[0].holds == profile::Holds::F32 && fp.frameRate->stepFloors[1].holds == profile::Holds::F64);
        const std::vector<std::string> fu = profile::ValuesUsed(fp);
        CHECK(std::find(fu.begin(), fu.end(), "floor") != fu.end() && std::find(fu.begin(), fu.end(), "test") != fu.end());
        // Every floor must be found: one missing keeps the rate where the game has it.
        std::map<std::string, std::string> o;
        SetLive(fp.values, {{"limit", 0x401000}, {"floor", 0x402000}});
        CHECK(!live::Usable(fp, o).frameRate && o.count("frame-rate") && o.at("frame-rate").find("floor on the game's time step") != std::string::npos);
        o.clear();
        SetLive(fp.values, {{"limit", 0x401000}, {"floor", 0x402000}, {"test", 0x403000}});
        const profile::Profile u = live::Usable(fp, o);
        CHECK(u.frameRate && u.frameRate->stepFloors.size() == 2 && o.empty());
        SetLive({}, {});
    }
    CHECK(ThrowsWith([&] { ParseT(Replace(floored, "holds = \"f64\"", "holds = \"f16\""), "f"); }, "\"f32\" or \"f64\""));
    CHECK(ThrowsWith([&] { ParseT(Replace(floored, ", holds = \"f64\"", ""), "f"); }, "\"f32\" or \"f64\""));
    CHECK(ThrowsWith([&] { ParseT(Replace(floored, "test = { at = \"test\", width = \"u32\" }", "test = { at = \"test\", width = \"f32\" }"), "f"); },
                     "width u32"));
    CHECK(ThrowsWith([&] { ParseT(Replace(floored, "holds = \"f64\" }]", "holds = \"f64\" }, { value = \"floor\", holds = \"f32\" }]"), "f"); }, "twice"));
    CHECK(ThrowsWith([&] { ParseT(Replace(floored, "holds = \"f64\" }]", "holds = \"f64\" }, { value = \"limit\", holds = \"f32\" }]"), "f"); },
                     "twice"));
    {
        std::string many;
        for (std::size_t i = 0; i <= profile::kMostStepFloors; ++i) many += "{ value = \"floor\", holds = \"f32\" }, ";
        CHECK(ThrowsWith([&] { ParseT(Replace(floored, "{ value = \"floor\", holds = \"f32\" }, ", many), "f"); }, "more than 16"));
    }
    CHECK(Throws([&] { ParseT(Replace(floored, "holds = \"f32\" }", "holds = \"f32\", set = 0 }"), "f"); }));
    CHECK(ThrowsWith([&] { ParseT(Replace(floored, "step_floors = [", "step_floors = 1 #"), "f"); }, "list of { value, holds }"));
    // The floor at a raised rate is the same share of a frame as at the game's own.
    CHECK(Near(frame_rate::FloorAt(0.5, 31, 200), 0.0775));
    CHECK(Near(frame_rate::FloorAt(0.5, 31, 31), 0.5));
    CHECK(Near(frame_rate::FloorAt(0.5, 30, 60), 0.25));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "fps = \"display\"\n", ""), "f"); }, "needs fps"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "limit = \"limit\"\n", ""), "f"); }, "needs limit"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "whole_ms = true", "whole_ms = 1"), "f"); }, "true or false"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "width = \"u32\"", "width = \"f32\""), "f"); }, "u32 or i32"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "[values]\nlimit = { at = \"limit\", width = \"u32\" }\n", ""), "f"); },
                     "does not place"));

    // The rate: the wanted one, lowered to whole milliseconds when asked, never below the game's own.
    CHECK(frame_rate::Target(200, true, 30) == 200);
    CHECK(frame_rate::Target(144, true, 30) == 125);
    CHECK(frame_rate::Target(165, true, 30) == 125);
    CHECK(frame_rate::Target(240, true, 30) == 200);
    CHECK(frame_rate::Target(60, true, 30) == 50);
    CHECK(frame_rate::Target(59, true, 30) == 50);
    CHECK(frame_rate::Target(144, false, 30) == 144);
    CHECK(frame_rate::Target(30, true, 30) == 30);
    CHECK(frame_rate::Target(24, false, 30) == 30);
    CHECK(frame_rate::Target(33, true, 30) == 30);
    CHECK(frame_rate::Target(20, true, 31) == 31);
    CHECK(frame_rate::Target(1000, true, 31) == 1000);
    CHECK(frame_rate::Target(999, true, 31) == 500);

    // A limit the shapes did not find turns the feature off, with why.
    std::map<std::string, std::string> off;
    SetLive(p.values, {});
    CHECK(!live::Usable(p, off).frameRate && off.count("frame-rate") && off.at("frame-rate").find("frame limit") != std::string::npos);
    off.clear();
    SetLive(p.values, {{"limit", 0x401000}});
    CHECK(live::Usable(p, off).frameRate && off.empty());
    SetLive({}, {});
}

const char* kFrameProfile = R"(schema = 1
[game]
name = "g"
exe = "g.exe"
engine = "renderware"
[camera]
frame = "frame"
[render]
pose_after = "set"
put_back_after = "draw"
[[find]]
code = "A1 <object:abs> E8 <set:rel> E8 <draw:rel>"
[[find]]
in = "set"
span = 16
code = "8B 80 <frame_field:u32> C3"
[values]
frame = { at = "object", hops = ["frame_field"], width = "ptr" }
)";

// [fxaa] names the function the pass goes on before and the device it draws with.
void FxaaProfile() {
    const std::string text = "schema = 1\n[game]\nname = \"F\"\nexe = \"f.exe\"\nengine = \"renderware\"\n"
                             "[collision]\nenabled = false\n[fxaa]\nbefore = \"hud\"\ndevice = \"device\"\n"
                             "[[find]]\ncode = \"E8 <hud:rel> 8B 0D <renderer:abs> 8B B9 <device_at:u32>\"\n"
                             "[values]\ndevice = { at = \"renderer\", hops = [\"device_at\"], width = \"ptr\" }\n";
    const profile::Profile p = ParseT(text, "f");
    CHECK(p.fxaa && p.fxaa->before == "hud" && p.fxaa->device == "device");
    const std::vector<std::string> used = profile::ValuesUsed(p);
    CHECK(std::find(used.begin(), used.end(), "device") != used.end());
    const std::vector<std::string> called = profile::FunctionsUsed(p);
    CHECK(std::find(called.begin(), called.end(), "hud") != called.end());
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "before = \"hud\"\n", ""), "f"); }, "[fxaa] needs before"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "device = \"device\"\n", ""), "f"); }, "[fxaa] needs device"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "width = \"ptr\"", "width = \"u32\""), "f"); }, "must have width ptr"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "E8 <hud:rel>", "E8 ?? ?? ?? ??"), "f"); }, "hud"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "device = \"device\"\n", "device = \"device\"\nwhole_frame = true\n"), "f"); }, "whole_frame"));
    {
        // Either one not found leaves the pass out, and says why.
        std::map<std::string, std::string> o;
        SetLive(p.values, {{"renderer", 0x401000}, {"device_at", 0xA4}});
        CHECK(!live::Usable(p, o).fxaa && o.count("fxaa") && o.at("fxaa").find("hud") != std::string::npos);
        o.clear();
        SetLive(p.values, {{"hud", 0x402000}, {"renderer", 0x401000}, {"device_at", 0xA4}});
        CHECK(live::Usable(p, o).fxaa && o.empty());
        SetLive({}, {});
    }
}

// A Y-up world (Manhunt): a head turn goes about the world's Y.
void FrameConversionYUp() {
    SetWorldYUp(true);
    const Affine level = Frame({1, 0, 0}, {0, 1, 0}, {10, 20, 3});
    uht::Vec3 eye{};
    uht::Rot rot{};
    ToShared(Axes(level, Handedness(level)), 100.0, eye, rot);
    CHECK(Near(rot.yaw, 0, 1e-6) && Near(rot.pitch, 0, 1e-6) && Near(rot.roll, 0, 1e-6));
    CHECK(Near(eye.x, 1000) && Near(eye.y, 300) && Near(eye.z, 2000));

    const Affine down = Frame({0, -0.3, 0.95}, {0, 1, 0}, {334.86, 0.46, -23.23});
    const CameraAxes axes = Axes(down, Handedness(down));
    ToShared(axes, 100.0, eye, rot);
    CHECK(rot.pitch < -15 && rot.pitch > -20 && Near(rot.roll, 0, 1e-6));
    rot.yaw += 30;
    const CameraAxes turned = FromShared(eye, rot, 100.0);
    CHECK(Near(turned.forward.y, axes.forward.y, 1e-9));
    CHECK(Near(turned.screenRight.y, 0, 1e-9));
    CHECK(NearV(turned.eye, axes.eye, 1e-9));

    // First person's heading: 0 faces +z and grows toward +x, as Manhunt takes
    // it; facing +z the player's right is -x, and the eye's up is y.
    const CameraAxes ahead = Axes(Frame({0, -0.5, 1}, {0, 1, 0}, {0, 2, 0}), 1);
    CHECK(NearV(first_person::Heading(ahead), {0, 0, 1}, 1e-9) && Near(first_person::HeadingRadians({0, 0, 1}), 0, 1e-9));
    CHECK(Near(first_person::HeadingRadians({1, 0, 0}), kPi / 2, 1e-9));
    CHECK(NearV(first_person::Heading(Axes(Frame({0, -1, 0}, {0, 0, 1}, {0, 2, 0}), 1)), {0, 0, 1}, 1e-9));
    CHECK(NearV(first_person::Heading(Axes(Frame({0, 1, 0}, {0, 0, -1}, {0, 2, 0}), 1)), {0, 0, 1}, 1e-9));
    const double offset[3] = {0.1, 0.2, 0.3};
    CHECK(NearV(first_person::EyeAt({1, 2, 3}, ahead, offset, 10.0), {0, 4, 6}, 1e-9));
    SetWorldYUp(false);

    const std::string text = "schema = 1\n[game]\nname = \"Y\"\nexe = \"y.exe\"\nengine = \"renderware\"\n[collision]\nenabled = false\n"
                             "[world]\nup = \"y\"\n";
    CHECK(ParseT(text, "y").yUp);
    CHECK(!ParseT(Replace(text, "up = \"y\"\n", ""), "y").yUp);
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "up = \"y\"", "up = \"x\""), "y"); }, "[world] up must be z or y"));
    const std::string head = "[head]\nhead = \"hf\"\n[[find]]\ncode = \"A1 <hf_at:abs>\"\n[values]\nhf = { at = \"hf_at\", width = \"ptr\" }\n";
    CHECK(ThrowsWith([&] { ParseT(text + head, "y"); }, "[world] up = \"y\" turns no head yet"));
}

// [widescreen] names RwCameraSetViewWindow, RenderWare's engine and its device; one not found turns it off.
void WidescreenProfile() {
    const std::string text = "schema = 1\n[game]\nname = \"W\"\nexe = \"w.exe\"\nengine = \"renderware\"\n"
                             "[collision]\nenabled = false\n[widescreen]\nset_view_window = \"svw\"\nengine = \"e\"\ndevice = \"d\"\n"
                             "[[find]]\ncode = \"E8 <svw:rel> 8B 0D <eng:abs> 83 C1 <df:u8>\"\n"
                             "[values]\ne = { at = \"eng\", width = \"ptr\" }\nd = { at = \"eng\", hops = [\"df\"], width = \"ptr\" }\n";
    const profile::Profile p = ParseT(text, "w");
    CHECK(p.widescreen && p.widescreen->setViewWindow == "svw" && p.widescreen->engine == "e" && p.widescreen->device == "d");
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "device = \"d\"\n", ""), "w"); }, "[widescreen] needs device"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "e = { at = \"eng\", width = \"ptr\" }", "e = { at = \"eng\", width = \"u32\" }"), "w"); },
                     "[widescreen] engine"));
    const std::vector<std::string> called = profile::FunctionsUsed(p);
    CHECK(std::find(called.begin(), called.end(), "svw") != called.end());
    std::map<std::string, std::string> o;
    SetLive(p.values, {{"eng", 0x404000}, {"df", 0x10}});
    CHECK(!live::Usable(p, o).widescreen && o.count("widescreen"));
    o.clear();
    SetLive(p.values, {{"svw", 0x401000}, {"eng", 0x404000}, {"df", 0x10}});
    CHECK(live::Usable(p, o).widescreen && o.empty());
    SetLive({}, {});

    // 4:3 and narrower keep the HUD across the screen; 21:9 and 32:9 pull it in to the middle 4:3.
    CHECK(widescreen::HudScaleFor(640, 480) == 1.0 && widescreen::HudScaleFor(1280, 1024) == 1.0);
    CHECK(Near(widescreen::HudScaleFor(2560, 1080), (4.0 / 3.0) / (2560.0 / 1080.0), 1e-12));
    CHECK(Near(widescreen::HudScaleFor(5120, 1440), 0.375, 1e-12));
    CHECK(widescreen::Squeezed(2560.0f, 5120, 0.375) == 2560.0f);
    CHECK(widescreen::Squeezed(0.0f, 5120, 0.375) == 1600.0f && widescreen::Squeezed(5120.0f, 5120, 0.375) == 3520.0f);
    // The crosshair: the middle stays the middle, and a placing taken through the squeeze comes back where it was.
    CHECK(widescreen::ShownFraction(0.5, 0.75) == 0.5 && widescreen::PlacedFraction(0.5, 0.75) == 0.5);
    CHECK(Near(widescreen::ShownFraction(0.9, 0.75), 0.8, 1e-12));
    CHECK(Near(widescreen::PlacedFraction(widescreen::ShownFraction(0.9, 0.75), 0.75), 0.9, 1e-12));
    CHECK(Near(widescreen::PlacedFraction(widescreen::ShownFraction(0.13, 0.375), 0.375), 0.13, 1e-12));

    // A frustum names an f32 value; one not found turns widescreen off with the rest.
    const std::string withFrustum = Replace(Replace(text, "device = \"d\"\n", "device = \"d\"\nfrustum = \"f\"\n"), "[values]\n",
                                            "[[find]]\ncode = \"D8 8B <ff:u32>\"\n[values]\nf = { at = \"eng + ff\", width = \"f32\" }\n");
    const profile::Profile pf = ParseT(withFrustum, "w");
    CHECK(pf.widescreen && pf.widescreen->frustum == "f");
    CHECK(ThrowsWith([&] { ParseT(Replace(withFrustum, "f = { at = \"eng + ff\", width = \"f32\" }", "f = { at = \"eng + ff\", width = \"ptr\" }"), "w"); },
                     "[widescreen] frustum"));
    SetLive(pf.values, {{"svw", 0x401000}, {"eng", 0x404000}, {"df", 0x10}});
    o.clear();
    CHECK(!live::Usable(pf, o).widescreen && o.count("widescreen"));
    SetLive(pf.values, {{"svw", 0x401000}, {"eng", 0x404000}, {"df", 0x10}, {"ff", 0xE940}});
    o.clear();
    CHECK(live::Usable(pf, o).widescreen && o.empty());
    SetLive({}, {});

    // A hud function and a black_sides_while path: each must be found for widescreen to go on.
    const std::string withHud = Replace(Replace(text, "device = \"d\"\n", "device = \"d\"\nhud = \"hd\"\nblack_sides_while = \"m=SNIPER|ROCKET\"\n"),
                                        "[values]\n",
                                        "[names.m]\nSNIPER = 7\nROCKET = 8\n[[find]]\ncode = \"E8 <hd:rel> 66 83 3D <mm:abs> 07\"\n[values]\n"
                                        "m = { at = \"mm\", width = \"i16\" }\n");
    const profile::Profile ph = ParseT(withHud, "w");
    CHECK(ph.widescreen && ph.widescreen->hud == "hd" && ph.widescreen->blackSidesWhile.size() == 1 && ph.widescreen->blackSidesWhile[0].value == "m" &&
          ph.widescreen->blackSidesWhile[0].oneOf == (std::vector<std::int64_t>{7, 8}));
    const std::vector<std::string> hudCalled = profile::FunctionsUsed(ph);
    CHECK(std::find(hudCalled.begin(), hudCalled.end(), "hd") != hudCalled.end());
    const std::vector<std::string> hudRead = profile::ValuesUsed(ph);
    CHECK(std::find(hudRead.begin(), hudRead.end(), "m") != hudRead.end());
    const profile::Profile pl = ParseT(Replace(withHud, "black_sides_while = \"m=SNIPER|ROCKET\"", "black_sides_while = [\"m=SNIPER|ROCKET\", \"p\"]") +
                                           "p = { at = \"mm\", width = \"u8\" }\n",
                                       "w");
    CHECK(pl.widescreen->blackSidesWhile.size() == 2 && pl.widescreen->blackSidesWhile[0].value == "m" && pl.widescreen->blackSidesWhile[1].value == "p");
    const std::vector<std::string> listRead = profile::ValuesUsed(pl);
    CHECK(std::find(listRead.begin(), listRead.end(), "p") != listRead.end());
    CHECK(Throws([&] { ParseT(Replace(withHud, "black_sides_while = \"m=SNIPER|ROCKET\"", "black_sides_while = [\"m=SNIPER|ROCKET\", \"nope\"]"), "w"); }));
    CHECK(ThrowsWith([&] { ParseT(Replace(withHud, "black_sides_while = \"m=SNIPER|ROCKET\"", "black_sides_while = []"), "w"); }, "black_sides_while"));
    CHECK(ThrowsWith([&] { ParseT(Replace(withHud, "hud = \"hd\"", "hud = \"h d\""), "w"); }, "[widescreen] hud"));
    CHECK(Throws([&] { ParseT(Replace(withHud, "m=SNIPER|ROCKET", "m=SNIPER|SCOPE"), "w"); }));
    CHECK(pf.widescreen->blackSidesWhile.empty() && pf.widescreen->hud.empty());
    const profile::Profile pt = ParseT(Replace(withHud, "hud = \"hd\"", "hud = \"hd\"\nhud_text = \"svw\""), "w");
    CHECK(pt.widescreen->hudText == "svw" && ph.widescreen->hudText.empty());
    CHECK(ThrowsWith([&] { ParseT(Replace(withHud, "hud = \"hd\"", "hud_text = \"hd\""), "w"); }, "[widescreen] hud_text needs hud"));
    SetLive(ph.values, {{"svw", 0x401000}, {"eng", 0x404000}, {"df", 0x10}, {"mm", 0x405000}});
    o.clear();
    CHECK(!live::Usable(ph, o).widescreen && o.at("widescreen").find("hd") != std::string::npos);
    SetLive(ph.values, {{"svw", 0x401000}, {"eng", 0x404000}, {"df", 0x10}, {"hd", 0x402000}});
    o.clear();
    CHECK(!live::Usable(ph, o).widescreen && o.count("widescreen"));
    SetLive(ph.values, {{"svw", 0x401000}, {"eng", 0x404000}, {"df", 0x10}, {"hd", 0x402000}, {"mm", 0x405000}});
    o.clear();
    CHECK(live::Usable(ph, o).widescreen && o.empty());
    SetLive({}, {});
}

// [widescreen] camera: a game drawn from a [camera] frame of its own (Bully) has its camera's window widened as
// the game sets it, against the screen's size the game keeps, and its frustum widened after the function the game
// works it out in. Its 2D is left as the game draws it, so it takes none of the scene camera path's 2D keys.
void WidescreenAtTheSetterProfile() {
    const std::string widescreen =
        "[widescreen]\nset_view_window = \"svw\"\ncamera = \"cam\"\nscreen_width = \"sw\"\nscreen_height = \"sh\"\n"
        "frustum = \"planes\"\nfrustum_after = \"planes_of\"\nfrustum_stride = 16\n"
        "[[find]]\ncode = \"E8 <svw:rel> 8B 15 <cam_at:abs> E8 <planes_of:rel> 8D 4E <planes_field:u8> 8B 15 <sw_at:abs> 8B 0D <sh_at:abs>\"\n";
    const std::string values = "cam = { at = \"cam_at\", width = \"ptr\" }\nsw = { at = \"sw_at\", width = \"i32\" }\n"
                               "sh = { at = \"sh_at\", width = \"i32\" }\nplanes = { at = \"cam_at + planes_field\", width = \"f32\" }\n";
    const std::string text = Replace(kFrameProfile, "[values]\n", widescreen + "[values]\n") + values;
    const profile::Profile p = ParseT(text, "s");
    CHECK(p.widescreen && p.widescreen->camera == "cam" && p.widescreen->screenWidth == "sw" && p.widescreen->screenHeight == "sh" &&
          p.widescreen->frustum == "planes" && p.widescreen->frustumAfter == "planes_of" && p.widescreen->frustumStride == 16);
    CHECK(p.widescreen->engine.empty() && p.widescreen->device.empty() && p.widescreen->hud.empty() && p.widescreen->blackSidesWhile.empty());
    const std::vector<std::string> read = profile::ValuesUsed(p);
    for (const char* v : {"cam", "sw", "sh", "planes"}) CHECK(std::find(read.begin(), read.end(), v) != read.end());
    const std::vector<std::string> called = profile::FunctionsUsed(p);
    for (const char* f : {"svw", "planes_of"}) CHECK(std::find(called.begin(), called.end(), f) != called.end());

    CHECK(ThrowsWith([&] { ParseT(Replace(text, "camera = \"cam\"\n", ""), "s"); }, "[widescreen] on the [camera] frame path needs camera"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "screen_width = \"sw\"\n", ""), "s"); }, "[widescreen] needs screen_width"));
    for (const char* key : {"engine = \"cam\"\n", "device = \"cam\"\n", "hud = \"svw\"\n", "black_sides_while = \"sw\"\n",
                            "black_sides_while = [\"sw\"]\n"})
        CHECK(ThrowsWith([&] { ParseT(Replace(text, "camera = \"cam\"\n", std::string("camera = \"cam\"\n") + key), "s"); }, "so it takes no"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "frustum_after = \"planes_of\"\n", ""), "s"); }, "frustum_after"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "frustum_stride = 16", "frustum_stride = 10"), "s"); }, "frustum_stride"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "frustum_stride = 16", "frustum_stride = 14"), "s"); }, "frustum_stride"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "frustum_stride = 16", "frustum_stride = 1600"), "s"); }, "frustum_stride"));
    const std::string noFrustum =
        Replace(Replace(Replace(text, "frustum = \"planes\"\n", ""), "frustum_stride = 16\n", ""), "frustum_after = \"planes_of\"\n", "");
    CHECK(ThrowsWith([&] { ParseT(noFrustum, "s"); }, "with camera needs frustum"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "sw = { at = \"sw_at\", width = \"i32\" }", "sw = { at = \"sw_at\", width = \"f32\" }"), "s"); },
                     "must have width i32"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "cam = { at = \"cam_at\", width = \"ptr\" }", "cam = { at = \"cam_at\", width = \"u32\" }"), "s"); },
                     "must have width ptr"));
    // A frustum worked out where it is widened needs the frustum, and a scene camera is widened at its update.
    CHECK(ThrowsWith([&] { ParseT(Replace(Replace(text, "frustum = \"planes\"\n", ""), "frustum_stride = 16\n", ""), "s"); },
                     "frustum_after needs frustum"));
    const std::string scene = "schema = 1\n[game]\nname = \"W\"\nexe = \"w.exe\"\nengine = \"renderware\"\n"
                              "[collision]\nenabled = false\n[widescreen]\nset_view_window = \"svw\"\nengine = \"e\"\ndevice = \"d\"\ncamera = \"e\"\n"
                              "[[find]]\ncode = \"E8 <svw:rel> 8B 0D <eng:abs> 83 C1 <df:u8>\"\n"
                              "[values]\ne = { at = \"eng\", width = \"ptr\" }\nd = { at = \"eng\", hops = [\"df\"], width = \"ptr\" }\n";
    CHECK(ThrowsWith([&] { ParseT(scene, "w"); }, "camera is for a game drawn from a [camera] frame"));
    // The scene camera path keeps packed planes unless it says otherwise.
    CHECK(ParseT(Replace(scene, "camera = \"e\"\n", ""), "w").widescreen->frustumStride == 12);

    // Each function and value must be found for widescreen to go on.
    const std::map<std::string, std::uint32_t> all = {{"object", 0x404000}, {"set", 0x401000}, {"draw", 0x401100}, {"frame_field", 0x140},
                                                      {"svw", 0x402000}, {"cam_at", 0x405000}, {"planes_of", 0x403000}, {"planes_field", 0xC8},
                                                      {"sw_at", 0x406000}, {"sh_at", 0x406004}};
    for (const char* missing : {"svw", "planes_of", "sw_at", "planes_field"}) {
        std::map<std::string, std::uint32_t> some = all;
        some.erase(missing);
        std::map<std::string, std::string> o;
        SetLive(p.values, some);
        CHECK(!live::Usable(p, o).widescreen && o.count("widescreen"));
    }
    std::map<std::string, std::string> o;
    SetLive(p.values, all);
    CHECK(live::Usable(p, o).widescreen && !o.count("widescreen"));
    SetLive({}, {});
}

// A frustum whose normals are padded to four floats each (Bully's CCamera keeps them at +0xC8, +0xD8, +0xE8 and +0xF8,
// as its IsSphereVisible reads them): each normal is widened as a packed one would be, and the padding is left alone.
void WidescreenPaddedFrustum() {
    const double half = 42.5 * 3.14159265358979323846 / 180, k = 2.0;
    const float c = static_cast<float>(std::cos(half)), s = static_cast<float>(std::sin(half));
    const float pad = 1234.5f;
    float padded[16] = {c, -s, 0, pad, -c, -s, 0, pad, 0, -s, c, pad, 0, -s, -c, pad};
    const float packed[4][3] = {{c, -s, 0}, {-c, -s, 0}, {0, -s, c}, {0, -s, -c}};
    widescreen::WidenNormals(padded, 16, k);
    for (int i = 0; i < 4; ++i) {
        float want[3];
        widescreen::WidenedNormal(packed[i], k, want);
        for (int j = 0; j < 3; ++j) CHECK(padded[i * 4 + j] == want[j]);
        CHECK(padded[i * 4 + 3] == pad);
    }
    // A point 100 m ahead at the widened view's right edge lies on the right plane.
    CHECK(Near(padded[0] * k * std::tan(half) * 100 + padded[1] * 100.0, 0.0, 1e-3));
    float packedPlanes[12] = {c, -s, 0, -c, -s, 0, 0, -s, c, 0, -s, -c};
    widescreen::WidenNormals(packedPlanes, 12, k);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 3; ++j) CHECK(packedPlanes[i * 3 + j] == padded[i * 4 + j]);
}

// A game whose view window is set at 16:9 (Bully's, with the widescreen flag it sets on a screen wider than 3:2)
// drawn on a 32:9 screen: twice as wide at its own height, so the picture is not stretched; on a 16:9 screen, or
// with no screen size read, it is kept.
void WidescreenFromSixteenNine() {
    const float x = static_cast<float>(std::tan(42.5 * 3.14159265358979323846 / 180));
    const V2 game{x, static_cast<float>(x / (16.0 / 9.0))};
    const V2 wide = widescreen::WidenedWindow(game, 32.0 / 9.0);
    CHECK(wide.y == game.y && Near(wide.x / game.x, 2.0, 1e-5) && Near(widescreen::WindowAspect(wide), 32.0 / 9.0, 1e-5));
    CHECK(widescreen::WidenedWindow(game, 16.0 / 9.0).x == game.x && widescreen::WidenedWindow(game, 0).x == game.x);
    CHECK(Near(widescreen::WidenedWindow(game, 21.0 / 9.0).x / game.x, 21.0 / 16.0, 1e-5));
}

// GTA III's view window at its own FOV of 70: tan(35 degrees) across, at 4:3,
// or at 16:9 with the game's widescreen byte set.
V2 GtaWindow(double designed) {
    const float x = static_cast<float>(std::tan(35.0 * 3.14159265358979323846 / 180));
    return {x, static_cast<float>(x / designed)};
}

// On 16:9, 21:9 and 32:9 the 3D keeps the game's height and fills the screen's
// width, the HUD keeps its 4:3 shape, and the crosshair is drawn on the shot:
// with the head still and with it turned. A game laid out at 4:3 (GTA III with
// its widescreen byte clear) keeps the crosshair where it holds it; one drawing
// its 3D at 16:9 has it moved onto the shot. Nothing is widened on a screen no
// wider than the game's 3D.
void WidescreenAtEveryAspect() {
    const double screens[] = {16.0 / 9.0, 2560.0 / 1080.0, 32.0 / 9.0};
    for (const double designed : {4.0 / 3.0, 16.0 / 9.0}) {
        const V2 game = GtaWindow(designed);
        CHECK(widescreen::WidenedWindow(game, designed).x == game.x && widescreen::WidenedWindow(game, 5.0 / 4.0).x == game.x);
        for (const double aspect : screens) {
            const V2 wide = widescreen::WidenedWindow(game, aspect);
            const double hud = widescreen::HudScaleForAspect(aspect, widescreen::kDesigned);
            // The HUD keeps its 4:3 shape: its width over the screen's height is 4:3.
            CHECK(Near(hud * aspect, 4.0 / 3.0, 1e-12));
            if (aspect <= designed * 1.001) {
                CHECK(wide.x == game.x && wide.y == game.y);
            } else {
                // Hor+: the same height and so the same vertical FOV, as wide as the screen, so nothing is stretched.
                CHECK(wide.y == game.y);
                CHECK(Near(widescreen::WindowAspect(wide), aspect, 1e-5));
                CHECK(2 * std::atan(wide.x) > 2 * std::atan(game.x));
            }

            const profile::Reticle r;
            const CameraAxes clean = Axes(Frame({0, 1, 0}, {0, 0, 1}, {0, 0, 0}), 1);
            V3 aim;
            CHECK(reticle::Aim(r, clean, game, 0.53, 0.4, aim));
            const V3 point = aim * 30.0;
            double x = 0, y = 0, fx = 0, fy = 0;
            // With the head still: on the shot, and at 4:3 no drift from where the game holds it.
            CHECK(reticle::Place(r, clean, wide, point, x, y, hud));
            CHECK(Project(clean, point, wide.x, wide.y, fx, fy));
            CHECK(Near(widescreen::ShownFraction(x, hud), fx, 1e-6) && Near(y, fy, 1e-6));
            CHECK(Near(y, 0.4, 1e-6));
            if (designed == 4.0 / 3.0) CHECK(Near(x, 0.53, 1e-6));
            // With the head turned 20 degrees right and 8 up: drawn on the aim point, no further.
            const double yaw = 20 * kPi / 180, pitch = 8 * kPi / 180;
            const CameraAxes posed =
                Axes(Frame({std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch)}, {0, 0, 1}, {0, 0, 0}), 1);
            CHECK(reticle::Place(r, posed, wide, point, x, y, hud));
            CHECK(Project(posed, point, wide.x, wide.y, fx, fy));
            CHECK(Near(widescreen::ShownFraction(x, hud), fx, 1e-6) && Near(y, fy, 1e-6));
            CHECK(fx < 0.5 && y > 0.4);
        }
    }
    // Manhunt's window, a little narrower than 4:3, is left alone on a 4:3 screen and made as wide as a wider one.
    CHECK(widescreen::WidenedWindow({0.7f, 0.546875f}, 4.0 / 3.0).x == 0.7f);
    CHECK(Near(widescreen::WindowAspect(widescreen::WidenedWindow({0.7f, 0.546875f}, 16.0 / 9.0)), 16.0 / 9.0, 1e-5));
    // 32:9 at the game's 4:3: 8/3 as wide, the HUD pulled in to 0.375 of the width.
    const V2 wide = widescreen::WidenedWindow(GtaWindow(4.0 / 3.0), 32.0 / 9.0);
    CHECK(Near(wide.x / GtaWindow(4.0 / 3.0).x, 8.0 / 3.0, 1e-6));
    CHECK(Near(widescreen::HudScaleFor(5120, 1440), 0.375, 1e-12));
    CHECK(Near(widescreen::HudScaleFor(1920, 1080), 0.75, 1e-12));
    CHECK(Near(widescreen::HudScaleFor(2560, 1080), (4.0 / 3.0) / (2560.0 / 1080.0), 1e-12));
}

// The steps reticle::Move takes on a widened picture: the shot is the game's
// own, through the window the game gave the camera at the crosshair it holds,
// and the crosshair is placed where the HUD, pulled in to 4:3, draws it on
// that shot. Aiming through the widened window instead puts it elsewhere.
void WidescreenReticleSteps() {
    const double kDeg = 3.14159265358979323846 / 180;
    const profile::Reticle r;
    const CameraAxes clean = Axes(Frame({0, 1, 0}, {0, 0, 1}, {0, 0, 0}), 1);
    const CameraAxes posed = Axes(Frame({std::sin(15 * kDeg), std::cos(15 * kDeg), 0}, {0, 0, 1}, {0, 0, 0}), 1);
    for (const double designed : {4.0 / 3.0, 16.0 / 9.0}) {
        const V2 game = GtaWindow(designed);
        const V2 wide = widescreen::WidenedWindow(game, 32.0 / 9.0);
        const double hud = widescreen::HudScaleForAspect(32.0 / 9.0, widescreen::kDesigned);
        const V3 shot = RayThrough(clean, 0.53, 0.4, game.x, game.y);
        for (const CameraAxes* view : {&clean, &posed}) {
            V3 aim, wrongAim;
            CHECK(reticle::Aim(r, clean, game, 0.53, 0.4, aim) && NearV(aim, shot, 1e-12));
            double x = 0, y = 0, fx = 0, fy = 0;
            CHECK(reticle::Place(r, *view, wide, aim * 50.0, x, y, hud));
            CHECK(Project(*view, shot * 50.0, wide.x, wide.y, fx, fy));
            CHECK(Near(widescreen::ShownFraction(x, hud), fx, 1e-6) && Near(y, fy, 1e-6));
            CHECK(reticle::Aim(r, clean, wide, 0.53, 0.4, wrongAim));
            CHECK(reticle::Place(r, *view, wide, wrongAim * 50.0, x, y, hud));
            CHECK(!Near(widescreen::ShownFraction(x, hud), fx, 1e-3));
        }
    }
}

// The planes the game culls against, widened with the view: the side planes
// sit where the widened view's edges are, at the length the game gave them,
// and the top and bottom planes are left alone.
void WidescreenFrustum() {
    const double half = 35.0 * 3.14159265358979323846 / 180, k = 8.0 / 3.0, ratio = 1440.0 / 5120.0;
    const float c = static_cast<float>(std::cos(half)), s = static_cast<float>(std::sin(half));
    // As GTA III's CCamera::CalculateDerivedValues lays them out (0x46EF0B on the Steam build): the two side planes,
    // then the two others scaled by the screen's height over its width.
    const float planes[4][3] = {{c, -s, 0}, {-c, -s, 0}, {0, static_cast<float>(-s * ratio), static_cast<float>(-c * ratio)},
                                {0, static_cast<float>(-s * ratio), static_cast<float>(c * ratio)}};
    const double wideHalf = std::atan(k * std::tan(half));
    for (int i = 0; i < 4; ++i) {
        float out[3];
        widescreen::WidenedNormal(planes[i], k, out);
        const double was = std::sqrt(planes[i][0] * planes[i][0] + planes[i][1] * planes[i][1] + planes[i][2] * planes[i][2]);
        CHECK(Near(std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]), was, 1e-6));
        if (i < 2) {
            CHECK(Near(std::fabs(out[0]), std::cos(wideHalf), 1e-6) && Near(out[1], -std::sin(wideHalf), 1e-6) && out[2] == 0);
            CHECK((out[0] > 0) == (planes[i][0] > 0));
            // A point at the widened view's edge, 100 m ahead, lies on the plane; one just inside is kept.
            const double side = planes[i][0] > 0 ? 1 : -1;
            const double edge = side * k * std::tan(half) * 100;
            CHECK(Near(out[0] * edge + out[1] * 100.0, 0.0, 1e-3));
            CHECK(out[0] * (edge - side) + out[1] * 100.0 < 0);
        } else {
            CHECK(out[0] == planes[i][0] && Near(out[1], planes[i][1], 1e-7) && Near(out[2], planes[i][2], 1e-7));
        }
    }
    // Not widened, a plane comes back as it was.
    float same[3];
    widescreen::WidenedNormal(planes[0], 1.0, same);
    CHECK(Near(same[0], planes[0][0], 1e-7) && Near(same[1], planes[0][1], 1e-7));
}

// What is pulled in with the HUD: a draw at the near screen depth (CSprite2d's
// HUD, menus and text), and anything inside the profile's hud function; not a
// sprite at a depth of its own (a corona, a particle), nor a copy of the
// screen laid back over it.
void WidescreenLaidOutOnScreen() {
    const float nearZ = 0.0001f;
    CHECK(widescreen::LaidOutOnScreen(nearZ, nearZ, false, false));
    CHECK(!widescreen::LaidOutOnScreen(0.93f, nearZ, false, false));
    CHECK(!widescreen::LaidOutOnScreen(std::nextafter(nearZ, 1.0f), nearZ, false, false));
    CHECK(widescreen::LaidOutOnScreen(0.93f, nearZ, true, false));
    CHECK(!widescreen::LaidOutOnScreen(nearZ, nearZ, false, true) && !widescreen::LaidOutOnScreen(nearZ, nearZ, true, true));
}

// While a scope is up, the screen past the middle 4:3 is covered: two
// opaque black bars, the full height, meeting the band the HUD is pulled in
// to on each side, at 16:9, 21:9 and 32:9; none at 4:3.
void WidescreenSideBars() {
    clip2d::Vertex v[widescreen::kSideBarVertices];
    CHECK(widescreen::SideBars(1600, 1200, widescreen::HudScaleFor(1600, 1200), 0.0001f, v) == 0);
    for (const auto& [w, h] : std::vector<std::pair<int, int>>{{1920, 1080}, {2560, 1080}, {3440, 1440}, {5120, 1440}}) {
        const double scale = widescreen::HudScaleFor(w, h);
        CHECK(widescreen::SideBars(w, h, scale, 0.0001f, v) == widescreen::kSideBarVertices);
        const float lo = widescreen::Squeezed(0.0f, w, scale), hi = widescreen::Squeezed(static_cast<float>(w), w, scale);
        // The band between the bars is the HUD's 4:3.
        CHECK(Near((hi - lo) / h, 4.0 / 3.0, 1e-4));
        float leftMost = 1e9f, leftLeast = -1e9f, rightLeast = 1e9f, rightMost = -1e9f;
        for (int i = 0; i < widescreen::kSideBarVertices; ++i) {
            CHECK(v[i].colour == 0xFF000000u && v[i].z == 0.0001f && (v[i].y == 0.0f || v[i].y == static_cast<float>(h)));
            if (i < 6) leftMost = std::min(leftMost, v[i].x), leftLeast = std::max(leftLeast, v[i].x);
            else rightLeast = std::min(rightLeast, v[i].x), rightMost = std::max(rightMost, v[i].x);
        }
        CHECK(leftMost == 0.0f && leftLeast == lo && rightLeast == hi && rightMost == static_cast<float>(w));
        // Each bar is two triangles covering its whole rectangle.
        for (int bar = 0; bar < 2; ++bar) {
            double area = 0;
            for (int t = 0; t < 2; ++t) {
                const clip2d::Vertex* a = &v[bar * 6 + t * 3];
                area += std::fabs((a[1].x - a[0].x) * (a[2].y - a[0].y) - (a[2].x - a[0].x) * (a[1].y - a[0].y)) / 2;
            }
            CHECK(Near(area, (bar ? w - hi : lo) * static_cast<double>(h), 1.0));
        }
    }
}

// San Andreas at 16:9, 21:9 and 32:9, at its FOV of 70 with its own 4:3 or
// 16:9 aspect: the view window widened at the game's height, the four planes
// CCamera::IsSphereVisible culls against (as the function at 0x521D00 on the
// Steam build lays them out: the side planes from the FOV, the other two
// scaled by the screen's height over its width) widened to the drawn edges,
// the HUD pulled in to 4:3 and the crosshair on the shot. The shipped profile
// widens it, keeps CHud::Draw's sprites with the HUD and covers the sides
// while the sniper's scope is up.
void SanAndreasWidescreen() {
    const double half = 35.0 * kPi / 180;
    const float c = static_cast<float>(std::cos(half)), s = static_cast<float>(std::sin(half));
    for (const auto& [w, h] : std::vector<std::pair<int, int>>{{1920, 1080}, {2560, 1080}, {5120, 1440}}) {
        const double aspect = static_cast<double>(w) / h, ratio = static_cast<double>(h) / w;
        const float planes[4][3] = {{c, -s, 0}, {-c, -s, 0}, {0, static_cast<float>(-s * ratio), static_cast<float>(-c * ratio)},
                                    {0, static_cast<float>(-s * ratio), static_cast<float>(c * ratio)}};
        for (const double designed : {4.0 / 3.0, 16.0 / 9.0}) {
            const V2 game = GtaWindow(designed);
            const V2 wide = widescreen::WidenedWindow(game, aspect);
            if (aspect <= designed * 1.001) {
                CHECK(wide.x == game.x && wide.y == game.y);
                continue;
            }
            CHECK(wide.y == game.y && Near(widescreen::WindowAspect(wide), aspect, 1e-5));
            const double k = static_cast<double>(wide.x) / game.x;
            for (int i = 0; i < 2; ++i) {
                float out[3];
                widescreen::WidenedNormal(planes[i], k, out);
                // A point at the drawn edge 80 m ahead lies on the plane; one a metre inside it is kept.
                const double side = planes[i][0] > 0 ? 1 : -1, edge = side * wide.x * 80.0;
                CHECK(Near(out[0] * edge + out[1] * 80.0, 0.0, 1e-3));
                CHECK(out[0] * (edge - side) + out[1] * 80.0 < 0);
            }
            for (int i = 2; i < 4; ++i) {
                float out[3];
                widescreen::WidenedNormal(planes[i], k, out);
                CHECK(out[0] == 0 && Near(out[1], planes[i][1], 1e-7) && Near(out[2], planes[i][2], 1e-7));
            }
            // The crosshair, held at San Andreas's third person place, lands on the shot through the widened view.
            const double hud = widescreen::HudScaleFor(w, h);
            CHECK(Near(hud * aspect, 4.0 / 3.0, 1e-12));
            const profile::Reticle r;
            const CameraAxes clean = Axes(Frame({0, 1, 0}, {0, 0, 1}, {0, 0, 0}), 1);
            V3 aim;
            CHECK(reticle::Aim(r, clean, game, 0.53, 0.4, aim));
            double x = 0, y = 0, fx = 0, fy = 0;
            CHECK(reticle::Place(r, clean, wide, aim * 30.0, x, y, hud));
            CHECK(Project(clean, aim * 30.0, wide.x, wide.y, fx, fy));
            CHECK(Near(widescreen::ShownFraction(x, hud), fx, 1e-6) && Near(y, fy, 1e-6));
            if (designed == 4.0 / 3.0) CHECK(Near(x, 0.53, 1e-6) && Near(y, 0.4, 1e-6));
        }
    }
}

// A 2D draw cut to a band of the screen keeps what lies inside, with its texture coordinates and colour between.
void Clip2D() {
    using clip2d::Vertex;
    const auto at = [](float x, float y, float u, std::uint32_t colour) { return Vertex{x, y, 0, 1, colour, u, 0}; };
    // A quad from x 0 to 200 as a strip, cut to 50..150.
    const Vertex strip[4] = {at(0, 0, 0, 0xFF000000), at(0, 10, 0, 0xFF000000), at(200, 0, 1, 0xFFFFFFFF), at(200, 10, 1, 0xFFFFFFFF)};
    std::vector<Vertex> out;
    clip2d::Triangles(clip2d::kTriStrip, strip, nullptr, 4, 50, 150, out);
    CHECK(!out.empty() && out.size() % 3 == 0);
    float lo = 1e9f, hi = -1e9f;
    for (const Vertex& v : out) lo = std::min(lo, v.x), hi = std::max(hi, v.x);
    CHECK(lo == 50 && hi == 150);
    for (const Vertex& v : out) CHECK(Near(v.u, v.x / 200.0, 1e-6));
    const Vertex mid = clip2d::Between(strip[0], strip[2], 0.5f);
    CHECK(mid.x == 100 && Near(mid.u, 0.5, 1e-6) && ((mid.colour >> 16) & 0xFF) == 128 && (mid.colour >> 24) == 0xFF);
    // A triangle wholly inside comes through as it was; one wholly outside does not.
    out.clear();
    const Vertex inside[3] = {at(60, 0, 0, 0), at(140, 0, 0, 0), at(100, 10, 0, 0)};
    clip2d::Triangles(clip2d::kTriList, inside, nullptr, 3, 50, 150, out);
    CHECK(out.size() == 3 && out[0].x == 60 && out[1].x == 140 && out[2].x == 100);
    out.clear();
    const Vertex outside[3] = {at(160, 0, 0, 0), at(190, 0, 0, 0), at(170, 10, 0, 0)};
    clip2d::Triangles(clip2d::kTriList, outside, nullptr, 3, 50, 150, out);
    CHECK(out.empty());
    // Indices pick the vertices; a line is cut at both ends.
    const std::uint16_t order[3] = {2, 0, 1};
    out.clear();
    clip2d::Triangles(clip2d::kTriList, inside, order, 3, 50, 150, out);
    CHECK(out.size() == 3 && out[0].x == 100 && out[1].x == 60);
    out.clear();
    clip2d::Lines(clip2d::kLineList, strip, nullptr, 2, 50, 150, out);
    CHECK(out.empty());
    const Vertex across[2] = {at(0, 5, 0, 0), at(200, 5, 1, 0)};
    clip2d::Lines(clip2d::kPolyLine, across, nullptr, 2, 50, 150, out);
    CHECK(out.size() == 2 && out[0].x == 50 && out[1].x == 150 && Near(out[0].u, 0.25, 1e-6));
}

// [video_modes] names RenderWare's three video mode functions; one not found leaves the windowed sizes out.
void VideoModesProfile() {
    const std::string text = "schema = 1\n[game]\nname = \"V\"\nexe = \"v.exe\"\nengine = \"renderware\"\n"
                             "[collision]\nenabled = false\n[video_modes]\ncount = \"n\"\ninfo = \"i\"\nset = \"s\"\n"
                             "width = [\"w\", \"mw\"]\nheight = \"h\"\n"
                             "[[find]]\ncode = \"E8 <n:rel> E8 <i:rel> E8 <s:rel> A1 <rs:abs> 8B 40 <wf:u8>\"\n"
                             "[values]\nw = { at = \"rs\", hops = [\"wf\"], width = \"i32\" }\nmw = { at = \"rs\", width = \"i32\" }\n"
                             "h = { at = \"rs\", width = \"i32\" }\n";
    const profile::Profile p = ParseT(text, "v");
    CHECK(p.videoModes && p.videoModes->count == "n" && p.videoModes->info == "i" && p.videoModes->set == "s");
    CHECK((p.videoModes->width == std::vector<std::string>{"w", "mw"} && p.videoModes->height == std::vector<std::string>{"h"}));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "height = \"h\"\n", ""), "v"); }, "[video_modes] needs width and height"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "h = { at = \"rs\", width = \"i32\" }", "h = { at = \"rs\", width = \"f32\" }"), "v"); },
                     "[video_modes] height h must have width i32"));
    const std::vector<std::string> called = profile::FunctionsUsed(p);
    for (const char* f : {"n", "i", "s"}) CHECK(std::find(called.begin(), called.end(), f) != called.end());
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "set = \"s\"\n", ""), "v"); }, "[video_modes] needs set"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "count = \"n\"\n", "count = \"n\"\nlist = 7\n"), "v"); }, "list"));
    std::map<std::string, std::string> o;
    SetLive(p.values, {{"n", 0x401000}, {"i", 0x402000}, {"rs", 0x404000}, {"wf", 4}});
    CHECK(!live::Usable(p, o).videoModes);
    SetLive(p.values, {{"n", 0x401000}, {"i", 0x402000}, {"s", 0x403000}, {"wf", 4}});
    CHECK(!live::Usable(p, o).videoModes);
    SetLive(p.values, {{"n", 0x401000}, {"i", 0x402000}, {"s", 0x403000}, {"rs", 0x404000}, {"wf", 4}});
    CHECK(live::Usable(p, o).videoModes);
    SetLive({}, {});
}

// The pass's shaders compile for Direct3D 9's shader model 3.
void FxaaShadersCompile() {
    fxaa_shader::Compiled c;
    try {
        c = fxaa_shader::Compile();
    } catch (const std::exception& e) {
        // Any other error is the shader's own, under Wine too.
        if (std::string(e.what()).find("not yet implemented feature") != std::string::npos &&
            uht::test::SkippedUnderWine("its d3dcompiler cannot compile the FXAA pixel shader"))
            return;
        throw;
    }
    CHECK(!c.vertex.empty() && (c.vertex[0] & 0xFFFF0000u) == 0xFFFE0000u && (c.vertex[0] & 0xFFFFu) == 0x0300u);
    CHECK(!c.pixel.empty() && (c.pixel[0] & 0xFFFF0000u) == 0xFFFF0000u && (c.pixel[0] & 0xFFFFu) == 0x0300u);
}

// A packed camera frame made up here, turned and tilted so its rows are not
// its columns: the at column runs from the eye to the target it looks at.
void PackedCameraFrame() {
    const packed::Matrix read{{-0.8f, 0.36f, 0.48f, 0.6f, 0.48f, 0.64f, 0.0f, 0.8f, -0.6f, 40.0f, -12.0f, 6.0f}};
    const Affine frame = packed::FromPacked(read);
    CHECK(OrthonormalError(frame) < 1e-3);
    const V3 toTarget = Normalized(V3{42.4, -8.8, 3.0} - V3{40.0, -12.0, 6.0});
    CHECK(NearV(frame.z, toTarget, 2e-3));
    CHECK(Near(frame.y.z, 0.8, 1e-6));
    CHECK(NearV(frame.t, {40.0, -12.0, 6.0}, 1e-3));
    CHECK(Handedness(frame) == 1);
    packed::Matrix back{};
    packed::ToPacked(frame, back);
    CHECK(std::memcmp(&back, &read, sizeof(back)) == 0);

    const std::string text = kFrameProfile;
    const profile::Profile p = ParseT(text, "f");
    CHECK(p.cameraFrame == "frame" && p.poseAfter == "set" && p.putBackAfter == "draw");
    CHECK(p.finds.size() == 3 && p.finds[1].in == "set" && p.finds[1].span == 16);
    CHECK(Throws([&] { ParseT(Replace(text, "put_back_after = \"draw\"\n", ""), "f"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "[camera]\nframe = \"frame\"\n", ""), "f"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "frame = \"frame\"\n", "frame = \"frame\"\npointer = \"frame\"\n"), "f"); }));
    CHECK(Throws([&] { ParseT(Replace(text, " E8 <draw:rel>", ""), "f"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "width = \"ptr\"", "width = \"f32\""), "f"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "[[find]]", "[reticle]\nx = \"frame\"\ny = \"frame\"\n[[find]]"), "f"); }));
    // A shape searched from a capture needs a span, and only from a name an earlier shape captures.
    CHECK(Throws([&] { ParseT(Replace(text, "span = 16\n", ""), "f"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "span = 16", "span = 0"), "f"); }));
    CHECK(Throws([&] { ParseT(Replace(text, "in = \"set\"", "in = \"frame_field\""), "f"); }));

    // [camera] view_window: an f32 value the profile names, only on the frame
    // path, and only with zoom compensation on.
    CHECK(p.cameraViewWindow.empty());
    const std::string withWindow = Must(Must(text, "frame = \"frame\"\n", "frame = \"frame\"\nview_window = \"window\"\n"),
                                        "width = \"ptr\" }\n", "width = \"ptr\" }\nwindow = { at = \"object\", width = \"f32\" }\n");
    CHECK(ParseT(withWindow, "f").cameraViewWindow == "window");
    CHECK(ThrowsWith([&] { ParseT(Must(withWindow, "width = \"f32\"", "width = \"u32\""), "f"); }, "must have width f32"));
    CHECK(ThrowsWith([&] { ParseT(Must(withWindow, "window = { at", "other = { at"), "f"); }, "reads window, which [values] does not place"));
    CHECK(ThrowsWith([&] { ParseT(withWindow + "[zoom]\nenabled = false\n", "f"); }, "view_window goes with zoom compensation on"));
    CHECK(ThrowsWith([&] { ParseT(text + "[zoom]\nbase_deg = 70\n", "f"); }, "needs [camera] view_window"));
    CHECK(ParseT(withWindow + "[zoom]\nbase_deg = 70\n", "f").zoomBaseDeg == 70);
    // The same profile with no frame path: nothing else is wrong with it but view_window.
    std::string noFrame = Must(withWindow, "frame = \"frame\"\n", "pointer = \"frame\"\n");
    noFrame = Must(noFrame, "[render]\npose_after = \"set\"\nput_back_after = \"draw\"\n", "");
    CHECK(ParseT(Must(Must(noFrame, "view_window = \"window\"\n", ""), "window = { at = \"object\", width = \"f32\" }\n", ""), "f").cameraPointer == "frame");
    CHECK(ThrowsWith([&] { ParseT(noFrame, "f"); }, "are for the [camera] frame path"));
}

// The frame path's profile with a crosshair as Bully keeps it: in HUD units,
// moved only while a flag says the point is on the screen, and projected
// through the view window read both ways.
const char* kFrameReticleProfile = R"(schema = 1
[game]
name = "g"
exe = "g.exe"
engine = "renderware"
[camera]
frame = "frame"
view_window = "window"
view_window_height = "window_y"
[render]
pose_after = "set"
put_back_after = "draw"
[reticle]
x = "xhair_x"
y = "xhair_y"
hud_width = 640
hud_height = 480
while = "on_screen"
[[find]]
code = "A1 <object:abs> E8 <set:rel> E8 <draw:rel>"
[[find]]
in = "set"
span = 16
code = "8B 80 <frame_field:u32> C3"
[[find]]
code = "D9 05 <window_field:u32> D9 05 <window_y_field:u32>"
[[find]]
code = "83 3D <on_screen:abs> 00 D9 1D <xhair_x:abs> D9 1D <xhair_y:abs>"
[values]
frame = { at = "object", hops = ["frame_field"], width = "ptr" }
window = { at = "object", hops = ["window_field"], width = "f32" }
window_y = { at = "object", hops = ["window_y_field"], width = "f32" }
xhair_x = { at = "xhair_x", width = "f32" }
xhair_y = { at = "xhair_y", width = "f32" }
on_screen = { at = "on_screen", width = "u32" }
)";

void FrameReticleProfile() {
    const std::string text = kFrameReticleProfile;
    const profile::Profile p = ParseT(text, "f");
    CHECK(p.reticle && p.reticle->x == "xhair_x" && p.reticle->y == "xhair_y");
    CHECK(p.reticle->hudWidth == 640 && p.reticle->hudHeight == 480);
    CHECK(p.reticle->onlyWhile && p.reticle->onlyWhile->value == "on_screen" && p.reticle->onlyWhile->oneOf.empty());
    CHECK(p.cameraViewWindow == "window" && p.cameraViewWindowHeight == "window_y");
    const std::vector<std::string> used = profile::ValuesUsed(p);
    for (const char* v : {"on_screen", "window_y", "xhair_x"}) CHECK(std::find(used.begin(), used.end(), v) != used.end());
    // Fractions of the screen when no HUD size is given; while may compare with numbers.
    const profile::Profile fractions = ParseT(Must(Must(text, "hud_width = 640\n", ""), "hud_height = 480\n", ""), "f");
    CHECK(fractions.reticle->hudWidth == 0 && fractions.reticle->hudHeight == 0);
    CHECK(ParseT(Must(text, "while = \"on_screen\"", "while = \"on_screen=1|3\""), "f").reticle->onlyWhile->oneOf ==
          std::vector<std::int64_t>({1, 3}));

    // Each of these is refused at load.
    CHECK(ThrowsWith([&] { ParseT(Must(text, "hud_height = 480\n", ""), "f"); }, "hud_width and hud_height go together"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "hud_width = 640\n", ""), "f"); }, "hud_width and hud_height go together"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "hud_width = 640", "hud_width = 0"), "f"); }, "must be above 0"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "hud_height = 480", "hud_height = -480"), "f"); }, "must be above 0"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "hud_width = 640", "hud_width = \"640\""), "f"); }, "hud_width must be a number"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "while = \"on_screen\"", "while = \"on screen\""), "f"); }, "[reticle] while:"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "while = \"on_screen\"", "while = \"on_screen=SHOWN\""), "f"); },
                     "there is no [names.on_screen]"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "while = \"on_screen\"", "while = \"off_screen\""), "f"); },
                     "reads off_screen, which [values] does not place"));
    // On the frame path the crosshair needs the view window both ways.
    CHECK(ThrowsWith([&] { ParseT(Must(Must(text, "view_window_height = \"window_y\"\n", ""), "window_y = {", "unread = {"), "f"); },
                     "needs [camera] view_window and view_window_height"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "view_window = \"window\"\n", ""), "f"); }, "view_window_height goes with view_window"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "[\"window_y_field\"], width = \"f32\"", "[\"window_y_field\"], width = \"u32\""), "f"); },
                     "window_y must have width f32"));
    // view_window_height is read for the crosshair alone.
    std::string noReticle = Must(text, "[reticle]\nx = \"xhair_x\"\ny = \"xhair_y\"\nhud_width = 640\nhud_height = 480\nwhile = \"on_screen\"\n", "");
    noReticle = Must(noReticle, "[[find]]\ncode = \"83 3D <on_screen:abs> 00 D9 1D <xhair_x:abs> D9 1D <xhair_y:abs>\"\n", "");
    noReticle = Must(noReticle, "xhair_x = { at = \"xhair_x\", width = \"f32\" }\nxhair_y = { at = \"xhair_y\", width = \"f32\" }\non_screen = { at = \"on_screen\", width = \"u32\" }\n", "");
    CHECK(ThrowsWith([&] { ParseT(noReticle, "f"); }, "view_window_height goes with a [reticle]"));
    CHECK(ParseT(Must(Must(noReticle, "view_window_height = \"window_y\"\n", ""), "window_y = { at = \"object\", hops = [\"window_y_field\"], width = \"f32\" }\n", ""), "f")
              .cameraViewWindowHeight.empty());
    // With zoom compensation off the view window is still read for the crosshair.
    CHECK(ParseT(text + "[zoom]\nenabled = false\n", "f").cameraViewWindow == "window");
    // The frame path still turns no head, and says when the sights are up.
    CHECK(ThrowsWith([&] { ParseT(text + "[head]\nhead = \"window\"\n", "f"); }, "turns no head"));
    const profile::Profile sights = ParseT(text + "[ads]\naiming = \"on_screen=2\"\n", "f");
    CHECK(sights.ads && sights.ads->aiming.size() == 1 && sights.ads->aiming[0].oneOf == std::vector<std::int64_t>({2}));
}

// A crosshair the game holds in HUD units goes through the same aim as one
// held in fractions of the screen.
void ReticleInHudUnits() {
    profile::Reticle hud;
    hud.hudWidth = 640;
    hud.hudHeight = 480;
    const profile::Reticle fractions;
    const CameraAxes clean = Axes(Frame({0, 1, 0}, {0, 0, 1}, {0, 0, 0}), 1);
    const V2 window{0.7f, 0.525f};
    V3 aim, aimFractions;
    // Bully's free aim: the HUD's centre is straight down the clean view.
    CHECK(reticle::Aim(hud, clean, window, 320, 240, aim) && NearV(aim, {0, 1, 0}, 1e-6));
    CHECK(reticle::Aim(hud, clean, window, 480, 120, aim) && reticle::Aim(fractions, clean, window, 0.75, 0.25, aimFractions));
    CHECK(NearV(aim, aimFractions, 1e-12));
    // Off the screen is not moved.
    CHECK(!reticle::Aim(hud, clean, window, 641, 240, aim));
    CHECK(!reticle::Aim(hud, clean, window, 320, -1, aim));
    CHECK(!reticle::Aim(fractions, clean, window, 1.2, 0.5, aim));
    // The clean view places the point back where it was.
    double x = 0, y = 0;
    CHECK(reticle::Aim(hud, clean, window, 320, 240, aim));
    CHECK(reticle::Place(hud, clean, window, aim * 30.0, x, y) && Near(x, 320, 1e-4) && Near(y, 240, 1e-4));
    // The head turned 10 degrees right and 5 up: the aim point lands left of
    // the centre and below it.
    const double yaw = 10 * 3.14159265358979323846 / 180, pitch = 5 * 3.14159265358979323846 / 180;
    const V3 forward{std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch)};
    const CameraAxes posed = Axes(Frame(forward, {0, 0, 1}, {0, 0, 0}), 1);
    CHECK(reticle::Place(hud, posed, window, aim * 30.0, x, y));
    CHECK(x < 320 && y > 240);
    CHECK(Near(x, 320 - 320 * std::tan(yaw) / window.x, 2.0));
    // The same move as fractions of the screen.
    double fx = 0, fy = 0;
    CHECK(reticle::Place(fractions, posed, window, aim * 30.0, fx, fy) && Near(fx * 640, x, 1e-6) && Near(fy * 480, y, 1e-6));
    // Behind the posed view nothing is placed.
    CHECK(!reticle::Place(hud, posed, window, aim * -30.0, x, y));
}

// The frame path's crosshair, moved in memory as Pose moves it, at 16:9, 21:9
// and 32:9: a 640 by 480 HUD across the whole screen and a 3D view set at 16:9
// and widened to the screen. The drawn view's ray through the moved crosshair
// meets the point the game's own window aims at. One crosshair is at the
// middle, where Bully keeps its own; the other is off it, where the game's
// window and the drawn one give different aims.
void FrameReticleAtEveryAspect() {
    static float heldX, heldY;
    const auto address = [](const float& f) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&f)); };
    const profile::Profile p = ParseT(kFrameReticleProfile, "f");
    profile::Reticle r = *p.reticle;
    r.onlyWhile.reset();
    SetLive(p.values, {{"xhair_x", address(heldX)}, {"xhair_y", address(heldY)}});
    const float half = static_cast<float>(std::tan(35.0 * kPi / 180));
    const V2 game{half, static_cast<float>(half / (16.0 / 9.0))};
    const CameraAxes clean = Axes(Frame({0, 1, 0}, {0, 0, 1}, {0, 0, 0}), 1);
    const double yaw = 25 * kPi / 180, pitch = 15 * kPi / 180;
    const CameraAxes turned = Axes(Frame({std::sin(yaw), std::cos(yaw), 0}, {0, 0, 1}, {0, 0, 0}), 1);
    const CameraAxes raised = Axes(Frame({0, std::cos(pitch), std::sin(pitch)}, {0, 0, 1}, {0, 0, 0}), 1);
    for (const double aspect : {16.0 / 9.0, 2560.0 / 1080.0, 32.0 / 9.0}) {
        const V2 drawn = widescreen::WidenedWindow(game, aspect);
        for (const V2 at : {V2{320, 240}, V2{370, 270}}) {
            const V3 shot = Normalized(RayThrough(clean, at.x / 640, at.y / 480, game.x, game.y));
            for (const CameraAxes& posed : {clean, turned, raised}) {
                heldX = at.x, heldY = at.y;
                std::vector<reticle::FloatWrite> writes;
                reticle::MoveOnFrame(r, 100, clean, posed, game.x, drawn, writes);
                CHECK(writes.size() == 2);
                CHECK(NearV(Normalized(RayThrough(posed, heldX / 640, heldY / 480, drawn.x, drawn.y)), shot, 1e-5));
                reticle::PutBack(writes);
                CHECK(heldX == at.x && heldY == at.y);
            }
        }
    }
    SetLive({}, {});
}

// Bytes of a pretend image at 0x400000: code in its first `code` bytes, data
// after them, every byte 0 that a test does not write.
struct FakeImage {
    static constexpr std::uint32_t kBase = 0x400000;
    std::vector<std::uint8_t> bytes;
    find::Image image;
    FakeImage(std::uint32_t code, std::uint32_t size) : bytes(size, 0) {
        image.base = kBase;
        image.size = size;
        image.bytes = bytes.data();
        image.code = {{kBase, kBase + code}};
    }
    // Writes hex bytes at an address; "@xxxxxxxx" writes an address as four
    // little-endian bytes; ">xxxxxxxx" writes the displacement of a call whose
    // four bytes go here and which lands on the address.
    std::uint32_t Put(std::uint32_t at, const std::string& text) {
        std::istringstream words(text);
        for (std::string w; words >> w;) {
            std::uint32_t v = 0;
            if (w[0] == '@' || w[0] == '>') {
                v = static_cast<std::uint32_t>(std::stoul(w.substr(1), nullptr, 16));
                if (w[0] == '>') v -= at + 4;
                std::memcpy(&bytes[at - kBase], &v, 4);
                at += 4;
            } else {
                bytes[at - kBase] = static_cast<std::uint8_t>(std::stoul(w, nullptr, 16));
                ++at;
            }
        }
        return at;
    }
};

std::vector<std::uint32_t> Sites(const std::vector<find::Match>& matches) {
    std::vector<std::uint32_t> out;
    for (const find::Match& m : matches) out.push_back(m.at);
    return out;
}

void FindShapes() {
    // Each of these is refused when it is read.
    for (const char* bad : {"", "..4 8B", "8B ..4", "8B ..0", "8B ..10000 C3", "8B <x>", "8B <x:abs> <x:abs>", "8B {x:here}",
                            "8B <x:u9>", "8B <a-b:abs>", "8G", "8B 123", "?? 8B", "4? 8B", "<x:abs> 8B", "{x} 8B", "<x:here> ?? 8B"})
        CHECK(Throws([bad] { find::Compile(bad); }));
    CHECK(Throws([] { find::Compile("8B", "f", 0); }));
    CHECK(Throws([] { find::Compile("8B", "", 4); }));
    // Searched from a capture, a shape may start with anything.
    CHECK(!Throws([] { find::Compile("?? 8B", "f", 4); }));
    CHECK(!Throws([] { find::Compile("<x:here> 8B ..4 C3"); }));

    const find::Shape joined = find::Compile("A1 <a:abs> 8B {a} E8 {b:rel}", "f", 8);
    CHECK(find::Captures(joined) == std::vector<std::string>({"a"}));
    CHECK(find::Needs(joined) == std::vector<std::string>({"b", "f"}));

    FakeImage f(0x100, 0x200);
    constexpr std::uint32_t B = FakeImage::kBase;
    // A global loaded twice, and once from outside the image.
    f.Put(B + 0x00, "A1 @400180 90 A1 @400180 90 A1 @500000");
    CHECK(Sites(find::Search(find::Compile("A1 <g:abs>"), f.image, {})) == std::vector<std::uint32_t>({B, B + 6}));
    // A call into the code, and one past it.
    f.Put(B + 0x20, "E8 >400060 E8 >401100");
    std::vector<find::Match> calls = find::Search(find::Compile("E8 <fn:rel>"), f.image, {});
    CHECK(calls.size() == 1 && calls[0].at == B + 0x20 && calls[0].captured.at("fn") == B + 0x60);
    // A compare with an earlier capture, as an address and as a call's target.
    CHECK(find::Search(find::Compile("A1 {g}"), f.image, {{"g", B + 0x180}}).size() == 2);
    CHECK(find::Search(find::Compile("A1 {g}"), f.image, {{"g", B + 0x184}}).empty());
    CHECK(find::Search(find::Compile("E8 {fn:rel}"), f.image, {{"fn", B + 0x60}}).size() == 1);
    // The same capture twice in one shape must read the same.
    f.Put(B + 0x30, "C6 05 @400190 01 C3 90 C6 05 @400190 00 C3 C6 05 @400194 01 C3 C6 05 @400198 00 C3");
    std::vector<find::Match> pair = find::Search(find::Compile("C6 05 <p:abs> ?? C3 ..2 C6 05 {p} ?? C3"), f.image, {});
    CHECK(pair.size() == 1 && pair[0].at == B + 0x30 && pair[0].captured.at("p") == B + 0x190);
    // A skip tries every length: each reading that matches is a match of its own.
    f.Put(B + 0x58, "8B 01 02 C3 C3");
    std::vector<find::Match> readings = find::Search(find::Compile("8B ..4 <f:u8> C3"), f.image, {});
    CHECK(readings.size() == 2 && readings[0].at == B + 0x58 && readings[1].at == B + 0x58);
    CHECK(readings[0].captured.at("f") + readings[1].captured.at("f") == 0x02 + 0xC3);
    // A nibble; a u32; where the shape reached.
    f.Put(B + 0x60, "55 8B 45 10 69 C0 @238 C3 8B 55 10");
    std::vector<find::Match> nibble = find::Search(find::Compile("8B 4? <field:u8>"), f.image, {});
    CHECK(nibble.size() == 1 && nibble[0].captured.at("field") == 0x10);
    std::vector<find::Match> stride = find::Search(find::Compile("<start:here> 55 8B ..2 69 C0 <stride:u32>"), f.image, {});
    CHECK(stride.size() == 1 && stride[0].captured.at("start") == B + 0x60 && stride[0].captured.at("stride") == 0x238);
    // Searched from a capture, a shape matches only within its span.
    CHECK(find::Search(find::Compile("69 C0", "fn", 4), f.image, {{"fn", B + 0x60}}).size() == 0);
    CHECK(find::Search(find::Compile("69 C0", "fn", 6), f.image, {{"fn", B + 0x60}}).size() == 1);
    // A match never runs off the end of the code.
    f.Put(B + 0xFE, "C7 05");
    CHECK(find::Search(find::Compile("C7 05 ??"), f.image, {}).empty());
}

void FindResolves() {
    constexpr std::uint32_t B = FakeImage::kBase;
    std::vector<std::string> lines;
    const find::Log log = [&lines](const std::string& line) { lines.push_back(line); };
    const auto logged = [&lines](const std::string& part) {
        return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
    };
    const auto shapes = [](std::initializer_list<const char*> codes) {
        std::vector<find::Shape> out;
        for (const char* c : codes) out.push_back(find::Compile(c));
        return out;
    };

    // Two cameras are set the same way; only one of them is also handed to the scene.
    FakeImage f(0x100, 0x200);
    f.Put(B + 0x00, "B9 @400100 E8 >400080 90 B9 @400140 E8 >400080");
    f.Put(B + 0x20, "68 @400140 E8 >400090");
    const find::Names narrowed = find::Resolve(shapes({"B9 <camera:abs> E8 <set:rel>", "68 {camera} E8 <scene:rel>"}), f.image, log);
    CHECK(narrowed == find::Names({{"camera", B + 0x140}, {"scene", B + 0x90}, {"set", B + 0x80}}));
    CHECK(logged("2 candidates") && logged("1 candidate"));

    // Left at two, the cameras disagree and neither is taken; the call they share is.
    lines.clear();
    const find::Names split = find::Resolve(shapes({"B9 <camera:abs> E8 <set:rel>"}), f.image, log);
    CHECK(split == find::Names({{"set", B + 0x80}}));
    CHECK(logged("camera is not found: the candidates disagree (400100, 400140)"));

    // A shape that matches nowhere finds nothing and changes nothing; one that
    // needs what it would have found is not searched.
    lines.clear();
    const find::Names partial =
        find::Resolve(shapes({"68 <scene_arg:abs>", "A1 <missing:abs>", "8B 0D {missing}", "B9 {scene_arg} E8 <after:rel>"}), f.image, log);
    CHECK(partial.count("scene_arg") && !partial.count("missing") && partial.at("after") == B + 0x80);
    CHECK(logged("matches nowhere") && logged("not searched, it needs missing"));

    // A shape searched inside a function that matches there for no candidate
    // takes the names of the shape that found the function with it.
    lines.clear();
    const find::Names checked = find::Resolve(
        {find::Compile("68 <pushed:abs> E8 <fn:rel>"), find::Compile("C3", "fn", 4), find::Compile("E8 {fn:rel}")}, f.image, log);
    CHECK(checked.empty() && logged("matches nowhere in fn, so fn, pushed are not found") && logged("not searched, it needs fn"));

    // Several matches that capture the same are one candidate.
    FakeImage same(0x100, 0x200);
    same.Put(B + 0x00, "A1 @400100 90 A1 @400100");
    CHECK(find::Resolve(shapes({"A1 <g:abs>"}), same.image, log) == find::Names({{"g", B + 0x100}}));

    // A shape loose enough to match hundreds of ways narrows nothing.
    lines.clear();
    FakeImage many(0x800, 0x1000);
    for (std::uint32_t i = 0; i < 300; ++i) {
        char text[32];
        std::snprintf(text, sizeof text, "A1 @%X", B + 0x800 + i * 4);
        many.Put(B + i * 5, text);
    }
    CHECK(find::Resolve(shapes({"A1 <g:abs>"}), many.image, log).empty());
    CHECK(logged("too many ways"));
}

// A profile whose shapes found only some of what it reads runs without the
// parts that read the rest, and says why each is off.
void UsableParts() {
    const profile::Profile p = ParseT(WithWorld(kProfile), "t");
    find::Names found{{"scene_camera", 0x500000}, {"the_camera", 0x500100}, {"construct_render_list", 0x401000},
                      {"active_cam_field", 0x10}, {"cam_stride", 0x1A4}, {"cam_mode_field", 0x20}};
    SetLive(p.values, found);
    std::map<std::string, std::string> off;
    const profile::Profile some = live::Usable(p, off);
    CHECK(some.cameraPointer == "scene_camera" && some.poseAt == "construct_render_list");
    CHECK(some.copies.empty() && !some.reticle && !some.collision && !some.head);
    CHECK(some.ads && some.gates.size() == 2);
    CHECK(off.size() == 3 && off.count("crosshair") && off.count("lean-collision") && off.count("head"));
    CHECK(off.at("crosshair").find("crosshair_x") != std::string::npos);

    // With everything found, nothing is taken out.
    for (const char* n : {"crosshair_x", "crosshair_y", "menu", "camera_matrix_field", "ignore_entity", "line", "players", "vehicle_field",
                          "in_vehicle_field", "head_node_field", "node_frame_field"})
        found[n] = 0x500200;
    SetLive(p.values, found);
    off.clear();
    const profile::Profile all = live::Usable(p, off);
    CHECK(off.empty() && all.copies.size() == 1 && all.reticle && all.collision && all.head && all.ads);

    // Without the function the pose goes on in, the view still runs.
    found.erase("construct_render_list");
    SetLive(p.values, found);
    const profile::Profile bare = live::Usable(p, off);
    CHECK(bare.poseAt.empty() && bare.cameraPointer == "scene_camera");
    // The camera's own global is where the scene camera is taken from: without it there is no view.
    found.erase("scene_camera");
    SetLive(p.values, found);
    CHECK(ThrowsWith([&] { live::Usable(p, off); }, "[camera] pointer"));

    // The camera frame path has no view without its frame and its two functions.
    const profile::Profile framed = ParseT(kFrameProfile, "f");
    SetLive(framed.values, {{"object", 0x500000}, {"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140}});
    CHECK(!Throws([&] { live::Usable(framed, off); }));
    SetLive(framed.values, {{"object", 0x500000}, {"set", 0x401000}, {"frame_field", 0x140}});
    CHECK(Throws([&] { live::Usable(framed, off); }));
    SetLive(framed.values, {{"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140}});
    CHECK(Throws([&] { live::Usable(framed, off); }));

    // A view window that was not found turns zoom compensation off, with why; found, it stays.
    const profile::Profile windowed = ParseT(
        Must(Must(kFrameProfile, "frame = \"frame\"\n", "frame = \"frame\"\nview_window = \"window\"\n"), "width = \"ptr\" }\n",
             "width = \"ptr\" }\nwindow = { at = \"object\", hops = [\"window_field\"], width = \"f32\" }\n[[find]]\ncode = \"D9 05 <window_field:u32>\"\n"),
        "f");
    off.clear();
    SetLive(windowed.values, {{"object", 0x500000}, {"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140}});
    const profile::Profile noWindow = live::Usable(windowed, off);
    CHECK(noWindow.cameraViewWindow.empty() && off.count("zoom") && off.at("zoom").find("view window") != std::string::npos);
    off.clear();
    SetLive(windowed.values, {{"object", 0x500000}, {"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140}, {"window_field", 0x198}});
    CHECK(live::Usable(windowed, off).cameraViewWindow == "window" && off.empty());

    // The frame path's crosshair is off, with why, when its flag or the view
    // window's half-height was not found; found, it stays.
    const profile::Profile aimed = ParseT(kFrameReticleProfile, "f");
    const find::Names aimedNames{{"object", 0x500000}, {"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140}, {"window_field", 0x198},
                          {"window_y_field", 0x19C}, {"on_screen", 0x500100}, {"xhair_x", 0x500104}, {"xhair_y", 0x500108}};
    for (const char* gone : {"on_screen", "window_y_field", "xhair_y"}) {
        find::Names partly = aimedNames;
        partly.erase(gone);
        SetLive(aimed.values, partly);
        off.clear();
        CHECK(!live::Usable(aimed, off).reticle && off.count("crosshair") && off.at("crosshair").find(gone) != std::string::npos);
    }
    SetLive(aimed.values, aimedNames);
    off.clear();
    CHECK(live::Usable(aimed, off).reticle && off.empty());
    SetLive({}, {});
}

void LayoutFromCode() {
    const std::string text = WithLayout(WithWorld(kProfile));
    CHECK(!Throws([&] { profile::Parse(text, "t"); }));
    // Each field a part turned on reads must be named, and nothing else.
    CHECK(Throws([&] { profile::Parse(Must(text, "camera_view_window = \"layout_camera_view_window\"\n", ""), "t"); }));
    CHECK(Throws([&] { profile::Parse(Must(text, "col_point_normal = \"layout_col_point_normal\"\n", ""), "t"); }));
    CHECK(Throws([&] { profile::Parse(Must(text, "frame_root = \"layout_frame_root\"\n", ""), "t"); }));
    CHECK(Throws([&] { profile::Parse(Must(text, "frame_ltm = \"layout_frame_ltm\"\n", ""), "t"); }));
    CHECK(Throws([&] { profile::Parse(Must(text, "[layout]\n", "[layout]\nhierarchy_count = \"layout_hierarchy_count\"\n"), "t"); }));
    CHECK(Throws([&] { profile::Parse(Must(text, "frame_ltm = \"layout_frame_ltm\"\n", "frame_ltm = \"nowhere\"\n"), "t"); }));
    CHECK(Throws([&] { profile::Parse(Must(text, "frame_ltm = \"layout_frame_ltm\"\n", "frame_ltm = 80\n"), "t"); }));

    const profile::Profile p = profile::Parse(text, "t");
    find::Names all{{"scene_camera", 0x500000}, {"the_camera", 0x500100}, {"construct_render_list", 0x401000},
                    {"active_cam_field", 0x10}, {"cam_stride", 0x1A4}, {"cam_mode_field", 0x20}};
    for (const char* n : {"crosshair_x", "crosshair_y", "menu", "camera_matrix_field", "ignore_entity", "line", "players", "vehicle_field",
                          "in_vehicle_field", "head_node_field", "node_frame_field"})
        all[n] = 0x500200;
    for (const auto& [k, v] : kTestLayout) all["layout_" + k] = v;
    const auto usable = [&](const std::string& gone, std::uint32_t moved, std::map<std::string, std::string>& off) {
        find::Names found = all;
        if (moved) found["layout_" + gone] = moved;
        else found.erase("layout_" + gone);
        live::Set(p.values, found);
        off.clear();
        return live::Usable(p, off);
    };
    std::map<std::string, std::string> off;

    // Found, every field is the offset its shape read.
    live::Set(p.values, all);
    const Layout found = live::LayoutOf(live::Usable(p, off));
    CHECK(off.empty() && found.frameModelling == kModellingAt && found.frameLtm == kLtmAt && found.frameRoot == kRootAt &&
          found.frameChild == kChildAt && found.frameNext == kNextAt && found.cameraViewWindow == kViewWindowAt && found.colPointNormal == kNormalAt);
    CHECK(found.hierarchyCount == 0 && found.cameraNearPlane == 0);

    // Without the frame's matrices, or with them outside a frame or on each other, there is no view.
    CHECK(Throws([&] { usable("frame_ltm", 0, off); }));
    CHECK(Throws([&] { usable("frame_ltm", 0x200, off); }));
    CHECK(Throws([&] { usable("frame_ltm", kModellingAt + 0x20, off); }));

    // Without the view window, zoom and the crosshair are off and the field is left unset.
    const profile::Profile noWindow = usable("camera_view_window", 0, off);
    CHECK(off.count("zoom") && off.count("crosshair") && !noWindow.reticle && off.at("zoom").find("camera_view_window") != std::string::npos);
    live::Set(p.values, [&] { find::Names n = all; n.erase("layout_camera_view_window"); return n; }());
    CHECK(live::LayoutOf(noWindow).cameraViewWindow == 0);
    CHECK(!usable("camera_view_window", camera::kExtent, off).reticle && off.count("zoom"));

    // Without the frame tree the head is off; without the hit's normal, lean collision.
    CHECK(!usable("frame_next", 0, off).head && off.size() == 1 && off.count("head"));
    const profile::Profile farChild = usable("frame_child", 0x400, off);
    CHECK(!farChild.head && off.size() == 1 && off.count("head"));
    // A link the head no longer reads is left out of the layout, so it widens no frame read.
    const Layout withoutTree = live::LayoutOf(farChild);
    CHECK(withoutTree.frameChild == 0 && withoutTree.frameRoot == 0 && withoutTree.frameLtm == kLtmAt);
    CHECK(!usable("frame_child", kLtmAt + 4, off).head && off.size() == 1 && off.count("head"));
    CHECK(!usable("col_point_normal", 0, off).collision && off.size() == 1 && off.count("lean-collision"));
    CHECK(!usable("col_point_normal", 4, off).collision && off.size() == 1 && off.count("lean-collision"));
    SetLive({}, {});
}

void FirstPersonPieces() {
    using namespace first_person;
    // A root, a pushed child with a popped leaf under it, then a popped leaf
    // back on the root.
    CHECK((skeleton::Parents({0, skeleton::hanim::kPush, skeleton::hanim::kPop, skeleton::hanim::kPop}) == std::vector<int>{-1, 0, 1, 0}));
    CHECK((skeleton::Subtree({-1, 0, 1, 0}, 1) == std::vector<bool>{false, true, true, false}));
    CHECK((skeleton::Subtree({-1, 0, 1, 0}, 0) == std::vector<bool>{true, true, true, true}));
    CHECK((skeleton::Subtree({-1, 0, 1, 0}, 4) == std::vector<bool>(4, false)));
    // A leaf that both pushes and pops leaves its parent for the next sibling.
    CHECK((skeleton::Parents({0, skeleton::hanim::kPush | skeleton::hanim::kPop, skeleton::hanim::kPop}) == std::vector<int>{-1, 0, 0}));
    CHECK((skeleton::Subtree({-1, 0, 0}, 1) == std::vector<bool>{false, true, false}));
    // A chain of frames: each child's place is its parent's after its own.
    {
        Affine root;
        root.t = {10, 0, 0};
        Affine child;
        child.x = {0, 1, 0}, child.y = {-1, 0, 0}, child.t = {1, 0, 0};
        Affine leaf;
        leaf.t = {0, 2, 0};
        const std::vector<Affine> world = skeleton::Chain({root, child, leaf}, {-1, 0, 1});
        CHECK(world.size() == 3);
        CHECK(NearV(world[0].t, {10, 0, 0}));
        CHECK(NearV(world[1].t, {11, 0, 0}) && NearV(world[1].x, {0, 1, 0}));
        CHECK(NearV(world[2].t, {9, 0, 0}) && NearV(world[2].y, {-1, 0, 0}));
        CHECK(skeleton::Chain({}, {}).empty());
    }

    const CameraAxes north = Axes(Frame({0, 1, 0}, {0, 0, 1}, {0, 0, 0}), 1);
    const CameraAxes east = Axes(Frame({1, 0, 0}, {0, 0, 1}, {0, 0, 0}), 1);
    CHECK(NearV(Heading(north), {0, 1, 0}));
    CHECK(NearV(Heading(Axes(Frame({0.6, 0.6, -0.5}, {0, 0, 1}, {0, 0, 0}), 1)), Normalized(V3{1, 1, 0})));
    // Straight down or up, the heading is where the top of the screen points along the ground.
    CHECK(NearV(Heading(Axes(Frame({0, 0, -1}, {0, 1, 0}, {0, 0, 0}), 1)), {0, 1, 0}));
    CHECK(NearV(Heading(Axes(Frame({0, 0, 1}, {0, -1, 0}, {0, 0, 0}), 1)), {0, 1, 0}));
    const double pi = 3.14159265358979323846;
    CHECK(Near(HeadingRadians({0, 1, 0}), 0));
    CHECK(Near(HeadingRadians({-1, 0, 0}), pi / 2));
    CHECK(Near(HeadingRadians({1, 0, 0}), -pi / 2));
    CHECK(Near(TurnToward(0, 3, 1), 1));
    CHECK(Near(TurnToward(0, 0.2, 1), 0.2));
    CHECK(Near(TurnToward(3, -3, 1), 3 + (2 * pi - 6)));
    CHECK(Near(TurnToward(-3, 3, 1), -3 - (2 * pi - 6)));

    const double offset[3] = {0.1, 0.08, 0.1};
    CHECK(NearV(EyeAt({10, 20, 1.5}, north, offset, 1.0), {10.1, 20.1, 1.58}));
    CHECK(NearV(EyeAt({10, 20, 1.5}, east, offset, 1.0), {10.1, 19.9, 1.58}));
    CHECK(NearV(EyeAt({10, 20, 1.5}, north, offset, 100.0), {20, 30, 9.5}));
}

const char* kFirstPersonPart = R"([first_person]
hierarchy = "hier"
head = "head"
position = "pos"
hide_after = "posed"
while = "cam=1"
eye_offset_m = [0, 0.08, 0.1]
face = "turn"
player = "ped"
heading = "heading"
face_unless = ["car"]
[[find]]
code = "A1 <ped_global:abs> 8B 80 <model_field:u32> 8B 80 <head_field:u32> 8B 80 <pos_field:u32> 8B 80 <heading_field:u32> 8B 80 <car_field:u32> A1 <cam:abs> E8 <posed:rel> E8 <turn:rel>"
)";

const char* kFirstPersonValues = R"(ped = { at = "ped_global", width = "ptr" }
hier = { at = "ped_global", hops = ["model_field"], width = "ptr" }
head = { at = "ped_global", hops = ["model_field", "head_field"], width = "f32" }
pos = { at = "ped_global", hops = ["pos_field"], width = "f32" }
heading = { at = "ped_global", hops = ["heading_field"], width = "f32" }
car = { at = "ped_global", hops = ["car_field"], width = "ptr" }
cam = { at = "cam", width = "u32" }
)";

std::string FirstPersonProfile() {
    return Must(kFrameProfile, "[[find]]\ncode = \"A1 <object:abs>", std::string(kFirstPersonPart) + "[[find]]\ncode = \"A1 <object:abs>") +
           kFirstPersonValues;
}

void FirstPersonProfiles() {
    const std::string text = FirstPersonProfile();
    const profile::Profile p = ParseT(text, "fp");
    CHECK(p.firstPerson.has_value());
    const profile::FirstPerson& fp = *p.firstPerson;
    CHECK(fp.hierarchy == "hier" && fp.head == "head" && fp.position == "pos" && fp.hideAfter == "posed");
    CHECK(fp.face == "turn" && fp.player == "ped" && fp.heading == "heading" && fp.faceUnless.size() == 1);
    CHECK(Near(fp.eyeOffsetM[0], 0) && Near(fp.eyeOffsetM[1], 0.08) && Near(fp.eyeOffsetM[2], 0.1) && !fp.startOn);
    CHECK(ParseT(Must(text, "face_unless = [\"car\"]\n", "face_unless = [\"car\"]\nstart_on = true\n"), "fp").firstPerson->startOn);
    for (const char* key : {"hierarchy = \"hier\"\n", "head = \"head\"\n", "position = \"pos\"\n", "hide_after = \"posed\"\n", "while = \"cam=1\"\n"})
        CHECK(ThrowsWith([&] { ParseT(Must(text, key, ""), "fp"); }, "[first_person] needs"));
    CHECK(Throws([&] { ParseT(Must(text, "while = \"cam=1\"", "while = \"cam=\""), "fp"); }));
    CHECK(Throws([&] { ParseT(Must(text, "while = \"cam=1\"", "while = \"cams=1\""), "fp"); }));
    CHECK(Throws([&] { ParseT(Must(text, "hide_after = \"posed\"", "hide_after = \"poses\""), "fp"); }));
    CHECK(Throws([&] { ParseT(Must(text, "face_unless = [\"car\"]\n", "face_unless = [\"car\"]\nneck = \"head\"\n"), "fp"); }));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "[0, 0.08, 0.1]", "[0, 0.08]"), "fp"); }, "eye_offset_m"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "[0, 0.08, 0.1]", "[0, 1.5, 0.1]"), "fp"); }, "each within 1"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "player = \"ped\"\n", ""), "fp"); }, "go together"));
    CHECK(ThrowsWith([&] { ParseT(Must(Must(Must(text, "face = \"turn\"\n", ""), "player = \"ped\"\n", ""), "heading = \"heading\"\n", ""), "fp"); },
                     "face_unless goes with face"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "[\"model_field\"], width = \"ptr\"", "[\"model_field\"], width = \"u32\""), "fp"); },
                     "must have width ptr"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "[\"pos_field\"], width = \"f32\"", "[\"pos_field\"], width = \"ptr\""), "fp"); },
                     "must have width f32"));

    // Facing, and what it needs, are optional; the eye offset has a default.
    std::string bare = Must(Must(Must(Must(text, "face = \"turn\"\n", ""), "player = \"ped\"\n", ""), "heading = \"heading\"\n", ""), "face_unless = [\"car\"]\n", "");
    bare = Must(Must(Must(bare, "ped = { at = \"ped_global\", width = \"ptr\" }\n", ""),
                     "heading = { at = \"ped_global\", hops = [\"heading_field\"], width = \"f32\" }\n", ""),
                "car = { at = \"ped_global\", hops = [\"car_field\"], width = \"ptr\" }\n", "");
    bare = Must(Must(Must(bare, " 8B 80 <heading_field:u32> 8B 80 <car_field:u32>", ""), " E8 <turn:rel>", ""), "eye_offset_m = [0, 0.08, 0.1]\n", "");
    const profile::Profile still = ParseT(bare, "fp");
    CHECK(still.firstPerson && still.firstPerson->face.empty() && Near(still.firstPerson->eyeOffsetM[1], 0.1));
    // A packed body is drawn turned from its heading, so turn_body_while needs one.
    CHECK(ThrowsWith([&] { ParseT(Must(bare, "while = \"cam=1\"\n", "while = \"cam=1\"\nturn_body_while = [\"cam=1\"]\n"), "fp"); },
                     "needs heading"));
}

void FirstPersonUsable() {
    const profile::Profile p = ParseT(FirstPersonProfile(), "fp");
    const find::Names all{{"object", 0x500000}, {"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140}, {"ped_global", 0x500100},
                          {"model_field", 0x114}, {"head_field", 0x2FC}, {"pos_field", 0x30}, {"heading_field", 0x1700}, {"car_field", 0x1554},
                          {"cam", 0x500200}, {"posed", 0x403000}, {"turn", 0x404000}};
    std::map<std::string, std::string> off;
    SetLive(p.values, all);
    const profile::Profile whole = live::Usable(p, off);
    CHECK(off.empty() && whole.firstPerson && whole.firstPerson->face == "turn" && whole.firstPerson->faceUnless.size() == 1);

    // Without the turn, or what it reads, the eye stays and the body is left to the game.
    for (const char* gone : {"turn", "heading_field", "car_field"}) {
        find::Names partly = all;
        partly.erase(gone);
        SetLive(p.values, partly);
        off.clear();
        const profile::Profile u = live::Usable(p, off);
        CHECK(off.empty() && u.firstPerson && u.firstPerson->face.empty() && u.firstPerson->player.empty() && u.firstPerson->heading.empty() &&
              u.firstPerson->faceUnless.empty());
    }
    // Without the head, the player's place, the camera test or the hook there is no first person, with why.
    for (const char* gone : {"head_field", "model_field", "pos_field", "cam", "posed"}) {
        find::Names partly = all;
        partly.erase(gone);
        SetLive(p.values, partly);
        off.clear();
        const profile::Profile u = live::Usable(p, off);
        CHECK(!u.firstPerson && off.count("first-person") && off.at("first-person").find(gone) != std::string::npos);
    }
    // The frame path draws first person at the FOV off the camera's view
    // window: without it there is no first person, with why.
    const std::string windowedText = Must(
        Must(Must(FirstPersonProfile(), "frame = \"frame\"\n", "frame = \"frame\"\nview_window = \"window\"\n"), "width = \"ptr\" }\n",
             "width = \"ptr\" }\nwindow = { at = \"object\", hops = [\"window_field\"], width = \"f32\" }\n"),
        "[[find]]\ncode = \"A1 <object:abs>", "[[find]]\ncode = \"D9 05 <window_field:u32>\"\n[[find]]\ncode = \"A1 <object:abs>");
    const profile::Profile windowed = ParseT(windowedText, "fp");
    SetLive(windowed.values, all);
    off.clear();
    const profile::Profile noWindow = live::Usable(windowed, off);
    CHECK(!noWindow.firstPerson && off.count("first-person") && off.at("first-person").find("view window") != std::string::npos);
    find::Names withWindow = all;
    withWindow["window_field"] = 0x198;
    SetLive(windowed.values, withWindow);
    off.clear();
    CHECK(live::Usable(windowed, off).firstPerson && off.empty());
    SetLive({}, {});
}

// The view's own look on top of FirstPersonProfile: the mouse's counts, the
// game's sensitivity, its Invert option and a menu flag in the ped's memory,
// at mx_field and after.
const char* kLookPart = R"(turn_body_while = ["car=0"]
look_x = "mx"
look_y = "my"
look_sensitivity = "sens"
look_degrees_per_count = 0.1
look_invert = "inv"
look_still_while = ["menu"]
look_unless = ["car"]
look_behind_object = "obj"
look_behind_vtable = "obj_vtable"
look_behind = ["back_field", "back2_field"]
)";

const char* kLookValues = R"(mx = { at = "ped_global", hops = ["mx_field"], width = "i32" }
my = { at = "ped_global", hops = ["my_field"], width = "i32" }
sens = { at = "ped_global", hops = ["sens_field"], width = "f32" }
inv = { at = "ped_global", hops = ["inv_field"], width = "u8" }
menu = { at = "ped_global", hops = ["menu_field"], width = "u8" }
obj = { at = "ped_global", hops = ["obj_field"], width = "ptr" }
)";

std::string LookProfile() {
    std::string text = Must(FirstPersonProfile(), "face_unless = [\"car\"]\n", std::string("face_unless = [\"car\"]\n") + kLookPart);
    text = Must(text, "[[find]]\ncode = \"A1 <ped_global:abs>",
                "[[find]]\ncode = \"8B 80 <mx_field:u32> 8B 80 <my_field:u32> 8B 80 <sens_field:u32> 8B 80 <inv_field:u32> 8B 80 <menu_field:u32> 8B 80 <obj_field:u32> 8B 80 <back_field:u32> 8B 80 <back2_field:u32> 68 <obj_vtable:abs>\"\n"
                "[[find]]\ncode = \"A1 <ped_global:abs>");
    return text + kLookValues;
}

void FirstPersonLook() {
    using namespace first_person;
    const double pi = 3.14159265358979323846;
    const double deg = pi / 180.0;
    // Level and facing +y, the view's right is +x and its up +z.
    const CameraAxes level = AxesOf({0, 0}, {1, 2, 3});
    CHECK(NearV(level.forward, {0, 1, 0}) && NearV(level.screenRight, {1, 0, 0}) && NearV(level.up, {0, 0, 1}) && NearV(level.eye, {1, 2, 3}));
    // Every look gives a rotation, and the game's frame for it reads back as the same look.
    for (const Look l : {Look{1.0, 0.5}, Look{-2.5, -1.2}, Look{3.0, 1.4}}) {
        const CameraAxes a = AxesOf(l, {});
        CHECK(Near(Length(a.forward), 1) && Near(Length(a.up), 1) && Near(Length(a.screenRight), 1) && Near(Dot(a.forward, a.up), 0) &&
              Near(Dot(a.forward, a.screenRight), 0) && Near(Dot(a.up, a.screenRight), 0) && Near(a.screenRight.z, 0));
        const Look back = LookAlong(Axes(FrameOf(a, 1), 1));
        CHECK(Near(back.heading, l.heading, 1e-9) && Near(back.pitch, l.pitch, 1e-9));
        const Look backRight = LookAlong(Axes(FrameOf(a, -1), -1));
        CHECK(Near(backRight.heading, l.heading, 1e-9) && Near(backRight.pitch, l.pitch, 1e-9));
    }
    // A look starts where the game's camera looks, held short of straight down.
    CHECK(Near(LookAlong(Axes(Frame({1, 0, 0}, {0, 0, 1}, {0, 0, 0}), 1)).heading, -pi / 2));
    CHECK(Near(LookAlong(Axes(Frame({0, 1, -1}, {0, 1, 1}, {0, 0, 0}), 1)).pitch, -pi / 4));
    CHECK(Near(LookAlong(Axes(Frame({0, 0, -1}, {0, 1, 0}, {0, 0, 0}), 1)).pitch, -profile::kLookPitchLimitDeg * deg));
    // The mouse right turns right, forward (counts away from the player are negative) looks up.
    const Look right = Turned({0, 0}, 900, 0, 0.1, false);
    CHECK(Near(right.heading, -pi / 2) && Near(right.pitch, 0) && NearV(AxesOf(right, {}).forward, {1, 0, 0}));
    CHECK(Near(Turned({0, 0}, -450, 0, 0.1, false).heading, pi / 4));
    const Look up = Turned({0, 0}, 0, -100, 0.1, false);
    CHECK(Near(up.pitch, 10 * deg) && AxesOf(up, {}).forward.z > 0);
    CHECK(Near(Turned({0, 0}, 0, -100, 0.1, true).pitch, -10 * deg));
    // The pitch stops short of straight up and down; the heading goes round.
    CHECK(Near(Turned({0, 0}, 0, -5000, 0.1, false).pitch, profile::kLookPitchLimitDeg * deg));
    CHECK(Near(Turned({0, 0}, 0, 5000, 0.1, false).pitch, -profile::kLookPitchLimitDeg * deg));
    CHECK(Near(Turned({3, 0}, -900, 0, 0.1, false).heading, 3 + pi / 2 - 2 * pi));

    // The profile keys.
    const std::string text = LookProfile();
    const profile::Profile p = ParseT(text, "fp");
    const profile::FirstPerson& fp = *p.firstPerson;
    CHECK(fp.lookX == "mx" && fp.lookY == "my" && fp.lookSensitivity == "sens" && Near(fp.lookDegreesPerCount, 0.1) && fp.lookInvert &&
          fp.lookInvert->value == "inv" && fp.lookStillWhile.size() == 1 && fp.lookUnless.size() == 1 && fp.turnBodyWhile.size() == 1 &&
          (fp.lookBehind == std::vector<std::string>{"back_field", "back2_field"}) && fp.lookBehindObject == "obj" &&
          fp.lookBehindVtable == "obj_vtable");
    const std::vector<std::string> used = profile::ValuesUsed(p);
    for (const char* v : {"mx", "my", "sens", "inv", "menu", "obj"}) CHECK(std::find(used.begin(), used.end(), v) != used.end());
    CHECK(ThrowsWith([&] { ParseT(Must(text, "look_y = \"my\"\n", ""), "fp"); }, "go together"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "look_degrees_per_count = 0.1\n", ""), "fp"); }, "go together"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "look_degrees_per_count = 0.1", "look_degrees_per_count = 2"), "fp"); }, "at most 1 degree"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "look_degrees_per_count = 0.1", "look_degrees_per_count = -0.1"), "fp"); }, "above 0"));
    CHECK(ThrowsWith([&] { ParseT(Must(Must(Must(text, "look_x = \"mx\"\n", ""), "look_y = \"my\"\n", ""), "look_degrees_per_count = 0.1\n", ""), "fp"); },
                     "go with look_x"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "[\"mx_field\"], width = \"i32\"", "[\"mx_field\"], width = \"u32\""), "fp"); }, "must have width i32"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "[\"sens_field\"], width = \"f32\"", "[\"sens_field\"], width = \"i32\""), "fp"); },
                     "must have width f32"));
    CHECK(Throws([&] { ParseT(Must(text, "look_invert = \"inv\"", "look_invert = \"invs\""), "fp"); }));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "[\"obj_field\"], width = \"ptr\"", "[\"obj_field\"], width = \"u32\""), "fp"); },
                     "must have width ptr"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "look_behind = [\"back_field\",", "look_behind = [\"back-x\","), "fp"); }, "must hold names"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "look_behind = [\"back_field\",", "look_behind = [\"front_field\","), "fp"); },
                     "which no [[find]] captures"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "look_behind_vtable = \"obj_vtable\"\n", ""), "fp"); }, "go together"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "look_behind_object = \"obj\"\n", ""), "fp"); }, "go together"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "look_behind = [\"back_field\", \"back2_field\"]\n", ""), "fp"); }, "go together"));
    CHECK(ThrowsWith([&] { ParseT(Must(text, "look_behind_vtable = \"obj_vtable\"", "look_behind_vtable = \"obj_type\""), "fp"); },
                     "which no [[find]] captures"));
    CHECK(Throws([&] { ParseT(Must(text, "look_still_while = [\"menu\"]", "look_still_while = [\"menus\"]"), "fp"); }));

    // Without the mouse found, first person stays and the game's camera turns the view.
    const find::Names all{{"object", 0x500000}, {"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140}, {"ped_global", 0x500100},
                          {"model_field", 0x114}, {"head_field", 0x2FC}, {"pos_field", 0x30}, {"heading_field", 0x1700}, {"car_field", 0x1554},
                          {"cam", 0x500200}, {"posed", 0x403000}, {"turn", 0x404000}, {"mx_field", 0x1800}, {"my_field", 0x1804},
                          {"sens_field", 0x1808}, {"inv_field", 0x180C}, {"menu_field", 0x1810},
                          {"obj_field", 0x1814}, {"back_field", 0x10}, {"back2_field", 0x18}, {"obj_vtable", 0x12345678}};
    std::map<std::string, std::string> off;
    SetLive(p.values, all);
    CHECK(live::Usable(p, off).firstPerson->lookX == "mx" && off.empty());
    for (const char* gone : {"mx_field", "sens_field", "inv_field", "menu_field", "obj_field", "back_field", "back2_field", "obj_vtable"}) {
        find::Names partly = all;
        partly.erase(gone);
        SetLive(p.values, partly);
        off.clear();
        const profile::Profile u = live::Usable(p, off);
        CHECK(off.empty() && u.firstPerson && u.firstPerson->lookX.empty() && u.firstPerson->lookY.empty() && !u.firstPerson->lookInvert &&
              u.firstPerson->lookStillWhile.empty() && u.firstPerson->lookUnless.empty() && u.firstPerson->lookDegreesPerCount == 0 &&
              u.firstPerson->lookBehind.empty() && u.firstPerson->lookBehindObject.empty() &&
              u.firstPerson->lookBehindVtable.empty());
    }
    // A packed body is drawn turned from its heading: without the face
    // function it keeps the heading, without the heading it is drawn as the
    // game turned it.
    {
        find::Names noFace = all;
        noFace.erase("turn");
        SetLive(p.values, noFace);
        off.clear();
        const profile::Profile u = live::Usable(p, off);
        CHECK(u.firstPerson->face.empty() && u.firstPerson->heading == fp.heading && u.firstPerson->turnBodyWhile.size() == 1);
        find::Names noHeading = all;
        noHeading.erase("heading_field");
        SetLive(p.values, noHeading);
        const profile::Profile v = live::Usable(p, off);
        CHECK(v.firstPerson->face.empty() && v.firstPerson->heading.empty() && v.firstPerson->turnBodyWhile.empty());
    }
    SetLive({}, {});
}

struct Turned {
    int calls = 0;
    std::uint32_t ped = 0;
    std::int32_t mode = -1;
    float radians = 0;
    float* heading = nullptr;
};
Turned g_turned;

void __cdecl FakeTurn(std::uint32_t ped, std::int32_t mode, float radians) {
    ++g_turned.calls;
    g_turned.ped = ped;
    g_turned.mode = mode;
    g_turned.radians = radians;
    *g_turned.heading = radians;
}

// First person's clock while a test holds it: each read moves it on a
// microsecond, as running code would, and a wait is a step the test takes.
double g_testMs = 1e6;
double TestMs() { return g_testMs += 0.001; }
struct TestClock {
    TestClock() { first_person::SetClock(TestMs); }
    ~TestClock() { first_person::SetClock(nullptr); }
};

// The player as the profile reads it, in this process: a ped with the hierarchy
// at model_field, its position at pos_field, its heading at heading_field and
// its vehicle at car_field; a 4-node hierarchy (a root, a pushed node 1 with
// node 2 below it, and node 3 back on the root) with node 1 as the head.
void FirstPersonInMemory() {
    using namespace first_person;
    const TestClock clock;
    const profile::Profile p = ParseT(FirstPersonProfile(), "fp");
    constexpr int kNodes = 4, kHead = 1;
    std::vector<std::uint8_t> ped(0x2000, 0);
    const std::uint32_t pedGlobal = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ped.data()));
    std::uint32_t cam = 1;
    auto* matrices = static_cast<float*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(matrices != nullptr);
    std::vector<std::uint8_t> nodes(kNodes * kNodeSize, 0);
    const std::uint32_t flags[kNodes] = {0, skeleton::hanim::kPush, skeleton::hanim::kPop, skeleton::hanim::kPop};
    for (int i = 0; i < kNodes; ++i) std::memcpy(&nodes[i * kNodeSize + kNodeFlags], &flags[i], 4);
    std::uint32_t header[kHierarchyHeaderWords] = {};
    header[kHierarchyCount / 4] = kNodes;
    header[kHierarchyMatrices / 4] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(matrices));
    header[kHierarchyNodes / 4] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(nodes.data()));
    const std::uint32_t headerAt = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(header));
    std::memcpy(&ped[0x114], &headerAt, 4);
    const auto put = [&ped](std::size_t at, float x, float y, float z) {
        const float v[3] = {x, y, z};
        std::memcpy(&ped[at], v, sizeof v);
    };
    put(0x30, 100, 200, 10);
    const float zero = 0;
    std::memcpy(&ped[0x1700], &zero, 4);
    constexpr std::size_t kFloats = kMatrixSize / 4;
    float original[kNodes * kFloats];
    for (std::size_t i = 0; i < kNodes * kFloats; ++i) original[i] = static_cast<float>(i) + 0.5f;
    std::memcpy(matrices, original, sizeof original);
    const std::uintptr_t headField = hier::kPosition + kHead * kMatrixSize - reinterpret_cast<std::uintptr_t>(header) +
                                     reinterpret_cast<std::uintptr_t>(matrices);
    g_turned = {};
    g_turned.heading = reinterpret_cast<float*>(&ped[0x1700]);
    SetLive(p.values, {{"object", 0x500000}, {"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140},
                         {"ped_global", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pedGlobal))}, {"model_field", 0x114},
                         {"head_field", static_cast<std::uint32_t>(headField)}, {"pos_field", 0x30}, {"heading_field", 0x1700},
                         {"car_field", 0x1554}, {"cam", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&cam))},
                         {"posed", 0x403000}, {"turn", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&FakeTurn))}});
    Player player(*p.firstPerson, 1.0);

    CHECK(player.Allowed());
    cam = 4;
    CHECK(!player.Allowed());
    cam = 1;

    // The eye: the head node's position, 0.08 up and 0.1 along the view, plus
    // how far the player moved since the last read while that read is fresh.
    const V3 head{original[kHead * kFloats + 9], original[kHead * kFloats + 10], original[kHead * kFloats + 11]};
    const CameraAxes north = Axes(Frame({0, 1, 0}, {0, 0, 1}, {0, 0, 0}), 1);
    const CameraAxes east = Axes(Frame({1, 0, 0}, {0, 0, 1}, {0, 0, 0}), 1);
    V3 eye{};
    CHECK(player.Eye(north, eye) && NearV(eye, head + V3{0, 0.1, 0.08}, 1e-5));
    put(0x30, 101, 200, 10);
    CHECK(player.Eye(north, eye) && NearV(eye, head + V3{1, 0.1, 0.08}, 1e-5));
    g_testMs += 250;
    put(0x30, 102, 200, 10);
    CHECK(player.Eye(north, eye) && NearV(eye, head + V3{0, 0.1, 0.08}, 1e-5));

    // Hiding collapses the head and the node below it onto the head's place and nothing else.
    player.Dress(north, true, 0);
    for (int n = 0; n < kNodes; ++n) {
        const float* m = matrices + n * kFloats;
        if (n == 1 || n == 2) {
            bool collapsed = true;
            for (int k = 0; k < 9; ++k) collapsed = collapsed && m[k] == 0;
            CHECK(collapsed && m[9] == static_cast<float>(head.x) && m[10] == static_cast<float>(head.y) && m[11] == static_cast<float>(head.z));
        } else {
            CHECK(std::memcmp(m, original + n * kFloats, kMatrixSize) == 0);
        }
    }
    float hidden[kNodes * kFloats];
    std::memcpy(hidden, matrices, sizeof hidden);
    player.Dress(north, true, 0);
    CHECK(std::memcmp(hidden, matrices, sizeof hidden) == 0);
    player.Undress();
    CHECK(std::memcmp(original, matrices, sizeof original) == 0);
    // A matrix the game posed again after the hiding keeps the game's.
    player.Dress(north, true, 0);
    matrices[2 * kFloats] = 7.0f;
    player.Undress();
    CHECK(std::memcmp(original, matrices, kFloats * 4 * 2) == 0 && matrices[2 * kFloats] == 7.0f);
    std::memcpy(matrices, original, sizeof original);
    // Matrices that cannot be written are left alone.
    DWORD was = 0;
    CHECK(VirtualProtect(matrices, 4096, PAGE_READONLY, &was));
    player.Dress(north, true, 0);
    player.Undress();
    CHECK(VirtualProtect(matrices, 4096, PAGE_READWRITE, &was));
    CHECK(std::memcmp(original, matrices, sizeof original) == 0);
    // A head that is not at a node's position gives no eye.
    SetLive(p.values, {{"object", 0x500000}, {"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140},
                         {"ped_global", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pedGlobal))}, {"model_field", 0x114},
                         {"head_field", static_cast<std::uint32_t>(headField + 4)}, {"pos_field", 0x30}, {"heading_field", 0x1700},
                         {"car_field", 0x1554}, {"cam", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&cam))},
                         {"posed", 0x403000}, {"turn", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&FakeTurn))}});
    CHECK(!player.Eye(north, eye));
    SetLive(p.values, {{"object", 0x500000}, {"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140},
                         {"ped_global", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pedGlobal))}, {"model_field", 0x114},
                         {"head_field", static_cast<std::uint32_t>(headField)}, {"pos_field", 0x30}, {"heading_field", 0x1700},
                         {"car_field", 0x1554}, {"cam", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&cam))},
                         {"posed", 0x403000}, {"turn", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&FakeTurn))}});

    // Standing still, the body turns toward the view at 300 degrees a second.
    const double pi = 3.14159265358979323846;
    player.Face(east, 0);
    CHECK(g_turned.calls == 0);
    player.Face(east, 0.1);
    CHECK(g_turned.calls == 1 && g_turned.ped == pedGlobal && g_turned.mode == 0 && Near(g_turned.radians, -pi / 6, 1e-6));
    player.Face(east, 0.1);
    CHECK(g_turned.calls == 2 && Near(g_turned.radians, -pi / 3, 1e-6));
    // Not in a vehicle, and not while moving.
    const std::uint32_t car = 0x1234;
    std::memcpy(&ped[0x1554], &car, 4);
    player.Face(east, 0.1);
    CHECK(g_turned.calls == 2);
    std::memset(&ped[0x1554], 0, 4);
    put(0x30, 103, 200, 10);
    player.Face(east, 0.1);
    CHECK(g_turned.calls == 2);
    player.Face(east, 0.1);
    CHECK(g_turned.calls == 3 && Near(g_turned.radians, -pi / 2, 1e-6));
    // Facing the view already, nothing is called.
    player.Face(east, 0.1);
    CHECK(g_turned.calls == 3);
    // The game turning the body itself after a turn leaves it to the game.
    player.Face(north, 0.1);
    CHECK(g_turned.calls == 4);
    const float gameHeading = 2.0f;
    std::memcpy(&ped[0x1700], &gameHeading, 4);
    player.Face(north, 0.1);
    player.Face(north, 0.1);
    CHECK(g_turned.calls == 4);

    SetLive({}, {});
    VirtualFree(matrices, 0, MEM_RELEASE);
}

// The view's direction written into the game's camera object: only into an
// object that is there and has the vtable the shapes found, read again each
// time.
void FirstPersonBehind() {
    using namespace first_person;
    const profile::Profile p = ParseT(LookProfile(), "fp");
    std::vector<std::uint8_t> ped(0x2000, 0);
    const std::uint32_t pedGlobal = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ped.data()));
    SetLive(p.values, {{"ped_global", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pedGlobal))}, {"obj_field", 0x1814},
                         {"back_field", 0x10}, {"back2_field", 0x18}, {"obj_vtable", 0x12345678}});
    std::uint32_t object[8] = {0x12345678, 0, 0, 0, 0x11111111, 0x22222222, 0x33333333, 0x44444444};
    const auto untouched = [&object] {
        return object[4] == 0x11111111 && object[5] == 0x22222222 && object[6] == 0x33333333 && object[7] == 0x44444444;
    };
    const auto placeObject = [&ped](const void* o) {
        const std::uint32_t at = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(o));
        std::memcpy(&ped[0x1814], &at, 4);
    };
    const CameraAxes east = AxesOf({-3.14159265358979323846 / 2, 0.3}, {});
    // No object: nothing written.
    CHECK(WriteBehind(*p.firstPerson, east).find("holds no object") != std::string::npos && untouched());
    placeObject(object);
    // An object of another type (or one freed and reused): nothing written.
    object[0] = 0x87654321;
    CHECK(WriteBehind(*p.firstPerson, east).find("does not hold an object with the vtable") != std::string::npos && untouched());
    // The follow camera: the level direction from the view back to the eye, at each offset.
    object[0] = 0x12345678;
    CHECK(WriteBehind(*p.firstPerson, east).empty());
    float written[4];
    std::memcpy(written, &object[4], sizeof written);
    CHECK(Near(written[0], -1, 1e-6) && Near(written[1], 0, 1e-6) && Near(written[2], -1, 1e-6) && Near(written[3], 0, 1e-6));
    // The object is read again each time: gone again, nothing written.
    std::memset(&ped[0x1814], 0, 4);
    object[4] = 0x11111111;
    object[5] = 0x22222222;
    object[6] = 0x33333333;
    object[7] = 0x44444444;
    CHECK(WriteBehind(*p.firstPerson, east).find("holds no object") != std::string::npos && untouched());
    // One offset on a page that cannot be written: neither is written.
    auto* pages = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x2000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(pages != nullptr);
    std::uint8_t* edge = pages + 0x1000 - 0x1C;
    const std::uint32_t vt = 0x12345678, marker = 0x11111111;
    std::memcpy(edge, &vt, 4);
    std::memcpy(edge + 0x10, &marker, 4);
    DWORD was = 0;
    CHECK(VirtualProtect(pages + 0x1000, 0x1000, PAGE_READONLY, &was));
    placeObject(edge);
    CHECK(WriteBehind(*p.firstPerson, east).find("back2_field in obj cannot be written") != std::string::npos);
    std::uint32_t still = 0;
    std::memcpy(&still, edge + 0x10, 4);
    CHECK(still == marker);
    // An object whose vtable cannot be read: nothing written.
    CHECK(VirtualProtect(pages + 0x1000, 0x1000, PAGE_NOACCESS, &was));
    placeObject(pages + 0x1000);
    CHECK(WriteBehind(*p.firstPerson, east).find("does not hold an object with the vtable") != std::string::npos);
    VirtualFree(pages, 0, MEM_RELEASE);
    SetLive({}, {});
}

// The mouse turning the view in first person, with the player of
// FirstPersonInMemory: the camera frame is to hold the view's own look, the
// body is drawn turned to it, and a vehicle hands the view back to the game's
// camera.
void FirstPersonLookInMemory() {
    using namespace first_person;
    const TestClock clock;
    const double pi = 3.14159265358979323846;
    const profile::Profile p = ParseT(LookProfile(), "fp");
    constexpr int kNodes = 4, kHead = 1;
    std::vector<std::uint8_t> ped(0x2000, 0);
    const std::uint32_t pedGlobal = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ped.data()));
    std::uint32_t cam = 1;
    auto* matrices = static_cast<float*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(matrices != nullptr);
    std::vector<std::uint8_t> nodes(kNodes * kNodeSize, 0);
    const std::uint32_t flags[kNodes] = {0, skeleton::hanim::kPush, skeleton::hanim::kPop, skeleton::hanim::kPop};
    for (int i = 0; i < kNodes; ++i) std::memcpy(&nodes[i * kNodeSize + kNodeFlags], &flags[i], 4);
    std::uint32_t header[kHierarchyHeaderWords] = {};
    header[kHierarchyCount / 4] = kNodes;
    header[kHierarchyMatrices / 4] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(matrices));
    header[kHierarchyNodes / 4] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(nodes.data()));
    const std::uint32_t headerAt = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(header));
    std::memcpy(&ped[0x114], &headerAt, 4);
    const float place[3] = {100, 200, 10};
    std::memcpy(&ped[0x30], place, sizeof place);
    const auto putI32 = [&ped](std::size_t at, std::int32_t v) { std::memcpy(&ped[at], &v, 4); };
    const auto putF32 = [&ped](std::size_t at, float v) { std::memcpy(&ped[at], &v, 4); };
    putF32(0x1808, 1.0f);
    constexpr std::size_t kFloats = kMatrixSize / 4;
    float original[kNodes * kFloats];
    for (std::size_t i = 0; i < kNodes * kFloats; ++i) original[i] = static_cast<float>(i % 7) + 0.25f;
    std::memcpy(matrices, original, sizeof original);
    const std::uintptr_t headField = hier::kPosition + kHead * kMatrixSize - reinterpret_cast<std::uintptr_t>(header) +
                                     reinterpret_cast<std::uintptr_t>(matrices);
    g_turned = {};
    g_turned.heading = reinterpret_cast<float*>(&ped[0x1700]);
    SetLive(p.values, {{"object", 0x500000}, {"set", 0x401000}, {"draw", 0x402000}, {"frame_field", 0x140},
                         {"ped_global", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pedGlobal))}, {"model_field", 0x114},
                         {"head_field", static_cast<std::uint32_t>(headField)}, {"pos_field", 0x30}, {"heading_field", 0x1700},
                         {"car_field", 0x1554}, {"cam", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&cam))},
                         {"posed", 0x403000}, {"turn", static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&FakeTurn))},
                         {"mx_field", 0x1800}, {"my_field", 0x1804}, {"sens_field", 0x1808}, {"inv_field", 0x180C}, {"menu_field", 0x1810},
                         {"obj_field", 0x1814}, {"back_field", 0x10}, {"back2_field", 0x18}, {"obj_vtable", 0x12345678}});

    Switch sw(*p.firstPerson, 1.0);
    sw.Flip();
    const CameraAxes north = Axes(Frame({0, 1, 0}, {0, 0, 1}, {0, -4, 2}), 1);
    uht::Vec3 eye{};
    uht::Rot rot{};
    const auto frame = [&](const CameraAxes& game) {
        ToShared(game, 100, eye, rot);
        return sw.Frame(game, "", 85, eye, rot);
    };
    const auto forwardOf = [](const uht::Rot& r) { return FromShared({}, r, 100).forward; };
    // On from a held view, the eye is drawn at once looking where the game's camera looks.
    CameraAxes clean;
    CHECK(frame(north) && sw.Steers(clean) && NearV(clean.forward, {0, 1, 0}) && NearV(forwardOf(rot), {0, 1, 0}, 1e-6));
    const V3 head{original[kHead * kFloats + 9], original[kHead * kFloats + 10], original[kHead * kFloats + 11]};
    // The frame the game steers the player by stays at the game's camera.
    CHECK(NearV(clean.eye, {0, -4, 2}, 1e-6));
    const auto readI32 = [&ped](std::size_t at) {
        std::int32_t v = 0;
        std::memcpy(&v, &ped[at], 4);
        return v;
    };
    // The mouse turns the view a quarter right, whatever the game's camera
    // does, and its counts are used up.
    putI32(0x1800, 900);
    CHECK(frame(north) && sw.Steers(clean) && NearV(clean.forward, {1, 0, 0}, 1e-6) && NearV(forwardOf(rot), {1, 0, 0}, 1e-6));
    CHECK(readI32(0x1800) == 0 && readI32(0x1804) == 0);
    // The eye is laid along the view's own heading.
    CHECK(NearV(FromShared(eye, rot, 100).eye, head + V3{0.1, 0, 0.08}, 1e-5));
    // Counts the game did not read again turn nothing more.
    CHECK(frame(north) && sw.Steers(clean) && NearV(clean.forward, {1, 0, 0}, 1e-6));
    // At the game's sensitivity of 0.5, 200 counts forward look up 10 degrees.
    putI32(0x1804, -200);
    putF32(0x1808, 0.5f);
    CHECK(frame(north) && sw.Steers(clean) && Near(clean.forward.z, std::sin(10 * pi / 180), 1e-6) && Near(clean.forward.x, std::cos(10 * pi / 180), 1e-6));
    // Inverted, the same counts look down.
    ped[0x180C] = 1;
    putI32(0x1804, -200);
    CHECK(frame(north) && sw.Steers(clean) && Near(clean.forward.z, 0, 1e-6));
    ped[0x180C] = 0;
    // Under a menu the mouse turns nothing, and its counts are left to the game.
    putI32(0x1800, 900);
    ped[0x1810] = 1;
    CHECK(frame(north) && sw.Steers(clean) && NearV(clean.forward, {1, 0, 0}, 1e-6) && readI32(0x1800) == 900);
    ped[0x1810] = 0;
    // A sensitivity of 0 turns nothing either.
    putF32(0x1808, 0.0f);
    CHECK(frame(north) && sw.Steers(clean) && NearV(clean.forward, {1, 0, 0}, 1e-6) && readI32(0x1800) == 900);
    putF32(0x1808, 1.0f);
    putI32(0x1800, 0);
    // Held for a frame (a gate), the look is kept, not started again from the
    // game's camera; held for longer, it starts again from there.
    sw.Frame(north, "a gate", 85, eye, rot);
    CHECK(!sw.Steers(clean));
    CHECK(frame(north) && sw.Steers(clean) && NearV(clean.forward, {1, 0, 0}, 1e-6));
    sw.Frame(north, "a gate", 85, eye, rot);
    g_testMs += profile::kLookHeldMs + 100;
    sw.Frame(north, "a gate", 85, eye, rot);
    CHECK(frame(north) && sw.Steers(clean) && NearV(clean.forward, {0, 1, 0}, 1e-6));
    putI32(0x1800, 900);
    CHECK(frame(north) && sw.Steers(clean) && NearV(clean.forward, {1, 0, 0}, 1e-6));

    // The body is drawn turned from its heading (where facing the view has got
    // it to) to the view's (east) about the head, and the head is hidden.
    CHECK(sw.HideHead() && sw.Dress());
    float heading = 0;
    std::memcpy(&heading, &ped[0x1700], 4);
    const double turn = std::remainder(-pi / 2 - heading, 2 * pi);
    CHECK(std::fabs(turn) > 0.1);
    for (int n = 0; n < kNodes; ++n) {
        const float* m = matrices + n * kFloats;
        if (n == 1 || n == 2) {
            CHECK(m[0] == 0 && m[4] == 0 && m[8] == 0 && m[9] == static_cast<float>(head.x) && m[10] == static_cast<float>(head.y));
            continue;
        }
        packed::Matrix was{};
        std::memcpy(was.m, original + n * kFloats, sizeof was.m);
        const Affine turned = TurnAboutZ(packed::FromPacked(was), turn, head);
        const Affine drawn = packed::FromPacked(*reinterpret_cast<const packed::Matrix*>(m));
        CHECK(NearV(drawn.t, turned.t, 1e-4) && NearV(drawn.x, turned.x, 1e-4) && NearV(drawn.y, turned.y, 1e-4) && NearV(drawn.z, turned.z, 1e-4));
        CHECK(m[12] == original[n * kFloats + 12]);
    }
    sw.Undress();
    CHECK(std::memcmp(original, matrices, sizeof original) == 0);

    // In a vehicle the game's camera turns the view and the frame stays the game's.
    const std::uint32_t car = 0x1234;
    std::memcpy(&ped[0x1554], &car, 4);
    const CameraAxes west = Axes(Frame({-1, 0, 0}, {0, 0, 1}, {0, 0, 2}), 1);
    putI32(0x1800, 900);
    CHECK(frame(west) && !sw.Steers(clean) && NearV(forwardOf(rot), {-1, 0, 0}, 1e-6));
    // Out of it, the look starts again from the game's camera.
    std::memset(&ped[0x1554], 0, 4);
    CHECK(frame(west) && sw.Steers(clean) && NearV(clean.forward, {-1, 0, 0}, 1e-6));
    // Switched off, the frame is the game's again.
    sw.Flip();
    frame(west);
    CHECK(!sw.Steers(clean));

    SetLive({}, {});
    VirtualFree(matrices, 0, MEM_RELEASE);
}

// First person on the scene camera path, with a head of the kind `head`
// (head_frame, or a skinned clump) and the finds and values it reads.
const char* kSceneFirstPerson = R"([first_person]
HEAD
position = "fp_pos"
while = ["cam_mode=FOLLOW_PED", "fp_playing"]
out_while = ["fp_car"]
turn_body_while = ["fp_walk"]
near_clip_m = 0.05
set_near_clip = "near"

)";

const char* kSceneFirstPersonFind = R"([[find]]
code = "A1 <fp_ped:abs> 8B 80 <fp_head_field:u32> 8B 80 <fp_pos_field:u32> A0 <fp_playing:abs> A0 <fp_car:abs> A0 <fp_walk:abs> E8 <near:rel>"

)";

const char* kSceneFirstPersonValues = R"(fp_head = { at = "fp_ped", hops = ["fp_head_field"], width = "ptr" }
fp_pos = { at = "fp_ped", hops = ["fp_pos_field"], width = "f32" }
fp_playing = { at = "fp_playing", width = "u8" }
fp_car = { at = "fp_car", width = "u8" }
fp_walk = { at = "fp_walk", width = "u8" }
)";

const char* kFrameHead = R"(head_frame = "fp_head")";
const char* kSkinnedHead = "clump = \"fp_head\"\nhierarchy_of_clump = \"hoc\"\nhead_bone = 5";
const char* kSkinnedHeadByFrame = "clump = \"fp_head\"\nhierarchy_of_frame = \"hof\"\nhead_bone = 5";

std::string SceneFirstPersonProfile(const std::string& head) {
    std::string part = Must(kSceneFirstPerson, "HEAD", head);
    std::string find = kSceneFirstPersonFind;
    if (head.find("hierarchy_of_clump") != std::string::npos) find = Must(find, " E8 <near:rel>", " E8 <near:rel> E8 <hoc:rel>");
    if (head.find("hierarchy_of_frame") != std::string::npos) find = Must(find, " E8 <near:rel>", " E8 <near:rel> E8 <hof:rel>");
    std::string s = Must(kProfile, "[names.cam_mode]", part + "[names.cam_mode]");
    s = Must(s, "[values]\n", find + "[values]\n");
    return s + kSceneFirstPersonValues;
}

void SceneFirstPersonProfiles() {
    const std::string framed = SceneFirstPersonProfile(kFrameHead);
    const profile::Profile p = ParseT(framed, "fp");
    CHECK(p.firstPerson && p.firstPerson->kind == profile::HeadKind::Frame && p.firstPerson->headFrame == "fp_head");
    CHECK(p.firstPerson->onlyWhile.size() == 2 && p.firstPerson->outWhile.size() == 1 && p.firstPerson->turnBodyWhile.size() == 1);
    CHECK(Near(p.firstPerson->nearClipM, 0.05) && p.firstPerson->setNearClip == "near");

    const profile::Profile s = ParseT(SceneFirstPersonProfile(kSkinnedHead), "fp");
    CHECK(s.firstPerson && s.firstPerson->kind == profile::HeadKind::Skinned && s.firstPerson->clump == "fp_head" &&
          s.firstPerson->hierarchyOfClump == "hoc" && s.firstPerson->headBone == 5);

    // One head, whole.
    CHECK(ThrowsWith([&] { ParseT(Must(framed, kFrameHead, std::string(kFrameHead) + "\nhead_bone = 5"), "fp"); }, "needs one head"));
    CHECK(ThrowsWith([&] { ParseT(Must(framed, kFrameHead, "clump = \"fp_head\"\nhead_bone = 5"), "fp"); },
                     "a skinned clump needs clump, one of hierarchy_of_clump and hierarchy_of_frame, and head_bone"));
    const profile::Profile byFrame = ParseT(SceneFirstPersonProfile(kSkinnedHeadByFrame), "fp");
    CHECK(byFrame.firstPerson && byFrame.firstPerson->kind == profile::HeadKind::Skinned && byFrame.firstPerson->hierarchyOfClump.empty() &&
          byFrame.firstPerson->hierarchyOfFrame == "hof");
    const std::vector<std::string> byFrameCalls = profile::FunctionsUsed(byFrame);
    CHECK(std::find(byFrameCalls.begin(), byFrameCalls.end(), "hof") != byFrameCalls.end());
    CHECK(ThrowsWith([&] { ParseT(Must(SceneFirstPersonProfile(kSkinnedHeadByFrame), "hierarchy_of_frame = \"hof\"\n",
                                       "hierarchy_of_frame = \"hof\"\nhierarchy_of_clump = \"hof\"\n"), "fp"); },
                     "one of hierarchy_of_clump and hierarchy_of_frame"));
    // A y-up world adds first person on the scene camera path, the body left to the game.
    const std::string yUp = Must(framed, "[first_person]", "[world]\nup = \"y\"\n[first_person]");
    CHECK(ThrowsWith([&] { ParseT(yUp, "fp"); }, "with the body left to the game"));
    CHECK(ParseT(Must(Must(yUp, "turn_body_while = [\"fp_walk\"]\n", ""), "fp_walk = { at = \"fp_walk\", width = \"u8\" }\n", ""), "fp").firstPerson);
    CHECK(ThrowsWith([&] { ParseT(Must(FirstPersonProfile(), "[first_person]", "[world]\nup = \"y\"\n[first_person]"), "fp"); },
                     "adds first person only on the scene camera path"));
    CHECK(ThrowsWith([&] { ParseT(Must(framed, "head_frame = \"fp_head\"\n", ""), "fp"); }, "needs one head"));
    CHECK(ThrowsWith([&] { ParseT(Must(framed, "[\"fp_head_field\"], width = \"ptr\"", "[\"fp_head_field\"], width = \"u32\""), "fp"); },
                     "must have width ptr"));
    // What it needs, and what goes together.
    CHECK(ThrowsWith([&] { ParseT(Must(framed, "position = \"fp_pos\"\n", ""), "fp"); }, "needs position"));
    CHECK(ThrowsWith([&] { ParseT(Must(framed, "while = [\"cam_mode=FOLLOW_PED\", \"fp_playing\"]\n", ""), "fp"); }, "needs while"));
    CHECK(ThrowsWith([&] { ParseT(Must(framed, "set_near_clip = \"near\"\n", ""), "fp"); }, "go together"));
    CHECK(ThrowsWith([&] { ParseT(Must(framed, "near_clip_m = 0.05", "near_clip_m = 2"), "fp"); }, "from 0.01 to 1"));
    CHECK(Throws([&] { ParseT(Must(framed, "out_while = [\"fp_car\"]", "out_while = [\"fp_cars\"]"), "fp"); }));
    CHECK(Throws([&] { ParseT(Must(framed, "turn_body_while = [\"fp_walk\"]", "turn_body_while = [\"fp_walks\"]"), "fp"); }));
    CHECK(Throws([&] { ParseT(Must(framed, "set_near_clip = \"near\"", "set_near_clip = \"nears\""), "fp"); }));
    CHECK(ThrowsWith([&] { ParseT(Must(framed, "set_near_clip = \"near\"\n", "set_near_clip = \"near\"\nface = \"near\"\nplayer = \"fp_head\"\nheading = \"fp_pos\"\n"), "fp"); },
                     "face goes with a packed hierarchy"));
    // A packed head is drawn turned from the heading the profile names, and draws on the frame path only.
    CHECK(ParseT(Must(FirstPersonProfile(), "while = \"cam=1\"\n", "while = \"cam=1\"\nturn_body_while = [\"cam=1\"]\n"), "fp")
              .firstPerson->turnBodyWhile.size() == 1);
    // The view's own look is for a packed head on the frame path.
    CHECK(ThrowsWith([&] { ParseT(Must(framed, "set_near_clip = \"near\"\n",
                                               "set_near_clip = \"near\"\nlook_x = \"fp_pos\"\nlook_y = \"fp_pos\"\nlook_degrees_per_count = 0.05\n"), "fp"); },
                     "look_x is for a packed hierarchy"));
    CHECK(ThrowsWith([&] { ParseT(Must(Must(FirstPersonProfile(), "hierarchy = \"hier\"\nhead = \"head\"\n", "head_frame = \"ped\"\n"),
                                               "hide_after = \"posed\"\n", ""), "fp"); },
                     "head_frame and a skinned clump are for the scene camera path"));

    // Settings of the game's own held while the view is off its camera: each one byte at a fixed place, named once.
    const auto holding = [&](const std::string& hold) { return Must(framed, "set_near_clip = \"near\"\n", "set_near_clip = \"near\"\nhold = " + hold + "\n"); };
    const profile::Profile held = ParseT(holding("[{ value = \"fp_walk\", set = 1 }, { value = \"fp_car\", set = 0 }]"), "fp");
    CHECK(held.firstPerson->hold.size() == 2 && held.firstPerson->hold[0].value == "fp_walk" && held.firstPerson->hold[0].set == 1 &&
          held.firstPerson->hold[1].value == "fp_car" && held.firstPerson->hold[1].set == 0);
    CHECK(p.firstPerson->hold.empty());
    CHECK(ThrowsWith([&] { ParseT(holding("\"fp_walk\""), "fp"); }, "hold must be a list of { value, set }"));
    CHECK(ThrowsWith([&] { ParseT(holding("[\"fp_walk\"]"), "fp"); }, "hold must be a list of { value, set }"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ value = \"fp_walk\", set = 1, back = 0 }]"), "fp"); }, "has a key 'back'"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ set = 1 }]"), "fp"); }, "hold needs value"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ value = \"fp_walk\" }]"), "fp"); }, "needs set, a number from 0 to 255"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ value = \"fp_walk\", set = 256 }]"), "fp"); }, "needs set, a number from 0 to 255"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ value = \"fp_walk\", set = -1 }]"), "fp"); }, "needs set, a number from 0 to 255"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ value = \"fp_walk\", set = 1 }, { value = \"fp_walk\", set = 0 }]"), "fp"); },
                     "hold names fp_walk twice"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ value = \"fp_pos\", set = 1 }]"), "fp"); }, "must have width u8"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ value = \"fp_gone\", set = 1 }]"), "fp"); }, "which [values] does not place"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ value = \"fp_flag\", set = 1 }]") + "fp_flag = { at = \"fp_ped\", hops = [\"fp_pos_field\"], width = \"u8\" }\n", "fp"); },
                     "takes no hops, index or mask"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ value = \"fp_flag\", set = 1 }]") + "fp_flag = { at = \"fp_walk\", mask = \"fp_pos_field\", width = \"u8\" }\n", "fp"); },
                     "takes no hops, index or mask"));
    CHECK(ThrowsWith([&] { ParseT(holding("[{ value = \"fp_flag\", set = 1 }]") + "fp_flag = { at = \"fp_walk\", index = \"fp_car\", stride = \"fp_pos_field\", width = \"u8\" }\n", "fp"); },
                     "takes no hops, index or mask"));

    // The walk: two functions, the player and four floats of his, all named.
    const std::string walkKey = "walk = { control = \"near\", velocity = \"near\", player = \"fp_head\", heading = \"fp_pos\", heading_goal = \"fp_pos\", shift_x = \"fp_pos\", shift_y = \"fp_pos\", pushed = \"fp_pos\" }\n";
    const auto walking = [&](const std::string& walk) { return Must(framed, "set_near_clip = \"near\"\n", "set_near_clip = \"near\"\n" + walk); };
    const profile::Profile walked = ParseT(walking(walkKey), "fp");
    CHECK(walked.firstPerson->walk && walked.firstPerson->walk->control == "near" && walked.firstPerson->walk->player == "fp_head" &&
          walked.firstPerson->walk->shiftY == "fp_pos");
    CHECK(!p.firstPerson->walk);
    CHECK(ThrowsWith([&] { ParseT(walking(Must(walkKey, ", pushed = \"fp_pos\"", "")), "fp"); }, "walk needs pushed"));
    CHECK(ThrowsWith([&] { ParseT(walking(Must(walkKey, " }", ", speed = 1 }")), "fp"); }, "has a key 'speed'"));
    CHECK(ThrowsWith([&] { ParseT(walking("walk = \"near\"\n"), "fp"); }, "walk must be a table"));
    CHECK(ThrowsWith([&] { ParseT(walking(Must(walkKey, "player = \"fp_head\"", "player = \"fp_pos\"")), "fp"); }, "must have width ptr"));
    CHECK(ThrowsWith([&] { ParseT(walking(Must(walkKey, "heading = \"fp_pos\"", "heading = \"fp_walk\"")), "fp"); }, "must have width f32"));
    CHECK(Throws([&] { ParseT(walking(Must(walkKey, "control = \"near\"", "control = \"nears\"")), "fp"); }));
    CHECK(ThrowsWith([&] { ParseT(Must(FirstPersonProfile(), "while = \"cam=1\"\n", "while = \"cam=1\"\n" + walkKey), "fp"); },
                     "walk is for the scene camera path"));
}

find::Names SceneFirstPersonNames(bool skinned) {
    find::Names n{{"scene_camera", 0x500000}, {"the_camera", 0x500100}, {"construct_render_list", 0x401000}, {"active_cam_field", 0x10},
                  {"cam_stride", 0x1A4},      {"cam_mode_field", 0x20},  {"crosshair_x", 0x500200},           {"crosshair_y", 0x500204},
                  {"menu", 0x500208},         {"camera_matrix_field", 0x40}, {"fp_ped", 0x500300},       {"fp_head_field", 0x1AC},
                  {"fp_pos_field", 0x34},     {"fp_playing", 0x500310},  {"fp_car", 0x500314},                {"fp_walk", 0x500318},
                  {"near", 0x402000}};
    if (skinned) n["hoc"] = 0x403000;
    return n;
}

void SceneFirstPersonUsable() {
    std::map<std::string, std::string> off;
    for (const bool skinned : {false, true}) {
        const profile::Profile p = ParseT(SceneFirstPersonProfile(skinned ? kSkinnedHead : kFrameHead), "fp");
        const find::Names all = SceneFirstPersonNames(skinned);
        SetLive(p.values, all);
        off.clear();
        const profile::Profile whole = live::Usable(p, off);
        CHECK(!off.count("first-person") && whole.firstPerson && whole.firstPerson->setNearClip == "near" &&
              whole.firstPerson->turnBodyWhile.size() == 1);

        // Without the near plane's setter the game's near plane stays; without
        // what the turn reads the body is left as the game turned it.
        find::Names partly = all;
        partly.erase("near");
        partly.erase("fp_walk");
        SetLive(p.values, partly);
        off.clear();
        const profile::Profile u = live::Usable(p, off);
        CHECK(!off.count("first-person") && u.firstPerson && u.firstPerson->setNearClip.empty() && u.firstPerson->nearClipM == 0 &&
              u.firstPerson->turnBodyWhile.empty());

        // Without the head, the player's place, a camera test, the way out or
        // the clump's hierarchy there is no first person, with why.
        std::vector<const char*> needed{"fp_head_field", "fp_pos_field", "fp_playing", "fp_car"};
        if (skinned) needed.push_back("hoc");
        for (const char* gone : needed) {
            find::Names without = all;
            without.erase(gone);
            SetLive(p.values, without);
            off.clear();
            const profile::Profile n = live::Usable(p, off);
            CHECK(!n.firstPerson && off.count("first-person") && off.at("first-person").find(gone) != std::string::npos);
        }

        // Without where the head's skeleton keeps its links there is no first
        // person either; without the camera's near plane the game's stays.
        find::Names withLayout = all;
        for (const auto& [k, v] : kTestLayout) withLayout["layout_" + k] = v;
        for (const char* gone : skinned ? std::vector<const char*>{"layout_hanim_count", "layout_hanim_node_flags"}
                                        : std::vector<const char*>{"layout_frame_child", "layout_frame_next"}) {
            find::Names without = withLayout;
            without.erase(gone);
            live::Set(p.values, without);
            off.clear();
            const profile::Profile n = live::Usable(p, off);
            CHECK(!n.firstPerson && off.count("first-person") && off.at("first-person").find(gone) != std::string::npos);
        }
        find::Names nearGone = withLayout;
        nearGone.erase("layout_camera_near_plane");
        live::Set(p.values, nearGone);
        off.clear();
        const profile::Profile nearKept = live::Usable(p, off);
        CHECK(nearKept.firstPerson && nearKept.firstPerson->setNearClip.empty() && !nearKept.layout.count("camera_near_plane"));
        // Without the view window first person has no width to draw at, so it is off.
        find::Names windowGone = withLayout;
        windowGone.erase("layout_camera_view_window");
        live::Set(p.values, windowGone);
        off.clear();
        CHECK(!live::Usable(p, off).firstPerson && off.count("first-person") &&
              off.at("first-person").find("view window") != std::string::npos);
    }
    // A walk whose function or value was not found is left to the game; first person stays.
    const profile::Profile walks = ParseT(
        Must(SceneFirstPersonProfile(kFrameHead), "set_near_clip = \"near\"\n",
             "set_near_clip = \"near\"\nwalk = { control = \"near\", velocity = \"near\", player = \"fp_head\", heading = \"fp_pos\", heading_goal = \"fp_pos\", shift_x = \"fp_pos\", shift_y = \"fp_pos\", pushed = \"fp_pos\" }\n"),
        "fp");
    find::Names walkNames = SceneFirstPersonNames(false);
    SetLive(walks.values, walkNames);
    off.clear();
    CHECK(live::Usable(walks, off).firstPerson->walk);
    walkNames.erase("near");
    SetLive(walks.values, walkNames);
    off.clear();
    const profile::Profile noWalk = live::Usable(walks, off);
    CHECK(!off.count("first-person") && noWalk.firstPerson && !noWalk.firstPerson->walk);

    // A held setting that was not found is left to the game; first person and the others stay.
    const profile::Profile holds = ParseT(
        Must(SceneFirstPersonProfile(kFrameHead), "set_near_clip = \"near\"\n",
             "set_near_clip = \"near\"\nhold = [{ value = \"fp_walk\", set = 1 }, { value = \"fp_car\", set = 0 }]\n"),
        "fp");
    find::Names found = SceneFirstPersonNames(false);
    SetLive(holds.values, found);
    off.clear();
    CHECK(live::Usable(holds, off).firstPerson->hold.size() == 2);
    found.erase("fp_walk");
    SetLive(holds.values, found);
    off.clear();
    const profile::Profile oneHeld = live::Usable(holds, off);
    CHECK(!off.count("first-person") && oneHeld.firstPerson && oneHeld.firstPerson->hold.size() == 1 && oneHeld.firstPerson->hold[0].value == "fp_car");
    SetLive({}, {});
}

void FirstPersonTurns() {
    using namespace first_person;
    const double pi = 3.14159265358979323846;
    // The walk: a step ahead for a body facing north, with the keys pushing
    // west (a quarter turn on), east and south, and a step to the right with them pushing west.
    const float quarter = static_cast<float>(pi / 2);
    const walk::Step west = walk::Turned(0, quarter, 0, 1);
    CHECK(Near(west.x, -1, 1e-6) && Near(west.y, 0, 1e-6));
    const walk::Step east = walk::Turned(0, -quarter, 0, 1);
    CHECK(Near(east.x, 1, 1e-6) && Near(east.y, 0, 1e-6));
    const walk::Step south = walk::Turned(1, 1 + 2 * quarter, 0, 1);
    CHECK(Near(south.x, 0, 1e-6) && Near(south.y, -1, 1e-6));
    const walk::Step same = walk::Turned(2, 2, 0.25f, 1);
    CHECK(Near(same.x, 0.25, 1e-6) && Near(same.y, 1, 1e-6));
    const walk::Step both = walk::Turned(0, quarter, 1, 0);
    CHECK(Near(both.x, 0, 1e-6) && Near(both.y, 1, 1e-6));
    // Frame by frame: the view north-east of a body still facing north, the keys pushing back.
    walk::Steering steering;
    const float view = -quarter / 2, back = view + 2 * quarter;
    walk::Ped ped{0, back, 0, 1};
    steering.Controlled(back);
    CHECK(steering.Steer(ped, view, true));
    CHECK(Near(ped.heading, view, 1e-6) && Near(ped.goal, view, 1e-6));
    // He goes south-west in the world: back and to the left of a body facing north.
    CHECK(Near(ped.x, -std::sqrt(0.5), 1e-6) && Near(ped.y, -std::sqrt(0.5), 1e-6));
    // The keys let go, the control function leaves the goal: he slows down still going back.
    ped.x = 0, ped.y = 0.5f;
    steering.Controlled(ped.goal);
    CHECK(steering.Steer(ped, view, false) && Near(ped.x, 0, 1e-6) && Near(ped.y, -0.5, 1e-6));
    // A later task wrote the goal: the frame is the game's, and the keys' angle is forgotten.
    ped = {view, 1.25f, 0, 1};
    steering.Controlled(view);
    CHECK(!steering.Steer(ped, view, true) && ped.goal == 1.25f && ped.heading == view && ped.y == 1);
    ped = {view, view, 0, 1};
    steering.Controlled(view);
    CHECK(steering.Steer(ped, view, false) && Near(ped.x, 0, 1e-6) && Near(ped.y, 1, 1e-6));
    // A quarter turn clockwise seen from above about a pivot: +y goes to +x,
    // and a point south of the pivot goes west of it.
    const Affine body{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {100, 200, 10}};
    const Affine turned = TurnAboutZ(body, -pi / 2, {100, 200.1, 50});
    CHECK(NearV(turned.x, {0, -1, 0}) && NearV(turned.y, {1, 0, 0}) && NearV(turned.z, {0, 0, 1}));
    CHECK(NearV(turned.t, {99.9, 200.1, 10}, 1e-9));
    CHECK(NearV(TurnAboutZ(body, 0, {5, 5, 5}).t, body.t));
    const Affine point = Collapsed(turned);
    CHECK(NearV(point.x, {}) && NearV(point.y, {}) && NearV(point.z, {}) && NearV(point.t, turned.t));
    CHECK(NearV(point.Point({3, 4, 5}), turned.t));
}

// An RwFrame laid out as rw_types.h has it, in a tree of them.
struct PlayerFrame {
    alignas(16) std::uint8_t bytes[0xC0]{};

    std::uintptr_t At() const { return reinterpret_cast<std::uintptr_t>(bytes); }
    Matrix& Modelling() { return *reinterpret_cast<Matrix*>(bytes + kModellingAt); }
    Matrix& Ltm() { return *reinterpret_cast<Matrix*>(bytes + kLtmAt); }
    void Link(std::size_t at, const PlayerFrame* f) {
        const auto v = static_cast<std::uint32_t>(f ? f->At() : 0);
        std::memcpy(bytes + at, &v, 4);
    }
};

Affine Placed(const V3& t) { return {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, t}; }

// GTA III's player in this process: a root frame at (100, 200, 10) facing +y,
// a body under it with the head and a hat under that, and an arm beside the
// body. The ped holds its head frame at +0x1AC and its position at +0x34.
void FrameFirstPersonInMemory() {
    using namespace first_person;
    const TestClock clock;
    const double pi = 3.14159265358979323846;
    const profile::Profile p = ParseT(SceneFirstPersonProfile(kFrameHead), "fp");
    PlayerFrame root, body, head, hat, arm;
    PlayerFrame* all[] = {&root, &body, &head, &hat, &arm};
    PlayerFrame* parentOf[] = {nullptr, &root, &body, &head, &root};
    const Affine modelling[] = {Placed({100, 200, 10}), Placed({0, 0, 0.5}), Placed({0, 0.1, 0.6}), Placed({0, 0, 0.1}), Placed({0.3, 0, 0.4})};
    for (int i = 0; i < 5; ++i) {
        all[i]->Link(frame::kParent, parentOf[i]);
        all[i]->Link(kRootAt, &root);
        ToMatrix(modelling[i], all[i]->Modelling());
    }
    root.Link(kChildAt, &body);
    body.Link(kNextAt, &arm);
    body.Link(kChildAt, &head);
    head.Link(kChildAt, &hat);
    Affine ltm[5];
    for (int i = 0; i < 5; ++i) {
        int up = -1;
        for (int j = 0; j < 5; ++j)
            if (all[j] == parentOf[i]) up = j;
        ltm[i] = up < 0 ? modelling[i] : Compose(ltm[up], modelling[i]);
        ToMatrix(ltm[i], all[i]->Ltm());
    }
    Matrix original[5][2];
    for (int i = 0; i < 5; ++i) original[i][0] = all[i]->Modelling(), original[i][1] = all[i]->Ltm();

    std::vector<std::uint8_t> ped(0x200, 0);
    const auto pedAt = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ped.data()));
    const auto headAt = static_cast<std::uint32_t>(head.At());
    std::memcpy(&ped[0x1AC], &headAt, 4);
    const float position[3] = {100, 200, 10};
    std::memcpy(&ped[0x34], position, sizeof position);
    std::uint8_t playing = 1, car = 0, walk = 1;
    find::Names names = SceneFirstPersonNames(false);
    // TheCamera with its first camera active and following the player on foot.
    std::vector<std::uint8_t> theCamera(0x40, 0);
    const std::int16_t followPed = 4;
    std::memcpy(&theCamera[0x20], &followPed, 2);
    names["the_camera"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(theCamera.data()));
    names["fp_ped"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pedAt));
    names["fp_playing"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&playing));
    names["fp_car"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&car));
    names["fp_walk"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&walk));
    SetLive(p.values, names);
    Player player(*p.firstPerson, 1.0);

    CHECK(player.Allowed() && !player.Out());
    playing = 0;
    CHECK(!player.Allowed());
    playing = 1;
    car = 1;
    CHECK(player.Out());
    car = 0;

    // The eye from the head frame's world matrix.
    const V3 headWorld{100, 200.1, 11.1};
    const CameraAxes east = Axes(Frame({1, 0, 0}, {0, 0, 1}, {90, 200, 12}), 1);
    V3 eye{};
    CHECK(player.Eye(east, eye) && NearV(eye, headWorld + V3{0.1, 0, 0.1}, 1e-5));

    // Looking east, the body facing north is drawn turned a quarter clockwise
    // about the head, the head and the hat shrunk to the head's place.
    player.Dress(east, true, 1.0);
    const Affine rootNow = FromMatrix(root.Modelling());
    CHECK(NearV(rootNow.y, {1, 0, 0}, 1e-6) && NearV(rootNow.t, {99.9, 200.1, 10}, 1e-5));
    CHECK(NearV(FromMatrix(head.Modelling()).x, {}) && NearV(FromMatrix(head.Modelling()).t, {0, 0.1, 0.6}, 1e-6));
    CHECK(NearV(FromMatrix(head.Ltm()).t, headWorld, 1e-5) && NearV(FromMatrix(head.Ltm()).y, {}));
    CHECK(NearV(FromMatrix(hat.Ltm()).t, headWorld, 1e-5) && NearV(FromMatrix(hat.Ltm()).z, {}));
    CHECK(NearV(FromMatrix(arm.Ltm()).t, {99.9, 199.8, 10.4}, 1e-5) && NearV(FromMatrix(arm.Ltm()).y, {1, 0, 0}, 1e-6));
    CHECK(std::memcmp(&body.Modelling(), &original[1][0], sizeof(Matrix)) == 0);
    // A second dressing before the undressing changes nothing.
    Matrix dressed = root.Modelling();
    player.Dress(east, true, 1.0);
    CHECK(std::memcmp(&dressed, &root.Modelling(), sizeof(Matrix)) == 0);
    player.Undress();
    for (int i = 0; i < 5; ++i) {
        CHECK(std::memcmp(&all[i]->Modelling(), &original[i][0], sizeof(Matrix)) == 0);
        CHECK(NearV(FromMatrix(all[i]->Ltm()).t, ltm[i].t, 1e-5) && NearV(FromMatrix(all[i]->Ltm()).y, ltm[i].y, 1e-6));
    }

    // Halfway through a flight the body is turned half as far; with the turn's
    // path false it is not turned, and only the head goes.
    player.Dress(east, false, 0.5);
    CHECK(Near(HeadingRadians(FromMatrix(root.Modelling()).y), -pi / 4, 1e-6) && !NearV(FromMatrix(head.Modelling()).x, {}));
    player.Undress();
    // The world matrices are last frame's until the camera begins its update:
    // the body turns about the head where this frame's modelling puts it.
    ToMatrix(Placed({101, 200, 10}), root.Modelling());
    player.Dress(east, false, 1.0);
    CHECK(NearV(FromMatrix(root.Modelling()).t, {100.9, 200.1, 10}, 1e-5) && NearV(FromMatrix(head.Ltm()).t, {101, 200.1, 11.1}, 1e-5));
    player.Undress();
    root.Modelling() = original[0][0];
    player.Undress();
    for (int i = 0; i < 5; ++i) all[i]->Ltm() = original[i][1];
    walk = 0;
    player.Dress(east, true, 1.0);
    CHECK(std::memcmp(&root.Modelling(), &original[0][0], sizeof(Matrix)) == 0 && NearV(FromMatrix(head.Modelling()).x, {}));
    player.Undress();
    walk = 1;

    // A modelling the game wrote after the dressing keeps the game's, and the
    // world matrices follow it.
    player.Dress(east, true, 1.0);
    const Affine gameRoot = Placed({50, 60, 70});
    ToMatrix(gameRoot, root.Modelling());
    player.Undress();
    CHECK(NearV(FromMatrix(root.Modelling()).t, gameRoot.t) && NearV(FromMatrix(arm.Ltm()).t, {50.3, 60, 70.4}, 1e-5));
    CHECK(std::memcmp(&head.Modelling(), &original[2][0], sizeof(Matrix)) == 0);
    ToMatrix(modelling[0], root.Modelling());
    player.Undress();

    // A head frame whose root hangs from another frame is not the player's skeleton.
    root.Link(frame::kParent, &arm);
    CHECK(!player.Eye(east, eye));
    root.Link(frame::kParent, nullptr);

    // The switch: off it leaves the view alone; on, it flies in from the
    // game's camera, lands at the eye with the head hidden, cuts back to the
    // game's camera under a gate and flies out when the player gets in a car.
    for (int i = 0; i < 5; ++i) all[i]->Modelling() = original[i][0], all[i]->Ltm() = original[i][1];
    Switch sw(*p.firstPerson, 1.0);
    const auto frameOf = [&](const std::string& held, uht::Vec3& at, uht::Rot& rot) {
        ToShared(east, 100.0, at, rot);
        return sw.Frame(east, held, 70, at, rot);
    };
    uht::Vec3 at{};
    uht::Rot rot{};
    CHECK(!frameOf("", at, rot) && !sw.Moved() && !sw.HideHead());
    sw.Flip();
    CHECK(sw.On() && frameOf("", at, rot) && sw.Moved() && !sw.HideHead());
    // A frame counts for 0.05 s of the 0.6 s flight at most, however long it took: one
    // long stall is not past it. The last frames of a flight sit within any tolerance of
    // the eye with the body still part-turned, so the check is on the frame after.
    g_testMs += 1000;
    CHECK(frameOf("", at, rot) && sw.Moved() && !sw.HideHead());
    for (int i = 0; i < 14; ++i) {
        g_testMs += 50;
        frameOf("", at, rot);
    }
    CHECK(sw.Moved() && sw.HideHead() && Near(at.x, (headWorld.x + 0.1) * 100, 1e-2));
    sw.Dress();
    CHECK(NearV(FromMatrix(head.Modelling()).x, {}) && NearV(FromMatrix(root.Modelling()).y, {1, 0, 0}, 1e-6));
    sw.Undress();
    CHECK(std::memcmp(&root.Modelling(), &original[0][0], sizeof(Matrix)) == 0);
    CHECK(!frameOf("a menu is up", at, rot) && !sw.Moved() && !sw.HideHead());
    sw.Dress();
    CHECK(std::memcmp(&head.Modelling(), &original[2][0], sizeof(Matrix)) == 0);
    sw.Undress();
    playing = 0;
    CHECK(!frameOf("", at, rot));
    playing = 1;
    // Back from a gate the eye is cut to; getting in a car flies out from it.
    frameOf("", at, rot);
    car = 1;
    CHECK(frameOf("", at, rot) && sw.Moved());
    bool out = false;
    for (int i = 0; i < 200 && !out; ++i) {
        g_testMs += 10;
        out = !frameOf("", at, rot);
    }
    CHECK(out && !sw.HideHead());
    sw.Skip();
    CHECK(!sw.Moved());
    car = 0;

    // A setting the profile holds: untouched while the view is the game's, set
    // from the first frame of the flight in, and what it read before put back
    // under a gate, as the flight out starts and when a draw reaches no frame.
    const profile::Profile hp = ParseT(
        Must(Must(SceneFirstPersonProfile(kFrameHead), "set_near_clip = \"near\"\n", "set_near_clip = \"near\"\nhold = [{ value = \"fp_style\", set = 1 }]\n") +
                 "fp_style = { at = \"fp_style\", width = \"u8\" }\n",
             " A0 <fp_walk:abs>", " A0 <fp_walk:abs> A0 <fp_style:abs>"),
        "fp");
    std::uint8_t style = 0;
    names["fp_style"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&style));
    SetLive(hp.values, names);
    Switch holder(*hp.firstPerson, 1.0);
    const auto holderFrame = [&](const std::string& held) {
        ToShared(east, 100.0, at, rot);
        return holder.Frame(east, held, 70, at, rot);
    };
    float eyeHeading = 9;
    CHECK(!holderFrame("") && style == 0 && !holder.AtEye(eyeHeading));
    holder.Flip();
    // The view looks east: a ped's heading of minus a quarter turn.
    CHECK(holderFrame("") && style == 1 && holder.AtEye(eyeHeading) && Near(eyeHeading, -pi / 2, 1e-6));
    CHECK(!holderFrame("a menu is up") && style == 0 && !holder.AtEye(eyeHeading));
    CHECK(holderFrame("") && style == 1);
    // What the game wrote while it was held is the game's to keep.
    style = 2;
    CHECK(!holderFrame("a menu is up") && style == 2);
    // Held again from there, 2 is what goes back.
    CHECK(holderFrame("") && style == 1);
    holder.LetGo();
    CHECK(style == 2);
    holder.LetGo();
    CHECK(style == 2);
    // Switched off, it goes back on the first frame of the flight out.
    style = 0;
    CHECK(holderFrame("") && style == 1);
    holder.Flip();
    CHECK(holderFrame("") && holder.Moved() && style == 0 && !holder.AtEye(eyeHeading));
    // And getting into a car: held on the flight in, back as the view turns out.
    holder.Flip();
    CHECK(holderFrame("") && style == 1);
    car = 1;
    holderFrame("");
    CHECK(style == 0);
    car = 0;

    // Two held: both set and both put back, and neither set while one cannot be written.
    const profile::Profile two = ParseT(
        Must(Must(SceneFirstPersonProfile(kFrameHead), "set_near_clip = \"near\"\n",
                  "set_near_clip = \"near\"\nhold = [{ value = \"fp_style\", set = 1 }, { value = \"fp_other\", set = 7 }]\n") +
                 "fp_style = { at = \"fp_style\", width = \"u8\" }\nfp_other = { at = \"fp_other\", width = \"u8\" }\n",
             " A0 <fp_walk:abs>", " A0 <fp_walk:abs> A0 <fp_style:abs> A0 <fp_other:abs>"),
        "fp");
    std::uint8_t other = 3;
    names["fp_other"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&other));
    SetLive(two.values, names);
    {
        Switch both(*two.firstPerson, 1.0);
        both.Flip();
        ToShared(east, 100.0, at, rot);
        CHECK(both.Frame(east, "", 70, at, rot) && style == 1 && other == 7);
        both.LetGo();
        CHECK(style == 0 && other == 3);
    }
    static const std::uint8_t readOnly = 3;
    names["fp_other"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&readOnly));
    SetLive(two.values, names);
    {
        Switch neither(*two.firstPerson, 1.0);
        neither.Flip();
        ToShared(east, 100.0, at, rot);
        CHECK(neither.Frame(east, "", 70, at, rot) && style == 0);
    }
    SetLive({}, {});
}

std::uintptr_t g_fakeHierarchy = 0;
std::uint32_t __cdecl FakeHierarchyOfClump(std::uint32_t) { return static_cast<std::uint32_t>(g_fakeHierarchy); }
std::uintptr_t g_fakeHierarchyFrame = 0;
std::uint32_t __cdecl FakeHierarchyOfFrame(std::uint32_t frame) {
    return frame == g_fakeHierarchyFrame ? static_cast<std::uint32_t>(g_fakeHierarchy) : 0;
}

// A skinned player (Vice City, San Andreas) in this process: a clump whose
// hierarchy, in world space, has a root node, the head (ID 5) pushed with a
// hat below it, and an arm back on the root.
void SkinnedFirstPersonInMemory() {
    using namespace first_person;
    namespace hanim = skeleton::hanim;
    const profile::Profile p = ParseT(SceneFirstPersonProfile(kSkinnedHead), "fp");
    PlayerFrame rootFrame;
    ToMatrix(Placed({100, 200, 10}), rootFrame.Ltm());
    alignas(16) Matrix matrices[4]{};
    const V3 placed[] = {{100, 200, 10}, {100, 200.1, 11.1}, {100, 200.1, 11.2}, {100.3, 200, 10.4}};
    for (int i = 0; i < 4; ++i) ToMatrix(Placed(placed[i]), matrices[i]);
    Matrix original[4];
    std::memcpy(original, matrices, sizeof original);
    std::uint32_t nodes[4][kHAnimNodeSize / 4]{};
    const std::uint32_t ids[] = {0, 5, 6, 7};
    const std::uint32_t flags[] = {0, hanim::kPush, hanim::kPop, hanim::kPop};
    for (int i = 0; i < 4; ++i) nodes[i][0] = ids[i], nodes[i][kHAnimNodeFlags / 4] = flags[i];
    std::uint32_t hierarchy[kHAnimParentFrame / 4 + 1]{};
    hierarchy[kHAnimFlags / 4] = 0x3000;
    hierarchy[kHAnimCount / 4] = 4;
    hierarchy[kHAnimMatrices / 4] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(matrices));
    hierarchy[kHAnimNodes / 4] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(nodes));
    hierarchy[kHAnimParentFrame / 4] = static_cast<std::uint32_t>(rootFrame.At());
    g_fakeHierarchy = reinterpret_cast<std::uintptr_t>(hierarchy);
    alignas(16) std::uint8_t clump[kClumpExtent]{};
    clump[0] = kTypeClump;

    std::vector<std::uint8_t> ped(0x200, 0);
    const auto pedAt = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ped.data()));
    const auto clumpAt = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(clump));
    std::memcpy(&ped[0x1AC], &clumpAt, 4);
    const float position[3] = {100, 200, 10};
    std::memcpy(&ped[0x34], position, sizeof position);
    std::uint8_t playing = 1, car = 0, walk = 1;
    find::Names names = SceneFirstPersonNames(true);
    names["fp_ped"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pedAt));
    names["fp_playing"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&playing));
    names["fp_car"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&car));
    names["fp_walk"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&walk));
    names["hoc"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&FakeHierarchyOfClump));
    SetLive(p.values, names);
    Player player(*p.firstPerson, 1.0);

    const V3 headWorld = placed[1];
    const CameraAxes east = Axes(Frame({1, 0, 0}, {0, 0, 1}, {90, 200, 12}), 1);
    V3 eye{};
    CHECK(player.Eye(east, eye) && NearV(eye, headWorld + V3{0.1, 0, 0.1}, 1e-5));

    player.Dress(east, true, 1.0);
    CHECK(NearV(FromMatrix(matrices[0]).y, {1, 0, 0}, 1e-6) && NearV(FromMatrix(matrices[0]).t, {99.9, 200.1, 10}, 1e-5));
    for (int i : {1, 2}) CHECK(NearV(FromMatrix(matrices[i]).x, {}) && NearV(FromMatrix(matrices[i]).t, headWorld, 1e-5));
    CHECK(NearV(FromMatrix(matrices[3]).t, {99.9, 199.8, 10.4}, 1e-5));
    player.Undress();
    CHECK(std::memcmp(original, matrices, sizeof original) == 0);

    // Only the head, with the turn's path false; a matrix the game posed again keeps the game's.
    walk = 0;
    player.Dress(east, true, 1.0);
    CHECK(std::memcmp(&matrices[0], &original[0], sizeof(Matrix)) == 0 && std::memcmp(&matrices[3], &original[3], sizeof(Matrix)) == 0);
    matrices[2] = original[0];
    player.Undress();
    CHECK(std::memcmp(&matrices[1], &original[1], sizeof(Matrix)) == 0 && std::memcmp(&matrices[2], &original[0], sizeof(Matrix)) == 0);
    matrices[2] = original[2];
    walk = 1;

    // No hierarchy on the clump now (a load) gives no eye; a head ID no node has gives none either.
    g_fakeHierarchy = 0;
    CHECK(!player.Eye(east, eye));
    g_fakeHierarchy = reinterpret_cast<std::uintptr_t>(hierarchy);
    nodes[1][0] = 9;
    CHECK(!player.Eye(east, eye));
    nodes[1][0] = 5;
    CHECK(player.Eye(east, eye));

    // Matrices kept relative to the ped's own frame: the same eye, turn and
    // hiding, written back relative to it.
    hierarchy[kHAnimFlags / 4] = 0x3000 | hanim::kLocalSpace;
    for (int i = 0; i < 4; ++i) ToMatrix(Placed(placed[i] - V3{100, 200, 10}), matrices[i]);
    std::memcpy(original, matrices, sizeof original);
    CHECK(player.Eye(east, eye) && NearV(eye, headWorld + V3{0.1, 0, 0.1}, 1e-5));
    CHECK(player.Dress(east, true, 1.0));
    CHECK(NearV(FromMatrix(matrices[0]).y, {1, 0, 0}, 1e-6) && NearV(FromMatrix(matrices[0]).t, {-0.1, 0.1, 0}, 1e-5));
    CHECK(NearV(FromMatrix(matrices[1]).x, {}) && NearV(FromMatrix(matrices[1]).t, {0, 0.1, 1.1}, 1e-5));
    CHECK(NearV(FromMatrix(matrices[3]).t, {-0.1, -0.2, 0.4}, 1e-5));
    player.Undress();
    CHECK(std::memcmp(original, matrices, sizeof original) == 0);

    // Manhunt's: the hierarchy is asked of each frame of the clump's tree, and
    // here it is on the clump frame's second child.
    const profile::Profile q = ParseT(SceneFirstPersonProfile(kSkinnedHeadByFrame), "fp");
    PlayerFrame top, body, holder;
    top.Link(kChildAt, &body);
    body.Link(kNextAt, &holder);
    const auto topAt = static_cast<std::uint32_t>(top.At());
    std::memcpy(clump + frame::kParent, &topAt, 4);
    g_fakeHierarchyFrame = holder.At();
    names.erase("hoc");
    names["hof"] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&FakeHierarchyOfFrame));
    SetLive(q.values, names);
    Player byFrame(*q.firstPerson, 1.0);
    CHECK(byFrame.Eye(east, eye) && NearV(eye, headWorld + V3{0.1, 0, 0.1}, 1e-5));
    // No frame of the tree holding one, or no frame on the clump yet, is no
    // hierarchy now; a link to what is no frame is a fault.
    skeleton::Hierarchy read;
    bool absent = false;
    g_fakeHierarchyFrame = 0;
    CHECK(skeleton::ReadHierarchy("fp_head", "", "hof", read, absent).empty() && absent && !byFrame.Eye(east, eye));
    g_fakeHierarchyFrame = holder.At();
    std::memset(clump + frame::kParent, 0, 4);
    CHECK(skeleton::ReadHierarchy("fp_head", "", "hof", read, absent).empty() && absent);
    std::memcpy(clump + frame::kParent, &topAt, 4);
    holder.bytes[frame::kType] = kTypeClump;
    CHECK(skeleton::ReadHierarchy("fp_head", "", "hof", read, absent) == "a frame below the clump's is not an RwFrame" && !absent);
    CHECK(!byFrame.Eye(east, eye));
    holder.bytes[frame::kType] = kTypeFrame;
    CHECK(skeleton::ReadHierarchy("fp_head", "", "hof", read, absent).empty() && !absent && read.count == 4);
    CHECK(byFrame.Eye(east, eye));
    SetLive({}, {});
}

profile::Profile BullyProfile() {
    std::ifstream in(std::filesystem::path(UHT_PROFILES_DIR) / "Bully.toml", std::ios::binary);
    CHECK(in.is_open());
    std::stringstream text;
    text << in.rdbuf();
    return profile::Parse(text.str(), "Bully.toml");
}

void TheBullyProfileHasFirstPersonWithFacing() {
    const profile::Profile b = BullyProfile();
    CHECK(b.firstPerson && !b.firstPerson->face.empty() && b.firstPerson->faceUnless.size() == 1);
    CHECK(b.copies.size() == 1 && b.copies[0].value == "camera_matrix_inverse" && !b.copies[0].toWorld);
}

// Bully's 3D is widened at its camera's window setter, against the screen size it keeps, with the padded planes its
// IsSphereVisible reads widened after the function that works them out; its 2D is left as it draws it.
void TheBullyProfileWidensItsViewAtTheSetter() {
    const profile::Profile b = BullyProfile();
    CHECK(b.widescreen && b.widescreen->setViewWindow == "camera_view_window" && b.widescreen->camera == "scene_camera_object");
    CHECK(b.widescreen->screenWidth == "screen_width" && b.widescreen->screenHeight == "screen_height");
    CHECK(b.widescreen->frustum == "frustum_normals" && b.widescreen->frustumAfter == "frustum_planes" && b.widescreen->frustumStride == 16);
    CHECK(b.widescreen->engine.empty() && b.widescreen->hud.empty() && b.widescreen->blackSidesWhile.empty());
}

// Bully moves its free aim crosshair, held in its 640 by 480 HUD, only while the record's flag says the point is in
// HUD units, through the scene camera's view window both ways; its sights are up while the active camera is either
// camera the middle crosshair is shown in (2, 13), and first person stays on the follow camera (1).
void BullyMovesItsCrosshairAndReadsItsSights() {
    const profile::Profile b = BullyProfile();
    CHECK(b.reticle && b.reticle->x == "xhair_x" && b.reticle->y == "xhair_y" && b.reticle->hudWidth == 640 && b.reticle->hudHeight == 480);
    CHECK(b.reticle->onlyWhile && b.reticle->onlyWhile->value == "xhair_in_hud_units" && b.reticle->onlyWhile->oneOf.empty());
    CHECK(b.cameraViewWindow == "view_window_x" && b.cameraViewWindowHeight == "view_window_y");
    CHECK(b.ads && b.ads->aiming.size() == 1 && b.ads->aiming[0].value == "active_camera" &&
          b.ads->aiming[0].oneOf == std::vector<std::int64_t>({2, 13}));
    CHECK(b.firstPerson && b.firstPerson->onlyWhile.size() == 1 && b.firstPerson->onlyWhile[0].value == "active_camera" &&
          b.firstPerson->onlyWhile[0].oneOf == std::vector<std::int64_t>({1}));
}

// An object either view lets in is drawn, and one only the drawn view lets in is kept to be put back.
void EntityCullVerdicts() {
    namespace ec = uht::rw::entity_cull;
    ec::Verdicts v;
    CHECK(v.Sphere(1, true, false));
    CHECK(v.Left(1).testClean && !v.Left(1).testDrawn);
    CHECK(v.BoxResult(1, true, false) && v.OnlyDrawn().empty());
    // Past the clean view's sides, in the drawn view: drawn, and put back after.
    CHECK(v.Sphere(2, false, true));
    CHECK(!v.Left(2).testClean && v.Left(2).testDrawn);
    CHECK(v.BoxResult(2, false, true) && v.OnlyDrawn() == std::vector<std::uintptr_t>{2});
    CHECK(!v.Sphere(3, false, false));
    CHECK(v.Sphere(4, true, true) && !v.BoxResult(4, false, false) && v.OnlyDrawn().size() == 1);
    // One the game tests no sphere for keeps its own box test alone.
    CHECK(v.Left(5).testClean && !v.Left(5).testDrawn);
    v.Clear();
    CHECK(v.OnlyDrawn().empty());

    // The drawn bit goes and the others stay; the frame it was drawn in goes back one, so in the next frame (8) the
    // game's test for one seen in the last frame (stamp >= 7) finds it new to the view.
    std::uint32_t flags = 0x8000001Au;
    std::int32_t lastDrawn = 7;
    ec::MarkNotDrawn(flags, lastDrawn);
    CHECK(flags == 0x8000000Au && lastDrawn < 7);

    CHECK(Near(ec::FullAngleDeg(0.7), 69.984, 1e-3) && Near(ec::FullAngleDeg(0.546875), 57.350, 1e-2));
    CHECK(Near(ec::FullAngleDeg(1.0), 90.0, 1e-9));
}

// Where a glow's 2D vertex lies in the world: along its pixel's ray, at the distance its depth says.
V3 VertexInWorld(const clip2d::Vertex& v, const CameraAxes& c, const V2& window, int w, int h, const glow::Depth& depth) {
    const double ahead = depth.scale / (v.z - depth.shift);
    return c.eye + c.forward * ahead + c.screenRight * ((v.x / w * 2 - 1) * window.x * ahead) + c.up * ((1 - v.y / h * 2) * window.y * ahead);
}

// Turning the head neither moves nor tilts a glow: every corner drawn, whatever the yaw, pitch and roll, lies on the
// same sheet in the world.
void GlowStandsInTheWorld() {
    const V3 eye{334.9, 1.6, -23.2}, light{342, 5.3, -10};
    const V3 worldUp{0, 1, 0};
    const glow::Sheet sheet = glow::SheetAt(eye, light, 9, 10, worldUp);
    const V3 facing = Normalized(light - eye);
    CHECK(Near(Dot(sheet.right, worldUp), 0, 1e-9) && Near(Dot(sheet.right, facing), 0, 1e-9) && Near(Dot(sheet.up, facing), 0, 1e-9));
    CHECK(sheet.up.y > 0 && Near(Length(sheet.right), 1, 1e-9) && Near(Length(sheet.up), 1, 1e-9));

    const V2 window{0.9722f, 0.546875f};
    const glow::Depth depth{-0.1001, 1.001};
    std::vector<clip2d::Vertex> fan;
    int drawn = 0;
    for (const double yaw : {-60.0, 0.0, 28.0, 60.0})
        for (const double pitch : {-30.0, 0.0, 45.0})
            for (const double roll : {-20.0, 0.0, 20.0}) {
                const double y = yaw * kPi / 180, p = pitch * kPi / 180, r = roll * kPi / 180;
                const V3 forward{std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};
                const V3 level = Normalized(Cross(forward, worldUp)), above = Cross(level, forward);
                const V3 up = above * std::cos(r) + level * std::sin(r);
                const CameraAxes camera = Axes(Frame(forward, up, eye), 1);
                glow::Project(sheet, camera, window, 0.05, 1280, 720, depth, 0x40FFEEDDu, fan);
                if (fan.empty()) continue;
                ++drawn;
                for (const clip2d::Vertex& v : fan) {
                    CHECK(v.x >= -0.01f && v.x <= 1280.01f && v.y >= -0.01f && v.y <= 720.01f && (v.colour >> 24) == 0x40u);
                    const V3 rel = VertexInWorld(v, camera, window, 1280, 720, depth) - light;
                    CHECK(Near(Dot(rel, facing), 0, 0.02));
                    CHECK(Near(Dot(rel, sheet.right), (v.u * 2 - 1) * 9, 0.02) && Near(Dot(rel, sheet.up), (1 - v.v * 2) * 10, 0.02));
                }
            }
    CHECK(drawn > 12);
}

void GlowProjects() {
    const V3 eye{0, 1, 0};
    const CameraAxes ahead = Axes(Frame({0, 0, 1}, {0, 1, 0}, eye), 1);
    const glow::Depth depth{-0.1, 1};
    const V2 window{1.0f, 0.5f};
    std::vector<clip2d::Vertex> fan;
    // Straight ahead it is the rectangle the game's sprite is, corner for corner from the top left.
    const glow::Sheet small = glow::SheetAt(eye, {0, 1, 10}, 1, 1, {0, 1, 0});
    glow::Project(small, ahead, window, 0.05, 1000, 500, depth, 0xFFFFFFFFu, fan);
    CHECK(fan.size() == 5 * 6);
    int corners = 0, full = 0;
    for (const clip2d::Vertex& v : fan) {
        CHECK(Near(v.x, 450 + v.u * 100, 0.01) && Near(v.y, 200 + v.v * 100, 0.01) && Near(v.z, 0.99, 1e-5) && Near(v.rhw, 0.1, 1e-6));
        // Black at the sheet's sides, the glow's own colour from kFull of the way out inwards.
        const double out = std::max(std::fabs(v.u - 0.5), std::fabs(v.v - 0.5)) * 2;
        CHECK(Near(out, 1, 1e-6) ? v.colour == 0xFF000000u : Near(out, glow::kFull, 1e-6) && v.colour == 0xFFFFFFFFu);
        ++(Near(out, 1, 1e-6) ? corners : full);
    }
    CHECK(corners == 12 && full == 18);
    // Behind the eye there is nothing to draw, and a glow bigger than the view is cut to it.
    glow::Project(glow::SheetAt(eye, {0, 1, -10}, 1, 1, {0, 1, 0}), ahead, window, 0.05, 1000, 500, depth, 0, fan);
    CHECK(fan.empty());
    glow::Project(glow::SheetAt(eye, {0, 1, 5}, 50, 50, {0, 1, 0}), ahead, window, 0.05, 1000, 500, depth, 0, fan);
    CHECK(fan.size() == 6);
    for (const clip2d::Vertex& v : fan) {
        CHECK((Near(v.x, 0, 0.01) || Near(v.x, 1000, 0.01)) && (Near(v.y, 0, 0.01) || Near(v.y, 500, 0.01)));
        CHECK(Near(v.u, 0.45 + v.x / 10000, 1e-4) && Near(v.v, 0.475 + v.y / 10000, 1e-4));
    }
    // A light straight overhead still has a sheet.
    const glow::Sheet over = glow::SheetAt(eye, {0, 9, 0}, 1, 1, {0, 1, 0});
    CHECK(Near(Length(over.right), 1, 1e-9) && Near(Length(over.up), 1, 1e-9) && Near(Dot(over.right, over.up), 0, 1e-9));

    // The camera the game's own glow code runs with puts the light in the middle of the screen at its distance.
    const V3 light{-3, 6, -8};
    const V3 seen = FromMatrix(glow::LookingAt(eye, light)).Point(light);
    const double off = Length(light - eye);
    CHECK(Near(seen.z, off, 1e-4) && Near(seen.x / seen.z, 0.5, 1e-6) && Near(seen.y / seen.z, 0.5, 1e-6));
}

// A world drawn into a texture is the picture's for the game that says so, and a texture is a mirror or a shadow for
// the others.
void ScenePasses() {
    using view::Pass;
    using view::PassOf;
    for (const bool intoTexture : {false, true}) {
        CHECK(PassOf(true, true, intoTexture) == Pass::Screen);
        CHECK(PassOf(false, true, intoTexture) == Pass::Other && PassOf(false, false, intoTexture) == Pass::Other);
    }
    CHECK(PassOf(true, false, true) == Pass::WorldTexture && PassOf(true, false, false) == Pass::Other);

    const std::string text = "schema = 1\n[game]\nname = \"W\"\nexe = \"w.exe\"\nengine = \"renderware\"\n[collision]\nenabled = false\n"
                             "[render]\npose_at = \"cull\"\nworld_into_texture = true\n[[find]]\ncode = \"E8 <cull:rel> 90 90\"\n";
    CHECK(ParseT(text, "w").worldIntoTexture && !ParseT(Replace(text, "world_into_texture = true\n", ""), "w").worldIntoTexture);
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "pose_at = \"cull\"\n", ""), "w"); }, "world_into_texture needs pose_at"));
    CHECK(!BullyProfile().worldIntoTexture);
}

// [entity_cull] and [glow] are captures, every one of them needed, and each part goes alone when one is not found.
void EntityCullAndGlowProfiles() {
    std::string cull = "[entity_cull]\n", glowText = "[glow]\n";
    std::vector<std::string> captures;
    for (const auto& [key, field] : profile::EntityCullKeys()) cull += std::string(key) + " = \"c_" + key + "\"\n", captures.push_back(std::string("c_") + key);
    for (const auto& [key, field] : profile::GlowKeys()) glowText += std::string(key) + " = \"g_" + key + "\"\n", captures.push_back(std::string("g_") + key);
    std::string code = "0F 0C 0F 0C";
    for (const std::string& c : captures) code += " <" + c + ":u32>";
    const std::string shape = "[[find]]\ncode = \"" + code + "\"\n";
    const std::string text = "schema = 1\n[game]\nname = \"W\"\nexe = \"w.exe\"\nengine = \"renderware\"\n[collision]\nenabled = false\n"
                             "[widescreen]\nset_view_window = \"svw\"\nengine = \"e\"\ndevice = \"d\"\n" +
                             cull + glowText + shape +
                             "[[find]]\ncode = \"E8 <svw:rel> 8B 0D <eng:abs> 83 C1 <df:u8>\"\n"
                             "[values]\ne = { at = \"eng\", width = \"ptr\" }\nd = { at = \"eng\", hops = [\"df\"], width = \"ptr\" }\n";
    const profile::Profile p = ParseT(text, "w");
    CHECK(p.entityCull && p.entityCull->boxTest == "c_box_test" && p.entityCull->entityLastDrawn == "c_entity_last_drawn");
    CHECK(p.glow && p.glow->spriteReturn == "g_sprite_return");
    // The glow is cut at the near plane, so the layout must name it.
    CHECK(p.layout.count("camera_near_plane"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "volume = \"c_volume\"\n", ""), "w"); }, "[entity_cull] needs volume"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "sprite = \"g_sprite\"\n", ""), "w"); }, "[glow] needs sprite"));
    CHECK(ThrowsWith([&] { ParseT(Replace(text, "position = \"g_position\"", "position = \"nowhere\""), "w"); }, "which no [[find]] captures"));

    find::Names all{{"svw", 0x401000}, {"eng", 0x404000}, {"df", 0x10}};
    for (const std::string& c : captures) all[c] = 0x405000;
    all["c_matrix"] = 0x40503C;
    all["g_depth_scale"] = 0x8C, all["g_depth_shift"] = 0x90;
    std::map<std::string, std::string> o;
    const auto usable = [&](const find::Names& names) {
        SetLive(p.values, names);
        o.clear();
        return live::Usable(p, o);
    };
    profile::Profile u = usable(all);
    CHECK(u.entityCull && u.glow && u.widescreen);
    find::Names less = all;
    less.erase("c_set_planes");
    u = usable(less);
    CHECK(!u.entityCull && u.glow && u.widescreen);
    less = all;
    less.erase("g_flags");
    u = usable(less);
    CHECK(u.entityCull && !u.glow && u.widescreen);
    // A matrix pointer that is not in the frustum, and a depth that is not in the camera, were found wrong.
    less = all;
    less["c_matrix"] = 0x406000;
    CHECK(!usable(less).entityCull);
    less = all;
    less["g_depth_scale"] = 0x1000;
    CHECK(!usable(less).glow);
    // The glow draws through the widescreen's device, and goes with it.
    less = all;
    less.erase("svw");
    u = usable(less);
    CHECK(!u.widescreen && !u.glow && u.entityCull);
    SetLive({}, {});
}

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "renderware_tests.prerelease.inc"
#endif

int main() {
    SetLayout(TestLayout());
    uht::test::Run("FrameConversion", [] { FrameConversion(); });
    uht::test::Run("CopiesFollowThePose", [] { CopiesFollowThePose(); });
    uht::test::Run("BullyCameraInverseFollowsThePose", [] { BullyCameraInverseFollowsThePose(); });
    uht::test::Run("Reticle", [] { Reticle(); });
    uht::test::Run("Profiles", [] { Profiles(); });
    uht::test::Run("Discovery", [] { Discovery(); });
    uht::test::Run("CollisionAndHeadProfiles", [] { CollisionAndHeadProfiles(); });
    uht::test::Run("HeadTurns", [] { HeadTurns(); });
    uht::test::Run("HierarchyTurns", [] { HierarchyTurns(); });
    uht::test::Run("HeadProfileShapes", [] { HeadProfileShapes(); });
    uht::test::Run("MaskedValues", [] { MaskedValues(); });
    uht::test::Run("ZoomBaseDeg", [] { ZoomBaseDeg(); });
    uht::test::Run("FrameRateProfile", [] { FrameRateProfile(); });
    uht::test::Run("FxaaProfile", [] { FxaaProfile(); });
    uht::test::Run("VideoModesProfile", [] { VideoModesProfile(); });
    uht::test::Run("EntityCullVerdicts", [] { EntityCullVerdicts(); });
    uht::test::Run("GlowStandsInTheWorld", [] { GlowStandsInTheWorld(); });
    uht::test::Run("GlowProjects", [] { GlowProjects(); });
    uht::test::Run("ScenePasses", [] { ScenePasses(); });
    uht::test::Run("EntityCullAndGlowProfiles", [] { EntityCullAndGlowProfiles(); });
    uht::test::Run("WidescreenProfile", [] { WidescreenProfile(); });
    uht::test::Run("WidescreenAtTheSetterProfile", [] { WidescreenAtTheSetterProfile(); });
    uht::test::Run("WidescreenPaddedFrustum", [] { WidescreenPaddedFrustum(); });
    uht::test::Run("WidescreenFromSixteenNine", [] { WidescreenFromSixteenNine(); });
    uht::test::Run("WidescreenAtEveryAspect", [] { WidescreenAtEveryAspect(); });
    uht::test::Run("WidescreenFrustum", [] { WidescreenFrustum(); });
    uht::test::Run("WidescreenReticleSteps", [] { WidescreenReticleSteps(); });
    uht::test::Run("WidescreenLaidOutOnScreen", [] { WidescreenLaidOutOnScreen(); });
    uht::test::Run("WidescreenSideBars", [] { WidescreenSideBars(); });
    uht::test::Run("SanAndreasWidescreen", [] { SanAndreasWidescreen(); });
    uht::test::Run("Clip2D", [] { Clip2D(); });
    uht::test::Run("FrameConversionYUp", [] { FrameConversionYUp(); });
    uht::test::Run("FxaaShadersCompile", [] { FxaaShadersCompile(); });
    uht::test::Run("PackedCameraFrame", [] { PackedCameraFrame(); });
    uht::test::Run("FrameReticleProfile", [] { FrameReticleProfile(); });
    uht::test::Run("ReticleInHudUnits", [] { ReticleInHudUnits(); });
    uht::test::Run("FrameReticleAtEveryAspect", [] { FrameReticleAtEveryAspect(); });
    uht::test::Run("BullyMovesItsCrosshairAndReadsItsSights", [] { BullyMovesItsCrosshairAndReadsItsSights(); });
    uht::test::Run("FindShapes", [] { FindShapes(); });
    uht::test::Run("FindResolves", [] { FindResolves(); });
    uht::test::Run("UsableParts", [] { UsableParts(); });
    uht::test::Run("LayoutFromCode", [] { LayoutFromCode(); });
    uht::test::Run("FirstPersonPieces", [] { FirstPersonPieces(); });
    uht::test::Run("FirstPersonProfiles", [] { FirstPersonProfiles(); });
    uht::test::Run("FirstPersonUsable", [] { FirstPersonUsable(); });
    uht::test::Run("FirstPersonInMemory", [] { FirstPersonInMemory(); });
    uht::test::Run("FirstPersonLook", [] { FirstPersonLook(); });
    uht::test::Run("FirstPersonBehind", [] { FirstPersonBehind(); });
    uht::test::Run("FirstPersonLookInMemory", [] { FirstPersonLookInMemory(); });
    uht::test::Run("SceneFirstPersonProfiles", [] { SceneFirstPersonProfiles(); });
    uht::test::Run("SceneFirstPersonUsable", [] { SceneFirstPersonUsable(); });
    uht::test::Run("FirstPersonTurns", [] { FirstPersonTurns(); });
    uht::test::Run("FrameFirstPersonInMemory", [] { FrameFirstPersonInMemory(); });
    uht::test::Run("SkinnedFirstPersonInMemory", [] { SkinnedFirstPersonInMemory(); });
    uht::test::Run("TheBullyProfileHasFirstPersonWithFacing", [] { TheBullyProfileHasFirstPersonWithFacing(); });
    uht::test::Run("TheBullyProfileWidensItsViewAtTheSetter", [] { TheBullyProfileWidensItsViewAtTheSetter(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
