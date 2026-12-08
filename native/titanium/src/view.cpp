// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "config.h"
#include "game.h"
#include "game_fov.h"
#include "chase.h"
#include "headhide.h"
#include "strafe.h"
#include "swoop.h"
#include "titanium_math.h"

namespace uht::titanium::view {
namespace {

namespace log = ::cameraunlock::logging;

// thiscall(viewport handle, camera, cull camera or null, flag, a float), ret 10h.
using HandoverFn = std::uintptr_t(__fastcall*)(void* self, void* edx, std::uintptr_t camera, std::uintptr_t cull, std::uint32_t flag,
                                               std::uint32_t value);

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    std::unique_ptr<uht::view::FovOverride> fov;
    HandoverFn handover = nullptr;
    std::string lastSaid;
    bool loggedFirst = false;
    SRWLOCK drawnLock = SRWLOCK_INIT;
    Drawn drawn;
    std::optional<profile::FirstPerson> firstPerson;
    std::string noJoint;
    std::atomic<bool> firstPersonOn{false};
    uht::flight::Flight flight;
    bool fromEye = false;
};

State* g = nullptr;

void Publish(const Drawn& d) {
    AcquireSRWLockExclusive(&g->drawnLock);
    g->drawn = d;
    ReleaseSRWLockExclusive(&g->drawnLock);
}

// A line when what is said changes, compared in its two parts so that
// nothing is built while it stays the same.
void Say(std::string_view what, std::string_view why = {}) {
    const std::string& last = g->lastSaid;
    if (last.size() == what.size() + why.size() && last.compare(0, what.size(), what) == 0 && last.compare(what.size(), why.size(), why) == 0)
        return;
    g->lastSaid.assign(what).append(why);
    log::Line("view: %s", g->lastSaid.c_str());
}

bool Bit(std::uint32_t flags, int bit) { return bit >= 0 && (flags >> bit) & 1; }

// What holds the pose this frame whatever CutsceneTracking says, "" for
// nothing. A menu, the pause screen, the map, a movie or a load is a game
// state pushed over the game's own (proto::InGameState); the player's death is
// the game's own go_IsDead. `cinematic` is set when the NIS state is running.
std::string HeldOutOfPlay(bool& cinematic) {
    const found::Found& f = g->setup.found;
    if (!f.states.value) return "the game's states were not found, so a menu cannot be told from play: " + f.states.why;
    const std::optional<game::Running> running = game::RunningStates(*f.states.value);
    if (!running) return "the game's running states do not read";
    if (running->count == 0) return "no game state is running";
    const std::uint32_t* end = running->ids + running->count;
    cinematic = std::find(running->ids, end, f.states.value->nis) != end;
    if (running->topVtable != game::At(f.states.value->inGame) && end[-1] != f.states.value->nis)
        return game::ClassOf(running->topVtable) + " is over the game (a menu, the map, a movie or a load)";
    if (!f.player.value) return "the player's script functions were not found, so the player's death cannot be told: " + f.player.why;
    if (game::LocalPlayerDead(*f.player.value)) return "the player is dead";
    return {};
}

// What holds the pose in play that CutsceneTracking lets through, "" for
// nothing: an in-engine cinematic (the NIS state), or a camera the camera
// manager runs in place of the player's (dramatic, scripted or framed).
std::string HeldByCutscene(bool cinematic) {
    const found::Found& f = g->setup.found;
    if (cinematic) return "an in-engine cinematic (the NIS state) is running";
    if (!f.cameras.value) return "the camera manager was not found, so a cutscene camera cannot be told from the player's: " + f.cameras.why;
    const found::CameraManager& m = *f.cameras.value;
    const std::optional<std::uint32_t> flags = game::CameraFlags(m);
    if (!flags) return "the camera manager does not read";
    if (!Bit(*flags, m.game) || Bit(*flags, m.dramatic) || Bit(*flags, m.scripted) || Bit(*flags, m.framer)) {
        char text[96];
        std::snprintf(text, sizeof text, "a camera other than the player's is active (camera manager bits 0x%X)", *flags);
        return text;
    }
    return {};
}

#ifdef UHT_DEV_INPUT
std::string HeldBy(bool cutscenesLifted) {
    bool cinematic = false;
    std::string held = HeldOutOfPlay(cinematic);
    if (!held.empty() || cutscenesLifted) return held;
    return HeldByCutscene(cinematic);
}

// What the hand-over is given and the camera manager's bits, every few
// seconds, for the rig.
void Probe(void* self, std::uintptr_t camera, std::uintptr_t cull, const game::CameraFields& f) {
    static ULONGLONG at = 0;
    static unsigned calls = 0;
    ++calls;
    const ULONGLONG now = GetTickCount64();
    if (now - at < 2000) return;
    const std::uint32_t flags = g->setup.found.cameras.value ? game::CameraFlags(*g->setup.found.cameras.value).value_or(0xFFFFFFFF) : 0xFFFFFFFF;
    log::Line("probe: %u hand-overs; handle %p camera %p cull %p flags 0x%X manager %p eye (%.3f %.3f %.3f) right (%.3f %.3f %.3f) up (%.3f %.3f %.3f) "
              "ahead (%.3f %.3f %.3f) hfov %.2f near %.3f",
              calls, self, reinterpret_cast<void*>(camera), reinterpret_cast<void*>(cull), flags,
              reinterpret_cast<void*>(g->setup.found.cameras.value ? game::Read<std::uintptr_t>(game::At(g->setup.found.cameras.value->global)).value_or(0) : 0),
              f.frame.eye.x, f.frame.eye.y, f.frame.eye.z, f.frame.right.x, f.frame.right.y, f.frame.right.z, f.frame.up.x, f.frame.up.y,
              f.frame.up.z, f.frame.ahead.x, f.frame.ahead.y, f.frame.ahead.z, f.hfovDeg, f.nearM);
    game::Matrices m;
    if (game::ReadMatrices(g->setup.found.camera, camera, m)) {
        float rebuilt[16];
        ToView(f.frame, rebuilt);
        double worst = 0;
        for (int i = 0; i < 16; ++i) worst = (std::max)(worst, std::fabs(double(rebuilt[i]) - m.view[i]));
        log::Line("probe:   the game's view and the one rebuilt from its world matrix differ by at most %.5f", worst);
    }
    if (g->setup.found.states.value) {
        if (const std::optional<game::Running> r = game::RunningStates(*g->setup.found.states.value)) {
            std::string ids;
            for (std::size_t i = 0; i < r->count; ++i) ids += " " + std::to_string(r->ids[i]);
            log::Line("probe:   running states%s, %s on top; held by: %s", ids.c_str(), game::ClassOf(r->topVtable).c_str(),
                      HeldBy(config::CutscenesTracked()).c_str());
        }
    }
    const bool inGame = g->setup.found.states.value && [] {
        const std::optional<game::Running> r = game::RunningStates(*g->setup.found.states.value);
        return r && r->topVtable == game::At(g->setup.found.states.value->inGame);
    }();
    if (g->firstPerson && inGame) {
        const game::Player p = game::LocalPlayer(*g->setup.found.player.value, g->firstPerson->joint.c_str());
        const V3 j = p.joint.value_or(V3{});
        log::Line("probe:   player %d, in a vehicle %d, dead %d, %s joint %s (%.3f %.3f %.3f), %.3f m from the camera; first person %s", p.exists,
                  p.inVehicle, p.dead, g->firstPerson->joint.c_str(), p.joint ? "at" : "unread", j.x, j.y, j.z, Length(j - f.frame.eye),
                  g->firstPersonOn.load() ? "on" : "off");
    }
    at = now;
    calls = 0;
}
#endif

double NowMs() { return static_cast<double>(uht::view::SteadyNowUs()) / 1000.0; }

// Whether the aim is up: the camera's FOV narrowed below the reference zoom
// compensation keeps (the FOV drawn at longest), its half tangent under this
// fraction of the reference's, the threshold the Asobo backend reads A
// Plague Tale's sling by (native/asobo/src/view.cpp SlingUp). The engine
// narrows the view by its own camera tunables (SmartCameraTunable's FOV and
// AdjustingZoom, engine::camera::Camera's HFOVDegrees, the module's own
// reflected names); whether Prototype 2's
// free aim narrows it that far was not seen in a run (2026-11-17), and a
// narrowing that does not reach it reads as the hip. A scripted framing that
// narrows as far reads as aiming too.
constexpr double kAimTangentFraction = 0.85;
// The share of the swoop past which the camera is close enough to the eye
// that the head is hidden: the last tenth of the way in, the first tenth out.
// Nearer, the camera passes through the hood; further, a headless Heller
// would be in view.
constexpr double kHeadHiddenShare = 0.9;
bool Aiming(double hfovDeg) {
    const double base = g->applier->ZoomBase();
    return base > 0 && std::tan(hfovDeg * kPi / 360) < kAimTangentFraction * std::tan(base * kPi / 360);
}

// `deg` through a lens widened as `gameDeg` was to `drawnDeg`: the tangents
// keep their ratio.
double WidenedAlike(double deg, double gameDeg, double drawnDeg) {
    return std::atan(std::tan(deg * kPi / 360) * std::tan(drawnDeg * kPi / 360) / std::tan(gameDeg * kPi / 360)) * 360 / kPi;
}

// The first-person eye: the player's joint the profile names, offset along
// the game camera's level heading (shared frame: X ahead, Y right, Z up, in
// cm). `why` says what holds first person off when there is none.
std::optional<Vec3> Eye(const Rot& game, std::string_view& why) {
    const game::Player p = game::LocalPlayer(*g->setup.found.player.value, g->firstPerson->joint.c_str());
    if (!p.exists) {
        why = "there is no local player";
        return std::nullopt;
    }
    if (p.inVehicle) {
        why = "the player is in a vehicle";
        return std::nullopt;
    }
    if (p.dead) {
        why = "the player is dead";
        return std::nullopt;
    }
    if (!p.joint) {
        why = g->noJoint;
        return std::nullopt;
    }
    const Vec3 joint = ToSharedPoint(*p.joint);
    const double yaw = game.yaw * kPi / 180.0;
    const auto& o = g->firstPerson->eyeOffsetM;
    const double ahead = o[2] * kCmPerMetre, right = o[0] * kCmPerMetre;
    return Vec3{joint.x + std::cos(yaw) * ahead - std::sin(yaw) * right, joint.y + std::sin(yaw) * ahead + std::cos(yaw) * right,
                joint.z + o[1] * kCmPerMetre};
}

// Where this frame is drawn from before the head pose: the eye while first
// person is on and nothing holds it, the camera flying between the game's
// camera and the eye for a while after the player switches it, else the
// game's camera, which anything else cuts back to at once. From the eye the
// view looks where the game's camera looks, with no roll. The game's FOV is
// kept at both ends.
void FirstPersonFrame(const std::string& held, double fovDeg, Vec3& location, Rot& rotation) {
    using View = uht::flight::Flight::View;
    View view = View::Held;
    std::string_view eyeWhy;
    Vec3 eye{};
    if (!g->firstPersonOn.load()) {
        if (held.empty()) view = View::SwitchedOff;
    } else if (held.empty()) {
        if (const std::optional<Vec3> at = Eye(rotation, eyeWhy)) {
            eye = *at;
            view = View::Drawn;
        }
    }
    const std::string_view why = held.empty() ? eyeWhy : std::string_view(held);
    if (g->firstPersonOn.load() && !why.empty()) Say("first person shows the game's camera: ", why);
    const Rot looking{rotation.pitch, rotation.yaw, 0};
    const auto was = g->flight.Going();
    uht::flight::Flown flown;
    const bool flying = g->flight.Step(NowMs(), view, {location, rotation, fovDeg}, {eye, looking, fovDeg}, flown);
    if (g->flight.Going() != was && g->flight.Going() != uht::flight::Flight::Way::None)
        log::Line(g->flight.Going() == uht::flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                                    : "first person: the camera flies out to the game's");
    const bool drawn = !flying && view == View::Drawn;
    if (flying) {
        location = flown.location;
        rotation = flown.rotation;
    } else if (drawn) {
        location = eye;
        rotation = looking;
    }
    if (drawn != g->fromEye && !flying) {
        g->fromEye = drawn;
        log::Line(drawn ? "first person: the view is from the player's eyes" : "first person: the game's own view");
    }
    strafe::Hold(g->fromEye);
    chase::Hold(g->fromEye);
    headhide::Hide(flying ? g->flight.Share() >= kHeadHiddenShare : g->fromEye);
}

// A frame the game draws from its own camera holds nothing of first person:
// the chase camera, the strafe and the head go back to the game's.
void LetGoOfThePlayer() {
    strafe::Hold(false);
    chase::Hold(false);
    headhide::Hide(false);
}

std::uintptr_t __fastcall Handover(void* self, void* edx, std::uintptr_t camera, std::uintptr_t cull, std::uint32_t flag, std::uint32_t value) {
    const found::Camera& fc = g->setup.found.camera;
    const std::optional<game::CameraFields> clean = game::ReadCamera(fc, camera);
    if (!clean) {
        Say("the camera handed to the viewport did not read as a camera; it is drawn as the game placed it");
        Publish({});
        LetGoOfThePlayer();
        return g->handover(self, edx, camera, cull, flag, value);
    }
    Drawn drawn;
    drawn.camera = camera;
    drawn.clean = clean->frame;
    drawn.cleanLens = drawn.drawnLens = {clean->tanAcross, clean->tanDown};
    Publish(drawn);
    if (cull == camera) cull = 0;
    std::optional<game::CameraFields> cullClean;
    if (cull) {
        cullClean = game::ReadCamera(fc, cull);
        if (!cullClean) {
            Say("the cull camera handed to the viewport did not read as a camera; nothing is posed");
            LetGoOfThePlayer();
            return g->handover(self, edx, camera, cull, flag, value);
        }
    }
#ifdef UHT_DEV_INPUT
    Probe(self, camera, cull, *clean);
#endif
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first hand-over at (%.2f %.2f %.2f) m, hfov %.1f, near %.3f m", clean->frame.eye.x, clean->frame.eye.y, clean->frame.eye.z,
                  clean->hfovDeg, clean->nearM);
    }
    Vec3 location;
    Rot rotation;
    ToShared(clean->frame, location, rotation);
    // First person is held through a cinematic whatever CutsceneTracking
    // says: its eye would replace the cinematic's camera. A cinematic's FOV
    // is kept out of GameFov's reference the same way.
    bool cinematic = false;
    std::string heldAlways = HeldOutOfPlay(cinematic);
    const bool outOfPlay = !heldAlways.empty();
    if (!outOfPlay) heldAlways = HeldByCutscene(cinematic);
    if (g->firstPerson) FirstPersonFrame(heldAlways, clean->hfovDeg, location, rotation);
    const bool moved = g->firstPerson && (g->fromEye || g->flight.Going() != uht::flight::Flight::Way::None);
    const std::string held = config::CutscenesTracked() && !outOfPlay ? std::string() : heldAlways;
    const bool aiming = Aiming(clean->hfovDeg);
    g->applier->Compute(camera, location, rotation, clean->hfovDeg, [&held] { return held; }, uht::view::LeanQuery{}, [aiming] { return aiming; });
    // An orthographic camera's lens is a width, not an angle, so GameFov leaves it alone.
    const double drawnFov =
        clean->ortho ? clean->hfovDeg : g->fov->Draw(clean->hfovDeg, aiming || !heldAlways.empty(), ::cameraunlock::camera::FovAxis::Horizontal, clean->aspect);
    const bool widened = drawnFov != clean->hfovDeg;
    pose::HeadPose head;
    const bool posedNow = g->applier->Last(head) || moved;
    if (!posedNow && !widened) return g->handover(self, edx, camera, cull, flag, value);
    game::Matrices saved{}, savedCull{};
    game::Lens lens{}, cullLens{};
    if (!game::ReadMatrices(fc, camera, saved) || (cull && !game::ReadMatrices(fc, cull, savedCull)) || !game::ReadLens(fc, camera, lens) ||
        (cull && !game::ReadLens(fc, cull, cullLens))) {
        Say("the camera's matrices or lens did not read; it is drawn as the game placed it");
        LetGoOfThePlayer();
        return g->handover(self, edx, camera, cull, flag, value);
    }
    if (posedNow) {
        const Frame posed = FromShared(location, rotation);
        drawn.posed = posed;
        game::WriteFrame(fc, camera, posed);
        if (cull) game::WriteFrame(fc, cull, MovedAlike(clean->frame, posed, cullClean->frame));
    } else {
        drawn.posed = clean->frame;
    }
    if (widened) {
        game::SetFov(fc, camera, drawnFov);
        if (cull) game::SetFov(fc, cull, WidenedAlike(cullClean->hfovDeg, clean->hfovDeg, drawnFov));
        drawn.drawnLens = {game::Read<float>(camera + fc.tanAcross).value_or(0), game::Read<float>(camera + fc.tanDown).value_or(0)};
    }
    drawn.isPosed = true;
    Publish(drawn);
    if (moved && g->firstPerson->nearClipM > 0) game::WriteNear(fc, camera, static_cast<float>(g->firstPerson->nearClipM));
    const std::uintptr_t result = g->handover(self, edx, camera, cull, flag, value);
    game::WriteMatrices(fc, camera, saved);
    if (cull) game::WriteMatrices(fc, cull, savedCull);
    // The lens holds the near plane too, so this also puts back first person's.
    game::WriteLens(fc, camera, lens);
    if (cull) game::WriteLens(fc, cull, cullLens);
    return result;
}

}  // namespace

Drawn LastDrawn() {
    AcquireSRWLockShared(&g->drawnLock);
    const Drawn d = g->drawn;
    ReleaseSRWLockShared(&g->drawnLock);
    return d;
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    if (profile.firstPerson && setup.found.player.value) {
        g->firstPerson = profile.firstPerson;
        g->noJoint = "the player's skeleton has no " + g->firstPerson->joint + " joint, or it did not read as a point";
    }
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetZoomReferenceCountsAiming(true);
    g->fov = std::make_unique<uht::view::FovOverride>("the view", profile.keepGameFov);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    cameraunlock::hooks::InstallHookOrThrow(game::At(setup.found.handover.function), reinterpret_cast<void*>(&Handover), reinterpret_cast<void**>(&g->handover),
                                            "the viewport's hand-over");
    log::Line("view: the viewport's hand-over (%p) hooked", reinterpret_cast<void*>(game::At(setup.found.handover.function)));
}

void ToggleFirstPerson() {
    if (!g || !g->firstPerson) return;
    // The hotkey thread is the only writer.
    g->firstPersonOn.store(!g->firstPersonOn.load());
}

}  // namespace uht::titanium::view
