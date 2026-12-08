// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <cameraunlock/camera/fov_axis.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"
#include "game_fov.h"
#include "lean.h"
#include "odyssey_math.h"
#include "steady_clock.h"
#include "swoop.h"

namespace uht::aurora::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using odyssey::Add;
using odyssey::AlongHeading;
using odyssey::AxesOf;
using odyssey::Conj;
using odyssey::FromSharedPoint;
using odyssey::FromSharedRot;
using odyssey::kDegToRad;
using odyssey::Mul;
using odyssey::Quat;
using odyssey::Sub;
using odyssey::ToSharedPoint;
using odyssey::ToSharedRot;
using odyssey::Turn;
using odyssey::V3;

// What the last draw of the camera put on it, in the camera's own frame, so
// the HUD's projections and the mouse's picks between draws see the scene as
// it was drawn.
struct Drawn {
    std::uintptr_t camera = 0;
    Quat turn;  // the clean orientation times this is the drawn one
    V3 offset;  // metres along the clean camera's axes
    double atMs = 0;
    // Whether the draw wrote its own lens (first person's, or GameFov's), and that lens.
    bool lens = false;
    double fov = 0, nearPlane = 0;
};

// How far past the near plane the lean's standoff must sit, so an angled wall
// in front of the eye is not cut either (as native/red2/src/view.cpp).
constexpr double kNearPlaneMargin = 1.5;

// A camera not drawn for this long (a menu, a load, a camera let go) projects
// as the game placed it.
constexpr double kDrawnForMs = 250;

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    std::unique_ptr<uht::view::FovOverride> fov;
    std::vector<Drawn> drawn;
    // Above zero inside a draw of any camera: a draw the game runs from
    // inside another is left to the outer one.
    int drawDepth = 0;
    // Above zero while the camera's fields hold a drawn pose (inside a posed
    // draw or a posed read): a read nested in one reads them as they are.
    int posedDepth = 0;
    double lastRadius = 0;
    std::optional<profile::FirstPerson> firstPerson;
    std::atomic<bool> firstPersonOn{false};
    uht::flight::Flight flight;
    bool fromEye = false;
    // Where the eye looked, and at what FOV, in the last frame outside a
    // conversation. A conversation's camera cuts between the speakers, so
    // first person keeps that until it ends.
    std::optional<std::pair<Rot, double>> beforeConversation;
    // Whether the profile's hide_parts may be scaled down on the player's
    // model, so are to be put back, and the last failure to scale one.
    bool partsHidden = false;
    bool partsLoggedHidden = false;
    std::string partsFailure;
    // The body's orientation as the game set it, while the draw shows it
    // turned to the view, and the last failure to turn it.
    std::optional<Quat> bodyBefore;
    bool bodyLoggedTurned = false;
    std::string bodyFailure;
    // Set once the game's own orientation could not be put back: the body is
    // not turned again this session, as each turn would build on the last.
    bool bodyTurnStopped = false;
    // The eyes from the first hide_parts entry, measured while it was not
    // hidden, along the camera's level heading as AlongHeading takes it.
    std::optional<std::array<double, 3>> eyesFromHidden;
    // While first person holds the profile's camera mode, the player's own,
    // put back when first person ends; and the last failure to switch.
    std::optional<int> playersMode;
    std::string modeFailure;
    const char* eyePart = nullptr;
    std::string lastSaid;
    bool loggedFirst = false;
    // Draws in a row while the module had a camera and no draw was of it.
    int unmatched = 0;
};

// Draws in a row of other cameras than the module's before that is logged.
constexpr int kUnmatchedSay = 600;
// Two draws of one clean view this close together are one frame's.
constexpr double kSameFrameMs = 2.0;

State* g = nullptr;

void Say(std::string_view why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", g->lastSaid.c_str());
}

