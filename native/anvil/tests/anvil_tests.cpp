// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "anvil_math.h"
#include "check.h"
#include "cull_guard.h"
#include "discover.h"
#include "lean.h"
#include "profile.h"

using namespace uht::anvil;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

namespace {

const char* const kGame = "schema = 1\n[game]\nname = \"G\"\nexe = \"g.exe\"\nengine = \"anvil\"\nanticheat = []\n";

// Refused for the reason `because` names, not by some other throw.
bool Refused(const std::string& text, const std::string& because) {
    try {
        profile::Parse(text, "g.toml");
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(because) != std::string::npos) return true;
        std::printf("    refused, but for another reason: %s\n", e.what());
        return false;
    }
    return false;
}

void AProfileWithTheGameAloneIsRead() {
    const profile::Profile p = profile::Parse(kGame, "g.toml");
    CHECK(p.name == "G" && p.anticheat && p.anticheat->empty());
    CHECK(p.collision.enabled && Near(p.collision.radiusCm, 15));
}

void TheLeansStandoffIsTheProfiles() {
    const profile::Profile p = profile::Parse(std::string(kGame) + "[collision]\nradius_cm = 20\n", "g.toml");
    CHECK(p.collision.enabled && Near(p.collision.radiusCm, 20));
    CHECK(!profile::Parse(std::string(kGame) + "[collision]\nenabled = false\n", "g.toml").collision.enabled);
    CHECK(Refused(std::string(kGame) + "[collision]\nradius_cm = 0\n", "radius_cm must be above 0"));
}

