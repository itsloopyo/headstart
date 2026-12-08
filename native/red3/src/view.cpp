// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/camera/fov_axis.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "body.h"
#include "game.h"
#include "lean.h"
#include "markers.h"
#include "red_math.h"
#include "steady_clock.h"
#include "swoop.h"

namespace uht::red3::view {
namespace {

namespace log = ::cameraunlock::logging;

using CalcFn = std::uintptr_t(__fastcall*)(void* hook, void* viewport, void* camera);
using CopyFn = void*(__fastcall*)(void* to, const void* from);
using LastFrameFn = void*(__fastcall*)(void* data, float frameTime, const void* camera);

// How far past the near plane the lean's standoff must sit, so an angled wall
// in front of the eye is not cut either (as native/cdc/src/view.cpp).
constexpr double kNearPlaneMargin = 1.5;
// A camera stack entry's size and where it keeps the camera's handle block
// (CCameraDirector.GetTopmostCameraObject, matched whole in discover.cpp).
constexpr std::uintptr_t kStackEntry = 0x28, kStackEntryBlock = 8;
// Room for a render camera, which the copy fills: 0x5E0 bytes in build
// 26238013 (two of them 0x5E0 apart in the render frame's info).
constexpr std::size_t kCameraRoom = 0x1000;

struct alignas(16) CameraRoom {
    std::uint8_t bytes[kCameraRoom] = {};
};

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    CalcFn calc = nullptr;
    CopyFn copy = nullptr;
    LastFrameFn lastFrame = nullptr;
    std::optional<profile::FirstPerson> firstPerson;
    std::atomic<bool> firstPersonOn{false};
    uht::flight::Flight flight;
    bool fromEye = false;
    // The game camera's yaw while this frame is drawn from the eye, for the body.
    std::optional<double> eyeYaw;
    std::optional<std::uint32_t> aimThrow;
    std::uintptr_t headBoneOf = 0;
    int headBone = -1;
    std::string lastSaid;
    double lastRadius = 0;
    bool loggedFirst = false;
    // The camera drawn last frame and the director it was filled by.
    std::unique_ptr<CameraRoom> drawn = std::make_unique<CameraRoom>();
    std::uintptr_t drawnFor = 0;
};

State* g = nullptr;

void Say(std::string_view why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", g->lastSaid.c_str());
}

float& Field(std::uintptr_t camera, std::uint32_t offset) { return *reinterpret_cast<float*>(camera + offset); }

// Where the camera keeps its position, three floats at its start, ahead of
// the fields discovery finds.
constexpr std::uint32_t kPositionAt = 0;

// Whether the director's topmost camera is a CCustomCamera, the camera the
// game is played from. A dialogue, a cutscene or a static camera puts another
// kind on top.
bool PlayCamera(std::uintptr_t world) {
    const found::Gates& gates = g->setup.found.gates;
    const std::uintptr_t director = game::Read<std::uintptr_t>(world + g->setup.found.view.director).value_or(0);
    if (!director) return false;
    const std::uint32_t count = game::Read<std::uint32_t>(director + gates.stackCount).value_or(0);
    const std::uintptr_t stack = game::Read<std::uintptr_t>(director + gates.stack).value_or(0);
    if (!count || !stack) return false;
    const std::uintptr_t camera = game::Object(stack + (count - 1) * kStackEntry + kStackEntryBlock);
    return camera && game::Read<std::uintptr_t>(camera).value_or(0) == game::At(gates.customCamera);
}

std::uintptr_t Player(std::uintptr_t gameObject) {
    const auto& p = g->setup.found.player.value;
    return p ? game::Object(gameObject + p->handle) : 0;
}

// The player's state is AimThrow while the crossbow or a bomb is aimed
// (CR4Player's AimThrow state), the time the game shows its crosshair.
// The state's name is made on the game thread the first time there is a
// player, when the game's names are up.
bool Aiming(std::uintptr_t player) {
    const found::Player& p = *g->setup.found.player.value;
    if (!g->aimThrow) {
        g->aimThrow = game::Name(p, "AimThrow");
        log::Line("view: the AimThrow state's name is %u", *g->aimThrow);
    }
    std::uint32_t state = 0;
    game::Call(p.stateName, player, &state);
    return state == *g->aimThrow;
}

// Why the pose is held off this frame, "" when it applies.
const char* HeldBy(std::uintptr_t hook, std::uintptr_t gameObject, std::uintptr_t world) {
    const found::View& v = g->setup.found.view;
    const found::Gates& gates = g->setup.found.gates;
    if (game::Read<std::uint8_t>(hook + v.freeCamera).value_or(1)) return "the free camera is on";
    if (!world) return "there is no world (a load)";
    if (game::Read<std::int32_t>(gameObject + gates.paused).value_or(1) != 0) return "the game is paused (a menu, the map, the inventory or a load)";
    std::uint8_t black = 1;
    game::Call(gates.blackscreen, gameObject, &black);
    if (black) return "the screen is black (a load or a fade)";
    if (game::Read<std::uint8_t>(gameObject + gates.nonGameplayScene).value_or(1)) return "a cutscene is playing";
    if (!PlayCamera(world)) return "the camera drawn is not the one the game is played from (a dialogue, a cutscene or another scripted camera)";
    if (!g->setup.found.player.value) return "";
    const std::uintptr_t player = Player(gameObject);
    if (!player) return "there is no player";
    if (!game::Read<std::uint8_t>(player + g->setup.found.player.value->alive).value_or(0)) return "the player is dead";
    if (Aiming(player))
        return "the crossbow or a bomb is aimed: the game puts its crosshair at the centre of the view, on the shot, so the head pose eases out";
    return "";
}

// The first-person eye: the player's head bone, offset along the game
// camera's level heading. Nothing when the player or the bone does not read.
std::optional<V3> Eye(std::uintptr_t gameObject, const Euler& clean) {
    const auto& head = g->setup.found.head.value;
    if (!head) return std::nullopt;
    const std::uintptr_t player = Player(gameObject);
    if (!player) return std::nullopt;
    if (player != g->headBoneOf) {
        int index = -1;
        game::Call(head->headBone, player, &index);
        if (index < 0) {
            Say("the player has no head bone, so first person shows the game's camera");
            return std::nullopt;
        }
        g->headBone = index;
        g->headBoneOf = player;
        log::Line("first person: the player's head bone is %d", index);
    }
    const std::optional<V3> at = game::BoneWorld(*head, player, g->headBone);
    if (!at) {
        Say("the player's head bone did not read, so first person shows the game's camera");
        return std::nullopt;
    }
    const auto& o = g->firstPerson->eyeOffsetM;
    const double offset[3] = {o[0], o[1], o[2]};
    return AlongHeading(*at, clean.yaw, offset);
}

// Where this frame is drawn from before the head pose: the eye while first
// person is on and nothing holds the view, the camera flying between the
// game's camera and the eye for a while after the player switches it, else
// the game's camera, which a gate cuts back to at once. `fovY` comes back the
// one to draw with.
uht::view::DrawnFov FirstPersonFrame(std::uintptr_t gameObject, const char* held, const Euler& clean, Vec3& location, Rot& rotation,
                                     double& fovY) {
    using View = uht::flight::Flight::View;
    View view = View::Held;
    Vec3 eye{};
    if (!*held) {
        if (!g->firstPersonOn.load()) view = View::SwitchedOff;
        else if (const std::optional<V3> at = Eye(gameObject, clean)) {
            eye = ToSharedPoint(*at);
            view = View::Drawn;
        }
    }
    const double eyeFov = g->firstPerson->fov > 0 ? g->firstPerson->fov : fovY;
    const auto was = g->flight.Going();
    uht::flight::Flown flown;
    const bool flying = g->flight.Step(NowMs(), view, {location, rotation, fovY}, {eye, rotation, eyeFov}, flown);
    if (g->flight.Going() != was && g->flight.Going() != uht::flight::Flight::Way::None)
        log::Line(g->flight.Going() == uht::flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                                    : "first person: the camera flies out to the game's");
    const bool drawn = !flying && view == View::Drawn;
    if (drawn) g->eyeYaw = clean.yaw;
    if (flying) {
        location = flown.location;
        rotation = flown.rotation;
        fovY = flown.fov;
    } else if (drawn) {
        location = eye;
        fovY = eyeFov;
    }
    if (drawn != g->fromEye && !flying) {
        g->fromEye = drawn;
        log::Line(drawn ? "first person: the view is from the player's eyes" : "first person: the game's own view");
    }
    if (g->firstPerson->fov > 0 && flying) return uht::view::DrawnFov::Flown(fovY, g->flight.Share());
    if (g->firstPerson->fov > 0 && drawn) return uht::view::DrawnFov::FirstPerson(fovY);
    return fovY;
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

bool Pose(std::uintptr_t hook, std::uintptr_t camera) {
    const found::View& v = g->setup.found.view;
    const found::Camera& c = v.camera;
    const V3 position{Field(camera, kPositionAt), Field(camera, kPositionAt + 4), Field(camera, kPositionAt + 8)};
    const Euler clean{Field(camera, c.rotation), Field(camera, c.rotation + 4), Field(camera, c.rotation + 8)};
    const double fovY = Field(camera, c.fov), aspect = Field(camera, c.aspect), nearM = Field(camera, c.nearPlane);
    if (!ReadsAsCamera(position, clean, fovY, aspect, nearM)) {
        Say("the camera does not read as one (a position, angles, FOV, aspect or near plane out of range); the pose is held off");
        return false;
    }
    const std::uintptr_t gameObject = hook - v.hookInGame;
    const std::uintptr_t world = game::Object(hook + v.activeWorld);
    lean::SetWorld(world);
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame at (%.2f %.2f %.2f) m, roll %.1f pitch %.1f yaw %.1f, fov %.1f high at aspect %.3f, near %.3f m", position.x,
                  position.y, position.z, clean.roll, clean.pitch, clean.yaw, fovY, aspect, nearM);
    }
    const char* held = HeldBy(hook, gameObject, world);
    Vec3 location = ToSharedPoint(position);
    Rot rotation = ToSharedRot(clean);
    double drawFovY = fovY;
    uht::view::DrawnFov drawn = drawFovY;
    if (g->firstPerson) drawn = FirstPersonFrame(gameObject, held, clean, location, rotation, drawFovY);
    const bool flying = g->firstPerson && g->flight.Going() != uht::flight::Flight::Way::None;
    const bool moved = g->firstPerson && (g->fromEye || flying);
    const double drawNearM = moved ? std::min(nearM, g->firstPerson->nearClipM) : nearM;
    KeepNearPlaneOut(drawNearM, drawFovY, aspect);
    drawn.deg = ::cameraunlock::camera::fov::FromVertical(drawFovY, ::cameraunlock::camera::FovAxis::Horizontal, aspect);
    g->applier->Compute(1, location, rotation, drawn, [held] { return std::string(held); }, g->setup.lean);
    pose::HeadPose head;
    if (!g->applier->Last(head) && !moved) return false;
    const V3 posed = FromSharedPoint(location);
    const Euler turned = FromSharedRot(rotation);
    Field(camera, kPositionAt) = static_cast<float>(posed.x);
    Field(camera, kPositionAt + 4) = static_cast<float>(posed.y);
    Field(camera, kPositionAt + 8) = static_cast<float>(posed.z);
    Field(camera, c.rotation) = static_cast<float>(turned.roll);
    Field(camera, c.rotation + 4) = static_cast<float>(turned.pitch);
    Field(camera, c.rotation + 8) = static_cast<float>(turned.yaw);
    if (moved) {
        Field(camera, c.fov) = static_cast<float>(drawFovY);
        Field(camera, c.nearPlane) = static_cast<float>(drawNearM);
    }
    // The copy works the matrices, the frustum's sizes and the rest of the
    // derived fields out again from what was just written; every field it
    // copies is plain data, so a camera copied onto itself is left as it was
    // apart from those.
    g->copy(reinterpret_cast<void*>(camera), reinterpret_cast<const void*>(camera));
    markers::Drawn({position, clean, fovY}, {posed, turned, moved ? drawFovY : fovY});
    return true;
}