// The lean's standoff: the profile's, or what keeps the whole near plane out
// of a wall the head turns to, whichever is further.
void KeepNearPlaneOut(double nearM, double fovY, double aspect) {
    if (!g->setup.lean.query) return;
    const double nearCm = nearM * kCmPerMetre;
    const double tanV = std::tan(fovY * kDegToRad / 2.0), tanH = tanV * aspect;
    const double radius = std::max({g->setup.collisionRadiusCm, nearCm * kNearPlaneMargin, nearCm * std::sqrt(1 + tanV * tanV + tanH * tanH)});
    if (std::fabs(radius - g->lastRadius) < 0.5) return;
    g->lastRadius = radius;
    lean::SetRadius(radius);
    log::Line("lean: the eye is kept %.1f cm off walls (the profile asks %.1f; the near plane is %.3f m)", radius, g->setup.collisionRadiusCm, nearM);
}

// What holds the pose this frame, "" for nothing. Cut scenes hold it only
// while CutsceneTracking is off. Conversations are held in Draw, and only
// when first person is not at the eyes (owner, 2026-11-08: a player in first
// person stays in it through a conversation).
std::string HeldBy(const game::Play& p) {
    if (!p.client) return "there is no client app (a load)";
    if (!p.module) return "no module is loaded (the main menu or a load)";
    if (p.pause) return "the game is paused (pause flags " + std::to_string(p.pause) + ")";
    if (p.fullScreenPanel) return "a full screen panel is open";
    if (p.deathMenu) return "the death menu is up";
    if (p.cutscene == g->setup.found.client.cutsceneStandard && !uht::config::CutscenesTracked()) return "a cut scene is playing";
    return {};
}

#ifdef UHT_DEV_INPUT
// Which of the camera's draws run, on which cameras, how often, and what the
// client says, logged every few seconds for the rig.
void Probe(int draw, std::uintptr_t camera, const game::Play& play) {
    struct Seen {
        int draw;
        std::uintptr_t camera;
        unsigned calls;
    };
    static double windowMs = 0;
    static std::vector<Seen> seen;
    const double now = NowMs();
    if (!windowMs) windowMs = now;
    auto it = std::find_if(seen.begin(), seen.end(), [&](const Seen& s) { return s.draw == draw && s.camera == camera; });
    if (it == seen.end()) seen.push_back({draw, camera, 1});
    else ++it->calls;
    if (now - windowMs < 5000) return;
    log::Line("probe: %.0f ms; client %d module %p camera %p pause %u full screen %d death %d cut scene %d", now - windowMs, play.client,
              reinterpret_cast<void*>(play.module), reinterpret_cast<void*>(play.camera), play.pause, play.fullScreenPanel, play.deathMenu,
              play.cutscene);
    for (const Seen& s : seen) {
        const std::optional<game::CameraFields> f = game::ReadCamera(g->setup.found.camera, s.camera);
        if (!f) {
            log::Line("probe:   draw %d camera %p: %u calls, unread", s.draw, reinterpret_cast<void*>(s.camera), s.calls);
            continue;
        }
        log::Line("probe:   draw %d camera %p (vtable %p): %u calls, at (%.2f %.2f %.2f) q (%.3f %.3f %.3f %.3f) fov %.2f aspect %.3f near %.3f", s.draw,
                  reinterpret_cast<void*>(s.camera), reinterpret_cast<void*>(game::Read<std::uintptr_t>(s.camera).value_or(0)), s.calls,
                  f->position.x, f->position.y, f->position.z, f->orientation.w, f->orientation.x, f->orientation.y, f->orientation.z, f->fov,
                  f->aspect, f->nearPlane);
    }
    windowMs = now;
    seen.clear();
}
#endif