// The backend reads nothing by path, has no first person and does not draw
// GameFov, so a profile that asks for them is refused rather than read and ignored.
void WhatTheBackendDoesNotDoIsRefused() {
    const std::string game = kGame;
    CHECK(Refused(game + "[first_person]\nnear_clip_m = 0.05\n", "has no key 'first_person'"));
    CHECK(Refused(game + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n", "the AnvilNext backend reads nothing by name"));
    CHECK(Refused(game + "[ads]\naiming = \"a.b\"\n", "the AnvilNext backend reads nothing by name"));
    CHECK(Refused(game + "[view]\nkeep_game_fov = \"framed\"\n", "never draws GameFov"));
}

struct Published {
    float position[4] = {0, 0, 0, 1};
    float rotation[4] = {0, 0, 0, 1};
};

// A turn of `degrees` about the axis (x, y, z), as the game's quaternion.
Published Turned(double x, double y, double z, double degrees) {
    Published p;
    const double half = degrees * kDeg / 2;
    p.rotation[0] = static_cast<float>(x * std::sin(half));
    p.rotation[1] = static_cast<float>(y * std::sin(half));
    p.rotation[2] = static_cast<float>(z * std::sin(half));
    p.rotation[3] = static_cast<float>(std::cos(half));
    return p;
}

Rot SharedRot(const Published& p) {
    Vec3 eye;
    Rot rot;
    ToShared(*ReadView(p.position, p.rotation), eye, rot);
    return rot;
}

// The game's unturned camera looks along the world's +Y with Z up: the shared
// frame's unturned, level view, its eye in centimetres with X and Y swapped.
void AnUnturnedCameraIsLevelAndLooksAlongY() {
    Published p;
    p.position[0] = 2;
    p.position[1] = 3;
    p.position[2] = 4;
    const auto v = ReadView(p.position, p.rotation);
    CHECK(v.has_value());
    CHECK(Near(v->forward.y, 1) && Near(v->right.x, 1) && Near(v->up.z, 1));
    Vec3 eye;
    Rot rot;
    ToShared(*v, eye, rot);
    CHECK(Near(rot.yaw, 0) && Near(rot.pitch, 0) && Near(rot.roll, 0));
    CHECK(Near(eye.x, 300) && Near(eye.y, 200) && Near(eye.z, 400));
}

// The game turns a view left for a positive angle about +Z and tips it up for
// one about +X (anvil_math.h); the shared frame's yaw is positive to the right,
// its pitch positive up, its roll positive with the right side dipping.
void TheSignsFollowTheSharedFrame() {
    Rot rot = SharedRot(Turned(0, 0, 1, -90));
    CHECK(Near(rot.yaw, 90, 1e-3) && Near(rot.pitch, 0, 1e-3));
    rot = SharedRot(Turned(0, 0, 1, 40));
    CHECK(Near(rot.yaw, -40, 1e-3));
    rot = SharedRot(Turned(1, 0, 0, 30));
    CHECK(Near(rot.pitch, 30, 1e-3) && Near(rot.yaw, 0, 1e-3) && Near(rot.roll, 0, 1e-3));
    rot = SharedRot(Turned(0, 1, 0, 20));
    CHECK(Near(rot.roll, 20, 1e-3) && Near(rot.yaw, 0, 1e-3) && Near(rot.pitch, 0, 1e-3));
}

void AViewGoesToTheSharedFrameAndBackUnchanged() {
    const Rot in{12.0, -40.0, 7.0};
    const Vec3 at{150.0, -20.0, 80.0};
    Published p;
    WriteView(FromShared(at, in), p.rotation, p.position, p.rotation);
    CHECK(p.position[3] == 1.0f);
    const auto back = ReadView(p.position, p.rotation);
    CHECK(back.has_value());
    Vec3 eye;
    Rot rot;
    ToShared(*back, eye, rot);
    CHECK(Near(rot.pitch, in.pitch, 1e-3) && Near(rot.yaw, in.yaw, 1e-3) && Near(rot.roll, in.roll, 1e-3));
    CHECK(Near(eye.x, at.x, 1e-3) && Near(eye.y, at.y, 1e-3) && Near(eye.z, at.z, 1e-3));
}

// Every quaternion a view can hold comes back as the same rotation, through
// each branch of the conversion (a turn of 180 degrees about each axis has no
// w to divide by).
void EveryRotationIsWrittenAsItWasRead() {
    const double axes[4][4] = {{0, 0, 1, 179.5}, {1, 0, 0, 179.5}, {0, 1, 0, 179.5}, {0.6, 0.48, 0.64, 75}};
    for (const auto& a : axes) {
        const Published in = Turned(a[0], a[1], a[2], a[3]);
        Published out;
        WriteView(*ReadView(in.position, in.rotation), in.rotation, out.position, out.rotation);
        for (int i = 0; i < 4; ++i) CHECK(Near(out.rotation[i], in.rotation[i], 1e-5));
    }
}

// q and -q are one rotation; the one written is on the side of the game's own.
void TheRotationIsWrittenOnTheGamesSide() {
    const Published in = Turned(0, 0, 1, 30);
    const float other[4] = {-in.rotation[0], -in.rotation[1], -in.rotation[2], -in.rotation[3]};
    Published out;
    WriteView(*ReadView(in.position, in.rotation), other, out.position, out.rotation);
    for (int i = 0; i < 4; ++i) CHECK(Near(out.rotation[i], other[i], 1e-5));
}

void WhatIsNoCameraIsRefused() {
    Published p;
    p.rotation[3] = 2;
    CHECK(!ReadView(p.position, p.rotation).has_value());
    p = {};
    p.rotation[3] = 0;
    CHECK(!ReadView(p.position, p.rotation).has_value());
    p = {};
    p.position[0] = std::nanf("");
    CHECK(!ReadView(p.position, p.rotation).has_value());
    p = {};
    p.rotation[1] = std::nanf("");
    CHECK(!ReadView(p.position, p.rotation).has_value());
}

struct Planes {
    float p[cull::kPlanes * 4];
};

void Put(Planes& out, int i, const V3& n, double d) {
    out.p[i * 4] = static_cast<float>(n.x);
    out.p[i * 4 + 1] = static_cast<float>(n.y);
    out.p[i * 4 + 2] = static_cast<float>(n.z);
    out.p[i * 4 + 3] = static_cast<float>(d);
}

// The frustum of `v` with its normals facing in, scaled by `scale` (a builder
// need not leave unit normals): left, right, bottom, top, near, far.
Planes FrustumOf(const View& v, double tanAcross, double tanUp, double nearClip, double farClip, double scale = 1.0) {
    Planes out;
    const double ca = 1 / std::sqrt(1 + tanAcross * tanAcross), sa = tanAcross * ca;
    const double cu = 1 / std::sqrt(1 + tanUp * tanUp), su = tanUp * cu;
    const V3 sides[4] = {Scale(v.right, ca) + Scale(v.forward, sa), Scale(v.right, -ca) + Scale(v.forward, sa),
                         Scale(v.up, cu) + Scale(v.forward, su), Scale(v.up, -cu) + Scale(v.forward, su)};
    for (int i = 0; i < 4; ++i) Put(out, i, Scale(sides[i], scale), -Dot(sides[i], v.eye) * scale);
    Put(out, 4, Scale(v.forward, scale), -Dot(v.forward, v.eye + Scale(v.forward, nearClip)) * scale);
    Put(out, 5, Scale(v.forward, -scale), Dot(v.forward, v.eye + Scale(v.forward, farClip)) * scale);
    return out;
}

bool Inside(const Planes& f, const V3& point) {
    for (int i = 0; i < cull::kPlanes; ++i)
        if (Dot(cull::Normal(f.p, i), point) + f.p[i * 4 + 3] < 0) return false;
    return true;
}

View ViewAt(const Vec3& eyeCm, const Rot& rot) { return FromShared(eyeCm, rot); }

void AFrustumAtTheEyeIsRead() {
    const View v = ViewAt({1200, -300, 150}, {-10, 35, 0});
    const Planes f = FrustumOf(v, 1.2, 0.675, 0.11, 2000, 3.0);
    const auto read = cull::AtEye(f.p, v.eye);
    CHECK(read.has_value());
    CHECK(read->nearPlane == 4 && read->farPlane == 5);
    CHECK(Near(read->nearClip, 0.11, 1e-3));
    CHECK(Near(read->tanWide, 1.2, 1e-3) && Near(read->tanNarrow, 0.675, 1e-3));
    // The eye a lean has moved is still this frustum's.
    CHECK(cull::AtEye(f.p, v.eye + Scale(v.right, 0.4)).has_value());
    // Zoomed in, the left and right planes nearly face each other, and the near and far planes are still told.
    const Planes narrow = FrustumOf(v, 0.08, 0.045, 0.11, 2000);
    const auto zoomed = cull::AtEye(narrow.p, v.eye);
    CHECK(zoomed.has_value() && zoomed->nearPlane == 4 && zoomed->farPlane == 5);
    CHECK(Near(zoomed->tanWide, 0.08, 1e-3) && Near(zoomed->tanNarrow, 0.045, 1e-3));
}

// A shadow's or a reflection's frustum has its apex somewhere else, and one
// with a plane of no length or a value that is not a number is no frustum.
void AFrustumThatIsNotTheEyesIsLeft() {
    const View v = ViewAt({1200, -300, 150}, {-10, 35, 0});
    const Planes f = FrustumOf(v, 1.2, 0.675, 0.11, 2000);
    CHECK(!cull::AtEye(f.p, v.eye + Scale(v.right, 30)).has_value());
    Planes broken = f;
    broken.p[0] = broken.p[1] = broken.p[2] = 0;
    CHECK(!cull::AtEye(broken.p, v.eye).has_value());
    broken = f;
    broken.p[7] = std::nanf("");
    CHECK(!cull::AtEye(broken.p, v.eye).has_value());
    // A box (an orthographic view) has no near and far pair with sides through the eye.
    Planes box;
    const V3 axes[3] = {v.right, v.up, v.forward};
    for (int i = 0; i < 3; ++i) {
        Put(box, i * 2, axes[i], -Dot(axes[i], v.eye) + 50);
        Put(box, i * 2 + 1, Scale(axes[i], -1), Dot(axes[i], v.eye) + 50);
    }
    CHECK(!cull::AtEye(box.p, v.eye).has_value());
}

// A frustum built from the clean view is told from one built from the drawn
// view, for a head turn about each axis, roll included.
void TheViewAFrustumWasBuiltFromIsTold() {
    const Vec3 eye{1200, -300, 150};
    const Rot cleanRot{-10, 35, 0};
    const View clean = ViewAt(eye, cleanRot);
    const Rot heads[4] = {{-10, 65, 0}, {15, 35, 0}, {-10, 35, 20}, {5, 20, -12}};
    for (const Rot& head : heads) {
        const View drawn = ViewAt({eye.x + 10, eye.y - 20, eye.z + 5}, head);
        const Planes fromClean = FrustumOf(clean, 1.2, 0.675, 0.11, 2000, 2.0), fromDrawn = FrustumOf(drawn, 1.2, 0.675, 0.11, 2000, 2.0);
        CHECK(cull::BuiltFromClean(fromClean.p, *cull::AtEye(fromClean.p, clean.eye), clean, drawn));
        CHECK(!cull::BuiltFromClean(fromDrawn.p, *cull::AtEye(fromDrawn.p, clean.eye), clean, drawn));
    }
    // With no pose on, the two views are one and nothing is moved.
    const Planes f = FrustumOf(clean, 1.2, 0.675, 0.11, 2000);
    CHECK(!cull::BuiltFromClean(f.p, *cull::AtEye(f.p, clean.eye), clean, clean));
}

// The moved frustum is the drawn view's own: plane for plane what the builder
// would have made from the drawn view, so what the head turned to is kept and
// what it turned away from is culled as before.
void AMovedFrustumIsTheDrawnViews() {
    const View clean = ViewAt({1200, -300, 150}, {-10, 35, 0});
    const View drawn = ViewAt({1210, -330, 155}, {20, 95, 15});
    Planes moved = FrustumOf(clean, 1.2, 0.675, 0.11, 2000, 2.0);
    cull::Move(moved.p, clean, drawn);
    const Planes want = FrustumOf(drawn, 1.2, 0.675, 0.11, 2000, 2.0);
    for (int i = 0; i < cull::kPlanes * 4; ++i) CHECK(Near(moved.p[i], want.p[i], i % 4 == 3 ? 2e-3 : 1e-5));
    const V3 ahead = drawn.eye + Scale(drawn.forward, 50) + Scale(drawn.right, 50) + Scale(drawn.up, 25);
    CHECK(Inside(moved, ahead));
    CHECK(!Inside(FrustumOf(clean, 1.2, 0.675, 0.11, 2000), ahead));
    CHECK(!Inside(moved, clean.eye + Scale(clean.forward, 50) + Scale(clean.right, -50)));
}

// A ray has no width, so the eye is stopped the standoff short of the surface
// along its normal: further back down the lean the more the lean glances it.
void ALeanStopsTheStandoffShortOfTheSurface() {
    const float range = lean::Range(40, 15);
    CHECK(Near(range, 100));
    auto a = lean::Answer({}, range, 15);
    CHECK(a.queried && !a.blocked);
    a = lean::Answer({true, 30, 1}, range, 15);
    CHECK(a.queried && a.blocked && Near(a.distance, 15));
    a = lean::Answer({true, 60, 0.5f}, range, 15);
    CHECK(a.blocked && Near(a.distance, 30));
    // Never behind the eye.
    a = lean::Answer({true, 10, 1}, range, 15);
    CHECK(a.blocked && Near(a.distance, 0));
    // A cosine below the floor counts as the floor. The range reaches every surface that can stop the eye short of
    // the lean: at the floor's angle, one 99 down the lean stops it at 39 of the 40 asked for.
    a = lean::Answer({true, 99, 0.01f}, range, 15);
    CHECK(a.blocked && Near(a.distance, 39));
    // A hit at or past the range is none.
    CHECK(!lean::Answer({true, 100, 1}, range, 15).blocked);
}

std::vector<std::uint8_t> ReadFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(in.tellg()));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in) throw std::runtime_error("cannot read " + path);
    return bytes;
}

