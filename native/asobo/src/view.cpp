// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/camera/fov_axis.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "asobo_math.h"
#include "bones.h"
#include "flow.h"
#include "game.h"
#include "game_fov.h"
#include "head_hide.h"
#include "player.h"
#include "reticle.h"
#include "steady_clock.h"
#include "swoop.h"

namespace uht::asobo::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using SetupFn = std::uintptr_t(__fastcall*)(void* viewport, std::uintptr_t a, std::uintptr_t b);
using ViewFromWorldFn = std::uintptr_t(__fastcall*)(void* camera, void* node);
using InverseFn = std::uintptr_t(__fastcall*)(const float* world, float* view);

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    SetupFn original = nullptr;
    ViewFromWorldFn viewFromWorld = nullptr;
    InverseFn inverse = nullptr;
    std::string lastSaid;
    bool loggedFirst = false;
    // Whether a main viewport's setup is running, and its camera once posed,
    // with the clean world matrix to put back.
    std::atomic<bool> busy{false};
    std::uintptr_t posedCamera = 0;
    float clean[16] = {};
    V3 posedEye{};
    std::unique_ptr<flow::Flow> flow;
    std::unique_ptr<player::Player> player;
    // The player's GameFov, drawn by writing the camera's FOV for the length of
    // the setup: the camera whose FOV was written and the game's own to put back.
    std::unique_ptr<uht::view::FovOverride> fov;
    std::uintptr_t fovCamera = 0;
    float gameFov = 0;
    // Whether this setup's camera has been looked at: once a setup.
    bool looked = false;
    // Set when the pose threw: nothing is posed or moved after it.
    bool dead = false;
#ifdef UHT_DEV_INPUT
    std::uint64_t devLogged = 0;
#endif
    // The HUD's reticle, and where this setup puts it: the clean aim on the drawn view.
    std::unique_ptr<reticle::Reticle> reticle;
    reticle::Offset aim;
    std::string reticleMissing;
    // Whether the game's flow has been in a load since the characters were last looked for.
    bool loaded = false;
    // The player's state and why it is not known, as last logged, and each state logged once.
    std::string_view lastMove;
    std::string lastWhy;
    std::set<std::string> logged;
    // First person: the profile's, the key's switch, the swoop, the head bone
    // and whether the last frame was drawn from the eye.
    std::optional<profile::FirstPerson> firstPerson;
    std::atomic<bool> firstPersonOn{false};
    uht::flight::Flight flight;
    std::unique_ptr<bones::Bone> head;
    std::unique_ptr<bones::Body> body;
    bool fromEye = false;
    // The last thing said about the body, so it is said once, and whether this setup drew it posed.
    std::string bodySaid;
    bool bodyPosed = false;
    // Whether the head is hidden from the view's skin matrices, and whether that has been tried.
    bool headHide = false, headHideTried = false;
    // Whether this setup drew the game in play, with nothing holding the pose off.
    bool inPlay = false;
    // The camera whose near plane this setup draws at the eye's, and the game's to put back.
    std::uintptr_t nearCamera = 0;
    float gameNear = 0;
};

State* g = nullptr;

// The main viewport whose setup this thread is running.
thread_local std::uintptr_t t_viewport = 0;

void Say(std::string_view why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", g->lastSaid.c_str());
}

float* Matrix(std::uintptr_t camera, std::uint32_t offset) { return reinterpret_cast<float*>(camera + offset); }

bool Sane(double v, double lo, double hi) { return std::isfinite(v) && v > lo && v < hi; }

// Why the pose is held off, or nothing when it applies.
std::string HeldBy() {
    const std::string_view state = g->flow->Current();
    if (state.empty()) return "the game's flow is not read: " + g->flow->Missing();
    if (state != "GlobalFlowStateClass_GAME")
        return "the game is not being played (its flow is in " + std::string(state) + ": a menu, the pause menu or a load)";
    // A load lets the characters go and makes new ones.
    if (g->loaded) {
        g->loaded = false;
        g->player->SearchAgain("the game was loaded and the player's characters are looked for again");
    }
    std::string why;
    const std::string_view move = g->player->State(why);
    if (move.empty() && why != g->lastWhy && g->logged.insert(why).second)
        log::Line("player: the player's character is not read, so the pose is held: %s", why.c_str());
    else if (!move.empty() && move != g->lastMove && g->logged.emplace(move).second)
        log::Line("player: in %.*s", static_cast<int>(move.size()), move.data());
    g->lastMove = move;
    if (move.empty()) g->lastWhy = why;
    else g->lastWhy.clear();
    return player::HeldFor(move, why);
}