// The first-person eye: between the player's eyes, offset along the level
// heading the eye looks along. Nothing when it does not read. The eyes are
// under the head a profile hides, so its scale pulls them in to the head's
// pivot: while it is hidden the eye is that pivot plus the eyes' offset from
// it along the heading, as measured the last frame it was shown.
std::optional<V3> Eye(const Quat& looking) {
    const found::Player& player = *g->setup.found.player.value;
    const found::Client& client = g->setup.found.client;
    const V3 forward = AxesOf(looking).forward;
    const char* part = nullptr;
    const char* why = nullptr;
    std::optional<V3> at;
    const std::vector<std::string>& hide = g->firstPerson->hideParts;
    if (g->partsHidden && g->eyesFromHidden) {
        part = "eyes, held where they were from the hidden part";
        const std::optional<V3> anchor = game::PlayerPart(player, client, hide.front().c_str(), why);
        if (anchor) {
            const double from[3] = {(*g->eyesFromHidden)[0], (*g->eyesFromHidden)[1], (*g->eyesFromHidden)[2]};
            at = AlongHeading(*anchor, forward, from);
        }
    } else {
        at = game::PlayerEyes(player, client, part, why);
        const char* anchorWhy = nullptr;
        const std::optional<V3> anchor = at && !hide.empty() && !g->partsHidden ? game::PlayerPart(player, client, hide.front().c_str(), anchorWhy) : std::nullopt;
        if (anchor) {
            const double n = std::sqrt(forward.x * forward.x + forward.y * forward.y);
            const V3 ahead = n > 1e-6 ? V3{forward.x / n, forward.y / n, 0} : V3{0, 1, 0};
            const V3 d = Sub(*at, *anchor);
            // A part scaled back may not have moved yet: eyes still on the pivot are not measured.
            if (d.x * d.x + d.y * d.y + d.z * d.z > 0.01 * 0.01)
                g->eyesFromHidden = std::array<double, 3>{d.x * ahead.y - d.y * ahead.x, d.z, d.x * ahead.x + d.y * ahead.y};
        }
    }
    if (!at) {
        Say(std::string("first person shows the game's camera: ") + why);
        return std::nullopt;
    }
    if (part != g->eyePart) {
        g->eyePart = part;
        log::Line("first person: the eye is at the player model's %s", part);
    }
    const auto& o = g->firstPerson->eyeOffsetM;
    const double offset[3] = {o[0], o[1], o[2]};
    return AlongHeading(*at, forward, offset);
}

// Scales the profile's hide_parts down while the view is at or near the eye,
// every frame there in case the game sets a part's scale back, and up again
// once it leaves, every frame until all are back. Not quite 0, so no matrix
// the game builds from a part becomes singular.
void HideParts(bool hide) {
    const std::vector<std::string>& parts = g->firstPerson->hideParts;
    if (parts.empty() || !g->setup.found.player.value->partScale || (!hide && !g->partsHidden)) return;
    std::string failure, names;
    for (const std::string& part : parts) {
        names += (names.empty() ? "" : ", ") + part;
        const char* why = nullptr;
        if (game::ScalePlayerPart(*g->setup.found.player.value, g->setup.found.client, part.c_str(), hide ? 0.001f : 1.0f, why) || !failure.empty())
            continue;
        failure = "first person cannot " + std::string(hide ? "hide" : "show") + " the player model's " + part + ": " + why;
    }
    if (failure != g->partsFailure) {
        if (!failure.empty()) log::Line("%s", failure.c_str());
        g->partsFailure = failure;
    }
    g->partsHidden = hide || !failure.empty();
    if (failure.empty() && g->partsLoggedHidden != hide) {
        g->partsLoggedHidden = hide;
        log::Line(hide ? "first person: the player model's %s hidden" : "first person: the player model's %s shown again", names.c_str());
    }
}

// The heading of a world direction, radians from +x towards +y.
double HeadingOf(const V3& v) { return std::atan2(v.y, v.x); }

// The heading the body model faces at orientation q: its turn about the
// world's up axis, plus a quarter turn, as the model's front is its own +y.
// Read off rig runs: walking forward in the high camera Geralt faces where he
// walks, and his model's turn was -171 degrees walking at heading -81 and 5
// walking at 95 (run w6); in the over-the-shoulder camera, -43 with him
// facing along the camera's heading 47 (run w3).
double BodyHeading(const Quat& q) { return 2.0 * std::atan2(q.z, q.w) + kPi / 2; }

