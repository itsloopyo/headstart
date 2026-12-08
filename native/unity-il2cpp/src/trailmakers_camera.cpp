// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "trailmakers_camera.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <stdexcept>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "vector3.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

// The game blends its cameras; below this much of its first-person one, another is in the picture.
constexpr double kFirstPersonness = 0.99;
// A seat's first-person camera is near the driver's head; a camera block's can be anywhere on the vehicle.
constexpr float kSeatEyeM = 1.5f;
// The game's camera is at the eye a frame or two after it is put on: it is waited for this long.
constexpr unsigned long long kTakeMs = 250;

// The player's own character while it is kept drawn, and whether the game's camera key picked
// a seat camera since the last frame.
std::atomic<il::Object*> g_shown{nullptr};
std::atomic<bool> g_picked{false};
std::size_t g_indexOffset = 0;
// The player's own seat camera while first person is on over it, else -1.
std::atomic<int> g_players{-1};
std::size_t g_beforeChallengeOffset = 0;

using SuppressedFn = bool (*)(il::Object*, const il::Method*);
using CyclingFn = void (*)(il::Object*, il::Object*, const il::Method*);
using ForceFn = void (*)(il::Object*, const il::Method*);
SuppressedFn g_suppressed = nullptr;
ForceFn g_force = nullptr;
CyclingFn g_cycling = nullptr;

template <class T>
T& At(il::Object* o, std::size_t offset) {
    return *reinterpret_cast<T*>(reinterpret_cast<char*>(o) + offset);
}

bool SuppressedDetour(il::Object* self, const il::Method* m) { return self != g_shown.load() && g_suppressed(self, m); }

void CyclingDetour(il::Object* self, il::Object* input, const il::Method* m) {
    const int before = At<int>(self, g_indexOffset);
    g_cycling(self, input, m);
    if (At<int>(self, g_indexOffset) != before) g_picked.store(true);
}

// Challenge_Client.SetForceCameraMode keeps the seat's camera to save it as the player's when the
// challenge ends, so it is given the player's own.
void ForceDetour(il::Object* self, const il::Method* m) {
    const int players = g_players.load();
    int& kept = At<int>(self, g_beforeChallengeOffset);
    const int before = kept;
    // It writes the field only for a player in a challenge that forces a camera.
    static constexpr int kUnwritten = -1000;
    struct Settle {
        int& kept;
        int before, players;
        // Run on a throw out of the game's method too.
        ~Settle() {
            if (kept == kUnwritten) kept = before;
            else if (players >= 0) kept = players;
        }
    } settle{kept, before, players};
    kept = kUnwritten;
    g_force(self, m);
}

il::Class* Type(Runtime& rt, const char* name) {
    il::Class* c = rt.Find(name);
    if (!c) throw std::runtime_error(std::string("the game has no type ") + name);
    return c;
}

std::size_t Offset(Runtime& rt, const char* type, const char* field, const char* fieldType) {
    il::Field* f = rt.FieldOf(Type(rt, type), field, false);
    if (!f) throw std::runtime_error(std::string(type) + " has no " + field);
    const std::string is = rt.FullName(rt.Api().class_from_type(rt.Api().field_get_type(f)));
    if (is != fieldType) throw std::runtime_error(std::string(type) + "." + field + " is a " + is + ", not a " + fieldType);
    return rt.Api().field_get_offset(f);
}

const il::Method* Compiled(Runtime& rt, const char* type, const char* name, int params) {
    const il::Method* m = rt.MethodOf(Type(rt, type), name, params, false);
    if (!m || !m->pointer) throw std::runtime_error(std::string(type) + " has no compiled " + name);
    return m;
}

void Hook(const il::Method* m, void* detour, void** original, const char* what) {
    cameraunlock::hooks::CreateHookOrThrow(m->pointer, detour, original, what);
    cameraunlock::hooks::EnableHookOrThrow(m->pointer, what);
}

// A path from the local player.
MemberPath Player(const std::string& rest) { return MemberPath::Parse("find(TrailmakersCore_Client).LocalPlayer" + rest); }

}  // namespace