// Discovery over an image of ACU.exe copied out of a running game, against
// what was read by hand in the build it was written for.
void GameImage(const std::string& path) {
    const std::vector<std::uint8_t> bytes = ReadFile(path);
    if (bytes.size() < 0x1000) throw std::runtime_error(path + " is too short to be an image");
    std::uint32_t header = 0, stamp = 0;
    std::memcpy(&header, bytes.data() + 0x3C, sizeof header);
    if (header + 12 > bytes.size()) throw std::runtime_error(path + " has no PE header");
    std::memcpy(&stamp, bytes.data() + header + 8, sizeof stamp);
    const cameraunlock::memory::pe::Image image(bytes.data(), bytes.size(), 0x140000000ull);
    const found::Found f = found::Discover(image);
    std::printf("%s (TimeDateStamp 0x%08X): publish +0x%X, menu test in %u places, frustum %s, ray %s\n", path.c_str(), stamp, f.camera.publish,
                f.menu.sites, f.frustum.value ? "found" : f.frustum.why.c_str(), f.ray.value ? "found" : f.ray.why.c_str());
    if (stamp != 0x54DB5826) {
        std::printf("  no values are recorded for this build, so only that discovery succeeds is checked\n");
        return;
    }
    // Assassin's Creed Unity 1.5.0.
    const found::Camera& c = f.camera;
    CHECK(c.manager == 0x521AAD0 && c.cameras == 0x40 && c.count == 0x4A && c.entity == 0x10);
    CHECK(c.publish == 0x1F0B650 && c.fx == 0x288);
    CHECK(c.position == 0x50 && c.rotation == 0x60 && c.fov == 0x70);
    CHECK(f.menu.manager == 0x51EACE8 && f.menu.stack == 0x30 && f.menu.sites == 11);
    CHECK(f.menu.counts[0] == 0x1A && f.menu.counts[1] == 0x143 && f.menu.counts[2] == 0x6A);
    CHECK(f.menu.flag == 0x70 && f.menu.counts[3] == 0x14F && f.menu.counts[4] == 0x137);
    CHECK(f.frustum.value && f.frustum.value->afterPlanes == 0x223C064 && f.frustum.value->planesBelowRcx == 0xC);
    CHECK(f.ray.value.has_value());
    if (!f.ray.value) return;
    const found::Ray& r = *f.ray.value;
    CHECK(r.cast == 0x25FD7D0 && r.construct == 0x25EC5A0 && r.destroy == 0x10340);
    CHECK(r.flags == 0x650 && r.shotFlags == 0x1A00805247ull);
    CHECK(r.results == 0x8 && r.resultCount == 0xA && r.resultStride == 0x60);
    CHECK(r.entity == 0x10 && r.world == 0x60);
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "anvil_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("AProfileWithTheGameAloneIsRead", [] { AProfileWithTheGameAloneIsRead(); });
    uht::test::Run("TheLeansStandoffIsTheProfiles", [] { TheLeansStandoffIsTheProfiles(); });
    uht::test::Run("WhatTheBackendDoesNotDoIsRefused", [] { WhatTheBackendDoesNotDoIsRefused(); });
    uht::test::Run("AnUnturnedCameraIsLevelAndLooksAlongY", [] { AnUnturnedCameraIsLevelAndLooksAlongY(); });
    uht::test::Run("TheSignsFollowTheSharedFrame", [] { TheSignsFollowTheSharedFrame(); });
    uht::test::Run("AViewGoesToTheSharedFrameAndBackUnchanged", [] { AViewGoesToTheSharedFrameAndBackUnchanged(); });
    uht::test::Run("EveryRotationIsWrittenAsItWasRead", [] { EveryRotationIsWrittenAsItWasRead(); });
    uht::test::Run("TheRotationIsWrittenOnTheGamesSide", [] { TheRotationIsWrittenOnTheGamesSide(); });
    uht::test::Run("WhatIsNoCameraIsRefused", [] { WhatIsNoCameraIsRefused(); });
    uht::test::Run("AFrustumAtTheEyeIsRead", [] { AFrustumAtTheEyeIsRead(); });
    uht::test::Run("AFrustumThatIsNotTheEyesIsLeft", [] { AFrustumThatIsNotTheEyesIsLeft(); });
    uht::test::Run("TheViewAFrustumWasBuiltFromIsTold", [] { TheViewAFrustumWasBuiltFromIsTold(); });
    uht::test::Run("AMovedFrustumIsTheDrawnViews", [] { AMovedFrustumIsTheDrawnViews(); });
    uht::test::Run("ALeanStopsTheStandoffShortOfTheSurface", [] { ALeanStopsTheStandoffShortOfTheSurface(); });
    const char* images = std::getenv("ANVIL_GAME_IMAGES");
    if (!images || !*images) {
        std::printf("No image named in ANVIL_GAME_IMAGES: the game-image check did not run.\n");
    } else {
        const std::string list = images;
        for (std::size_t start = 0; start <= list.size();) {
            const std::size_t end = list.find(';', start);
            const std::string one = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!one.empty()) uht::test::Run(one.c_str(), [&] { GameImage(one); });
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
#ifdef UHT_PRERELEASE_PROFILES_DIR
    PrereleaseTests();
#endif
    return uht::test::Tally();
}