// With [first_person] face_view, the body model drawn turned about the world's
// up axis to face `viewHeading`, for this draw only: the game's own heading,
// which its movement and animation read, is put back by TurnBodyBack after
// the draw. The legs keep the game's walk; the chest and arms face the view.
void TurnBodyToView(bool turn, double viewHeading) {
    if (!g->firstPerson->faceView || !g->setup.found.player.value->setOrientation || g->bodyTurnStopped) return;
    const found::Player& player = *g->setup.found.player.value;
    const char* why = nullptr;
    std::string failure;
    if (turn) {
        if (const std::optional<Quat> before = game::PlayerOrientation(player, g->setup.found.client, why)) {
            const double half = (viewHeading - BodyHeading(*before)) / 2.0;
            const Quat turned = Mul(Quat{std::cos(half), 0, 0, std::sin(half)}, *before);
            if (game::SetPlayerOrientation(player, g->setup.found.client, turned, why)) g->bodyBefore = *before;
            else failure = std::string("first person cannot turn the body to the view: ") + why;
        } else {
            failure = std::string("first person cannot read the body's orientation: ") + why;
        }
    }
    if (failure != g->bodyFailure) {
        if (!failure.empty()) log::Line("%s", failure.c_str());
        g->bodyFailure = failure;
    }
    if (g->bodyBefore.has_value() != g->bodyLoggedTurned) {
        g->bodyLoggedTurned = g->bodyBefore.has_value();
        log::Line(g->bodyLoggedTurned ? "first person: the body is drawn facing the view" : "first person: the body is drawn as the game turns it");
    }
}

void TurnBodyBack() {
    if (!g->bodyBefore) return;
    const char* why = nullptr;
    if (!game::SetPlayerOrientation(*g->setup.found.player.value, g->setup.found.client, *g->bodyBefore, why)) {
        log::Line("first person: the body's own orientation could not be put back (%s); the body is no longer turned to the view", why);
        g->bodyTurnStopped = true;
    }
    g->bodyBefore.reset();
}

// With [first_person] camera_mode, first person plays in that camera mode,
// switched to through the game's own SwitchCameraMode: there the mouse alone
// turns the camera, at the game's sensitivity and invert setting, and the
// movement keys strafe and walk back, where the other modes swing the camera
// round behind a walking player. A mode the player picks while first person
// is on is kept for when it ends, and the profile's is switched back to.
void KeepCameraMode(bool on) {
    const std::optional<int> want = g->firstPerson->cameraMode;
    const found::Part<found::CameraMode>& found = g->setup.found.cameraMode;
    if (!want || !found.value) return;
    const std::optional<int> now = game::CameraMode(*found.value);
    std::string failure;
    const char* why = nullptr;
    if (!now) {
        failure = "first person cannot read the camera mode";
    } else if (on && *now != *want) {
        const bool first = !g->playersMode;
        if (game::SwitchCameraMode(*found.value, g->setup.found.client, *want, why)) {
            g->playersMode = *now;
            if (first) log::Line("first person: the camera mode is %d, whose mouse turns the view; the player's %d comes back when first person ends", *want, *now);
            else log::Line("first person: the player picked camera mode %d, which comes back when first person ends", *now);
        } else {
            failure = std::string("first person cannot switch the camera mode: ") + why;
        }
    } else if (!on && g->playersMode) {
        const int back = *g->playersMode;
        if (*now == back || game::SwitchCameraMode(*found.value, g->setup.found.client, back, why)) {
            g->playersMode.reset();
            log::Line("first person: the player's camera mode %d is back", back);
        } else {
            failure = std::string("first person cannot put the player's camera mode back: ") + why;
        }
    }
    if (failure != g->modeFailure) {
        if (!failure.empty()) log::Line("%s", failure.c_str());
        g->modeFailure = failure;
    }
}