TrailmakersCamera::TrailmakersCamera(Runtime& rt, Engine& engine, Body& body, const profile::TrailmakersCamera& section, const Runtime::Roots& roots)
    : rt_(rt),
      engine_(engine),
      body_(body),
      section_(section),
      roots_(roots),
      character_(Player(".Character")),
      movement_(Player(".Character.CharacterMovement")),
      inSeat_(Player(".Character.CharacterMovement.IsInSeat")),
      swimming_(Player(".Character.CharacterMovement.IsSwimmingOrDiving")),
      zeroG_(Player(".Character.CharacterMovement.IsInZeroG")),
      footCam_(Player(".Character.CharacterMovement.FirstPersonCam")),
      mesh_(Player(".Character.m_currentCharacterMesh")),
      head_(Player(".Character.m_currentCharacterMesh.CharacterModel.HeadAnchorTransform")),
      controlled_(Player(".ControlledCam")),
      firstPersonness_(Player(".ControlledCam.m_currentSettings.FirstPersonness")),
      seats_(Player(".VehicleCameraSystem")),
      seat_(Player(".VehicleCameraSystem.m_seat")),
      locked_(Player(".VehicleCameraSystem.CycleCameraSuppressor.IsSuppressed")),
      controllers_(Player(".VehicleCameraSystem.m_camControllers")),
      seatCam_(Player(".VehicleCameraSystem.m_firstPersonCam")),
      chaseCam_(Player(".VehicleCameraSystem.m_chaseCam")),
      indexChanged_(Player(".VehicleCameraSystem.OnCameraIndexChanged")),
      add_(Compiled(rt, "Lightbulb.Pioneers.ControlledCamera", "AddBaseCameraController", 1)),
      fadeIn_(Compiled(rt, "Lightbulb.Pioneers.CamController", "FadeIn", 1)),
      fadeOut_(Compiled(rt, "Lightbulb.Pioneers.CamController", "FadeOut", 1)),
      footMode_(Offset(rt, "CharacterMovement_Client", "firstPersonMode", "System.Boolean")),
      seatIndex_(Offset(rt, "VehicleCameraSystem", "m_camControllerIndex", "System.Int32")) {
    const il::Method* suppressed = Compiled(rt, "TrailMakersCharacter_Client", "ShouldVisibilityBeSuppressed", 0);
    const il::Method* cycling = Compiled(rt, "VehicleCameraSystem", "CheckCameraCycling", 1);
    const il::Method* force = Compiled(rt, "Challenge_Client", "SetForceCameraMode", 0);
    g_indexOffset = seatIndex_;
    g_beforeChallengeOffset = Offset(rt, "Challenge_Client", "m_localPlayerCameraIndexBeforeChallenge", "System.Int32");
    Hook(force, reinterpret_cast<void*>(&ForceDetour), reinterpret_cast<void**>(&g_force), "Trailmakers' Challenge_Client.SetForceCameraMode");
    Hook(suppressed, reinterpret_cast<void*>(&SuppressedDetour), reinterpret_cast<void**>(&g_suppressed),
         "Trailmakers' TrailMakersCharacter_Client.ShouldVisibilityBeSuppressed");
    Hook(cycling, reinterpret_cast<void*>(&CyclingDetour), reinterpret_cast<void**>(&g_cycling), "Trailmakers' VehicleCameraSystem.CheckCameraCycling");
    log::Line("trailmakers: first person uses the game's own cameras, on foot and in a seat");
}

il::Object* TrailmakersCamera::Read(const MemberPath& path) {
    const PathValue v = rt_.Evaluate(path, roots_);
    if (v.Ok()) return v.value.object;
    if (v.status == PathStatus::Missing) once_.Line(path.text + v.detail, "first person: " + path.text + " unreadable: " + v.detail);
    return nullptr;
}

bool TrailmakersCamera::True(const MemberPath& path) {
    il::Object* o = Read(path);
    return o && rt_.Truthy({o, o->klass});
}

double TrailmakersCamera::Number(const MemberPath& path) {
    il::Object* o = Read(path);
    return o ? rt_.Number({o, o->klass}) : 0;
}

int TrailmakersCamera::IndexOf(const MemberPath& controller) {
    il::Object* list = Read(controllers_);
    il::Object* cam = Read(controller);
    if (!list || !cam) return -1;
    const std::vector<Value> items = rt_.Items({list, list->klass});
    for (std::size_t i = 0; i < items.size(); ++i)
        if (items[i].object == cam) return static_cast<int>(i);
    return -1;
}

