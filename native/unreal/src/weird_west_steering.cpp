// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "weird_west_steering.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "mouse_look.h"
#include "raw_mouse.h"
#include "process_event_hook.h"
#include "steering_view.h"
#include <cameraunlock/unreal/ue_call.h>
#include "ue_engine.h"

#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "aim_hold.h"

namespace uht::weird_west {
namespace {

namespace log = ::cameraunlock::logging;

// Weird West is Unreal Engine 4: its vectors and rotators are floats.
using steering::Rot3f;
using steering::Vec3f;
using steering::kDegToRad;
// UE4's FTransform as a reflected function hands it back: a rotation, a
// translation and a scale, four floats each.
constexpr std::int32_t kFloatTransformSize = 0x30;

constexpr double kPitchLimit = 80.0;
// How far along the view the aim point is looked for, and where it is put when
// nothing is there.
constexpr double kAimReachCm = 5000.0;
// The most the controller's yaw is set off the view's so that the shot leaves
// along the view (2.4 deg was needed with the pistol).
constexpr double kMaxAimTurn = 8.0;
// How quickly the shot's miss is taken up: about this many seconds for most
// of it, whatever the frame rate, slow beside the frames the game takes to
// turn the shot after the controller.
constexpr double kAimTurnSeconds = 0.2;
// Nearer than this, across the ground, the point the view looks at says
// little about which way to shoot (looking down at the feet, or at a wall
// close by), so the shot is sent along the view's yaw.
constexpr double kAimNearCm = 150.0;
// The view turning by more than this in a frame is the mouse turning it; the
// game's shot lags a turn, so its miss then is not taken up.
constexpr double kTurningDeg = 0.01;

constexpr int kSeats = 4;
// How far towards the picture's edge the aim cross may be put, as the pinned
// cursor is (mouse_look.cpp kRestLimit).
constexpr double kMarkLimit = 0.9;

struct Seat {
    std::uintptr_t controller = 0;
    std::uintptr_t pawn = 0;
    bool active = false;
    // The view last went back to the game's camera because a gate held it (a
    // menu, a cutscene, a conversation), not because first person was switched off.
    bool held = false;
    double yaw = 0, pitch = 0;
    // While aiming: how far the controller's yaw is set off the view's, so
    // that the shot leaves along the view.
    bool aiming = false;
    double aimTurn = 0;
    double aimYaw = 0;  // the view's yaw when the shot was last looked at
    std::chrono::steady_clock::time_point aimAt{};
    // Where the point the view looks at falls in the game window, in its
    // client pixels; what the game's mouse position answers.
    bool marked = false;
    float markX = 0, markY = 0;
};
std::array<Seat, kSeats> g_seats{};
// Why the view must stay the game's; empty while it can be steered.
std::string g_rejected;

void Reject(std::string why) {
    g_rejected = std::move(why);
    log::Line("steering: off, the view is the game's: %s", g_rejected.c_str());
}

cu::ScriptFunction g_actorRotation;
cu::ScriptFunction g_lastAim;
std::int32_t g_cameraManager = 0;
std::int32_t g_controlRotation = 0;
// From the camera manager to its cached view's rotation.
std::int32_t g_cachedRotation = 0;
// ModifyMoveInput's parameters: the move as the game made it, and as it comes back.
std::int32_t g_move = 0;
std::int32_t g_modified = 0;
const ue::Discovery* g_discovery = nullptr;
const cu::Reflection* g_refl = nullptr;
std::uintptr_t g_novaController = 0;
// The controller classes whose events are followed, and the events.
std::vector<std::uintptr_t> g_followed;
std::vector<std::uintptr_t> g_followedEvents;
#ifdef UHT_DEV_INPUT
cu::ScriptFunction g_actorLocation;
cu::ScriptFunction g_mousePosition;
cu::ScriptFunction g_underCursor;
std::int32_t g_hitLocation = 0;
#endif

template <class T>
T Read(std::uintptr_t at) {
    return *reinterpret_cast<const T*>(at);
}

// The game walks its character along its camera's yaw, and writing that yaw
// where the camera manager caches it does not change where it walks (seen
// 2026-11-03). The movement keys' moves pass through the controller's
// ModifyMoveInput event on their way to the pawn, so the move it hands back is
// turned there by the view's yaw less the camera's, about the vertical.
void OnModifyMoveInput(std::uintptr_t controller, void* params) {
    for (Seat& s : g_seats) {
        if (!s.active || s.controller != controller) continue;
        auto* block = static_cast<std::uint8_t*>(params);
        Vec3f& v = *reinterpret_cast<Vec3f*>(block + g_modified);
        const std::uintptr_t manager = Read<std::uintptr_t>(controller + g_cameraManager);
        if (!manager) {
            static bool told = false;
            if (!told) log::Line("steering: the controller has no camera manager, so its moves walk along the game's camera");
            told = true;
            return;
        }
        const double camera = Read<Rot3f>(manager + g_cachedRotation).Yaw;
        const double turn = (s.yaw - camera) * kDegToRad;
        const double c = std::cos(turn), n = std::sin(turn);
        const float x = v.X, y = v.Y;
#ifdef UHT_DEV_INPUT
        static ULONGLONG last = 0;
        if (const ULONGLONG now = GetTickCount64(); (x != 0 || y != 0) && now - last >= 1000) {
            last = now;
            const Vec3f& move = *reinterpret_cast<const Vec3f*>(block + g_move);
            log::Line("steering move: player move (%.2f %.2f) came back (%.2f %.2f), camera yaw %.1f, view yaw %.1f, turned to (%.2f %.2f)",
                      move.X, move.Y, x, y, camera, s.yaw, x * c - y * n, x * n + y * c);
        }
#endif
        v.X = static_cast<float>(x * c - y * n);
        v.Y = static_cast<float>(x * n + y * c);
        return;
    }
}

// The character turns to the controller's rotation, which the game sets from
// its aim cursor each tick; written after the controller Blueprint's tick, the
// character faces the view, aiming or not (seen 2026-11-03: at view yaw 90 and
// 180 it faced 92.7 and -176.6 with the aim button held).
void OnTick(std::uintptr_t controller, void*) {
    for (const Seat& s : g_seats) {
        if (!s.active || s.controller != controller) continue;
        auto& r = *reinterpret_cast<Rot3f*>(controller + g_controlRotation);
        r.Yaw = static_cast<float>(s.yaw + (s.aiming ? s.aimTurn : 0.0));
        return;
    }
}

// APlayerController::GetMousePosition. The game draws its aim cross on the
// ground under its mouse position (GetHitResultUnderConstrainedCursorByChannel
// asks GetMousePosition, then deprojects it), and in first person that
// position is not where the view looks: in a rig it read (0,0) and the cross
// stayed about 1.4 m ahead of the character (2026-11-03). For a controller
// steered from the eye it answers the point the view looks at, held inside the
// picture as the pinned cursor is.
using GetMousePositionFn = bool (*)(std::uintptr_t controller, float* x, float* y);
GetMousePositionFn g_getMousePosition = nullptr;

bool GetMousePositionDetour(std::uintptr_t controller, float* x, float* y) {
    for (const Seat& s : g_seats) {
        if (!s.active || s.controller != controller || !s.marked) continue;
        *x = s.markX;
        *y = s.markY;
        return true;
    }
    return g_getMousePosition(controller, x, y);
}

// Other PlayerController natives, whose thunks' calls on the controller tell
// GetMousePosition's thunk's checks from the function it wraps.
constexpr const char* kOtherControllerNatives[] = {"/Script/Engine.PlayerController:GetInputMouseDelta",
                                                   "/Script/Engine.PlayerController:GetViewportSize",
                                                   "/Script/Engine.PlayerController:GetInputAnalogStickState"};

void DetourMousePosition(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code) {
    const cu::Objects& o = discovery.objects;
    const char* path = "/Script/Engine.PlayerController:GetMousePosition";
    const std::uintptr_t fn = o.FindPath(path);
    if (!fn) throw std::runtime_error(std::string(path) + " is not loaded");
    std::set<std::uintptr_t> helpers;
    int others = 0;
    for (const char* other : kOtherControllerNatives) {
        const std::uintptr_t f = o.FindPath(other);
        if (!f) continue;
        ++others;
        const auto calls = ue::ThisCallsOf(*o.mem, code, code.Map(), refl.NativeFunc(f));
        helpers.insert(calls.begin(), calls.end());
    }
    if (others < 2) throw std::runtime_error("fewer than two other PlayerController natives are loaded to tell its helpers by");
    std::string why;
    const std::uintptr_t target = ue::FindThisCall(*o.mem, code, code.Map(), refl.NativeFunc(fn), helpers, why);
    if (!target) throw std::runtime_error(std::string(path) + ": " + why);
    cameraunlock::hooks::InitializeHooksOrThrow();
    void* t = reinterpret_cast<void*>(target);
    cameraunlock::hooks::CreateHookOrThrow(t, &GetMousePositionDetour, &g_getMousePosition, "GetMousePosition");
    cameraunlock::hooks::EnableHookOrThrow(t, "GetMousePosition");
    log::Line("steering: detoured GetMousePosition at RVA 0x%llx, so the game's aim cross is drawn where the view looks",
              static_cast<unsigned long long>(target - code.Map().base));
}

#ifdef UHT_DEV_INPUT
// Dev builds: once a second, where the view faces, where the character faces,
// where the game's camera faces and where the cursor is held, so a scripted run
// reads the steering off the log.
void Probe(const Frame& frame, const cu::FVector& aim, bool valid, double x, double y) {
    static ULONGLONG last = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - last < 1000) return;
    last = now;
    cu::ScriptFunction::Frame facing(g_actorRotation);
    facing.Call(frame.pawn);
    cu::ScriptFunction::Frame at(g_actorLocation);
    at.Call(frame.pawn);
    const Vec3f p = at.Get<Vec3f>("ReturnValue");
    const std::uintptr_t manager = Read<std::uintptr_t>(frame.controller + g_cameraManager);
    cu::ScriptFunction::Frame mouse(g_mousePosition);
    mouse.Call(frame.controller);
    cu::ScriptFunction::Frame under(g_underCursor);
    under.Call(frame.controller);
    const Vec3f hit = *reinterpret_cast<const Vec3f*>(under.Bytes("HitResult") + g_hitLocation);
    log::Line("steering probe: game mouse %s (%.0f %.0f), under the cursor %s (%.0f %.0f %.0f)", mouse.Get<bool>("ReturnValue") ? "at" : "none",
              mouse.Get<float>("LocationX"), mouse.Get<float>("LocationY"), under.Get<bool>("ReturnValue") ? "hit" : "nothing", hit.X, hit.Y, hit.Z);
    log::Line("steering probe: player %d view yaw %.1f pitch %.1f | character at (%.0f %.0f %.0f) yaw %.1f | cached yaw %.1f | "
              "drawn yaw %.1f pitch %.1f | aim (%.0f %.0f %.0f) at %s %.2f %.2f",
              frame.player + 1, frame.facing.Yaw, frame.facing.Pitch, p.X, p.Y, p.Z, facing.Get<Rot3f>("ReturnValue").Yaw,
              manager ? Read<Rot3f>(manager + g_cachedRotation).Yaw : 0.0f,
              frame.viewRotation.Yaw, frame.viewRotation.Pitch, aim.X, aim.Y, aim.Z, valid ? "ndc" : "(off the picture)", x, y);
}
#endif

// While the aim button is held the game's shot leaves a little off the
// controller's yaw (with the pistol, 2026-11-04: the body sat 2.2 to 2.5 deg
// off it, and the shot settled on the view with the controller 2.4 deg the
// other side), so with the controller on the view the shot misses what the
// view looks at. The game's own last aim says where the shot leaves from and which way;
// the controller's yaw is turned until it leaves towards `aim`, the point the
// view looks at. Only the yaw: the game's shots keep their own height. While
// the game has a fire target (its aim assist, which took a bottle 11 deg off
// the view, seen 2026-11-04) it aims the shot at that target whatever the
// controller's yaw, and while the mouse turns the view the shot lags it, so
// the turn is held as it was then.
void AimShot(Seat& seat, std::uintptr_t controller, const cu::FVector& aim) {
    // Follow refused a controller that is not a NovaPlayerController; its
    // function must not be called on another class.
    if (!g_rejected.empty()) {
        seat.aiming = false;
        return;
    }
    cu::ScriptFunction::Frame last(g_lastAim);
    last.Call(controller);
    const bool aiming = last.Get<bool>("bIsAiming");
    const auto now = std::chrono::steady_clock::now();
    const double seconds = seat.aiming ? std::chrono::duration<double>(now - seat.aimAt).count() : 0.0;
    const double turned = std::abs(std::remainder(seat.yaw - seat.aimYaw, 360.0));
    seat.aimAt = now;
    seat.aimYaw = seat.yaw;
    // UE4's FTransform: the rotation quaternion (X, Y, Z, W), then the translation, as floats.
    const auto* t = reinterpret_cast<const float*>(last.Bytes("AimStartTransform"));
    const cu::FVector along = cu::QuatRotateVec({t[0], t[1], t[2], t[3]}, {1, 0, 0});
    // Not aiming, or no way the shot goes yet: the view's own yaw is written.
    seat.aiming = aiming && (along.X != 0 || along.Y != 0);
    if (!seat.aiming) return;
    const cu::FVector from{t[4], t[5], t[6]};
    const bool targeted = *reinterpret_cast<const std::uintptr_t*>(last.Bytes("FireTarget")) != 0;
    const double shot = std::atan2(along.Y, along.X) / kDegToRad;
    const double dx = aim.X - from.X, dy = aim.Y - from.Y;
    const double wanted = std::hypot(dx, dy) < kAimNearCm ? seat.yaw : std::atan2(dy, dx) / kDegToRad;
    const double miss = std::remainder(wanted - shot, 360.0);
    if (!targeted && turned <= kTurningDeg)
        seat.aimTurn = std::clamp(seat.aimTurn + miss * std::min(1.0, seconds / kAimTurnSeconds), -kMaxAimTurn, kMaxAimTurn);
#ifdef UHT_DEV_INPUT
    static ULONGLONG lastLine = 0;
    if (const ULONGLONG tick = GetTickCount64(); tick - lastLine >= 1000) {
        lastLine = tick;
        log::Line("steering aim: shot from (%.0f %.0f %.0f) yaw %.2f pitch %.2f, wanted yaw %.2f (to %.0f %.0f %.0f), view yaw %.2f, "
                  "controller set %.2f off, fire target %s",
                  from.X, from.Y, from.Z, shot, std::asin(std::clamp(along.Z, -1.0, 1.0)) / kDegToRad, wanted, aim.X, aim.Y, aim.Z,
                  seat.yaw, seat.aimTurn, targeted ? "set (turn held)" : "none");
    }
#endif
}

// The ModifyMoveInput and ReceiveTick each class of a controller's chain
// declares, the controller's own class first; 0 where a class declares none.
struct ChainEvents {
    std::vector<std::uintptr_t> moves, ticks;
};

ChainEvents EventsOf(std::uintptr_t cls) {
    const auto& objects = g_discovery->objects;
    std::vector<std::uintptr_t> chain;
    for (std::uintptr_t c = cls; c; c = g_refl->Super(c)) chain.push_back(c);
    ChainEvents found{std::vector<std::uintptr_t>(chain.size(), 0), std::vector<std::uintptr_t>(chain.size(), 0)};
    objects.ForEach([&](std::uintptr_t obj) {
        const auto at = std::find(chain.begin(), chain.end(), objects.Outer(obj));
        if (at == chain.end() || objects.ClassName(obj) != "Function") return false;
        const std::string n = objects.Name(obj);
        if (n == "ModifyMoveInput") found.moves[static_cast<std::size_t>(at - chain.begin())] = obj;
        if (n == "ReceiveTick") found.ticks[static_cast<std::size_t>(at - chain.begin())] = obj;
        return false;
    });
    return found;
}

// The one declared nearest the controller's own class, or 0.
std::uintptr_t Nearest(const std::vector<std::uintptr_t>& declared) {
    const auto at = std::find_if(declared.begin(), declared.end(), [](std::uintptr_t e) { return e != 0; });
    return at == declared.end() ? 0 : *at;
}

// ProcessEvent is handed the ModifyMoveInput and ReceiveTick nearest the
// controller's class, the Blueprint's where it has its own, so those are the
// ones followed. A Blueprint class can load after Install, so this is looked up
// per class.
void Follow(std::uintptr_t controller) {
    const auto& objects = g_discovery->objects;
    const std::uintptr_t cls = objects.Class(controller);
    if (std::find(g_followed.begin(), g_followed.end(), cls) != g_followed.end()) return;
    if (!g_refl->IsA(cls, g_novaController))
        throw std::runtime_error(objects.PathName(cls) + " is not a NovaPlayerController, so its moves cannot be followed");
    const ChainEvents declared = EventsOf(cls);
    // Actor declares ReceiveTick too; only the controller Blueprint's own runs
    // after the tick that sets the rotation.
    const std::uintptr_t tick = Nearest(declared.ticks);
    if (!tick || !g_refl->IsA(objects.Outer(tick), g_novaController))
        throw std::runtime_error(objects.PathName(cls) + " has no ReceiveTick of its own");
    const std::uintptr_t event = Nearest(declared.moves);
    if (!event) throw std::runtime_error(objects.PathName(cls) + " has no ModifyMoveInput");
    const auto move = g_refl->Find(event, "Move");
    const auto modified = g_refl->Find(event, "Modified");
    if (!move || !modified || move->offset != g_move || modified->offset != g_modified)
        throw std::runtime_error(objects.PathName(event) + " lays out Move and Modified unlike NovaPlayerController's");
    const auto followed = [](std::uintptr_t f) {
        return std::find(g_followedEvents.begin(), g_followedEvents.end(), f) != g_followedEvents.end();
    };
    const bool newEvent = !followed(event), newTick = !followed(tick);
    if (process_event::FreeSlots() < static_cast<std::size_t>(newEvent) + static_cast<std::size_t>(newTick))
        throw std::runtime_error("no ProcessEvent callback slots are left for " + objects.PathName(cls));
    if (newEvent) {
        process_event::CallAfter(g_discovery->processEvent, event, &OnModifyMoveInput);
        g_followedEvents.push_back(event);
    }
    if (newTick) {
        process_event::CallAfter(g_discovery->processEvent, tick, &OnTick);
        g_followedEvents.push_back(tick);
    }
    g_followed.push_back(cls);
    log::Line("steering: follows %s and %s", objects.PathName(event).c_str(), objects.PathName(tick).c_str());
}

// The view went back to the game's camera: the mouse is the game's again.
void Released(const Frame& frame, Seat& seat) {
    // Switched off, even while a gate held it: switched on again it starts from the character.
    if (frame.switchedOff) {
        seat.held = false;
        seat.aimTurn = 0;
    }
    seat.marked = false;
    if (seat.active) {
        mouse_look::Take(false);
        if (!frame.switchedOff) seat.held = true;
        log::Line("steering: player %d is back on the game's camera, steering and aim", frame.player + 1);
    }
    seat.active = false;
}

// NovaPlayerController:GetLastAimResult, which says where the game's shot
// leaves from and which way. Throws when it does not hand back what AimShot reads.
void FindLastAim(const ue::Discovery& discovery, const cu::Reflection& refl) {
    g_lastAim = cu::ScriptFunction(refl, discovery.processEvent, "/Script/Nova.NovaPlayerController:GetLastAimResult");
    const cu::Field& aiming = g_lastAim.Param("bIsAiming");
    const cu::Field& start = g_lastAim.Param("AimStartTransform");
    const cu::Field& target = g_lastAim.Param("FireTarget");
    if (aiming.type != "BoolProperty" || aiming.size != 1 || start.type != "StructProperty" ||
        start.size != kFloatTransformSize || discovery.objects.Name(refl.PropertyStruct(start)) != "Transform" ||
        target.type != "ObjectProperty" || target.size != static_cast<std::int32_t>(sizeof(std::uintptr_t)))
        throw std::runtime_error("NovaPlayerController.GetLastAimResult does not hand back bIsAiming, a float Transform "
                                 "AimStartTransform and a FireTarget object");
}

}  // namespace