// Where this frame is drawn from before the head pose: the eye while first
// person is on and nothing holds the view, the camera flying between the
// game's camera and the eye for a while after the player switches it, else
// the game's camera, which a gate cuts back to at once. From the eye the view
// looks where the game camera looks, its pitch kept (the over-the-shoulder
// camera's mouse look up and down), without its roll, and through a
// conversation where it looked, at its FOV, as the conversation began.
// `fovY` comes back the one to draw with.
uht::view::DrawnFov FirstPersonFrame(bool on, bool held, bool conversation, Vec3& location, Rot& rotation, double& fovY) {
    using View = uht::flight::Flight::View;
    View view = View::Held;
    Vec3 eye{};
    Rot unrolled{rotation.pitch, rotation.yaw, 0};
    double eyeFov = g->firstPerson->fov > 0 ? g->firstPerson->fov : fovY;
    if (!conversation) g->beforeConversation = std::make_pair(unrolled, eyeFov);
    else if (g->beforeConversation) std::tie(unrolled, eyeFov) = *g->beforeConversation;
    if (!held) {
        if (!on) view = View::SwitchedOff;
        else if (const std::optional<V3> at = Eye(FromSharedRot(unrolled))) {
            eye = ToSharedPoint(*at);
            view = View::Drawn;
        }
    }
    const auto was = g->flight.Going();
    uht::flight::Flown flown;
    const bool flying = g->flight.Step(NowMs(), view, {location, rotation, fovY}, {eye, unrolled, eyeFov}, flown);
    if (g->flight.Going() != was && g->flight.Going() != uht::flight::Flight::Way::None)
        log::Line(g->flight.Going() == uht::flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                                    : "first person: the camera flies out to the game's");
    const bool drawn = !flying && view == View::Drawn;
    if (flying) {
        location = flown.location;
        rotation = flown.rotation;
        fovY = flown.fov;
    } else if (drawn) {
        location = eye;
        rotation = unrolled;
        fovY = eyeFov;
    }
    // From halfway in, so the head is gone before the camera reaches it.
    HideParts(drawn || (flying && g->flight.At() > 0.5));
    TurnBodyToView(drawn || (flying && g->flight.At() > 0.5), HeadingOf(AxesOf(FromSharedRot(unrolled)).forward));
    if (drawn != g->fromEye && !flying) {
        g->fromEye = drawn;
        log::Line(drawn ? "first person: the view is from the player's eyes" : "first person: the game's own view");
    }
    if (g->firstPerson->fov > 0 && flying) return uht::view::DrawnFov::Flown(fovY, g->flight.Share());
    if (g->firstPerson->fov > 0 && drawn) return uht::view::DrawnFov::FirstPerson(fovY);
    return fovY;
}

std::vector<Drawn>::iterator DrawnOf(std::uintptr_t camera) {
    return std::find_if(g->drawn.begin(), g->drawn.end(), [camera](const Drawn& d) { return d.camera == camera; });
}

void Forget(std::uintptr_t camera) {
    const auto it = DrawnOf(camera);
    if (it != g->drawn.end()) g->drawn.erase(it);
}

bool SamePose(const game::CameraFields& a, const game::CameraFields& b) {
    return a.position.x == b.position.x && a.position.y == b.position.y && a.position.z == b.position.z && a.orientation.w == b.orientation.w &&
           a.orientation.x == b.orientation.x && a.orientation.y == b.orientation.y && a.orientation.z == b.orientation.z;
}

bool SameLens(const game::CameraFields& a, const game::CameraFields& b) { return a.fov == b.fov && a.nearPlane == b.nearPlane; }