// Stops posing for good, the frame drawn as the game made it from here on: an
// exception must not unwind through the game's frames.
void Die(const char* what) {
    g->dead = true;
    log::Line("FATAL: view: %s; the view is drawn as the game makes it from here on", what);
}

// Whether the sling is up: the view drawn narrower than the reference the
// zoom compensation keeps (the FOV played at longest) by more than the
// standalone mod's threshold, a tangent under 0.85 of the hip's
// (a-plague-tale-innocence-headtracking src/ads_gate.h:20-21). Raising the
// sling took the vertical half-angle tangent from 0.477803 to 0.326109, and a
// primed throw to 0.273709 (its notes, "What the aim is", 2026-10-04).
// A scripted framing that narrows the view as far reads as aiming too, and the
// reference is whatever FOV was drawn longest, so a long hold of the sling, or
// a narrow framing at the start, moves it.
constexpr double kSlingTangentFraction = 0.85;
bool SlingUp(double fovH) {
    const double base = g->applier->ZoomBase();
    return base > 0 && std::tan(fovH * kDeg / 2) < kSlingTangentFraction * std::tan(base * kDeg / 2);
}

// `offset` [right, up, ahead] in metres from `at`, along the level heading of
// `forward` with world up (asobo_math.h: right is forward x up).
V3 AlongHeading(const V3& at, const V3& forward, const std::array<double, 3>& offset) {
    const double n = std::sqrt(forward.x * forward.x + forward.z * forward.z);
    const V3 ahead = n > 1e-6 ? V3{forward.x / n, 0, forward.z / n} : V3{0, 0, 1};
    const V3 right{-ahead.z, 0, ahead.x};
    return {at.x + right.x * offset[0] + ahead.x * offset[2], at.y + offset[1], at.z + right.z * offset[0] + ahead.z * offset[2]};
}

// The first-person eye: the player's head bone, offset along the game
// camera's level heading. Nothing when the character or the bone does not read.
std::optional<V3> Eye(const V3& forward) {
    const std::uintptr_t node = g->player->Node();
    if (!node) {
        Say("the character the player moves is not read, so first person shows the game's camera");
        return std::nullopt;
    }
    const std::optional<V3> at = g->head->World(node);
    if (!at) {
        Say(g->head->Missing() + ", so first person shows the game's camera");
        return std::nullopt;
    }
    return AlongHeading(*at, forward, g->firstPerson->eyeOffsetM);
}

// The body drawn turned to the view, and near the eye its head asked hidden
// from the view (head_hide.h): the game's heading and movement stay its own.
// Holding D in rig run plague-b turned Amicia to face right; the only strafe
// the game may have is the sling's aim. True when it was drawn so.
bool PoseBody(const V3& forward, double share, bool hideHead) {
    const std::uintptr_t node = g->player->Node();
    if (!node) return false;
    if (g->body->Pose(node, forward, share, hideHead)) {
        g->bodySaid.clear();
        g->bodyPosed = true;
        return true;
    }
    if (g->body->Missing() != g->bodySaid) {
        g->bodySaid = g->body->Missing();
        log::Line("first person: %s, so the body is drawn as the game has it", g->bodySaid.c_str());
    }
    return false;
}

// Where this frame is drawn from before the head pose: the eye while first
// person is on and nothing holds the view, the camera flying between the
// game's camera and the eye for a while after the player switches it, else
// the game's camera, which a gate cuts back to at once.
void FirstPersonFrame(const std::string& held, const V3& forward, double fovY, Vec3& location, Rot& rotation) {
    using FlightView = uht::flight::Flight::View;
    FlightView view = FlightView::Held;
    Vec3 eye{};
    if (held.empty()) {
        if (!g->firstPersonOn.load()) view = FlightView::SwitchedOff;
        else if (const std::optional<V3> at = Eye(forward)) {
            const V3 p = Scale(ToShared(*at), kCmPerMetre);
            eye = {p.x, p.y, p.z};
            view = FlightView::Drawn;
        }
    }
    const auto was = g->flight.Going();
    const uht::flight::Flown played{location, rotation, fovY};
    uht::flight::Flown flown;
    const bool flying = g->flight.Step(NowMs(), view, played, {eye, rotation, fovY}, flown);
    if (g->flight.Going() != was && g->flight.Going() != uht::flight::Flight::Way::None)
        log::Line(g->flight.Going() == uht::flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                                    : "first person: the camera flies out to the game's");
    const bool drawn = !flying && view == FlightView::Drawn;
    if (flying) {
        location = flown.location;
        rotation = flown.rotation;
    } else if (drawn) {
        location = eye;
    }
    // How far into the swoop the head is hidden: late, so the fly-in shows her
    // from behind until the last stretch.
    constexpr double kFoldFrom = 0.8;
    if ((drawn || flying) && PoseBody(forward, flying ? g->flight.Share() : 1.0, drawn || g->flight.At() >= kFoldFrom)) {
        // The turn moves the head about the character's origin, and the eye
        // with it, so the camera goes to the eye of the body as drawn: aimed
        // at the unturned eye, the swoop in ended a turn's worth away from
        // the first frame at the eye.
        if (const std::optional<V3> at = Eye(forward)) {
            const V3 p = Scale(ToShared(*at), kCmPerMetre);
            const Vec3 posed{p.x, p.y, p.z};
            if (drawn) location = posed;
            else location = uht::flight::Fly(played, {posed, played.rotation, fovY}, g->flight.At()).location;
        }
    }
    if (drawn != g->fromEye && !flying) {
        g->fromEye = drawn;
        log::Line(drawn ? "first person: the view is at the player's eye" : "first person: the game's own view");
    }
}