const std::string& Rejected() { return g_rejected; }

cu::FRotator CharacterFacing(std::uintptr_t pawn) {
    cu::ScriptFunction::Frame f(g_actorRotation);
    f.Call(pawn);
    return {0.0, f.Get<Rot3f>("ReturnValue").Yaw, 0.0};
}

cu::FRotator Facing(int player, std::uintptr_t controller, std::uintptr_t pawn) {
    Seat& s = g_seats[static_cast<std::size_t>(player)];
    const bool starting = !s.active || s.controller != controller;
    const bool resuming = starting && s.held && s.pawn == pawn;
    double yaw = s.yaw, pitch = s.pitch;
    mouse_look::Turn turn;
    if (starting) {
        try {
            Follow(controller);
        } catch (const std::exception& e) {
            Reject(std::string("the moves cannot be steered: ") + e.what());
        }
        // What the mouse did while the game's camera was up is not a turn.
        mouse_look::Take(false);
        if (!resuming) {
            yaw = CharacterFacing(pawn).Yaw;
            pitch = 0;
            s.aimTurn = 0;
        }
    } else {
        turn = mouse_look::Take(raw_mouse::GameHasForeground());
    }
    s.controller = controller;
    s.pawn = pawn;
    s.yaw = std::remainder(yaw + turn.yaw, 360.0);
    s.pitch = std::clamp(pitch + turn.pitch, -kPitchLimit, kPitchLimit);
    if (starting)
        log::Line("steering: player %d steers and aims by the first-person view, from yaw %.1f pitch %.1f, %s", player + 1, s.yaw,
                  s.pitch, resuming ? "where it was before a gate held it" : "the character's facing");
    return {s.pitch, s.yaw, 0.0};
}

