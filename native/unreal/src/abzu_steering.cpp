// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "abzu_steering.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>

#include "abzu_swim.h"
#include "ascent_stick.h"
#include "mouse_look.h"
#include "raw_mouse.h"

namespace uht::abzu {
namespace {

namespace log = ::cameraunlock::logging;
using steering::Rot3f;

constexpr double kPitchLimit = 80.0;
// The game goes on swimming the diver while nothing is drawn, so a view not drawn for this long steers no more.
constexpr std::uint64_t kStaleMs = 250;
constexpr double kLongestFrame = 0.1;
// EControllerAnalogStick::CAS_RightStick
constexpr std::uint8_t kLookStick = 1;
// Where the movement keeps the body, back from its AttachOverride, and where the controller keeps how far the swim
// button or trigger is held, on from its SwimInput. Neither is reflected; both are checked against what is.
constexpr std::int32_t kBodyBefore = 0x70, kSwimHeldAfter = 0x4c;
// No component's virtual functions run on further than this.
constexpr std::size_t kSlots = 0x90;

struct Fields {
    std::int32_t movement = 0;                                                    // of the diver, its pawn
    std::int32_t body = 0, openWater = 0, current = 0;                            // of its movement
    std::int32_t swim = 0, invertX = 0, invertY = 0, lookInvertX = 0, lookInvertY = 0;  // of the controller
};
Fields g_at;
const ue::Discovery* g_discovery = nullptr;
const cu::Reflection* g_refl = nullptr;
const cameraunlock::memory::LoadedModule* g_code = nullptr;
std::uintptr_t g_diver = 0, g_openWaterClass = 0;
cu::ScriptFunction g_rotation, g_velocity, g_hasController, g_hasTarget, g_stick;
std::string g_rejected;

using StepFn = void (*)(std::uintptr_t mode, float seconds, Before* before);
StepFn g_step = nullptr;

struct View {
    std::uintptr_t pawn = 0;
    std::int32_t pawnIndex = 0;
    std::uintptr_t movement = 0;
    std::uintptr_t mode = 0;  // its open water one
    std::uintptr_t controller = 0;
    bool active = false, held = false;
    bool checked = false;  // the body is where it is taken to be
    double yaw = 0, pitch = 0;
    cu::FQuat4d body{0, 0, 0, 1};
    std::chrono::steady_clock::time_point at{};
};
View g_view;  // game thread, as the step is
Stroke g_stroke;
std::uint64_t g_atEyeMs = 0;

template <class T>
T& At(std::uintptr_t at) {
    return *reinterpret_cast<T*>(at);
}

void Reject(std::string why) {
    g_rejected = std::move(why);
    log::Line("steering: off, the view is the game's: %s", g_rejected.c_str());
}

bool Asks(const cu::ScriptFunction& f, std::uintptr_t object) {
    cu::ScriptFunction::Frame frame(f);
    frame.Call(object);
    return frame.Get<bool>("ReturnValue");
}

cu::FQuat4d ViewTurn() { return cu::QuatFromEulerDeg(g_view.pitch, g_view.yaw, 0.0); }

// Whether the diver swims by the player's own keys in open water, and not by a script or towards something.
bool Swims() {
    return At<std::uintptr_t>(g_view.movement + g_at.current) == At<std::uintptr_t>(g_view.movement + g_at.openWater) &&
           !Asks(g_hasController, g_view.movement) && !Asks(g_hasTarget, g_view.movement);
}

void StepDetour(std::uintptr_t mode, float seconds, Before* before) {
    // The mode first: that of another diver says the one the view was on may be gone, its movement with it.
    const bool ours = g_view.active && g_view.checked && GetTickCount64() - g_atEyeMs < kStaleMs && mode == g_view.mode && Swims();
    if (!ours) {
        g_stroke.LetGo();
        return g_step(mode, seconds, before);
    }
    Body& body = At<Body>(g_view.movement + g_at.body);
    const cu::FQuat4d turned = TurnOf(body), view = ViewTurn();
    const double right = before->yaw * (At<bool>(g_view.controller + g_at.invertX) ? -1.0 : 1.0);
    const double keys = before->pitch * (At<bool>(g_view.controller + g_at.invertY) ? -1.0 : 1.0);
    const float button = At<float>(g_view.controller + g_at.swim + kSwimHeldAfter);
    const double ahead = std::clamp(keys + (button >= 0 && button <= 1 ? button : 0.0f), -1.0, 1.0);
    const Vec3f v = body.velocity;
    const cu::FQuat4d stroke = g_stroke.Heading(view, right, ahead, std::hypot(v.X, v.Y, v.Z));
    // The controller eases this towards how far the button is held, so once it is written no more the stroke ends as the
    // game's own does.
    float& swim = At<float>(g_view.controller + g_at.swim);
    swim = std::max(swim, static_cast<float>(g_stroke.Share()));
    for (Body* b : {&body, &before->body}) {
        Turn(*b, stroke);
        b->spin = {};
    }
    before->pitch = before->yaw = 0;
    g_step(mode, seconds, before);
    // The game takes how fast the body spins from how far a step turned it.
    Turn(before->body, turned);
    Turn(body, TurnedTo(turned, view, seconds));
#ifdef UHT_DEV_INPUT
    static ULONGLONG last = 0;
    if (const ULONGLONG now = GetTickCount64(); now - last >= 500) {
        last = now;
        const cu::FVector along = cu::QuatRotateVec(cu::QuatInv(view), {body.velocity.X, body.velocity.Y, body.velocity.Z});
        const cu::FRotator is = cu::QuatToRotator(turned);
        log::Line("steering probe: view yaw %.1f pitch %.1f | body yaw %.1f pitch %.1f roll %.1f | keys right %.2f ahead %.2f | "
                  "moving ahead %.0f right %.0f up %.0f of the view",
                  g_view.yaw, g_view.pitch, is.Yaw, is.Pitch, is.Roll, right, ahead, along.X, along.Y, along.Z);
    }
#endif
}

std::vector<std::uint8_t> BytesOf(std::uintptr_t function) {
    std::vector<std::uint8_t> all;
    for (const cameraunlock::memory::Range& part : g_code->Parts(g_code->RootOf(function))) {
        std::vector<std::uint8_t> bytes(part.end - part.begin);
        if (bytes.empty() || !g_discovery->objects.mem->Read(part.begin, bytes.data(), bytes.size())) continue;
        all.insert(all.end(), bytes.begin(), bytes.end());
    }
    return all;
}

// The one virtual function of the open water mode that works by all three of these fields is its step.
std::uintptr_t FindStep(std::uintptr_t mode) {
    std::vector<std::int32_t> fields;
    for (const char* name : {"InAirGravity", "InAirDrag", "LookAheadPredictionSeconds"}) {
        const auto f = g_refl->Find(g_openWaterClass, name);
        if (!f) throw std::runtime_error(std::string("MoveModeOpenWater has no ") + name);
        fields.push_back(f->offset);
    }
    const std::uintptr_t table = At<std::uintptr_t>(mode);
    std::vector<std::uintptr_t> found;
    for (std::size_t i = 0; i < kSlots; ++i) {
        std::uintptr_t f = 0;
        if (!g_discovery->objects.mem->Get(table + i * sizeof f, f) || !g_code->PartAt(f).Contains(f)) continue;
        if (std::find(found.begin(), found.end(), f) == found.end() && Reaches(BytesOf(f), fields)) found.push_back(f);
    }
    if (found.size() != 1)
        throw std::runtime_error("the step of the open water mode is found " + std::to_string(found.size()) + " times among its functions, not once");
    return found[0];
}

// The body is where it is taken to be: turned as the actor is, and moving as the movement says.
void Check(std::uintptr_t pawn, std::uintptr_t movement) {
    const Body& body = At<Body>(movement + g_at.body);
    cu::ScriptFunction::Frame rotation(g_rotation), velocity(g_velocity);
    rotation.Call(pawn);
    velocity.Call(movement);
    const Rot3f r = rotation.Get<Rot3f>("ReturnValue");
    const Vec3f v = velocity.Get<Vec3f>("ReturnValue");
    const cu::FQuat4d is = TurnOf(body), want = cu::QuatFromEulerDeg(r.Pitch, r.Yaw, r.Roll);
    const double same = std::fabs(is.X * want.X + is.Y * want.Y + is.Z * want.Z + is.W * want.W);
    if (!(same > 0.99) || v.X != body.velocity.X || v.Y != body.velocity.Y || v.Z != body.velocity.Z)
        throw std::runtime_error("the diver's movement does not keep the body where this build is known to");
}

void Follow(std::uintptr_t controller, std::uintptr_t pawn) {
    const auto& objects = g_discovery->objects;
    if (!g_refl->IsA(objects.Class(pawn), g_diver)) throw std::runtime_error(objects.ClassName(pawn) + " is not the diver");
    const std::uintptr_t movement = At<std::uintptr_t>(pawn + g_at.movement);
    if (!movement) throw std::runtime_error("the diver has no movement");
    const std::uintptr_t mode = At<std::uintptr_t>(movement + g_at.openWater);
    if (!mode) throw std::runtime_error("the diver's movement has no open water mode");
    if (!g_step) {
        const std::uintptr_t step = FindStep(mode);
        cameraunlock::hooks::InstallHookOrThrow(step, &StepDetour, &g_step, "the diver's open water step");
        log::Line("steering: the diver's open water step is at +0x%llx", static_cast<unsigned long long>(step - g_code->Map().base));
    }
    g_view.controller = controller;
    g_view.pawn = pawn;
    g_view.pawnIndex = At<std::int32_t>(pawn + cu::kUObjectIndex);
    g_view.movement = movement;
    g_view.mode = mode;
    g_view.checked = false;
}

}  // namespace

const std::string& Rejected() { return g_rejected; }

cu::FRotator CharacterFacing(std::uintptr_t pawn) {
    cu::ScriptFunction::Frame f(g_rotation);
    f.Call(pawn);
    const Rot3f r = f.Get<Rot3f>("ReturnValue");
    return {std::clamp(static_cast<double>(r.Pitch), -kPitchLimit, kPitchLimit), r.Yaw, 0.0};
}

cu::FRotator Facing(std::uintptr_t controller, std::uintptr_t pawn, HWND window) {
    const bool same = g_view.pawn == pawn && g_view.controller == controller && cu::Live(g_discovery->objects, pawn, g_view.pawnIndex);
    const bool starting = !g_view.active || !same, resuming = starting && g_view.held && same;
    const auto now = std::chrono::steady_clock::now();
    if (starting) {
        // What the mouse did while the game's camera was up is not a turn.
        mouse_look::Take(false);
        const cu::FRotator body = CharacterFacing(pawn);
        if (!resuming) g_view.yaw = body.Yaw, g_view.pitch = body.Pitch;
        try {
            raw_mouse::ListenOn(window);
            Follow(controller, pawn);
        } catch (const std::exception& e) {
            Reject(e.what());
            return body;
        }
        g_view.active = true;
        g_view.held = false;
        log::Line("steering: the diver swims by the first-person view, from yaw %.1f pitch %.1f, %s", g_view.yaw, g_view.pitch,
                  resuming ? "where it was before a gate held it" : "the way the body points");
    } else {
        raw_mouse::ListenOn(window);
        const bool swims = Swims();
        if (swims && !g_view.checked) {
            try {
                Check(pawn, g_view.movement);
            } catch (const std::exception& e) {
                Reject(e.what());
                return {g_view.pitch, g_view.yaw, 0.0};
            }
            g_view.checked = true;
        }
        // Moved by the game, the diver takes the view along.
        if (!swims) g_view.yaw += CameRound(g_view.body, TurnOf(At<Body>(g_view.movement + g_at.body)));
        const mouse_look::Turn mouse = mouse_look::Take(raw_mouse::GameHasForeground());
        cu::ScriptFunction::Frame stick(g_stick);
        stick.Set("WhichStick", kLookStick);
        stick.Call(controller);
        const ascent::StickTurn by = ascent::TurnBy({stick.Get<float>("StickX"), stick.Get<float>("StickY")},
                                                    std::min(std::chrono::duration<double>(now - g_view.at).count(), kLongestFrame));
        // The game comes with Camera Pitch at Inverted. There the mouse pushed away looks up, and the stick pushed away
        // takes the camera up and round to look down: at an eye it looks up, whichever is chosen.
        // The engine has the stick pushed away as -1 here.
        const double x = At<bool>(controller + g_at.lookInvertX) ? -1 : 1, y = At<bool>(controller + g_at.lookInvertY) ? 1 : -1;
        g_view.yaw = std::remainder(g_view.yaw + x * (mouse.yaw + by.yaw), 360.0);
        g_view.pitch = std::clamp(g_view.pitch + y * mouse.pitch - by.pitch, -kPitchLimit, kPitchLimit);
    }
    g_view.at = now;
    g_view.body = TurnOf(At<Body>(g_view.movement + g_at.body));
    g_atEyeMs = GetTickCount64();
    return {g_view.pitch, g_view.yaw, 0.0};
}

void LetGo(bool forget) {
    if (forget) g_view.held = false;
    if (!g_view.active) return;
    g_view.active = false;
    g_view.held = !forget;
    g_stroke.LetGo();
    mouse_look::Take(false);
    log::Line("steering: the diver swims by the game's own keys again");
}

void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code) {
    if (discovery.layout.realSize != sizeof(float)) throw std::runtime_error("this build's vectors are doubles; ABZU is UE4's floats");
    const auto t = discovery.objects.FindPaths({"/Script/AbzuGame.DiverPawn", "/Script/AbzuGame.DiverMovement",
                                                "/Script/AbzuGame.MoveModeOpenWater", "/Script/AbzuGame.AbzuPlayerController"});
    if (!t[0] || !t[1] || !t[2] || !t[3]) throw std::runtime_error("DiverPawn, DiverMovement, MoveModeOpenWater or AbzuPlayerController is not loaded");
    const auto at = [&](std::uintptr_t type, const char* name, const char* kind) {
        const auto f = refl.Find(type, name);
        if (!f || f->type != kind) throw std::runtime_error(discovery.objects.Name(type) + " has no " + kind + " " + name);
        return f->offset;
    };
    g_at.movement = at(t[0], "Movement", "ObjectProperty");
    g_at.body = at(t[1], "AttachOverride", "StructProperty") - kBodyBefore;
    g_at.openWater = at(t[1], "Mode_OW", "ObjectProperty");
    g_at.current = at(t[1], "CurMode", "ObjectProperty");
    g_at.swim = at(t[3], "SwimInput", "FloatProperty");
    g_at.invertX = at(t[3], "bInvertLeftStickX", "BoolProperty");
    g_at.invertY = at(t[3], "bInvertLeftStickY", "BoolProperty");
    g_at.lookInvertX = at(t[3], "bInvertRightStickX", "BoolProperty");
    g_at.lookInvertY = at(t[3], "bInvertRightStickY", "BoolProperty");
    const auto function = [&](cu::ScriptFunction& f, const char* path, std::size_t size) {
        f = cu::ScriptFunction(refl, discovery.processEvent, path);
        f.Param("ReturnValue", size);
    };
    function(g_rotation, "/Script/Engine.Actor:K2_GetActorRotation", sizeof(Rot3f));
    function(g_velocity, "/Script/AbzuGame.DiverMovement:GetVelocity", sizeof(Vec3f));
    function(g_hasController, "/Script/AbzuGame.DiverMovement:HasController", sizeof(bool));
    function(g_hasTarget, "/Script/AbzuGame.DiverMovement:HasTarget", sizeof(bool));
    g_stick = cu::ScriptFunction(refl, discovery.processEvent, "/Script/Engine.PlayerController:GetInputAnalogStickState");
    g_stick.Param("WhichStick", sizeof(std::uint8_t));
    g_stick.Param("StickX", sizeof(float));
    g_stick.Param("StickY", sizeof(float));
    g_diver = t[0];
    g_openWaterClass = t[2];
    g_discovery = &discovery;
    g_refl = &refl;
    g_code = &code;
    log::Line("steering: ABZU's diver is swum and turned by the first-person view");
}

}  // namespace uht::abzu