// The viewport the world is drawn through: the renderer's first.
bool MainViewport(std::uintptr_t viewport) {
    const found::View& v = g->setup.found.view;
    return game::Read<std::uintptr_t>(viewport - v.viewports).value_or(0) == game::At(v.renderer);
}

// Poses the camera's world matrix, before its view matrix is worked out.
void Pose(std::uintptr_t viewport, std::uintptr_t camera) {
    const found::View& v = g->setup.found.view;
    float* world = Matrix(camera, v.camera.world);
    const std::optional<View> clean = ReadView(world);
    const double fovRad = *reinterpret_cast<const float*>(camera + v.camera.fov);
    const int w = game::Read<int>(viewport + v.width).value_or(0), h = game::Read<int>(viewport + v.height).value_or(0);
    if (!clean || !Sane(fovRad, 0.01, 3.1) || w <= 0 || h <= 0) {
        Say("the camera does not read as one (its world matrix, FOV or viewport size out of range); the pose is held off");
        return;
    }
    const double aspect = static_cast<double>(w) / h;
    const double fovY = fovRad / kDeg;
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame at (%.2f %.2f %.2f) m looking (%.3f %.3f %.3f), fov %.1f high at %dx%d, near %.3f m, on thread %lu",
                  clean->eye.x, clean->eye.y, clean->eye.z, clean->forward.x, clean->forward.y, clean->forward.z, fovY, w, h,
                  *reinterpret_cast<const float*>(camera + v.camera.nearPlane), GetCurrentThreadId());
    }
    Vec3 location;
    Rot rotation;
    ToShared(*clean, location, rotation);
    const double fovH = ::cameraunlock::camera::fov::FromVertical(fovY, ::cameraunlock::camera::FovAxis::Horizontal, aspect);
    const bool sling = SlingUp(fovH);
    // Seen every frame, not only while tracking is on: a load made with it off lets the characters go all the same.
    if (g->flow->Current() == "GlobalFlowStateClass_LOADING") g->loaded = true;
    bool moved = false;
    if (g->firstPerson) {
        const std::string held = HeldBy();
        g->inPlay = held.empty();
        FirstPersonFrame(held, clean->forward, fovY, location, rotation);
        moved = g->fromEye || g->flight.Going() != uht::flight::Flight::Way::None;
        g->applier->Compute(1, location, rotation, uht::view::DrawnFov(fovH), [&held] { return held; }, {}, [sling] { return sling; });
    } else {
        g->applier->Compute(1, location, rotation, uht::view::DrawnFov(fovH), HeldBy, {}, [sling] { return sling; });
    }
    // The setup reads the FOV after the view is worked out (discover.cpp ReadSetup), so it is drawn at this one.
    const double drawnY = g->fov->Draw(fovY, sling, ::cameraunlock::camera::FovAxis::Vertical, aspect);
    if (drawnY != fovY) {
        float* fov = reinterpret_cast<float*>(camera + v.camera.fov);
        g->gameFov = *fov;
        g->fovCamera = camera;
        *fov = static_cast<float>(drawnY * kDeg);
    }
    if (moved) {
        float* nearPlane = reinterpret_cast<float*>(camera + v.camera.nearPlane);
        g->gameNear = *nearPlane;
        g->nearCamera = camera;
        *nearPlane = std::min(*nearPlane, static_cast<float>(g->firstPerson->nearClipM));
    }
    pose::HeadPose head;
    if (!g->applier->Last(head) && !moved) return;
    const View posed = FromShared(location, rotation);
    if (g->reticle) {
        const double aim[3] = {clean->forward.x, clean->forward.y, clean->forward.z};
        const double right[3] = {posed.right.x, posed.right.y, posed.right.z}, up[3] = {posed.up.x, posed.up.y, posed.up.z},
                     forward[3] = {posed.forward.x, posed.forward.y, posed.forward.z};
        const double tanHalfY = std::tan(drawnY * kDeg / 2);
        g->aim = reticle::AimOffset(aim, right, up, forward, tanHalfY * aspect, tanHalfY);
    }