void Settled(const Frame& frame, const Trace& trace) {
    Seat& seat = g_seats[static_cast<std::size_t>(frame.player)];
    if (!frame.drawn) {
        Released(frame, seat);
        return;
    }
    try {
        raw_mouse::ListenOn(frame.window);
    } catch (const std::exception& e) {
        Reject(std::string("the mouse cannot be read from the game window, so the view cannot be steered: ") + e.what());
        return;
    }
    seat.active = true;
    const cu::FVector& eye = frame.eye;
    const cu::FVector reach = steering::PointAlong(eye, steering::Ahead(frame.facing.Pitch, frame.facing.Yaw), kAimReachCm);
    const cu::FVector aim = trace(eye, reach).value_or(reach);
    AimShot(seat, frame.controller, aim);
    RECT client{};
    double x = 0, y = 0;
    bool valid = false;
    if (GetClientRect(frame.window, &client) && client.right > 0 && client.bottom > 0)
        valid = steering::Project(aim, frame.view, frame.viewRotation, frame.fov, frame.fovAxis, client.right, client.bottom, x, y);
    // Off the picture (looking steeply up or down), the cross stays where it last was.
    if (valid) {
        seat.marked = true;
        seat.markX = static_cast<float>((std::clamp(x, -kMarkLimit, kMarkLimit) + 1.0) * 0.5 * client.right);
        seat.markY = static_cast<float>((1.0 - std::clamp(y, -kMarkLimit, kMarkLimit)) * 0.5 * client.bottom);
    }
#ifdef UHT_DEV_INPUT
    Probe(frame, aim, valid, x, y);
#endif
    if (!raw_mouse::GameHasForeground()) return;
    // The mouse turns the view, so the cursor is pinned inside the window, on
    // the point the view looks at.
    mouse_look::Rest(frame.window, valid, x, y, 0.0);
}