// One of the camera's draws, `call` running the game's own. Only the camera
// the module plays through is posed.
template <class Call>
auto Draw(int draw, void* cameraPtr, Call call) {
    if (g->drawDepth > 0) return call();
    ++g->drawDepth;
    struct Leave {
        ~Leave() { --g->drawDepth; }
    } leave;
    const std::uintptr_t camera = reinterpret_cast<std::uintptr_t>(cameraPtr);
    const found::Camera& fc = g->setup.found.camera;
    const game::Play play = game::ReadPlay(g->setup.found.client);
#ifdef UHT_DEV_INPUT
    Probe(draw, camera, play);
#else
    (void)draw;
#endif
    // The module hands its camera to Lua as a CAurCamera through its GetCamera
    // wrapper, and the camera's Lua members call the vtable at that pointer,
    // so the draws see the same pointer.
    if (!play.camera) return call();
    if (play.camera != camera) {
        if (++g->unmatched == kUnmatchedSay)
            Say("the module has a camera, and none of the last " + std::to_string(kUnmatchedSay) + " draws was of it; nothing is posed");
        return call();
    }
    g->unmatched = 0;
    const std::optional<game::CameraFields> clean = game::ReadCamera(fc, camera);
    if (!clean || clean->fov <= 1 || clean->fov >= 179 || clean->aspect <= 0) {
        Say(!clean ? "the module's camera did not read; its draw is left as it is" : "the module's camera has no usable FOV or aspect; its draw is left as it is");
        Forget(camera);
        return call();
    }
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first draw of the module's camera at (%.2f %.2f %.2f) m, fov %.1f high, aspect %.3f, near %.3f m", clean->position.x,
                  clean->position.y, clean->position.z, clean->fov, clean->aspect, clean->nearPlane);
    }
    const std::uintptr_t scene = game::Read<std::uintptr_t>(camera + fc.scene).value_or(0);
    const bool sceneReads = game::Read<std::uintptr_t>(scene).has_value();
    const std::string held = HeldBy(play);
    // First person and the un-zoomed reference are held by the same gates, and
    // by cut scenes whatever CutsceneTracking says: their camera is the game's.
    // A conversation keeps first person at the eyes.
    const bool heldWithScenes = !held.empty() || play.cutscene == g->setup.found.client.cutsceneStandard;
    const bool conversation = play.cutscene != g->setup.found.client.cutsceneNone && play.cutscene != g->setup.found.client.cutsceneStandard;
    Vec3 location = ToSharedPoint(clean->position);
    Rot rotation = ToSharedRot(clean->orientation);
    double fovY = clean->fov;
    uht::view::DrawnFov drawn = fovY;
    // The body turned to the view is put back after the draw, however it returns.
    struct BodyBack {
        ~BodyBack() { TurnBodyBack(); }
    } bodyBack;
    // Never under a menu, a cut scene or a conversation, whose camera is the game's.
    const bool firstPersonOn = g->firstPersonOn.load();
    if (g->firstPerson && !heldWithScenes && !conversation) KeepCameraMode(firstPersonOn);
    if (g->firstPerson) drawn = FirstPersonFrame(firstPersonOn, heldWithScenes, conversation, location, rotation, fovY);
    const bool flying = g->firstPerson && g->flight.Going() != uht::flight::Flight::Way::None;
    const bool moved = g->firstPerson && (g->fromEye || flying);
    const double nearM = moved ? std::min(clean->nearPlane, g->firstPerson->nearClipM) : clean->nearPlane;
    // Outside first person a conversation's camera cuts between the speakers,
    // and is the game's, not the player's.
    std::string poseHeld = held;
    if (poseHeld.empty() && conversation && !moved && !uht::config::CutscenesTracked())
        poseHeld = "a conversation is playing (cut scene type " + std::to_string(play.cutscene) + ")";
    drawn.deg = ::cameraunlock::camera::fov::FromVertical(fovY, ::cameraunlock::camera::FovAxis::Horizontal, clean->aspect);
    // GameFov. The camera's FOV is vertical degrees: the draw scales its
    // tangent of half of it by the aspect for the frustum's sides. The applier is handed the game's own FOV, so zoom
    // compensation is the same at any GameFov; the camera is drawn at the
    // rescaled one. A first person at the profile's FOV makes that the
    // un-zoomed FOV GameFov replaces.
    g->fov->SetOwn(drawn.whose == uht::view::DrawnFov::Whose::GameCamera ? 0.0 : g->firstPerson->fov,
                   drawn.whose == uht::view::DrawnFov::Whose::FirstPerson ? 1.0 : drawn.share);
    // A long conversation at another FOV would otherwise become the un-zoomed reference.
    const double drawFovY = g->fov->Draw(fovY, flying || heldWithScenes || conversation, ::cameraunlock::camera::FovAxis::Vertical, clean->aspect);
    const bool lens = moved || drawFovY != clean->fov;
    lean::SetScene(sceneReads ? scene : 0);
    KeepNearPlaneOut(nearM, drawFovY, clean->aspect);
    if (!g->applier->Replay(camera, g->applier->MsSinceComputed() < kSameFrameMs, location, rotation))
        g->applier->Compute(camera, location, rotation, drawn, [&poseHeld] { return poseHeld; }, g->setup.lean);
    pose::HeadPose head;
    if (!g->applier->Last(head) && !lens) {
        Forget(camera);
        return call();
    }
    const V3 position = FromSharedPoint(location);
    const Quat orientation = FromSharedRot(rotation);
    const Quat back = Conj(clean->orientation);
    const Drawn d{camera, Mul(back, orientation), Turn(back, Sub(position, clean->position)), NowMs(), lens, drawFovY, nearM};
    if (const auto it = DrawnOf(camera); it != g->drawn.end()) *it = d;
    else g->drawn.push_back(d);
    game::WritePose(fc, camera, position, orientation);
    if (lens) game::WriteLens(fc, camera, drawFovY, nearM);
    const std::optional<game::CameraFields> posed = game::ReadCamera(fc, camera);
    ++g->posedDepth;
    const auto result = call();
    --g->posedDepth;
    // What a draw sets on the camera and leaves there is kept. One of the
    // camera's draws moves the position and puts the pose back before it
    // returns, which reads here as unchanged.
    const std::optional<game::CameraFields> after = game::ReadCamera(fc, camera);
    const bool keepPose = posed && after && !SamePose(*posed, *after);
    const bool keepLens = lens && posed && after && !SameLens(*posed, *after);
    if (keepPose || keepLens) Say("a draw of the camera left its own pose or lens on it, which is kept");
    if (!keepPose) game::WritePose(fc, camera, clean->position, clean->orientation);
    if (lens && !keepLens) game::WriteLens(fc, camera, clean->fov, clean->nearPlane);
    return result;
}