#ifdef UHT_DEV_INPUT
    // Dev builds only: where the clean camera is, once a second, to walk a rig run by.
    if (const std::uint64_t now = GetTickCount64(); now - g->devLogged >= 1000) {
        g->devLogged = now;
        log::Line("dev: eye (%.1f %.1f %.1f) yaw %.0f, tan half y %.6f, drawn %.1f high, sling %s, aim offset (%.3f %.3f)", clean->eye.x, clean->eye.y,
                  clean->eye.z, std::atan2(clean->forward.x, clean->forward.z) / kDeg, std::tan(fovY * kDeg / 2), drawnY, sling ? "up" : "down", g->aim.dx,
                  g->aim.dy);
    }
#endif
    std::memcpy(g->clean, world, sizeof g->clean);
    WriteView(posed, world);
    g->posedCamera = camera;
    g->posedEye = posed.eye;
}

std::uintptr_t __fastcall ViewFromWorld(void* camera, void* node) {
    // Once a setup, on its thread, for the camera the setup's viewport draws
    // (the one its node holds): a second call would read the posed matrix as clean.
    const std::uintptr_t c = reinterpret_cast<std::uintptr_t>(camera);
    if (t_viewport && !g->looked && !g->dead &&
        game::Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(node) + g->setup.found.view.cameraInNode).value_or(0) == c) {
        g->looked = true;
        try {
            Pose(t_viewport, c);
        } catch (const std::exception& e) {
            Die(e.what());
        }
    }
    return g->viewFromWorld(camera, node);
}

// Hooks the view's skin matrices once the player's character is drawn
// through a skeleton, whose first frame buffer leads to the game's Direct3D
// 11 device: in play, before first person is first switched on, so the hooks'
// moment's freeze does not land in the swoop (rig run plague-s6: 0.6 s).
void StartHeadHide() {
    const std::optional<found::Palette>& p = g->setup.found.palette;
    const std::uintptr_t node = g->player->Node();
    const std::uintptr_t skeleton = node ? bones::SkeletonOf(*g->setup.found.skeleton, node) : 0;
    const std::uintptr_t z = skeleton ? game::Read<std::uintptr_t>(skeleton + p->buffers).value_or(0) : 0;
    const std::uintptr_t buffer = z ? game::Read<std::uintptr_t>(z + p->gpu).value_or(0) : 0;
    // Not in play yet, or her buffers not made yet.
    if (!buffer) return;
    g->headHideTried = true;
    const std::uintptr_t vtable = game::Read<std::uintptr_t>(buffer).value_or(0);
    HMODULE module = nullptr;
    if (!vtable ||
        !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(vtable), &module) ||
        module != GetModuleHandleW(L"d3d11.dll")) {
        log::Line("first person: the player's skin matrices are not in a Direct3D 11 buffer, so the head shows at the eye");
        return;
    }
    try {
        head_hide::Install(*p, reinterpret_cast<void*>(buffer));
        g->headHide = true;
    } catch (const std::exception& e) {
        log::Line("first person: %s, so the head shows at the eye", e.what());
    }
}