void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code) {
    if (discovery.layout.realSize != 4) throw std::runtime_error("this build's vectors are doubles; Weird West is UE4's floats");
    const std::uintptr_t pe = discovery.processEvent;
    g_actorRotation = cu::ScriptFunction(refl, pe, "/Script/Engine.Actor:K2_GetActorRotation");
    g_actorRotation.Param("ReturnValue", sizeof(Rot3f));
    FindLastAim(discovery, refl);
    const auto t = discovery.objects.FindPaths({"/Script/Engine.PlayerController", "/Script/Engine.PlayerCameraManager",
                                                "/Script/Engine.CameraCacheEntry", "/Script/Nova.NovaPlayerController",
                                                "/Script/Nova.NovaPlayerController:ModifyMoveInput"});
    if (!t[0] || !t[1] || !t[2] || !t[3] || !t[4])
        throw std::runtime_error("PlayerController, PlayerCameraManager, CameraCacheEntry, NovaPlayerController or its "
                                 "ModifyMoveInput is not loaded");
    const auto manager = refl.Find(t[0], "PlayerCameraManager");
    const auto cache = refl.Find(t[1], "CameraCachePrivate");
    const auto pov = refl.Find(t[2], "POV");
    const auto move = refl.Find(t[4], "Move");
    const auto modified = refl.Find(t[4], "Modified");
    if (!manager || !cache || !pov) throw std::runtime_error("the camera manager's cached view is not reflected");
    if (!move || !modified || move->size != static_cast<std::int32_t>(sizeof(Vec3f)) ||
        modified->size != static_cast<std::int32_t>(sizeof(Vec3f)))
        throw std::runtime_error("NovaPlayerController.ModifyMoveInput does not take a Move and a Modified vector");
    g_cameraManager = manager->offset;
    const auto control = refl.Find(t[0], "ControlRotation");
    if (!control || control->size != static_cast<std::int32_t>(sizeof(Rot3f)))
        throw std::runtime_error("PlayerController.ControlRotation is not a float rotator");
    g_controlRotation = control->offset;
    g_cachedRotation = cache->offset + pov->offset + discovery.viewInfo.rotation;
    g_move = move->offset;
    g_modified = modified->offset;
    g_novaController = t[3];
    g_discovery = &discovery;
    g_refl = &refl;
    try {
        DetourMousePosition(discovery, refl, code);
    } catch (const std::exception& e) {
        hold::Missing("crosshair", std::string("the game's aim cross cannot be put where the view looks: ") + e.what());
    }
#ifdef UHT_DEV_INPUT
    g_actorLocation = cu::ScriptFunction(refl, pe, "/Script/Engine.Actor:K2_GetActorLocation");
    g_mousePosition = cu::ScriptFunction(refl, pe, "/Script/Engine.PlayerController:GetMousePosition");
    g_underCursor = cu::ScriptFunction(refl, pe, "/Script/Nova.NovaPlayerController:GetHitResultUnderConstrainedCursorByChannel");
    const auto location = refl.Find(refl.PropertyStruct(g_underCursor.Param("HitResult")), "Location");
    if (!location) throw std::runtime_error("HitResult has no Location");
    g_actorLocation.Param("ReturnValue", sizeof(Vec3f));
    g_mousePosition.Param("LocationX", sizeof(float));
    g_mousePosition.Param("LocationY", sizeof(float));
    g_mousePosition.Param("ReturnValue", sizeof(bool));
    g_underCursor.Param("ReturnValue", sizeof(bool));
    g_hitLocation = location->offset;
    // The cursor is pinned with SetCursorPos, so a scripted session has to see it land.
    dev::LetGameMoveScriptedCursor();
#endif
    log::Line("steering: Weird West's moves are turned from the camera's yaw to the first-person view's, and the "
              "character faces the view");
}

}  // namespace uht::weird_west