#ifdef UHT_DEV_INPUT
// Twice a second for the rig: the game camera's yaw, where the player's root
// bone is and which way its forward row points, and what the body hold does.
void BodyProbe(std::uintptr_t gameObject, std::uintptr_t camera) {
    static double lastMs = 0;
    const double now = NowMs();
    if (now - lastMs < 500) return;
    lastMs = now;
    const std::uintptr_t player = Player(gameObject);
    const auto& head = g->setup.found.head.value;
    if (!player || !head) return;
    const auto root = game::BoneMatrix(*head, player, 0);
    if (!root) return;
    log::Line("probe: camera yaw %.1f, root bone at (%.2f %.2f %.2f) facing %.1f; %s", Field(camera, g->setup.found.view.camera.rotation + 8),
              (*root)[12], (*root)[13], (*root)[14], std::atan2(-(*root)[4], (*root)[5]) / kDegToRad, body::Describe().c_str());
}
#endif

#ifdef UHT_DEV_INPUT
// How often the calculation runs, logged every few seconds for the rig.
void Probe() {
    static double windowMs = 0;
    static unsigned calls = 0;
    const double now = NowMs();
    if (!windowMs) windowMs = now;
    ++calls;
    if (now - windowMs < 5000) return;
    log::Line("probe: the camera calculation ran %u times in %.0f ms", calls, now - windowMs);
    windowMs = now;
    calls = 0;
}
#endif