std::uintptr_t __fastcall DrawSetup(void* viewport, std::uintptr_t a, std::uintptr_t b) {
    const found::View& v = g->setup.found.view;
    // A setup inside another, or on another thread while one runs, is drawn unposed.
    bool idle = false;
    if (!MainViewport(reinterpret_cast<std::uintptr_t>(viewport)) || !g->busy.compare_exchange_strong(idle, true)) {
        const std::uintptr_t outer = t_viewport;
        t_viewport = 0;
        const std::uintptr_t result = g->original(viewport, a, b);
        t_viewport = outer;
        return result;
    }
    t_viewport = reinterpret_cast<std::uintptr_t>(viewport);
    g->posedCamera = 0;
    g->fovCamera = 0;
    g->nearCamera = 0;
    g->bodyPosed = false;
    g->inPlay = false;
    g->looked = false;
    g->aim = {};
    const std::uintptr_t result = g->original(viewport, a, b);
    t_viewport = 0;
    // The game skins the body after the setup returns (put back here, neither
    // the turn nor the fold showed in rig run plague-c), so what was written
    // stays until the game animates again, and is put back on a setup that
    // does not pose it.
    if (g->body && !g->bodyPosed) g->body->PutBack();
    if (g->inPlay && g->setup.found.palette && !g->headHideTried) StartHeadHide();
    if (g->headHide) {
        if (g->bodyPosed && g->body->HidesHead()) head_hide::Set(g->body->Skeleton(), g->body->HeadSlots(), g->body->FoldPlace());
        else head_hide::Set(0, {}, {});
    }
    if (const std::uintptr_t camera = g->fovCamera) {
        *reinterpret_cast<float*>(camera + v.camera.fov) = g->gameFov;
        g->fovCamera = 0;
    }
    if (const std::uintptr_t camera = g->nearCamera) {
        *reinterpret_cast<float*>(camera + v.camera.nearPlane) = g->gameNear;
        g->nearCamera = 0;
    }
    // Dead, the reticle is put back where the game has it, once.
    if (g->reticle && g->dead && g->reticle->Away()) {
        try {
            g->reticle->Place(0, 0);
        } catch (const std::exception& e) {
            log::Line("FATAL: reticle: putting it back threw: %s", e.what());
            g->reticle.reset();
        }
    }
    if (g->reticle && !g->posedCamera) g->reticle->LookWhileHeld();
    if (g->reticle && !g->dead && (g->posedCamera || g->reticle->Away())) {
        try {
            if (!g->reticle->Place(g->aim.dx, g->aim.dy) && g->reticle->Missing() != g->reticleMissing) {
                g->reticleMissing = g->reticle->Missing();
                log::Line("reticle: %s, so it is not moved", g->reticleMissing.c_str());
            }
        } catch (const std::exception& e) {
            Die(e.what());
        }
    }
    if (const std::uintptr_t camera = g->posedCamera) {
        // The context keeps the eye from the camera's node, which the pose
        // never touched: it is the posed eye the frame is drawn from.
        float* eye = reinterpret_cast<float*>(reinterpret_cast<std::uintptr_t>(viewport) + v.context + v.contextEye);
        eye[0] = static_cast<float>(g->posedEye.x);
        eye[1] = static_cast<float>(g->posedEye.y);
        eye[2] = static_cast<float>(g->posedEye.z);
        std::memcpy(Matrix(camera, v.camera.world), g->clean, sizeof g->clean);
        g->inverse(Matrix(camera, v.camera.world), Matrix(camera, v.camera.view));
        g->posedCamera = 0;
    }
    g->busy.store(false);
    return result;
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->flow = std::make_unique<flow::Flow>(*setup.image, *setup.rtti);
    g->player = std::make_unique<player::Player>(*setup.image, *setup.rtti,
                                                  profile.firstPerson && setup.found.skeleton ? setup.found.skeleton->nodeVtable : 0);
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetZoomReferenceCountsAiming(true);
    g->fov = std::make_unique<uht::view::FovOverride>("the view", profile.keepGameFov);
    if (setup.found.gui) g->reticle = std::make_unique<reticle::Reticle>(*setup.image, *setup.found.gui);
    g->applier->SetHorizonLean(profile.position.horizon);
    if (profile.firstPerson && setup.found.skeleton) {
        g->firstPerson = profile.firstPerson;
        g->head = std::make_unique<bones::Bone>(*setup.found.skeleton, profile.firstPerson->headBone);
        g->body = std::make_unique<bones::Body>(*setup.found.skeleton, profile.firstPerson->headBone);
    }
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    const found::View& v = setup.found.view;
    g->inverse = reinterpret_cast<InverseFn>(game::At(v.inverse));
    hooks::InstallHookOrThrow(game::At(v.viewFromWorld), reinterpret_cast<void*>(&ViewFromWorld), reinterpret_cast<void**>(&g->viewFromWorld),
         "the camera's view-from-world stub");
    hooks::InstallHookOrThrow(game::At(v.setup), reinterpret_cast<void*>(&DrawSetup), reinterpret_cast<void**>(&g->original), "the viewport's draw setup");
    log::Line("view: the viewport's draw setup (%p) and its view-from-world stub (%p) hooked", reinterpret_cast<void*>(game::At(v.setup)),
              reinterpret_cast<void*>(game::At(v.viewFromWorld)));
}

void ToggleFirstPerson() {
    if (!g || !g->firstPerson) return;
    bool was = g->firstPersonOn.load();
    while (!g->firstPersonOn.compare_exchange_weak(was, !was)) {
    }
}

}  // namespace uht::asobo::view