trailmakers::Native TrailmakersCamera::ReadNative() {
    trailmakers::Native n;
    const bool picked = g_picked.exchange(false);
    walker_ = Read(movement_);
    system_ = Read(seats_);
    // Out of the seat, the player's camera is put back as the one the next seat starts with.
    if (system_ && switch_.PlayersCamera() >= 0 && !Read(seat_)) {
        // The game fades the seat's camera out as it is left, but not when the seat is destroyed.
        if (il::Object* cam = Read(seatCam_)) Fade(fadeOut_, cam);
        At<int>(system_, seatIndex_) = switch_.PlayersCamera();
        switch_.LeftSeat();
    }
    if (!walker_) return n;
    const bool footOn = At<bool>(walker_, footMode_);
    if (!True(inSeat_)) {
        n.place = walker_;
        n.on = footOn;
        return n;
    }
    const int firstPerson = system_ ? IndexOf(seatCam_) : -1;
    if (firstPerson < 0) return n;
    n.place = Read(seat_);
    n.seated = true;
    n.index = At<int>(system_, seatIndex_);
    n.on = n.index == firstPerson;
    n.playerPicked = picked;
    n.locked = True(locked_);
    return n;
}

void TrailmakersCamera::Invoke(const il::Method* m, il::Object* self, void* argument, const char* what) {
    void* args[] = {argument};
    il::Object* threw = nullptr;
    rt_.Api().runtime_invoke(m, self, args, &threw);
    if (threw) throw std::runtime_error(std::string("Trailmakers' ") + what + " threw " + il::Describe(threw));
}

void TrailmakersCamera::Fade(const il::Method* fade, il::Object* controller) {
    float seconds = 0;
    Invoke(fade, controller, &seconds, fade == fadeIn_ ? "CamController.FadeIn" : "CamController.FadeOut");
}

void TrailmakersCamera::Add(il::Object* controller) {
    il::Object* cam = Read(controlled_);
    if (!cam) throw std::runtime_error("Trailmakers' player has no ControlledCam");
    Invoke(add_, cam, controller, "ControlledCamera.AddBaseCameraController");
}

void TrailmakersCamera::RaiseIndex(int index) {
    il::Object* event = Read(indexChanged_);
    const il::Method* invoke = event ? rt_.MethodOf(event->klass, "Invoke", 1, false) : nullptr;
    if (!invoke) return;
    // Only the game's hint hears of it, and the camera is switched already, so a throw there is logged and no more.
    void* args[] = {&index};
    il::Object* threw = nullptr;
    rt_.Api().runtime_invoke(invoke, event, args, &threw);
    if (threw) once_.Line("hint", "first person: the game's OnCameraIndexChanged threw " + il::Describe(threw));
}

// The on-foot camera left on would be blended into the seat's, so with first person on it is
// faded out for the seat and comes back on leaving it. Its switch stays as the game has it.
void TrailmakersCamera::FootInSeat(bool seated, bool on) {
    if (footFaded_ != walker_) footFaded_ = nullptr;
    const bool out = seated && walker_ && At<bool>(walker_, footMode_) && (on || switch_.FootIsOurs());
    if (out == (footFaded_ != nullptr)) return;
    il::Object* cam = Read(footCam_);
    if (!cam) return;
    footFaded_ = out ? walker_ : nullptr;
    if (!out && !At<bool>(walker_, footMode_)) return;
    if (!out) Add(cam);
    Fade(out ? fadeOut_ : fadeIn_, cam);
}

// As CharacterMovement_Client.RunUpdate does on the game's camera key, without its message.
void TrailmakersCamera::SetFoot(bool on) {
    il::Object* cam = Read(footCam_);
    if (!cam) return;
    if (on) Add(cam);
    Fade(on ? fadeIn_ : fadeOut_, cam);
    At<bool>(walker_, footMode_) = on;
    RaiseIndex(on ? 1 : 0);
}

// As VehicleCameraSystem.SetCameraIndex does, without saving the index as the player's.
void TrailmakersCamera::SetSeat(int index) {
    il::Object* list = Read(controllers_);
    if (!list) return;
    const std::vector<Value> items = rt_.Items({list, list->klass});
    const int old = At<int>(system_, seatIndex_);
    const int count = static_cast<int>(items.size());
    if (index < 0 || index >= count || old < 0 || old >= count || rt_.Destroyed(items[index].object) || rt_.Destroyed(items[old].object)) {
        once_.Line("index", "first person: the seat has no camera " + std::to_string(index) + " to go to from " + std::to_string(old) + " of " +
                                std::to_string(count));
        return;
    }
    Fade(fadeOut_, items[old].object);
    At<int>(system_, seatIndex_) = index;
    Add(items[index].object);
    Fade(fadeIn_, items[index].object);
    if (index != old) RaiseIndex(index);
}