// `call` with the camera posed as its last draw was, so a point projects to
// where the scene drew it and a screen point picks what was drawn under it.
template <class Call>
auto AsDrawn(void* cameraPtr, Call call) {
    const std::uintptr_t camera = reinterpret_cast<std::uintptr_t>(cameraPtr);
    const auto it = DrawnOf(camera);
    if (g->posedDepth > 0 || it == g->drawn.end() || NowMs() - it->atMs > kDrawnForMs) return call();
    const found::Camera& fc = g->setup.found.camera;
    const std::optional<game::CameraFields> clean = game::ReadCamera(fc, camera);
    if (!clean) return call();
    game::WritePose(fc, camera, Add(clean->position, Turn(clean->orientation, it->offset)), Mul(clean->orientation, it->turn));
    if (it->lens) game::WriteLens(fc, camera, it->fov, it->nearPlane);
    ++g->posedDepth;
    const auto result = call();
    --g->posedDepth;
    game::WritePose(fc, camera, clean->position, clean->orientation);
    if (it->lens) game::WriteLens(fc, camera, clean->fov, clean->nearPlane);
    return result;
}

// The camera's members are thiscall with `args` dwords on the stack, and
// return in eax (and edx). A __fastcall with the same dwords after ecx and
// edx takes them as they come and pops them as they do, so one detour per
// member and count passes everything through untouched.
constexpr int kMaxMembers = 8;
constexpr std::size_t kMaxArgs = 8;
using Result = std::uint64_t;
template <std::size_t>
using Dword = std::uint32_t;

