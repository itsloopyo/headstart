// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "camera.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/re_engine/app_entries.h>
#include <cameraunlock/re_engine/scene.h>
#include <cameraunlock/re_engine/tdb.h>

#include "aim_hold.h"
#include "aim_marker_overlay.h"
#include "aim_trace.h"
#include "arm.h"
#include "clock.h"
#include "feature_log.h"
#include "fire_line.h"
#include "first_person.h"
#include "fps_controls.h"
#include "gate.h"
#ifdef UHT_DEV_INPUT
#include "dev_console.h"
#endif
#include "head.h"
#include "hud.h"
#include "lean_trace.h"
#include "light.h"
#include "live_light.h"
#include "pinned.h"
#include "player.h"
#include "profile_shared.h"
#include "pose_applier.h"
#include "ray_tracing.h"
#include "re_frame.h"
#include "rt/rt.h"
#include "said.h"
#include "sights.h"
#include "swoop.h"
#include "two_eyes.h"
#include "vr/standing.h"

namespace uht::re::camera {
namespace {

namespace log = cameraunlock::logging;

using Static = void* (*)(void* ctx);
using Getter = void* (*)(void* ctx, void* self);
using FloatGetter = float (*)(void* ctx, void* self);
using MatrixGetter = void* (*)(void* out, void* ctx, void* self);

using eyes::Placed;

struct State {
    Static getMainView = nullptr;
    Getter getPrimaryCamera = nullptr;
    Getter getGameObject = nullptr;
    Getter getTransform = nullptr;
    FloatGetter getFov = nullptr;
    MatrixGetter getProjection = nullptr;
    std::optional<view::PoseApplier> applier;
    std::optional<Gate> gate;
    std::optional<rt::Scene> scene;
    std::optional<light::Carrier> light;
    std::optional<Player> player;
    std::optional<head::Turner> head;
    std::optional<LeanTrace> lean;
    std::optional<Sights> sights;
    std::optional<arm::Arm> arm;
    bool armGave = false;
    std::optional<AimTrace> aim;
    std::optional<FireLine> fire;
    // This frame's fire line, read before the pose is written.
    std::optional<FireLine::Line> fireLine;
    std::optional<Hud> hud;
    std::optional<FirstPerson> firstPerson;
    // After firstPerson, which it uses, so it goes first.
    std::optional<FpsControls> controls;
    flight::Flight flight;
    bool fromEye = false;
    bool fieldsChecked = false;
    int fieldCheckFaults = 0;
    bool saidLens = false;
    SaidFlag gameReticle{16};
    // What the reticle's depth came from, said when it changes (AimReport).
    struct Depth {
        bool gun = false, hit = false, cameraOff = false;
        bool operator==(const Depth& o) const { return gun == o.gun && hit == o.hit && cameraOff == o.cameraOff; }
    };
    std::optional<Depth> saidDepth;
    Depth pendingDepth;
    std::uint64_t pendingSince = 0;
    // The depth can flip all through play. It is said this many times at most,
    // so the log is not written on every flip.
    int depthLogsLeft = 16;
    bool pins = false;
    Mat4* written = nullptr;
    Mat4 clean{};
    // The camera that the HUD of a player inside the game places its marks for (eyes::PanelCamera).
    std::optional<Mat4> panel;
    // The view the last frame was drawn from, before its pose: the next
    // frame's pose is computed against it at UpdateBehavior (EarlyPose).
    struct Drawn {
        std::uintptr_t key;
        Vec3 location;
        Rot rotation;
        view::DrawnFov fov;
        Mat4 clean;
    };
    std::optional<Drawn> lastDrawn;
    // Set when EarlyPose computed this frame's pose, which BeginRendering
    // then puts on the frame's own view.
    bool early = false;
    bool earlyAsked = false;
    bool earlyHeld = false;
    // The thread BeginRendering runs on. The state EarlyPose shares with it is
    // not locked, so EarlyPose runs only on that thread, and says once when
    // UpdateBehavior comes on another.
    std::atomic<DWORD> renderThread{0};
    bool saidThreads = false;
    bool saidEarlyDrawn = false;
    headset::Headset headset;
    std::optional<TwoEyes> eyes;
    // A player who stands inside the game: which way their body faces, how far a wall lets them lean, and how far off
    // their mark is.
    struct Standing {
        vr::Vec body{};
        struct OffWalls {
            cameraunlock::camera::LeanClamp clamp;
            double atMs = 0;
            Vec3 from{};
        } lean, rise;
        vr::AimDepth depth;
        std::array<Placed, 2> sees;
        Placed level;
    } standing;
};
// Never destroyed: Direct3D 11, which the pictures of 3D and VR are packed with, waits as the process ends for a thread that
// is gone.
State& g = *new State;

// The camera chain meets objects a scene change can free between frames; one
// that does not read as a live object reads as no camera this frame.
bool ResolveCamera(void* ctx, void*& camera, void*& transform) {
    void* view = g.getMainView(ctx);
    if (!rt::Scene::Live(view)) return false;
    camera = g.getPrimaryCamera(ctx, view);
    if (!rt::Scene::Live(camera)) return false;
    void* object = g.getGameObject(ctx, camera);
    if (!rt::Scene::Live(object)) return false;
    transform = g.getTransform(ctx, object);
    return transform != nullptr;
}

// The tangent of half the vertical field of view, from the camera's projection
// matrix (row 1's y), so nothing depends on which axis get_FOV measures; 0 when
// the camera does not read as a live object.
double TanHalfVertical(void* ctx, void* camera) {
    if (!rt::Scene::Live(camera)) return 0;
    alignas(16) float m[4][4] = {};
    g.getProjection(m, ctx, camera);
    return m[1][1] > 0.01f && std::isfinite(m[1][1]) ? 1.0 / m[1][1] : 0;
}

double Distance(const Vec3& a, const Vec3& b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

// Says what places the reticle's depth when that changes and holds for
// kDepthMs: whether the shot's line is the gun's or the game's camera's,
// whether the cast meets something on it, and, while the line is the
// camera's, whether that camera is away from the eye the view is drawn from
// (first person with the game's camera over the shoulder), where a reticle
// with no depth is off by that distance. The gun's line holds wherever the
// camera is, so it does not count there.
void ReportDepth(const Vec3& camera, const Vec3& eye, const std::optional<Vec3>& point) {
    constexpr std::uint64_t kDepthMs = 500;
    // Further than this from the eye, a reticle with no depth is visibly off at arm's length.
    constexpr double kCameraOffCm = 30.0;
    if (g.depthLogsLeft <= 0) return;
    const double apart = Distance(camera, eye);
    const State::Depth now{g.fireLine.has_value(), point.has_value(), !g.fireLine && apart > kCameraOffCm};
    const std::uint64_t ms = GetTickCount64();
    if (g.saidDepth && *g.saidDepth == now) {
        g.pendingSince = 0;
        return;
    }
    if (!(now == g.pendingDepth) || !g.pendingSince) {
        g.pendingDepth = now;
        g.pendingSince = ms;
    }
    if (ms - g.pendingSince < kDepthMs) return;
    g.saidDepth = now;
    g.pendingSince = 0;
    --g.depthLogsLeft;
    const Vec3& from = g.fireLine ? g.fireLine->origin : camera;
    char depth[96] = "meets nothing within 100 m, so it is drawn on the line's way to the horizon";
    if (point) std::snprintf(depth, sizeof depth, "meets something %.1f m along it, and is drawn on that", Distance(*point, from) / 100.0);
    const double fromCamera = Distance(from, camera);
    log::Line("reticle: the shot's line, from %s %.2f m from the game's camera, %s; the game's camera is %.2f m from the eye the view is drawn from%s",
              now.gun ? "the gun's fire line," : "the game's camera,", fromCamera / 100.0, depth, apart / 100.0,
              g.depthLogsLeft ? "" : " (said for the last time)");
}

// The reticle, the markers and the free look marker, for the view just posed.
// `clean` is the game's camera, which the game aims from, whatever the view is
// drawn from.
// `eye` is where the view is drawn from before the head pose moves it.
// Answers what the clean aim meets, in the shared frame, where that was looked for.
std::optional<Vec3> PlaceAimMarks(void* ctx, void* camera, const CameraView& clean, const Vec3& eye, const Vec3& location, const Rot& rotation, double fov,
                                  bool twoEyes, bool inside) {
    const float opacity = g.applier->MarkerOpacity();
    pose::HeadPose applied;
    const bool posed = g.applier->Last(applied);
    if (!posed && g.hud) g.hud->Clear(ctx);
    if (!posed && opacity <= 0 && !twoEyes) {
        view::PublishAimMarker(false, 0, 0, 0);
        return std::nullopt;
    }
    const double tanHalf = TanHalfVertical(ctx, camera);
    if (!g.saidLens) {
        g.saidLens = true;
        log::Line("camera: drawn at %.1f degrees vertical by the projection matrix; get_FOV reads %.1f", 2 * std::atan(tanHalf) * kRadToDeg, fov);
    }
    if (tanHalf <= 0) {
        if (g.hud) g.hud->Clear(ctx);
        view::PublishAimMarker(false, 0, 0, 0);
        return std::nullopt;
    }
    // The shot leaves along the gun's fire line where the profile names one
    // and a gun is out, else along the game's camera.
    const Vec3 from = g.fireLine ? g.fireLine->origin : clean.location;
    const Rot along = g.fireLine ? g.fireLine->direction : clean.rotation;
    std::optional<Vec3> point;
    const bool cast = g.aim && (g.hud || twoEyes || (opacity > 0 && view::AimMarkerDraws()));
    if (cast) point = view::CastAim(g.aim->Aim(ctx), from, along);
    if (cast) ReportDepth(clean.location, eye, point);
#ifdef UHT_DEV_INPUT
    if (g.fire) g.fire->Probe(ctx, g.clean, point);
#endif
    // The game's own reticle, moved onto the aim, is the marker while it shows.
    const bool gameReticle = posed && g.hud && g.hud->Apply(ctx, {clean.rotation, rotation, location, point, camera, tanHalf, along, inside});
    if (g.gameReticle.Set(gameReticle))
        log::Line("%s%s",
                  gameReticle ? "marker: the game's reticle shows on the aim, so the overlay marker is not drawn"
                              : "marker: the game shows no reticle, so the overlay marker is drawn when the aim mode wants one",
                  g.gameReticle.SaidLast() ? " (said for the last time)" : "");
    view::PublishAimMarker(gameReticle || inside ? 0.f : opacity, along, rotation, {tanHalf, true}, location, point);
    return point;
}

// The reticle, the markers and the aim cast are optional: one that throws is
// turned off, said in the log, and the view goes on.
void StopAimMarks(void* ctx, const char* why) {
    log::Line("FATAL: placing the reticle and markers threw, so they are turned off: %s", why);
    if (g.hud) {
        try {
            g.hud->Clear(ctx);
        } catch (const std::exception& e) {
            log::Line("FATAL: putting the reticle and markers back threw as well, so they stay where they were last put: %s", e.what());
        }
    }
    g.hud.reset();
    g.aim.reset();
    if (g.fire) g.fire->HoldToView(false, g.clean);
    g.fire.reset();
    g.fireLine.reset();
    g.gameReticle.Set(false);
    view::PublishAimMarker(false, 0, 0, 0);
}

// First person is optional too: one that throws is turned off, said in the
// log, and the view goes on from the game's camera.
void StopFirstPerson(void* ctx, const char* why) {
    log::Line("FATAL: first person threw, so it is turned off and the view is the game's: %s", why);
    try {
        g.firstPerson->HideHead(ctx, nullptr, false);
        g.firstPerson->RestoreLens(ctx);
    } catch (const std::exception& e) {
        log::Line("FATAL: putting the head and the lens back threw as well: %s", e.what());
    }
    g.controls.reset();
    g.firstPerson.reset();
    g.fromEye = false;
}

// Where this frame is drawn from before the head pose: the eye while first
// person is on and nothing holds the view, the camera flying between the
// game's camera and the eye for a while after the player switches it, else the
// game's camera (`game`), which a gate cuts back to at once. Returns `fov`, the
// FOV it is drawn at, and whose that is.
view::DrawnFov FirstPersonFrame(void* ctx, void* camera, void* transform, const CameraView& game, double gameFov, bool held, Vec3& location,
                                Rot& rotation, double& fov) {
    using View = flight::Flight::View;
    const profile::FirstPerson& fp = g.firstPerson->Section();
    View view = View::Held;
    Vec3 eye{};
    if (held)
        view = View::Held;
    else if (!g.firstPerson->On())
        view = View::SwitchedOff;
    else if (g.firstPerson->Eye(ctx, transform, game.location, game.rotation, eye))
        view = View::Drawn;
    const double eyeFov = fp.fov > 0 ? fp.fov : gameFov;
    const flight::Flight::Way was = g.flight.Going();
    flight::Flown flown;
    const bool flying = g.flight.Step(NowMs(), view, {game.location, game.rotation, gameFov}, {eye, game.rotation, eyeFov}, flown);
    if (g.flight.Going() != was && g.flight.Going() != flight::Flight::Way::None)
        log::Line(g.flight.Going() == flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                                : "first person: the camera flies out to the game's");
    const bool drawn = !flying && view == View::Drawn;
    if (g.controls) g.controls->SetDrawn(drawn);
    if (flying) {
        location = flown.location;
        rotation = flown.rotation;
        fov = flown.fov;
    } else if (drawn) {
        location = eye;
        fov = eyeFov;
    }
    g.firstPerson->SetBodyTurn(drawn ? 1.0 : flying ? g.flight.Share() : 0.0, game.rotation.yaw);
    // The head goes once the camera is all but at the eye, and comes back as it leaves.
    constexpr double kHeadGoesAt = 0.85;
    g.firstPerson->HideHead(ctx, camera, drawn || (flying && g.flight.At() >= kHeadGoesAt));
    if (drawn || flying) g.firstPerson->SetLens(ctx, camera, std::fabs(fov - gameFov) > 0.01 ? fov : 0);
    if (drawn != g.fromEye && !flying) {
        g.fromEye = drawn;
        if (drawn)
            log::Line("first person: the game's camera is at %.1f %.1f %.1f cm facing %.1f, the eye at %.1f %.1f %.1f", game.location.x,
                      game.location.y, game.location.z, game.rotation.yaw, eye.x, eye.y, eye.z);
        log::Line(drawn ? "first person: the view is from the player's eyes" : "first person: the game's own view");
    }
    // A first person that keeps the game's FOV flies at it too, so both are the game camera's.
    if (fp.fov > 0 && flying) return view::DrawnFov::Flown(fov, g.flight.Share());
    if (fp.fov > 0 && drawn) return view::DrawnFov::FirstPerson(fov);
    return fov;
}

// Where managed fields are is checked once, on the first frame a string can be
// made. False on a frame it cannot; throws after kFieldCheckFrames of them.
bool FieldsChecked(void* ctx) {
    constexpr int kFieldCheckFrames = 600;
    if (g.fieldsChecked) return true;
    g.fieldsChecked = g.scene->CheckFields(ctx);
    if (g.fieldsChecked) return true;
    if (++g.fieldCheckFaults == 1) log::Line("scene: making a System.String to check the field base faulted; it is made again each frame");
    if (g.fieldCheckFaults == kFieldCheckFrames)
        throw std::runtime_error("making a System.String to check the field base faulted on " + std::to_string(kFieldCheckFrames) +
                                 " frames running");
    return false;
}

// A frame with no camera to pose: what the last frame moved goes back, and the
// head and sights hooks, which run in other stages, are told there is no pose.
void ReleaseFrame(void* ctx) {
    g.applier->NoPose();
    g.lastDrawn.reset();
    g.early = false;
    if (g.pins) pinned::Clear();
    if (g.hud) g.hud->Clear(ctx);
    if (g.firstPerson) {
        g.firstPerson->HideHead(ctx, nullptr, false);
        g.firstPerson->SetBodyTurn(0, 0);
    }
    if (g.controls) g.controls->SetDrawn(false);
    if (g.fire) g.fire->HoldToView(false, g.clean);
    if (g.arm) g.arm->Rest();
}

// This frame's fire line, read before first person turns the body and the pose
// moves the camera, which the gun's fire line may be read from. With the sights
// up the player root already carries the lean across the view (Sights::Carry,
// before LateUpdateBehavior); whether the fire matrix moves with it is not
// measured.
void ReadFireLine(void* ctx) {
    g.fireLine.reset();
    if (!g.fire) return;
    try {
        g.fireLine = g.fire->Read(ctx, g.clean);
    } catch (const std::exception& e) {
        log::Line("FATAL: reading the gun's fire line threw, so the reticle follows the game's camera: %s", e.what());
        g.fire->HoldToView(false, g.clean);
        g.fire.reset();
    }
}

// The light is optional: one that throws is turned off, said in the log, and
// the view goes on.
void TurnLight(void* ctx, bool held, const Mat4& drawn, double multiplier) {
    if (!g.light) return;
    try {
        if (held) {
            g.light->Forget();
            if (g.arm) g.arm->Rest();
            return;
        }
        Quat given{};
        const bool armGave = g.arm && g.arm->Gave(given);
        g.light->Apply(ctx, g.clean, drawn, multiplier);
        if (!g.arm) return;
        if (g.light->Turned())
            g.arm->Follow(g.clean, drawn, multiplier);
        else
            g.arm->Rest();
        if (armGave != g.armGave) {
            g.armGave = armGave;
            if (armGave)
                log::Line("arm: the hand holding the light is turned %.1f with the beam",
                          2 * std::acos(std::fmin(1.0, std::fabs(given.W))) * 57.29577951308232);
            else
                log::Line("arm: the hand is the animation's again");
        }
    } catch (const std::exception& e) {
        log::Line("FATAL: turning the light threw, so it no longer turns with the head: %s", e.what());
        g.light->Restore();
        g.light.reset();
        if (g.arm) g.arm->Rest();
    }
}

Placed PlacedFrom(const Vec3& location, const Rot& rotation) {
    CameraView plain;
    return eyes::PlacedAt(ToEngine(location, rotation, plain, {}));
}

// How far `head` may go from where the player stands, out of walls.
Vec3 StandingAt(void* ctx, State::Standing::OffWalls& hold, double skinCm, const Vec3& from, const Vec3& head) {
    constexpr double kCutCm = 100, kCutMs = 250, kMostMs = 100;
    const double now = NowMs(), gap = now - std::exchange(hold.atMs, now);
    if (gap > kCutMs || Distance(from, std::exchange(hold.from, from)) > kCutCm) hold.clamp.Reset();
    if (!g.lean || !view::CollisionEnabled()) return head;
    const view::LeanQuery query = g.lean->Query(ctx);
    hold.clamp.SetSettings({static_cast<float>(skinCm), view::CollisionReleaseSmoothing()});
    const auto allowed = hold.clamp.Apply({static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)},
                                          {static_cast<float>(head.x - from.x), static_cast<float>(head.y - from.y), static_cast<float>(head.z - from.z)},
                                          static_cast<float>(std::min(gap, kMostMs) / 1000), query.query, query.context);
    return {from.x + allowed.x, from.y + allowed.y, from.z + allowed.z};
}

// The view of a player who stands inside the game at `location`, whose aim and body stay the game's: `location` and
// `rotation` become their head's.
void StandInside(void* ctx, const vr::View& view, Vec3& location, Rot& rotation) {
    const Placed aim = PlacedFrom(location, rotation);
    const eyes::Body body = eyes::BodyOf(aim.turn, vr::AimLimitsOf(view), g.standing.body);
    g.standing.body = body.back;
    const auto seenAt = [&](const vr::Pose& at) { return ToNeutral(eyes::World(eyes::On({aim.at, body.level}, at, 1))); };
    vr::Pose low = view.head;
    low.at[1] -= view.raise;
    const CameraView head = seenAt(low);
    const Rot facing = rotation;
    const Vec3 clean = location;
    if (view.raise > 0) location = StandingAt(ctx, g.standing.rise, headset::kRiseSkinCm, clean, seenAt({{0, view.raise, 0}, {0, 0, 0, 1}}).location);
    location = StandingAt(ctx, g.standing.lean, 0, location,
                          {location.x + head.location.x - clean.x, location.y + head.location.y - clean.y, location.z + head.location.z - clean.z});
    rotation = head.rotation;
    pose::HeadPose off{};
    off.yaw = static_cast<float>(std::remainder(rotation.yaw - facing.yaw, 360));
    off.pitch = static_cast<float>(std::remainder(rotation.pitch - facing.pitch, 360));
    off.roll = static_cast<float>(-std::remainder(rotation.roll - facing.roll, 360));
    g.applier->Stand(off, headset::kInside);
    g.standing.level = {aim.at, body.level};
    const Placed at = PlacedFrom(location, rotation);
    for (int i = 0; i < 2; ++i) g.standing.sees[i] = eyes::On(at, view.eyes[i].fromHead, 1);
}

// Has the frame drawn for both eyes, and says what they aim at.
void DrawEyes(void* ctx, void* camera, bool inside, const CameraView& clean, const Vec3& location, const Rot& rotation, const std::optional<Vec3>& point) {
    const TwoEyes::Shot shot{ctx, camera, g.getGameObject(ctx, camera)};
    const Vec3 from = g.fireLine ? g.fireLine->origin : clean.location;
    const Placed aim = PlacedFrom(from, g.fireLine ? g.fireLine->direction : clean.rotation);
    const vr::Vec along = vr::Turned(aim.turn, {0, 0, -1});
    const float metres = point ? static_cast<float>(Distance(*point, from) / 100) : vr::kFarAimMetres;
    if (inside) {
        if (g.eyes->Inside(shot) && g.gameReticle.On()) g.eyes->MarkAt(eyes::AimMarks(g.standing.sees, aim.at, along, metres, 1, g.standing.depth, NowMs()));
        return;
    }
    alignas(16) Mat4 lens{};
    g.getProjection(&lens, ctx, camera);
    if (!g.eyes->Depth(shot, 1, lens.m[0][0])) return;
    const std::array<float, 3> at{aim.at[0] + along[0] * metres, aim.at[1] + along[1] * metres, aim.at[2] + along[2] * metres};
    const Placed eye = PlacedFrom(location, rotation);
    const vr::Mark mark = eyes::MarkOn(eye, at);
    if (mark.shown)
        g.eyes->AimAt((1 + mark.right * lens.m[0][0]) / 2, (1 - mark.up * lens.m[1][1]) / 2,
                      std::hypot(at[0] - eye.at[0], at[1] - eye.at[1], at[2] - eye.at[2]));
}

void PoseFrame() {
    void* ctx = rt::Tdb::Get().ThreadContext();
    if (!FieldsChecked(ctx)) {
        g.applier->NoPose();
        g.lastDrawn.reset();
        g.early = false;
        if (g.arm) g.arm->Rest();
        return;
    }
#ifdef UHT_DEV_INPUT
    dev::Frame(ctx, *g.scene);
#endif
    void* camera = nullptr;
    void* transform = nullptr;
    Mat4* world = nullptr;
    if (ResolveCamera(ctx, camera, transform)) world = static_cast<Mat4*>(g.scene->WorldMatrix(ctx, transform));
    if (!world) {
        ReleaseFrame(ctx);
        g.eyes->Flat(ctx);
        return;
    }
    g.clean = *world;
    const CameraView clean = ToNeutral(g.clean);
    ReadFireLine(ctx);
    Vec3 location = clean.location;
    Rot rotation = clean.rotation;
    double fov = g.getFov(ctx, camera);
    view::DrawnFov drawnFov = fov;
    bool held = false;
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(world);
    g.renderThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    ::uht::profile::FirstPersonAnswer firstPersonHeld;
    // What holds the pose holds first person too, whether tracking is on or not, apart
    // from the cutscene and conversation gates, which CutsceneLifted tells apart.
    if (g.firstPerson) firstPersonHeld = ::uht::profile::AskForFirstPerson([ctx] { return g.gate->HeldBy(ctx); });
    const auto heldBy = [ctx, &held, &firstPersonHeld] {
        std::string why = g.firstPerson && firstPersonHeld.standsForPose ? firstPersonHeld.held : g.gate->HeldBy(ctx);
        held = !why.empty();
        return why;
    };
    // EarlyPose's pose is drawn unless the frame's update changed what it was
    // computed for: another camera, a cut, or a gate that opened or closed.
    // Computed again here, the tracker is stepped a second time this frame.
    bool early = g.early && g.lastDrawn && g.lastDrawn->key == key &&
                 WithinAFrame(g.lastDrawn->clean, g.clean);
    g.early = false;
    // Compute asks the gates only while tracking is on; where it did not ask, they did not count.
    if (early && g.earlyAsked) early = heldBy().empty() == !g.earlyHeld;
    if (g.firstPerson) {
        try {
            drawnFov = FirstPersonFrame(ctx, camera, transform, clean, fov, !firstPersonHeld.held.empty(), location, rotation, fov);
        } catch (const std::exception& e) {
            StopFirstPerson(ctx, e.what());
            location = clean.location;
            rotation = clean.rotation;
            fov = g.getFov(ctx, camera);
            drawnFov = fov;
        }
    }
    std::function<bool()> aiming;
    if (g.sights) aiming = [ctx] { return g.sights->Up(ctx); };
    const Vec3 eye = location;
    // Where the game's camera is not at the eye its shots are not aimed from there.
    constexpr double kAtEyeCm = 10.0;
    if (g.fire) g.fire->HoldToView(g.fromEye && Distance(clean.location, eye) < kAtEyeCm, g.clean);
    const bool up = g.headset.Up();
    const bool inside = up && g.headset.Now() && g.eyes->CanStandInside() && heldBy().empty();
    g.lastDrawn = State::Drawn{key, location, rotation, drawnFov, g.clean};
    const view::LeanQuery lean = g.lean ? g.lean->Query(ctx) : view::LeanQuery{};
    if (inside) {
        StandInside(ctx, *g.headset.Now(), location, rotation);
    } else if (up) {
        // The picture hangs in front of the player, who has the head already.
        g.applier->Stand({}, headset::kInsideFlat);
    } else if (early) {
        g.applier->ApplyLast(location, rotation, lean);
        if (!g.saidEarlyDrawn) log::Line("camera: a frame was drawn with the pose computed before UpdateBehavior");
        g.saidEarlyDrawn = true;
    } else {
        g.applier->Compute(key, location, rotation, drawnFov, heldBy, lean, aiming);
    }
    const Mat4 drawn = ToEngine(location, rotation, clean, g.clean);
    if (inside && g.pins) {
        alignas(16) Mat4 lens{};
        g.getProjection(&lens, ctx, camera);
        const vr::View& view = *g.headset.Now();
        if (const std::optional<float> aspect = TwoEyes::HudAspect())
            g.panel = eyes::PanelCamera(g.standing.level, {view.panel[0], view.panel[1], view.panel[2], view.panel[3]}, PlacedFrom(location, rotation).at, vr::FromPanel(view, view.panel),
                                        *aspect, lens.m[0][0], lens.m[1][1]);
        pinned::Clear();
    }
    // Before the camera holds the posed view: a projection reading the camera
    // between the two would lay the pose on it a second time.
    if (g.pins && !inside) {
        if (!SameCamera(drawn, g.clean))
            pinned::Set(g.clean, drawn, nullptr);
        else
            pinned::Clear();
    }
    *world = drawn;
    g.written = world;
    const bool twoEyes = inside || (!up && g.eyes->Wanted());
    std::optional<Vec3> point;
    try {
        point = PlaceAimMarks(ctx, camera, clean, eye, location, rotation, fov, twoEyes, inside);
    } catch (const std::exception& e) {
        StopAimMarks(ctx, e.what());
    }
    // The light lies where a player inside the game looks, and not half as far again.
    TurnLight(ctx, held, *world, inside ? 1.0 : view::LightMultiplier());
    if (twoEyes)
        DrawEyes(ctx, camera, inside, clean, location, rotation, point);
    else
        g.eyes->Flat(ctx);
}

// This frame's pose, computed before the game's scripts run. A script that
// places a marker by projecting a world point from the game's camera (pinned.h)
// does it in its update, before BeginRendering, so with the pose computed there
// each marker trailed the picture by a frame while the head moved. Computed
// here, against the view the last frame was drawn from, the markers, the head
// joints and the sights' lean all get the pose BeginRendering then puts on this
// frame's view (ApplyLast). Two frames differ: one whose update cut the camera
// or changed a gate, which BeginRendering computes again, and one where a wall
// nearer this frame's eye stops the lean shorter, which ApplyLast casts for.
void EarlyPose() {
    const DWORD renderThread = g.renderThread.load(std::memory_order_relaxed);
    if (!renderThread) return;
    if (renderThread != GetCurrentThreadId()) {
        if (!g.saidThreads)
            log::Line("camera: UpdateBehavior runs on thread %lu and BeginRendering on %lu, so each frame's pose is computed at BeginRendering "
                      "and the markers, head joints and sights' lean go a frame behind it",
                      GetCurrentThreadId(), renderThread);
        g.saidThreads = true;
        return;
    }
    g.early = false;
    if (!g.lastDrawn || g.headset.Up()) return;
    void* ctx = rt::Tdb::Get().ThreadContext();
    const State::Drawn& last = *g.lastDrawn;
    ::uht::profile::FirstPersonAnswer firstPersonHeld;
    if (g.firstPerson) firstPersonHeld = ::uht::profile::AskForFirstPerson([ctx] { return g.gate->HeldBy(ctx); });
    bool held = false, asked = false;
    const auto heldBy = [ctx, &held, &asked, &firstPersonHeld] {
        std::string why = g.firstPerson && firstPersonHeld.standsForPose ? firstPersonHeld.held : g.gate->HeldBy(ctx);
        held = !why.empty();
        asked = true;
        return why;
    };
    std::function<bool()> aiming;
    if (g.sights) aiming = [ctx] { return g.sights->Up(ctx); };
    Vec3 location = last.location;
    Rot rotation = last.rotation;
    g.applier->Compute(last.key, location, rotation, last.fov, heldBy, g.lean ? g.lean->Query(ctx) : view::LeanQuery{}, aiming);
    if (g.pins) {
        const Mat4 drawn = ToEngine(location, rotation, ToNeutral(last.clean), last.clean);
        if (!SameCamera(drawn, last.clean))
            pinned::Set(last.clean, drawn, reinterpret_cast<const Mat4*>(last.key));
        else
            pinned::Clear();
    }
    g.earlyAsked = asked;
    g.earlyHeld = held;
    g.early = true;
}

void BeforeUpdate() {
    try {
        EarlyPose();
    } catch (...) {
        g.early = false;
        log::Line("camera: from now each frame's pose is computed at BeginRendering, and the markers, head joints and sights' lean go a frame behind it");
        throw;
    }
}

// A throw takes this hook off for good (AppEntries), so the head and sights
// hooks are told first that no pose is on.
void BeforeRendering() {
    try {
        ReleasedOnThrow(HeldShot(), [] {
            g.headset.Begin(g.eyes->VrOn());
            if (g.headset.Up()) g.eyes->Compose();
            PoseFrame();
        });
    } catch (...) {
        g.applier->NoPose();
        // EarlyPose would go on posing the head, the sights and the markers for a view never posed.
        g.lastDrawn.reset();
        g.early = false;
        if (g.pins) pinned::Clear();
        g.eyes->Drawn();
        void* const ctx = rt::Tdb::Get().ThreadContext();
        g.eyes->Flat(ctx);
        ray_tracing::Hold(false, *g.scene, ctx);  // Flat keeps it while 3D is wanted, and no frame comes here again
        throw;
    }
}

void AfterRendering() {
    g.eyes->Drawn();
    if (g.light) g.light->Restore();
    if (g.firstPerson) g.firstPerson->RestoreLens(rt::Tdb::Get().ThreadContext());
    if (!g.written) return;
    *g.written = g.clean;
    // The game places what the HUD has on the world in its next update, for the panel as it stands now.
    if (g.panel) pinned::Set(g.clean, *g.panel, g.written);
    g.panel.reset();
    g.written = nullptr;
}

// Builds one optional feature. A refusal leaves it off, and the view goes on
// without it. The reason it is off; empty when it was built.
template <class Make>
std::string Build(Make&& make) {
    try {
        make();
        return {};
    } catch (const std::exception& e) {
        return e.what();
    }
}

void Say(const char* name, const std::string& off) {
    if (off.empty())
        feature::On(name);
    else
        feature::Off(name, off);
}

void FindCameraMethods() {
    g.getMainView = reinterpret_cast<Static>(rt::StaticMethodCode("via.SceneManager", "get_MainView", 0));
    g.getPrimaryCamera = reinterpret_cast<Getter>(rt::MethodCode("via.SceneView", "get_PrimaryCamera", 0));
    g.getGameObject = reinterpret_cast<Getter>(rt::MethodCode("via.Component", "get_GameObject", 0));
    g.getTransform = reinterpret_cast<Getter>(rt::MethodCode("via.GameObject", "get_Transform", 0));
    g.getFov = reinterpret_cast<FloatGetter>(rt::MethodCode("via.Camera", "get_FOV", 0, "System.Single"));
    g.getProjection = reinterpret_cast<MatrixGetter>(rt::MethodCode("via.Camera", "get_ProjectionMatrix", 0, "via.mat4"));
}

// The hooks that hand the game's HUD the drawn view for the markers it places
// itself ([markers] through and drawn_view_for).
void InstallMarkerPins(const profile::Markers& markers) {
    // The camera first: hooked without it, the markers would be placed from a camera the game does not project them from.
    if (markers.camera) {
        const std::string cameraOff = Build([&] { pinned::ProjectFrom(*markers.camera, markers.cameraMatrix, *g.scene); });
        if (!cameraOff.empty()) {
            log::Line("%s, so the markers the HUD projects stay where the game's camera puts them", cameraOff.c_str());
            return;
        }
    }
    if (!markers.through.empty()) {
        const std::string pinsOff = Build([&] { pinned::Install(markers.through); });
        g.pins = pinsOff.empty();
        if (!g.pins) log::Line("%s, so the markers the HUD projects stay where the game's camera puts them", pinsOff.c_str());
    }
    if (!markers.drawnViewFor.empty()) {
        const std::string viewsOff = Build([&] { pinned::InstallViews(markers.drawnViewFor, markers.drawnViewGetter); });
        g.pins = g.pins || viewsOff.empty();
        if (!viewsOff.empty()) log::Line("%s, so the markers the HUD places by the camera's view stay where the game's camera puts them", viewsOff.c_str());
    }
}

}  // namespace

#ifdef UHT_DEV_INPUT
void SayEyes() { g.eyes->Say(); }
void SetArmOff(bool off) {
    if (g.arm) g.arm->SetOff(off);
}
#endif

void ToggleFirstPerson() {
    if (g.firstPerson) g.firstPerson->Toggle();
}

void Install(view::Trackers& trackers, const Config& config, const profile::Profile& game) {
    g.scene.emplace();
    FindCameraMethods();
    g.gate.emplace(game.gate, *g.scene);
    g.applier.emplace(trackers.Of(0));
    const std::string lightOff = !game.light ? "no profile names a light that turns with the head"
                                             : Build([&] { g.light.emplace(*game.light, config.light.multiplier, *g.scene); });
    const std::string playerOff = game.player ? Build([&] { g.player.emplace(*game.player, *g.scene); }) : "";
    const auto onPlayer = [&](auto&& make) { return g.player ? Build(make) : "the player: " + playerOff; };
    // The first-person controls place the game's camera at the eye after
    // LateUpdateBehavior, from the head joint before [head] turns it there, so
    // they hook that stage before the head does: a stage hooked later runs its
    // after outside the earlier one.
    const bool controlsFirst = game.firstPerson && game.firstPerson->controls;
    std::string firstPersonOff;
    std::string controlsOff;
    const auto buildFirstPerson = [&] {
        firstPersonOff = onPlayer([&] { g.firstPerson.emplace(*g.player, *game.firstPerson); });
        if (g.firstPerson && game.firstPerson->controls)
            controlsOff = Build([&] { g.controls.emplace(*g.player, *g.firstPerson, *game.firstPerson->controls, *g.scene, &ResolveCamera); });
    };
    if (controlsFirst) buildFirstPerson();
    const std::string headOff = !game.head ? "no profile names the player's neck and head joints"
                                           : onPlayer([&] { g.head.emplace(*g.player, *game.head, *g.applier); });
    const std::string leanOff = !game.collision ? "no profile names the player's collision filter, so a lean can go through walls"
                                                : onPlayer([&] { g.lean.emplace(*game.collision, *g.player); });
    if (game.firstPerson && !controlsFirst) buildFirstPerson();
    const std::string adsOff = !game.ads ? "no profile names the player's sights-up flag"
                                         : onPlayer([&] { g.sights.emplace(*game.ads, *g.player, *g.applier); });
    // The body's turn hooks its stage after the controls and the head, and
    // before the arm (FirstPerson::PrepareBody).
    if (g.firstPerson) {
        const std::string bodyOff = Build([] { g.firstPerson->PrepareBody(); });
        if (!bodyOff.empty())
            log::Line("first person: %s, so nothing turns the body to the view: neither [first_person] turn_body nor the controls while "
                      "the player stands",
                      bodyOff.c_str());
    }
    if (g.light && game.light->arm) {
        const std::string armOff =
            !g.sights ? "the sights: " + adsOff : Build([&] { g.arm.emplace(*g.player, *game.light->arm, *g.sights); });
        if (!armOff.empty()) log::Line("arm: %s, so the hand holding the light is the animation's", armOff.c_str());
    }
    if (game.reticle) {
        const std::string aimOff = Build([&] { g.aim.emplace(*game.reticle, *g.scene); });
        if (!aimOff.empty()) log::Line("aim: %s, so the reticle goes along the clean aim, with no depth", aimOff.c_str());
        if (game.reticle->fire) {
            const profile::Fire& fire = *game.reticle->fire;
            const auto makeFire = [&] { g.fire.emplace(fire, g.player ? &*g.player : nullptr, *g.scene); };
            const std::string fireOff = fire.weapon ? Build(makeFire) : onPlayer(makeFire);
            if (!fireOff.empty()) log::Line("fire: %s, so the reticle follows the game's camera", fireOff.c_str());
            if (!fire.cameraShot.empty() && game.firstPerson) uht::hold::InstallOrMissing("aim", fireOff, [&] { g.fire->HookCameraShots(fire); });
        }
    }
    const bool markersGui = game.markers && !game.markers->gui.empty();
    const std::string hudOff = game.reticle || markersGui ? Build([&] { g.hud.emplace(game.reticle, game.markers, *g.scene); }) : "";
    if (!hudOff.empty() && markersGui) log::Line("hud: %s, so the markers stay where the game draws them", hudOff.c_str());
    if (game.markers) InstallMarkerPins(*game.markers);
    view::SetTrackingEnabled(config.enable_on_startup);
    view::SetWorldSpaceYaw(config.world_space_yaw);
    g.eyes.emplace(*g.scene, g.headset);
    if (game.stereo) {
        const std::string rayTracingOff = Build([&] { ray_tracing::Install(game.stereo->rayTracing, game.stereo->rayTracingUpdate); });
        if (!rayTracingOff.empty()) log::Line("3d: %s, so with the game's ray tracing on, 3D and VR lack the light that bounces off walls", rayTracingOff.c_str());
    }
    rt::AppEntries::Get().Hook({{"BeginRendering", &BeforeRendering, &AfterRendering}});
    log::Line("camera: the head pose goes on the primary camera through BeginRendering");
    const std::string earlyOff = Build([] { rt::AppEntries::Get().Hook({{"UpdateBehavior", &BeforeUpdate, nullptr}}); });
    if (earlyOff.empty())
        log::Line("camera: UpdateBehavior is hooked to compute each frame's pose before the game's scripts place anything by it");
    else
        log::Line("camera: %s, so each frame's pose is computed at BeginRendering and the markers, head joints and sights' lean go a frame behind it",
                  earlyOff.c_str());

    Say("head", headOff);
    if (!game.reticle) {
        feature::Off("crosshair", "no profile names the game's reticle, so it stays where the game draws it");
    } else if (!hudOff.empty()) {
        uht::hold::Missing("crosshair", hudOff);
    } else {
        uht::hold::Installed("crosshair");
    }
    Say("light-follow", lightOff);
    Say("lean-collision", leanOff);
    feature::On("zoom");
    Say("ads", adsOff);
    if (game.firstPerson) Say("first-person", firstPersonOff);
    if (game.firstPerson && firstPersonOff.empty() && !controlsOff.empty())
        log::Line("controls: off, so in first person the view turns with the game's camera: %s", controlsOff.c_str());
}

bool HasFirstPerson() { return g.firstPerson.has_value(); }

}  // namespace uht::re::camera
