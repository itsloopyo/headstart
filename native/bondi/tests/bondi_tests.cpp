// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "bondi_math.h"
#include "head_look.h"
#include "check.h"
#include "layout.h"
#include "pose.h"
#include "profile.h"
#include "resolution.h"
#include "scan.h"
#include "window_style.h"

namespace profile = uht::bondi::profile;
namespace bondi = uht::bondi;
namespace head = uht::bondi::head;
namespace layout = uht::bondi::layout;
namespace scan = uht::bondi::scan;
using uht::test::Near;

namespace {

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

std::wstring Wide(const char* s) { return std::wstring(s, s + std::char_traits<char>::length(s)); }

// TB::HeadLookAtNode's states as read in a running game (2026-11-23) and off
// its update's switch in the Steam exe, file version 2675.1.
constexpr head::NodeStates kGameStates{0, 1, 2, 3, 4};

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"bondi\"\n";
const std::string kCameras = "[cameras]\nplayer = [\".?AVPlayerCamera@@\", \".?AVCoverCamera@@\"]\nwalking = \".?AVPlayerCamera@@\"\n";

// Rodrigues: v turned by `angle` radians about the unit axis k.
bondi::V3 Rotate(const bondi::V3& v, const bondi::V3& k, double angle) {
    const double c = std::cos(angle), s = std::sin(angle);
    return bondi::Add(bondi::Add(bondi::Scale(v, c), bondi::Scale(bondi::Cross(k, v), s)), bondi::Scale(k, bondi::Dot(k, v) * (1 - c)));
}

bondi::V3 Normalized(const bondi::V3& v) { return bondi::Scale(v, 1 / bondi::Length(v)); }

// la-noire-headtracking's lean (src/camera_hook.cpp:160-165), on the body
// levelled to world up: x along the right, y up, -z along the forward. The
// mod laid x along -right; the mirror that puts its turn right (bondi_math.h)
// takes the sideways lean the other way with it.
bondi::Transform ModLean(bondi::Transform t, const uht::pose::HeadPose& p) {
    const bondi::V3 worldUp{0, 1, 0};
    const bondi::V3 flatForward = Normalized(bondi::Cross(t.right, worldUp));
    const bondi::V3 flatRight = Normalized(bondi::Cross(worldUp, flatForward));
    t.position = bondi::Add(t.position, bondi::Add(bondi::Add(bondi::Scale(flatRight, p.x), bondi::Scale(worldUp, p.y)),
                                                   bondi::Scale(flatForward, -p.z)));
    return t;
}

// la-noire-headtracking's turn (src/camera_hook.cpp:182-191) in world-space
// yaw: -yaw about world up, then -pitch about the turned right, then -roll
// about the turned forward.
bondi::Transform ModTurn(bondi::Transform t, const uht::pose::HeadPose& p) {
    const bondi::V3 worldUp{0, 1, 0};
    const double yaw = -p.yaw * bondi::kDegToRad, pitch = -p.pitch * bondi::kDegToRad, roll = -p.roll * bondi::kDegToRad;
    t.right = Rotate(t.right, worldUp, yaw);
    t.up = Rotate(t.up, worldUp, yaw);
    t.forward = Rotate(t.forward, worldUp, yaw);
    t.up = Rotate(t.up, t.right, pitch);
    t.forward = Rotate(t.forward, t.right, pitch);
    t.right = Rotate(t.right, t.forward, roll);
    t.up = Rotate(t.up, t.forward, roll);
    return t;
}

// The camera as the backend poses it: into the shared frame, the shared pose
// code, and back.
bondi::Transform BackendApplyHead(const bondi::Transform& t, const uht::pose::HeadPose& p) {
    uht::Vec3 location;
    uht::Rot rotation;
    bondi::ToShared(t, location, rotation);
    const uht::Rot turned = uht::pose::ApplyRotationOnAxes(rotation, p, true);
    const uht::Vec3 offset = uht::pose::PositionOffset(rotation, p, true);
    return bondi::FromShared({location.x + offset.x, location.y + offset.y, location.z + offset.z}, turned);
}

bool Same(const bondi::V3& a, const bondi::V3& b) { return Near(a.x, b.x, 1e-4) && Near(a.y, b.y, 1e-4) && Near(a.z, b.z, 1e-4); }

bool Same(const bondi::Transform& a, const bondi::Transform& b) {
    return Same(a.right, b.right) && Same(a.up, b.up) && Same(a.forward, b.forward) && Same(a.position, b.position);
}

// A camera turned `yawDeg` about world up towards its right row and pitched
// `pitchDeg` (positive up) at a place in the world.
bondi::Transform Camera(double yawDeg, double pitchDeg) {
    bondi::Transform t{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {12.5, 3.0, -40.0}};
    const bondi::V3 worldUp{0, 1, 0};
    const double yaw = yawDeg * bondi::kDegToRad, pitch = -pitchDeg * bondi::kDegToRad;
    t.right = Rotate(t.right, worldUp, yaw);
    t.forward = Rotate(t.forward, worldUp, yaw);
    t.up = Rotate(t.up, t.right, pitch);
    t.forward = Rotate(t.forward, t.right, pitch);
    return t;
}

void TheConversionKeepsTheCameraItReads() {
    for (const bondi::Transform& t : {Camera(0, 0), Camera(40, -20), Camera(-135, 35)}) {
        CHECK(bondi::Orthonormal(t));
        uht::Vec3 location;
        uht::Rot rotation;
        bondi::ToShared(t, location, rotation);
        CHECK(Same(bondi::FromShared(location, rotation), t));
    }
    uht::Vec3 location;
    uht::Rot rotation;
    bondi::ToShared(Camera(40, -20), location, rotation);
    // The right row is the shared frame's left, so turning towards it is a yaw to the left.
    CHECK(Near(rotation.yaw, -40, 1e-4) && Near(rotation.pitch, -20, 1e-4) && Near(rotation.roll, 0, 1e-4));
    CHECK(Near(location.x, -4000, 1e-3) && Near(location.y, -1250, 1e-3) && Near(location.z, 300, 1e-3));
}

// The head turns, pitches and rolls the view as la-noire-headtracking's
// ApplyHead did, which the owner found right in game (bondi_math.h).
void TheHeadTurnsTheViewAsTheModDid() {
    const uht::pose::HeadPose turns[] = {{30, 0, 0, 0, 0, 0}, {0, 15, 0, 0, 0, 0}, {0, 0, -20, 0, 0, 0}, {25, -10, 8, 0, 0, 0}};
    for (const bondi::Transform& t : {Camera(0, 0), Camera(40, -20), Camera(-135, 35)})
        for (const uht::pose::HeadPose& p : turns) CHECK(Same(BackendApplyHead(t, p), ModTurn(t, p)));
    // Yaw turns about world up whichever way the camera pitches.
    const bondi::Transform down = Camera(10, -40);
    const bondi::Transform turned = BackendApplyHead(down, {25, 0, 0, 0, 0, 0});
    CHECK(Near(turned.forward.y, down.forward.y, 1e-6));
}

// The lean lands along the levelled body, as la-noire-headtracking laid it,
// with the sideways part mirrored with the turn.
void TheLeanFollowsTheBody() {
    const uht::pose::HeadPose leans[] = {{0, 0, 0, 0.1f, 0, 0}, {0, 0, 0, 0, 0.08f, 0}, {0, 0, 0, 0, 0, -0.2f}, {0, 0, 0, 0.05f, -0.03f, 0.1f}};
    for (const bondi::Transform& t : {Camera(0, 0), Camera(40, -20), Camera(-135, 35)})
        for (const uht::pose::HeadPose& p : leans) CHECK(Same(BackendApplyHead(t, p), ModLean(t, p)));
}

// Cole's look-at target goes round the eye with the head: a point ahead of the
// clean view is as far ahead of the drawn one, and one above it as far above.
// The game's right row points to the screen's left (bondi_math.h), so a head
// turned right, positive yaw, takes the point away from that row, the side a
// rig run saw his head turn to the screen's right for (2026-11-23).
void TheLookAtTargetTurnsWithTheHead() {
    const uht::pose::HeadPose turns[] = {{30, 0, 0, 0, 0, 0}, {0, 15, 0, 0, 0, 0}, {-50, -10, 8, 0, 0, 0}};
    for (const bondi::Transform& t : {Camera(0, 0), Camera(40, -20), Camera(-135, 35)}) {
        CHECK(Near(bondi::TurnDeg(t, t), 0, 1e-4));
        const bondi::V3 ahead = bondi::Add(t.position, bondi::Scale(t.forward, 6.4));
        const bondi::V3 off = bondi::Add(ahead, bondi::Scale(t.up, 0.5));
        for (const uht::pose::HeadPose& p : turns) {
            const bondi::Transform drawn = BackendApplyHead(t, p);
            CHECK(Same(bondi::TurnedAsDrawn(t, drawn, t.position, ahead), bondi::Add(t.position, bondi::Scale(drawn.forward, 6.4))));
            CHECK(Same(bondi::TurnedAsDrawn(t, drawn, t.position, off),
                       bondi::Add(bondi::Add(t.position, bondi::Scale(drawn.forward, 6.4)), bondi::Scale(drawn.up, 0.5))));
        }
    }
    const bondi::Transform level = Camera(40, 0);
    const bondi::Transform right = BackendApplyHead(level, {30, 0, 0, 0, 0, 0});
    CHECK(Near(bondi::TurnDeg(level, right), 30, 1e-6));
    const bondi::V3 ahead = bondi::Add(level.position, bondi::Scale(level.forward, 6.4));
    CHECK(bondi::Dot(bondi::Sub(bondi::TurnedAsDrawn(level, right, level.position, ahead), level.position), level.right) < -3);
}

// The game's own look is carried with the head; with none, a turned head holds
// one, which lets go only well inside where it took hold and fades out the
// game's way.
void TheLookIsTakenAndGivenBackWithTheTurn() {
    using head::Act;
    const head::NodeStates& s = kGameStates;
    for (std::uint8_t state : {s.fadingIn, s.on, s.held}) {
        CHECK(head::Decide(s, state, true, false, true, 20) == Act::TurnGames);
        CHECK(head::Decide(s, state, true, false, true, 0.5) == Act::TurnGames);
        CHECK(head::Decide(s, state, true, false, false, 0) == Act::Pass);
        CHECK(head::Decide(s, state, false, false, true, 20) == Act::Hold);
    }
    for (std::uint8_t state : {s.off, s.fadingOut}) {
        CHECK(head::Decide(s, state, true, false, true, 20) == Act::Hold);
        CHECK(head::Decide(s, state, false, false, true, 2) == Act::Pass);
        CHECK(head::Decide(s, state, false, false, false, 0) == Act::Pass);
    }
    // Held: kept down to the release angle, given back under it or when the frame is not tracked.
    CHECK(head::Decide(s, s.held, true, true, true, 2) == Act::Hold);
    CHECK(head::Decide(s, s.held, true, true, true, 1) == Act::Release);
    CHECK(head::Decide(s, s.held, true, true, false, 0) == Act::Release);
    // Not yet held: taken only past the start angle.
    CHECK(head::Decide(s, s.off, false, false, true, 2.9) == Act::Pass);
    CHECK(head::Decide(s, s.off, false, false, true, 3.1) == Act::Hold);
    CHECK(Near(head::HeldStrength(head::kReleaseDeg), 0) && Near(head::HeldStrength(head::kFullDeg), 1) && Near(head::HeldStrength(90), 1));
    CHECK(Near(head::HeldStrength(3.25), 0.5));
}

void TheBodyFacesTheViewOnTheGround() {
    // The player's rows as read in game (2026-11-23): forward (0.991, 0, -0.132),
    // right (-0.132, 0, -0.991).
    bondi::Transform body;
    body.position = {1, 2, 3};
    CHECK(bondi::FacingBody({0.980, -0.150, -0.130}, body));
    CHECK(Near(body.forward.x, 0.991, 1e-3) && Near(body.forward.y, 0) && Near(body.forward.z, -0.131, 1e-3));
    CHECK(Near(body.right.x, -0.131, 1e-3) && Near(body.right.y, 0) && Near(body.right.z, -0.991, 1e-3));
    CHECK(bondi::Orthonormal(body) && Near(body.position.y, 2));
    CHECK(!bondi::FacingBody({0.05, -0.99, 0.05}, body));
}

void TheTorchLeadsTheHeadByTheMultiplier() {
    // A camera facing +z, its drawn twin turned 20 degrees about the up axis.
    const double r = 20 * 3.14159265358979 / 180;
    bondi::Transform clean{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};
    bondi::Transform drawn{{std::cos(r), 0, -std::sin(r)}, {0, 1, 0}, {std::sin(r), 0, std::cos(r)}, {0, 0, 0}};
    const bondi::V3 eye{2, 1.5, -3}, target{2, 1.5, 7};
    // At 1 the point goes where the drawn view carries it.
    const bondi::V3 one = bondi::TurnedLit(clean, drawn, eye, target, 1.0);
    const bondi::V3 asDrawn = bondi::TurnedAsDrawn(clean, drawn, eye, target);
    CHECK(Near(one.x, asDrawn.x, 1e-4) && Near(one.y, asDrawn.y, 1e-4) && Near(one.z, asDrawn.z, 1e-4));
    // At 1.5 it is 30 degrees round the eye, at the same distance and height.
    const bondi::V3 lit = bondi::TurnedLit(clean, drawn, eye, target, 1.5);
    const bondi::V3 d = bondi::Sub(lit, eye);
    CHECK(Near(std::atan2(d.x, d.z) * 180 / 3.14159265358979, 30, 1e-3) && Near(d.y, 0, 1e-5) && Near(bondi::Length(d), 10, 1e-4));
    // No turn, no move.
    const bondi::V3 still = bondi::TurnedLit(clean, clean, eye, target, 1.5);
    CHECK(Near(still.x, 2) && Near(still.y, 1.5) && Near(still.z, 7));
}

void TheFieldOfViewIsTheGamesHorizontalOverTheAspect() {
    // The walking camera: 1.2 rad across a 16:9 screen is 38.67 degrees high.
    CHECK(Near(bondi::VerticalDeg(1.2, 16.0 / 9.0), 38.6747, 1e-3));
    CHECK(Near(bondi::HorizontalRad(bondi::VerticalDeg(1.2, 16.0 / 9.0), 16.0 / 9.0), 1.2, 1e-9));
}

void TheProfileNamesTheCamerasThePlayerDrives() {
    const profile::Profile p = profile::Parse(kGame + kCameras, "test.toml");
    CHECK(p.cameras.player.size() == 2 && p.cameras.walking == ".?AVPlayerCamera@@");
    CHECK(ThrowsWith(kGame, "[cameras] is needed"));
    CHECK(ThrowsWith(kGame + "[cameras]\nplayer = [\".?AVCoverCamera@@\"]\nwalking = \".?AVPlayerCamera@@\"\n", "walking must be one of the player cameras"));
    CHECK(ThrowsWith(kGame + "[cameras]\nplayer = [\"PlayerCamera\"]\nwalking = \"PlayerCamera\"\n", "is not an MSVC class name"));
    CHECK(ThrowsWith(kGame + "[cameras]\nplayer = []\nwalking = \".?AVPlayerCamera@@\"\n", "must name at least one camera class"));
}

void TheFrameRateAndThePassesAreChecked() {
    const profile::Profile p = profile::Parse(kGame + kCameras + "[frame_rate]\nmax = 120\n", "test.toml");
    CHECK(p.frameRate.present && p.frameRate.max == 120);
    CHECK(!profile::Parse(kGame + kCameras, "test.toml").frameRate.present);
    CHECK(ThrowsWith(kGame + kCameras + "[frame_rate]\n", "needs max"));
    CHECK(ThrowsWith(kGame + kCameras + "[frame_rate]\non_by_default = true\nmax = 120\n", "has no key 'on_by_default'"));
    CHECK(ThrowsWith(kGame + kCameras + "[frame_rate]\nmax = 20\n", "max must be from 31 to 1000"));
    const std::string post = "[post]\nambient_occlusion = 0.8\nsharpening = 0.4\nvibrance = 0.0\ncontrast = -0.2\n";
    const profile::Profile q = profile::Parse(kGame + kCameras + post, "test.toml");
    CHECK(q.post.present && Near(q.post.ambientOcclusion, 0.8) && Near(q.post.contrast, -0.2));
    CHECK(ThrowsWith(kGame + kCameras + "[post]\nambient_occlusion = 1.5\nsharpening = 0\nvibrance = 0\ncontrast = 0\n", "must be from"));
    CHECK(ThrowsWith(kGame + kCameras + "[post]\nambient_occlusion = 0.5\n", "[post] needs sharpening"));
    CHECK(ThrowsWith(kGame + kCameras + "[screen_fit]\n", "[screen_fit] needs enabled"));
}

void PathsAndOtherEnginesAreRefused() {
    CHECK(ThrowsWith(kGame + kCameras + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"));
    CHECK(ThrowsWith(kGame + kCameras + "[absent]\nswoop = \"x\"\n", "is not a feature [absent] can name here"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n" + kCameras, "this is the bondi backend"));
}

void TheShippedProfileLoadsForTheGame() {
    const std::wstring dir = Wide(UHT_BONDI_PROFILES);
    const profile::Profile p = profile::Load(dir, L"LANoire.exe");
    CHECK(p.name == "L.A. Noire" && p.collision.enabled && Near(p.collision.radiusCm, 20));
    CHECK(p.frameRate.present && p.frameRate.max == 120);
    CHECK(p.post.present && p.screenFit && p.displayModes);
    CHECK(p.anticheat && p.anticheat->empty());
    CHECK(uht::test::Throws([&] { profile::Load(dir, L"Unknown.exe"); }));
}

// A null vtable is read 4 bytes before 0 for its class; that must not count as inside.
void AnAddressNearTheTopIsNotInTheImage() {
    const scan::Image image{0x1000, 0x100};
    CHECK(!image.Holds(static_cast<std::uintptr_t>(0) - 4, 4));
    CHECK(!image.Holds(static_cast<std::uintptr_t>(0) - 4, 8));
    CHECK(image.Holds(0x10fc, 4));
    CHECK(!image.Holds(0x10fd, 4));
}

// Code that is not the game's is refused, part by part, rather than read.
void AnImageWithoutTheGamesCodeIsRefused() {
    std::vector<std::uint8_t> zeros(0x10000);
    const scan::Image image{reinterpret_cast<std::uintptr_t>(zeros.data()), zeros.size()};
    CHECK(uht::test::Throws([&] { layout::FindCamera(image); }));
    CHECK(uht::test::Throws([&] { layout::FindFirstPerson(image); }));
    CHECK(uht::test::Throws([&] { layout::FindHead(image); }));
    CHECK(uht::test::Throws([&] { layout::FindSweep(image); }));
    CHECK(uht::test::Throws([&] { layout::FindTorch(image); }));
    CHECK(uht::test::Throws([&] { layout::FindClock(image); }));
    CHECK(uht::test::Throws([&] { layout::FindReticle(image); }));
    CHECK(uht::test::Throws([&] { layout::FindResolution(image); }));
}

// The modes Windows gave for a 5120x1440 monitor, as the game keeps them.
void AWideMonitorsModesAreListedOnceEach() {
    namespace res = uht::bondi::resolution;
    const std::vector<res::Mode> modes = {{640, 180, 60, 1},       {1920, 1080, 60, 1},        {2560, 1440, 240, 1},     {3840, 1080, 60000, 1001},
                                          {5120, 1440, 59940, 1000}, {5120, 1440, 60, 1},       {5120, 1440, 239998, 1000}, {5120, 1440, 60, 0}};
    const auto wide = res::OfShapes(modes.data(), modes.size(), {5120.0f / 1440.0f});
    CHECK((wide == std::vector<std::string>{"3840x1080x60", "5120x1440x60", "5120x1440x240"}));
    CHECK(res::OfShapes(modes.data(), modes.size(), {3440.0f / 1440.0f}).empty());
    const res::Mode ultra{3440, 1440, 144, 1};
    CHECK((res::OfShapes(&ultra, 1, {1920.0f / 1080.0f, 3440.0f / 1440.0f}) == std::vector<std::string>{"3440x1440x144"}));
}

void AChosenResolutionComesBackOnlyOverTheGamesFallback() {
    namespace res = uht::bondi::resolution;
    const std::vector<std::string> added = {"3840x1080x60", "5120x1440x60", "5120x1440x240"};
    CHECK(res::ToRestore("5120x1440x240", "1280x720x60", added) == "5120x1440x240");
    CHECK(res::ToRestore("5120x1440x240", "800x600x60", added) == "5120x1440x240");
    CHECK(res::ToRestore("5120x1440x120", "1280x720x60", added) == "5120x1440x240");
    CHECK(res::ToRestore("5120x1440x120", "1280x720x60", {"5120x1440x240", "5120x1440x60"}) == "5120x1440x240");
    CHECK(res::ToRestore("5120x1440x240", "2560x1440x60", added).empty());
    CHECK(res::ToRestore("3440x1440x60", "1280x720x60", added).empty());
    CHECK(res::ToRestore("5120x1440x240", "1280x720x60", {}).empty());
    CHECK(res::ToRestore("", "1280x720x60", added).empty());
}

// The walking camera is 1.25 rad across at 16:9. Widened, a shot 10 degrees off
// the drawn view is as many pixels from the middle at every shape of one height.
void TheCrosshairLandsOnTheShotAtEveryShape() {
    const double vertical = bondi::VerticalDeg(1.25, 16.0 / 9.0);
    const double half = std::tan(vertical * bondi::kDegToRad / 2), off = std::tan(10 * bondi::kDegToRad);
    const float view[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (const int width : {2560, 3440, 5120}) {
        const double aspect = width / 1440.0;
        // As the game builds it: [1][1] from its horizontal over the aspect, [0][0] from that.
        const float p11 = float(1 / std::tan(bondi::HorizontalRad(vertical, aspect) / (2 * aspect)));
        const float projection[16] = {float(p11 / aspect), 0, 0, 0, 0, p11, 0, 0, 0, 0, 1, 1, 0, 0, -0.1f, 0};
        double dx = 0, dy = 0;
        CHECK(bondi::ScreenOffset(view, projection, {off * 20, off * 20, 20}, true, width, 1440, dx, dy));
        CHECK(std::fabs(dx - off / half * 720) < 0.01 && std::fabs(dy + off / half * 720) < 0.01);
        CHECK(!bondi::ScreenOffset(view, projection, {0, 0, -1}, true, width, 1440, dx, dy));
    }
}

void AResolutionTheMonitorsSizeDoesNotFitInAWindow() {
    namespace res = uht::bondi::resolution;
    CHECK(res::FitsInAWindow("1920x1080x120", 5120, 1440));
    CHECK(res::FitsInAWindow("3840x1080x240", 5120, 1440));
    CHECK(!res::FitsInAWindow("5120x1440x240", 5120, 1440));
    CHECK(!res::FitsInAWindow("2560x1440x60", 5120, 1440));
    CHECK(!res::FitsInAWindow("5120x1080x60", 5120, 1440));
    CHECK(!res::FitsInAWindow("5120x1440x240", 2560, 1440));
}

// The two styles L.A. Noire makes its window with, and what Windows adds to
// them once it is shown.
void OnlyTheGamesWindowedStyleIsAWindow() {
    CHECK(bondi::RunsInAWindow(0x00CA0000));
    CHECK(bondi::RunsInAWindow(0x00CA0000 | WS_VISIBLE | WS_CLIPSIBLINGS));
    CHECK(!bondi::RunsInAWindow(LONG(WS_POPUP)));
    CHECK(!bondi::RunsInAWindow(LONG(WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS)));
    CHECK(!bondi::RunsInAWindow(LONG(WS_POPUP | WS_BORDER)));
}
}  // namespace

int main() {
    uht::test::Run("TheConversionKeepsTheCameraItReads", [] { TheConversionKeepsTheCameraItReads(); });
    uht::test::Run("TheBodyFacesTheViewOnTheGround", [] { TheBodyFacesTheViewOnTheGround(); });
    uht::test::Run("TheHeadTurnsTheViewAsTheModDid", [] { TheHeadTurnsTheViewAsTheModDid(); });
    uht::test::Run("TheLeanFollowsTheBody", [] { TheLeanFollowsTheBody(); });
    uht::test::Run("TheLookAtTargetTurnsWithTheHead", [] { TheLookAtTargetTurnsWithTheHead(); });
    uht::test::Run("TheLookIsTakenAndGivenBackWithTheTurn", [] { TheLookIsTakenAndGivenBackWithTheTurn(); });
    uht::test::Run("TheTorchLeadsTheHeadByTheMultiplier", [] { TheTorchLeadsTheHeadByTheMultiplier(); });
    uht::test::Run("TheFieldOfViewIsTheGamesHorizontalOverTheAspect", [] { TheFieldOfViewIsTheGamesHorizontalOverTheAspect(); });
    uht::test::Run("TheProfileNamesTheCamerasThePlayerDrives", [] { TheProfileNamesTheCamerasThePlayerDrives(); });
    uht::test::Run("TheFrameRateAndThePassesAreChecked", [] { TheFrameRateAndThePassesAreChecked(); });
    uht::test::Run("PathsAndOtherEnginesAreRefused", [] { PathsAndOtherEnginesAreRefused(); });
    uht::test::Run("TheShippedProfileLoadsForTheGame", [] { TheShippedProfileLoadsForTheGame(); });
    uht::test::Run("AnAddressNearTheTopIsNotInTheImage", [] { AnAddressNearTheTopIsNotInTheImage(); });
    uht::test::Run("AnImageWithoutTheGamesCodeIsRefused", [] { AnImageWithoutTheGamesCodeIsRefused(); });
    uht::test::Run("AWideMonitorsModesAreListedOnceEach", [] { AWideMonitorsModesAreListedOnceEach(); });
    uht::test::Run("AChosenResolutionComesBackOnlyOverTheGamesFallback", [] { AChosenResolutionComesBackOnlyOverTheGamesFallback(); });
    uht::test::Run("TheCrosshairLandsOnTheShotAtEveryShape", [] { TheCrosshairLandsOnTheShotAtEveryShape(); });
    uht::test::Run("OnlyTheGamesWindowedStyleIsAWindow", [] { OnlyTheGamesWindowedStyleIsAWindow(); });
    uht::test::Run("AResolutionTheMonitorsSizeDoesNotFitInAWindow", [] { AResolutionTheMonitorsSizeDoesNotFitInAWindow(); });
    return uht::test::Tally();
}