// The director works a camera's last frame data out from the camera it kept
// last frame, which is the game's own, so with the head turned the motion
// blur's previous view was off from the drawn one by the whole pose and
// smeared the frame for as long as the head was held turned. The data is
// worked out again here from the camera drawn last frame, with the director's
// frame time, unless the block's valid byte is clear (the director's reset
// copies one in).
bool LastFrameFromDrawn(std::uintptr_t director, std::uintptr_t camera) {
    const auto& lastFrame = g->setup.found.lastFrame.value;
    if (!lastFrame || !director || director != g->drawnFor) return false;
    const std::uintptr_t data = camera + g->setup.found.view.camera.lastFrame;
    if (!*reinterpret_cast<const std::uint8_t*>(data)) return false;
    g->lastFrame(reinterpret_cast<void*>(data), *reinterpret_cast<const float*>(data + lastFrame->time), g->drawn->bytes);
    return true;
}

std::uintptr_t __fastcall Calc(void* hook, void* viewport, void* camera) {
    const found::View& v = g->setup.found.view;
    const std::uintptr_t result = g->calc(hook, viewport, camera);
    const auto at = reinterpret_cast<std::uintptr_t>(camera);
    const std::uintptr_t world = game::Object(reinterpret_cast<std::uintptr_t>(hook) + v.activeWorld);
    const std::uintptr_t director = world ? game::Read<std::uintptr_t>(world + v.director).value_or(0) : 0;
    const bool lastFrameRedone = LastFrameFromDrawn(director, at);
    const std::uintptr_t gameObject = reinterpret_cast<std::uintptr_t>(hook) - v.hookInGame;
#ifdef UHT_DEV_INPUT
    Probe();
    BodyProbe(gameObject, at);
#endif
    g->eyeYaw.reset();
    if (!Pose(reinterpret_cast<std::uintptr_t>(hook), at)) {
        markers::NotPosed();
        if (lastFrameRedone) g->copy(camera, camera);
    }
    body::Frame(gameObject, g->eyeYaw.has_value(), g->eyeYaw.value_or(0));
    g->copy(g->drawn->bytes, camera);
    g->drawnFor = director;
    return result;
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->firstPerson = profile.firstPerson;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    g->copy = reinterpret_cast<CopyFn>(game::At(setup.found.view.copy));
    g->lastFrame = reinterpret_cast<LastFrameFn>(game::At(setup.found.view.lastFrameSet));
    cameraunlock::hooks::InstallHookOrThrow(game::At(setup.found.view.calc), reinterpret_cast<void*>(&Calc), reinterpret_cast<void**>(&g->calc), "the game's camera calculation");
    log::Line("view: the game's camera calculation (%p) hooked; the drawn camera's matrices rebuilt by its copy (%p)",
              reinterpret_cast<void*>(game::At(setup.found.view.calc)), reinterpret_cast<void*>(game::At(setup.found.view.copy)));
}

void ToggleFirstPerson() {
    if (!g || !g->firstPerson) return;
    bool was = g->firstPersonOn.load();
    while (!g->firstPersonOn.compare_exchange_weak(was, !was)) {
    }
}

}  // namespace uht::red3::view