void* g_drawOriginal[kMaxMembers] = {};
void* g_readOriginal[kMaxMembers] = {};

template <bool IsDraw, int Index, class Seq>
struct Thunk;

template <bool IsDraw, int Index, std::size_t... I>
struct Thunk<IsDraw, Index, std::index_sequence<I...>> {
    using Fn = Result(__fastcall*)(void*, void*, Dword<I>...);
    static Result __fastcall Run(void* self, void* edx, Dword<I>... a) {
        const auto call = [&] { return reinterpret_cast<Fn>(IsDraw ? g_drawOriginal[Index] : g_readOriginal[Index])(self, edx, a...); };
        if constexpr (IsDraw) return Draw(Index, self, call);
        else return AsDrawn(self, call);
    }
};

template <bool IsDraw, int Index, std::size_t... N>
void* ThunkWithArgs(std::size_t args, std::index_sequence<N...>) {
    static void* const table[] = {reinterpret_cast<void*>(&Thunk<IsDraw, Index, std::make_index_sequence<N>>::Run)...};
    return table[args];
}

template <bool IsDraw, int Index>
void* ThunkOf(std::size_t args) {
    return ThunkWithArgs<IsDraw, Index>(args, std::make_index_sequence<kMaxArgs + 1>{});
}

template <bool IsDraw, std::size_t... Index>
void* ThunkAt(std::size_t index, std::size_t args, std::index_sequence<Index...>) {
    static void* (*const table[])(std::size_t) = {&ThunkOf<IsDraw, static_cast<int>(Index)>...};
    return table[index](args);
}

template <bool IsDraw>
void HookAll(const std::vector<found::Member>& members, void** originals, const char* what, std::vector<std::uintptr_t>& hooked) {
    if (members.size() > static_cast<std::size_t>(kMaxMembers))
        throw std::runtime_error(std::to_string(members.size()) + " " + what + " found, more than the backend wraps");
    for (std::size_t i = 0; i < members.size(); ++i) {
        const found::Member& m = members[i];
        if (m.args < 0 || static_cast<std::size_t>(m.args) > kMaxArgs)
            throw std::runtime_error(std::string(what) + " at " + std::to_string(m.at) + " takes " + std::to_string(m.args) + " arguments, more than the backend wraps");
        if (std::find(hooked.begin(), hooked.end(), m.at) != hooked.end())
            throw std::runtime_error(std::string(what) + " at " + std::to_string(m.at) + " is already hooked as another of the camera's members");
        void* detour = ThunkAt<IsDraw>(i, static_cast<std::size_t>(m.args), std::make_index_sequence<kMaxMembers>{});
        hooks::InstallHookOrThrow(m.at, detour, &originals[i], what);
        hooked.push_back(m.at);
        log::Line("view: hooked %s at %p (%d arguments)", what, reinterpret_cast<void*>(m.at), m.args);
    }
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->firstPerson = profile.firstPerson;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->fov = std::make_unique<uht::view::FovOverride>("the view", profile.keepGameFov);
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    // All or none: a camera posed by some of its members and not others
    // would put the head into what the game reads.
    std::vector<std::uintptr_t> hooked;
    try {
        HookAll<true>(setup.found.camera.draws, g_drawOriginal, "a draw of the camera", hooked);
        HookAll<false>(setup.found.camera.reads, g_readOriginal, "a read of the camera's pose", hooked);
    } catch (...) {
        for (const std::uintptr_t at : hooked) hooks::HookManager::Instance().RemoveHook(reinterpret_cast<void*>(at));
        throw;
    }
}

void ToggleFirstPerson() {
    if (!g || !g->firstPerson) return;
    // The hotkey thread is the only writer.
    g->firstPersonOn.store(!g->firstPersonOn.load());
}

}  // namespace uht::aurora::view