void TrailmakersCamera::Say(const std::string& why) {
    if (why == said_) return;
    said_ = why;
    if (!why.empty()) log::Line("first person: not at the eyes: %s", why.c_str());
}

void TrailmakersCamera::Frame(FirstPerson& firstPerson, const std::string& held, const Vector3& camera, const Quaternion& facing) {
    const trailmakers::Native n = ReadNative();
    FootInSeat(walker_ && True(inSeat_), firstPerson.On());
    const trailmakers::Act act = switch_.Step(n, firstPerson.On(), !held.empty());
    if (act.left) {
        firstPerson.Set(false);
        log::Line("first person: switched off with the game's own camera key");
    }
    if (act.set && !n.seated) SetFoot(*act.set);
    // With no camera to go back to (the player's saved one is first person), the chase camera.
    if (act.set && n.seated) SetSeat(*act.set ? IndexOf(seatCam_) : act.index >= 0 ? act.index : IndexOf(chaseCam_));
    g_players.store(switch_.PlayersCamera());

    const bool on = firstPerson.On();
    const bool wanted = on && held.empty() && walker_;
    const unsigned long long now = GetTickCount64();
    // Nothing is waited for in a seat whose camera cannot change.
    const bool stuck = n.seated && n.locked && !n.on;
    if (wanted && !wanted_ && !stuck) {
        taking_ = true;
        takeUntil_ = now + kTakeMs;
        swoops_ = !wasHeld_;
    }
    if (wanted && atEye_ && n.place != place_ && !stuck) {
        moving_ = true;
        takeUntil_ = now + kTakeMs;
    }
    place_ = n.place;
    if (now >= takeUntil_ || !wanted) taking_ = moving_ = false;
    // Let go by a gate, or given a character only now, the view cuts to the eye.
    wasHeld_ = !held.empty() || !walker_;
    wanted_ = wanted;
    g_shown.store(wanted ? Read(character_) : nullptr);
    atEye_ = false;
    il::Object* head = Read(head_);
    if (head) headAt_ = engine_.Position(head);
    if (!wanted) {
        Say(!on ? "" : !held.empty() ? held : "no character to see from");
        return;
    }
    const Quaternion yaw = Yaw(FacingYaw(facing));
    const Vector3 atHead = Sum(headAt_, Rotate(yaw, {0, static_cast<float>(section_.eyeUpM), static_cast<float>(section_.eyeForwardM)}));
    if (!head || Number(firstPersonness_) < kFirstPersonness) {
        if (head && moving_) {
            eye_ = atHead;
            atEye_ = true;
        } else if (!taking_) {
            Say(!head                  ? "the character has no head yet"
                : n.seated && n.locked ? "the game allows no camera change in this seat"
                                       : "the game draws another of its cameras");
        }
        return;
    }
    taking_ = moving_ = false;
    if (n.seated) {
        const Vector3 off = Difference(camera, headAt_);
        const float away = std::sqrt(off.x * off.x + off.y * off.y + off.z * off.z);
        if (away > kSeatEyeM) {
            Say("the game draws a camera away from the driver's head");
            return;
        }
        if (!once_.Said("seat"))
            once_.Line("seat", "first person: the seat's camera is " + std::to_string(away) + " m from the middle of the driver's head, " +
                                   std::to_string(off.y) + " m of it up");
        eye_ = camera;
    } else {
        // Swimming and floating lay the body along its way, so only an upright one is turned.
        il::Object* mesh = !True(swimming_) && !True(zeroG_) ? Read(mesh_) : nullptr;
        if (mesh) body_.FaceBody(engine_.TransformOf(mesh), yaw);
        // The turn swings the head about the body.
        eye_ = Sum(atHead, Difference(engine_.Position(head), headAt_));
    }
    atEye_ = true;
    Say("");
}

void TrailmakersCamera::Release() {
    g_shown.store(nullptr);
    g_players.store(-1);
    atEye_ = false;
    const trailmakers::Native n = ReadNative();
    if (footFaded_ && footFaded_ == walker_ && switch_.FootIsOurs()) At<bool>(walker_, footMode_) = false;
    FootInSeat(false, false);
    const trailmakers::Act act = switch_.Step(n, false, true);
    if (!act.set) return;
    if (n.seated) SetSeat(act.index >= 0 ? act.index : IndexOf(chaseCam_));
    else SetFoot(false);
}

}  // namespace uht::unity
