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
    bool active = false;
    BodyCheck check;
    Look look;
    std::chrono::steady_clock::time_point at{};
};
View g_view;  // game thread, as the step is
Stroke g_stroke;
std::uint64_t g_atEyeMs = 0;
#ifdef UHT_DEV_INPUT
DWORD g_viewThread = 0;
#endif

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

cu::FQuat4d ViewTurn() { return cu::QuatFromEulerDeg(g_view.look.Pitch(), g_view.look.Yaw(), 0.0); }

// Whether the diver swims by the player's own keys in open water, and not by a script or towards something.
bool Swims() {
    return At<std::uintptr_t>(g_view.movement + g_at.current) == At<std::uintptr_t>(g_view.movement + g_at.openWater) &&
           !Asks(g_hasController, g_view.movement) && !Asks(g_hasTarget, g_view.movement);
}

void StepDetour(std::uintptr_t mode, float seconds, Before* before) {
    // The mode first: that of another diver says the one the view was on may be gone, its movement with it.
    const bool ours = g_view.active && g_view.check.Passed() && GetTickCount64() - g_atEyeMs < kStaleMs && mode == g_view.mode && Swims();
    if (!ours) {
        g_stroke.LetGo();
        return g_step(mode, seconds, before);
    }
    Body& body = At<Body>(g_view.movement + g_at.body);
    const std::uintptr_t controller = g_view.controller;
    const Keys keys = KeysOf(*before, At<bool>(controller + g_at.invertX), At<bool>(controller + g_at.invertY),
                             At<float>(controller + g_at.swim + kSwimHeldAfter));
    const cu::FQuat4d view = ViewTurn();
#ifdef UHT_DEV_INPUT
    const cu::FRotator is = cu::QuatToRotator(TurnOf(body));
#endif
    Swim(body, *before, g_stroke, view, keys, At<float>(controller + g_at.swim), seconds, [&] { g_step(mode, seconds, before); });
#ifdef UHT_DEV_INPUT
    static ULONGLONG last = 0;
    if (const ULONGLONG now = GetTickCount64(); now - last >= 500) {
        last = now;
        const cu::FVector along = cu::QuatRotateVec(cu::QuatInv(view), {body.velocity.X, body.velocity.Y, body.velocity.Z});
        log::Line("steering probe: view yaw %.1f pitch %.1f | body yaw %.1f pitch %.1f roll %.1f | keys right %.2f ahead %.2f | "
                  "moving ahead %.0f right %.0f up %.0f of the view | thread %lu, the view's %lu",
                  g_view.look.Yaw(), g_view.look.Pitch(), is.Yaw, is.Pitch, is.Roll, keys.right, keys.ahead, along.X, along.Y, along.Z,
                  GetCurrentThreadId(), g_viewThread);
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

// Whether the body is where it is taken to be: turned as the actor is, and moving as the movement says.
bool BodyIsThere(std::uintptr_t pawn, std::uintptr_t movement) {
    const Body& body = At<Body>(movement + g_at.body);
    cu::ScriptFunction::Frame rotation(g_rotation), velocity(g_velocity);
    rotation.Call(pawn);
    velocity.Call(movement);
    const Rot3f r = rotation.Get<Rot3f>("ReturnValue");
    const Vec3f v = velocity.Get<Vec3f>("ReturnValue");
    const cu::FQuat4d is = TurnOf(body), want = cu::QuatFromEulerDeg(r.Pitch, r.Yaw, r.Roll);
    const double same = std::fabs(is.X * want.X + is.Y * want.Y + is.Z * want.Z + is.W * want.W);
    return same > 0.99 && v.X == body.velocity.X && v.Y == body.velocity.Y && v.Z == body.velocity.Z;
}

// Takes up `pawn`; says why where it is not a diver ready to swim, as while a level comes in. Throws where the game is
// not the one this was made for.
std::string Follow(std::uintptr_t controller, std::uintptr_t pawn) {
    const auto& objects = g_discovery->objects;
    if (!g_refl->IsA(objects.Class(pawn), g_diver)) return objects.ClassName(pawn) + " is not the diver";
    const std::uintptr_t movement = At<std::uintptr_t>(pawn + g_at.movement);
    if (!movement) return "the diver has no movement";
    const std::uintptr_t mode = At<std::uintptr_t>(movement + g_at.openWater);
    if (!mode) return "the diver's movement has no open water mode";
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
    g_view.check = {};
    return {};
}

}  // namespace

const std::string& Rejected() { return g_rejected; }

cu::FRotator CharacterFacing(std::uintptr_t pawn) {
    cu::ScriptFunction::Frame f(g_rotation);
    f.Call(pawn);
    const Rot3f r = f.Get<Rot3f>("ReturnValue");
    return {std::clamp(static_cast<double>(r.Pitch), -Look::kPitchLimit, Look::kPitchLimit), r.Yaw, 0.0};
}

std::optional<cu::FRotator> Facing(std::uintptr_t controller, std::uintptr_t pawn, HWND window, std::string& why) {
    const bool same = g_view.pawn == pawn && g_view.controller == controller && cu::Live(g_discovery->objects, pawn, g_view.pawnIndex);
    const auto now = std::chrono::steady_clock::now();
    const auto refuse = [&](const char* what) {
        Reject(what);
        why = g_rejected;
        return std::nullopt;
    };
    if (!window) {
        why = "the game's window is not known yet";
        return std::nullopt;
    }
    try {
        raw_mouse::ListenOn(window);
    } catch (const std::exception& e) {
        return refuse((std::string("the mouse cannot be read from the game window: ") + e.what()).c_str());
    }
    if (!g_view.active || !same) {
        // What the mouse did while the game's camera was up is not a turn.
        mouse_look::Take(false);
        try {
            if (why = Follow(controller, pawn); !why.empty()) return std::nullopt;
        } catch (const std::exception& e) {
            return refuse(e.what());
        }
        const bool resumes = g_view.look.Start(same, CharacterFacing(pawn), TurnOf(At<Body>(g_view.movement + g_at.body)));
        g_view.active = true;
        log::Line("steering: the diver swims by the first-person view, from yaw %.1f pitch %.1f, %s", g_view.look.Yaw(), g_view.look.Pitch(),
                  resumes ? "where it was before a gate held it" : "the way the body points");
    } else {
        const bool swims = Swims();
        if (swims && !g_view.check.Passed()) {
            g_view.check.Seen(BodyIsThere(pawn, g_view.movement));
            if (g_view.check.Broken()) return refuse("the diver's movement does not keep the body where this build is known to");
        }
        g_view.look.Follow(!swims, TurnOf(At<Body>(g_view.movement + g_at.body)));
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
        g_view.look.Turn(x * (mouse.yaw + by.yaw), y * mouse.pitch - by.pitch);
    }
    g_view.at = now;
    g_atEyeMs = GetTickCount64();
#ifdef UHT_DEV_INPUT
    g_viewThread = GetCurrentThreadId();
#endif
    return cu::FRotator{g_view.look.Pitch(), g_view.look.Yaw(), 0.0};
}

void LetGo(bool flies) {
    if (flies) g_view.look.LetGo(true);
    if (!g_view.active) return;
    g_view.active = false;
    g_view.look.LetGo(flies);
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
