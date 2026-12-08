// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "flashlight.h"

#include <array>
#include <atomic>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "live_light.h"
#include "method.h"
#include "view_hook.h"
#include "view_setup.h"

namespace uht::source {
namespace {

namespace log = cameraunlock::logging;

using UpdateLightFn = void(__fastcall*)(UHT_THIS_TYPES, const float* pos, const float* dir, const float* right, const float* up,
                                        int distance);
UpdateLightFn g_original = nullptr;
const EngineClient* g_engine = nullptr;

// UpdateLight(entIndex, pos, dir, right, up, then five arguments passed on
// as they came, one of them the texture name: a slot each, pointer wide.
using ByEntityArg = std::uintptr_t;
using ByEntityFn = void(__fastcall*)(UHT_THIS_TYPES, int entIndex, const float* pos, const float* dir, const float* right,
                                     const float* up, ByEntityArg a, ByEntityArg b, ByEntityArg c, ByEntityArg d,
                                     ByEntityArg e);
constexpr std::size_t kMaxByEntity = 4;
std::array<ByEntityFn, kMaxByEntity> g_byEntity{};
// Each entity's flashlight is logged once, whether it follows or not; a game
// has a few dozen players at most.
std::set<int> g_seen, g_followed;

// Set on the thread running INFRA's held light's update, which has already
// turned its light: a stock UpdateLight it may reach is passed through as is.
thread_local bool t_inHeld = false;

// Off until every light hook the backend asked for is in: the hooks that went
// in before one that failed leave the light where the game aims it.
std::atomic<bool> g_live{false};

bool Live() { return g_live.load(std::memory_order_acquire); }

Vec3 V(const float* p) { return {p[0], p[1], p[2]}; }
void Put(const Vec3& v, float* out) {
    out[0] = static_cast<float>(v.x), out[1] = static_cast<float>(v.y), out[2] = static_cast<float>(v.z);
}

// Set while a local player's turned light goes through the game's UpdateLight:
// the eye it was handed and the drawn view's forward, for the shadow manager's
// detours to put the light the game makes back onto the view's axis.
struct OnView {
    bool armed = false;
    Vec3 eye;
    Vec3 viewForward;
};
thread_local OnView t_onView;
bool g_onViewLogged = false;
bool g_notAQuaternion = false;

class Arm {
public:
    Arm(const std::optional<FrameViews>& f, const float* eye) { t_onView = {true, V(eye), Forward(f->posedAngles)}; }
    ~Arm() { t_onView.armed = false; }
    Arm(const Arm&) = delete;
    Arm& operator=(const Arm&) = delete;
};

// FlashlightState_t begins with the light's origin and its orientation.
void PutOnViewAxis(std::uint8_t* state) {
    if (!t_onView.armed || g_notAQuaternion) return;
    float* const origin = reinterpret_cast<float*>(state);
    const float* const quaternion = reinterpret_cast<const float*>(state + 12);
    const double q[4] = {quaternion[0], quaternion[1], quaternion[2], quaternion[3]};
    // A wrong slot or a FlashlightState_t laid out differently shows here
    // first; the game builds this quaternion from an orthonormal basis.
    if (const double n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]; std::abs(n - 1.0) > 1e-3) {
        g_notAQuaternion = true;
        log::Line("flashlight: the light state handed to the shadow manager has no unit quaternion at +0xc (length squared %.4f), so "
                  "its light stays where the game set it back",
                  n);
        return;
    }
    Vec3 forward, right, up;
    QuaternionAxes(q, forward, right, up);
    const Vec3 was = V(origin);
    const Vec3 moved = LightOnViewAxis(was, forward, t_onView.eye, t_onView.viewForward);
    Put(moved, origin);
    if (!g_onViewLogged && (moved.x != was.x || moved.y != was.y || moved.z != was.z)) {
        g_onViewLogged = true;
        const double dx = moved.x - was.x, dy = moved.y - was.y, dz = moved.z - was.z;
        log::Line("flashlight: moved a light the game set back from the eye %.1f units, from its turned beam's axis onto the drawn view's",
                  std::sqrt(dx * dx + dy * dy + dz * dz));
    }
}

using CreateFn = std::uint32_t(__fastcall*)(UHT_THIS_TYPES, std::uint8_t* state);
using UpdateStateFn = void(__fastcall*)(UHT_THIS_TYPES, std::uint32_t handle, std::uint8_t* state);
CreateFn g_create = nullptr;
UpdateStateFn g_updateState = nullptr;

std::uint32_t __fastcall CreateDetour(UHT_THIS, std::uint8_t* state) {
    PutOnViewAxis(state);
    return g_create(UHT_PASS, state);
}

void __fastcall UpdateStateDetour(UHT_THIS, std::uint32_t handle, std::uint8_t* state) {
    PutOnViewAxis(state);
    g_updateState(UHT_PASS, handle, state);
}

// A light's place and axes, as an UpdateLight is handed them.
struct Beam {
    float pos[3], dir[3], right[3], up[3];
};

// This beam turned with the head and moved with the lean of the player whose
// last frame `f` is, into `out`; false before that player's view has had a
// frame.
bool Followed(const std::optional<FrameViews>& f, const float* pos, const float* dir, const float* right, const float* up, Beam& out) {
    if (!f || t_inHeld || !Live()) return false;
    Vec3 d = V(dir), r = V(right), u = V(up);
    FollowHead(f->cleanAngles, f->posedAngles, uht::view::LightMultiplier(), d, r, u);
    Put({pos[0] + f->posedOrigin.x - f->cleanOrigin.x, pos[1] + f->posedOrigin.y - f->cleanOrigin.y,
         pos[2] + f->posedOrigin.z - f->cleanOrigin.z},
        out.pos);
    Put(d, out.dir);
    Put(r, out.right);
    Put(u, out.up);
    return true;
}

void __fastcall UpdateLight(UHT_THIS, const float* pos, const float* dir, const float* right, const float* up, int distance) {
    Beam b;
    const std::optional<FrameViews>& f = LastFrame();
    if (!Followed(f, pos, dir, right, up, b)) return g_original(UHT_PASS, pos, dir, right, up, distance);
    const Arm arm(f, b.pos);
    g_original(UHT_PASS, b.pos, b.dir, b.right, b.up, distance);
}

// Whether entity `entIndex`'s flashlight is a local player's (each split-screen
// player's included), whose last frame is `f`, and has been turned with that
// player's head into `out`; logs each owner once.
bool LocalFollowed(int entIndex, const std::optional<FrameViews>& f, const float* pos, const float* dir, const float* right,
                   const float* up, Beam& out) {
    if (!f) {
        if (g_seen.size() < 64 && g_seen.insert(entIndex).second)
            log::Line("flashlight: entity %d's is drawn as the game aims it (no local player is entity %d; player one is %d)", entIndex,
                      entIndex, g_engine->GetLocalPlayer());
        return false;
    }
    if (!Followed(f, pos, dir, right, up, out)) return false;
    if (g_followed.size() < 64 && g_followed.insert(entIndex).second)
        log::Line("flashlight: entity %d's, a local player's, follows that player's head", entIndex);
    return true;
}

template <std::size_t N>
void __fastcall ByEntity(UHT_THIS, int entIndex, const float* pos, const float* dir, const float* right, const float* up,
                         ByEntityArg a, ByEntityArg b, ByEntityArg c, ByEntityArg d, ByEntityArg e) {
    Beam turned;
    const std::optional<FrameViews>& f = LastFrameOfEntity(entIndex);
    if (LocalFollowed(entIndex, f, pos, dir, right, up, turned)) {
        const Arm arm(f, turned.pos);
        return g_byEntity[N](UHT_PASS, entIndex, turned.pos, turned.dir, turned.right, turned.up, a, b, c, d, e);
    }
    g_byEntity[N](UHT_PASS, entIndex, pos, dir, right, up, a, b, c, d, e);
}

// UpdateLight(pos, dir, right, up, distance, flag) on an effect that holds its
// owner's entity index at g_ownerField.
using OwnedFn = void(__fastcall*)(UHT_THIS_TYPES, const float* pos, const float* dir, const float* right, const float* up,
                                  int distance, std::uint32_t flag);
OwnedFn g_owned = nullptr;
std::uint32_t g_ownerField = 0;

void __fastcall Owned(UHT_THIS, const float* pos, const float* dir, const float* right, const float* up, int distance,
                      std::uint32_t flag) {
    const int owner = *reinterpret_cast<const int*>(static_cast<const std::uint8_t*>(self) + g_ownerField);
    Beam b;
    const std::optional<FrameViews>& f = LastFrameOfEntity(owner);
    if (LocalFollowed(owner, f, pos, dir, right, up, b)) {
        const Arm arm(f, b.pos);
        return g_owned(UHT_PASS, b.pos, b.dir, b.right, b.up, distance, flag);
    }
    g_owned(UHT_PASS, pos, dir, right, up, distance, flag);
}

// UpdateFlashlight(origin, player, forward, right, up) on the light renderer.
using DeferredFn = void(__fastcall*)(UHT_THIS_TYPES, const float* origin, void* player, const float* forward, const float* right,
                                     const float* up);
DeferredFn g_deferred = nullptr;
const Entities* g_entities = nullptr;

void __fastcall Deferred(UHT_THIS, const float* origin, void* player, const float* forward, const float* right,
                         const float* up) {
    Beam b;
    if (player && origin && forward && right && up && player == g_entities->EntityAt(g_engine->GetLocalPlayer()) &&
        Followed(LastFrame(), origin, forward, right, up, b))
        return g_deferred(UHT_PASS, b.pos, player, b.dir, b.right, b.up);
    g_deferred(UHT_PASS, origin, player, forward, right, up);
}

#ifndef _WIN64
// Update(Vector position, Quaternion orientation), both by value.
using HeldFn = void(__fastcall*)(UHT_THIS_TYPES, float px, float py, float pz, float qx, float qy, float qz, float qw);
HeldFn g_held = nullptr;
// How far from the last frame's clean eye a light held by the player may be
// (inches) to count as that frame's: further, the frame is another map's or
// another view's, and the light is drawn as the game placed it.
constexpr double kHeldReach = 64;

void __fastcall Held(UHT_THIS, float px, float py, float pz, float qx, float qy, float qz, float qw) {
    const std::optional<FrameViews>& f = LastFrame();
    if (!f || !Live() || std::fabs(px - f->cleanOrigin.x) > kHeldReach || std::fabs(py - f->cleanOrigin.y) > kHeldReach ||
        std::fabs(pz - f->cleanOrigin.z) > kHeldReach)
        return g_held(UHT_PASS, px, py, pz, qx, qy, qz, qw);
    const double q[4] = {qx, qy, qz, qw};
    Vec3 d, r, u;
    QuaternionAxes(q, d, r, u);
    FollowHead(f->cleanAngles, f->posedAngles, uht::view::LightMultiplier(), d, r, u);
    double t[4];
    AxesQuaternion(d, r, u, t);
    // The same hemisphere as the game's, should it blend between them.
    if (t[0] * q[0] + t[1] * q[1] + t[2] * q[2] + t[3] * q[3] < 0)
        for (double& v : t) v = -v;
    const auto F = [](double v) { return static_cast<float>(v); };
    t_inHeld = true;
    g_held(UHT_PASS, F(px + f->posedOrigin.x - f->cleanOrigin.x), F(py + f->posedOrigin.y - f->cleanOrigin.y),
           F(pz + f->posedOrigin.z - f->cleanOrigin.z), F(t[0]), F(t[1]), F(t[2]), F(t[3]));
    t_inHeld = false;
}

#endif

const std::array<ByEntityFn, kMaxByEntity> kByEntity = {&ByEntity<0>, &ByEntity<1>, &ByEntity<2>, &ByEntity<3>};

const char* const kUpdate = "the flashlight's update";

}  // namespace

void InstallFlashlightShadow(const FlashlightShadow& shadow, const Image& client) {
    void* const manager = client.Read<void*>(shadow.holder);
    if (!manager) throw std::runtime_error("the shadow manager the flashlight hands its light to is not made yet");
    const auto* const vtable = *static_cast<const Va* const*>(manager);
    const Va create = vtable[shadow.create / sizeof(Va)], update = vtable[shadow.update / sizeof(Va)];
    if (!client.InCode(create) || !client.InCode(update))
        throw std::runtime_error("the shadow manager's CreateFlashlight or UpdateFlashlightState is not in client.dll's code");
    void* const targets[2] = {reinterpret_cast<void*>(static_cast<std::uintptr_t>(create)),
                              reinterpret_cast<void*>(static_cast<std::uintptr_t>(update))};
    cameraunlock::hooks::CreateHookOrThrow(targets[0], reinterpret_cast<void*>(&CreateDetour), reinterpret_cast<void**>(&g_create), "CreateFlashlight");
    cameraunlock::hooks::CreateHookOrThrow(targets[1], reinterpret_cast<void*>(&UpdateStateDetour), reinterpret_cast<void**>(&g_updateState), "UpdateFlashlightState");
    for (void* const target : targets) cameraunlock::hooks::EnableHookOrThrow(target, "a shadow manager function");
    log::Line("flashlight: detoured the shadow manager's CreateFlashlight (vtable +0x%x, RVA 0x%x) and UpdateFlashlightState (+0x%x, "
              "RVA 0x%x)",
              shadow.create, static_cast<unsigned>(create - client.Base()), shadow.update, static_cast<unsigned>(update - client.Base()));
}

void InstallFlashlight(const Flashlight& light, const Image& client, const EngineClient& engine, double multiplier) {
    g_engine = &engine;
    if (light.ownerField) {
        if (light.updateLights.size() != 1) throw std::logic_error("the six-argument flashlight has one UpdateLight");
        g_ownerField = light.ownerField;
        cameraunlock::hooks::InstallHookOrThrow(light.updateLights[0], &Owned, &g_owned, kUpdate);
        log::Line("flashlight: detoured CFlashlightEffect::UpdateLight at RVA 0x%x, the owner's entity index at +0x%x; the local player's "
                  "turns %.2f times as far as the head",
                  static_cast<unsigned>(light.updateLights[0] - client.Base()), light.ownerField, multiplier);
        return;
    }
    if (!light.byEntity) {
        if (light.updateLights.size() != 1) throw std::logic_error("the 2013 branch's flashlight has one UpdateLight");
        cameraunlock::hooks::InstallHookOrThrow(light.updateLights[0], &UpdateLight, &g_original, kUpdate);
        log::Line("flashlight: detoured CFlashlightEffect::UpdateLight at RVA 0x%x; it turns %.2f times as far as the head",
                  static_cast<unsigned>(light.updateLights[0] - client.Base()), multiplier);
        return;
    }
    if (light.updateLights.size() > kMaxByEntity)
        throw std::runtime_error(std::to_string(light.updateLights.size()) + " UpdateLight functions take an entity index, more than " +
                                 std::to_string(kMaxByEntity));
    for (std::size_t i = 0; i < light.updateLights.size(); ++i) {
        cameraunlock::hooks::InstallHookOrThrow(light.updateLights[i], kByEntity[i], &g_byEntity[i], kUpdate);
        log::Line("flashlight: detoured CFlashlightEffect::UpdateLight(entIndex, ...) at RVA 0x%x; the local player's turns %.2f times "
                  "as far as the head",
                  static_cast<unsigned>(light.updateLights[i] - client.Base()), multiplier);
    }
}

#ifndef _WIN64
void InstallHeldFlashlight(Va update, const Image& client, double multiplier) {
    cameraunlock::hooks::InstallHookOrThrow(update, &Held, &g_held, kUpdate);
    log::Line("flashlight: detoured the held flashlight's update (position, orientation) at RVA 0x%x; it turns %.2f times as far as the "
              "head",
              static_cast<unsigned>(update - client.Base()), multiplier);
}
#endif

void InstallDeferredFlashlight(Va updateFlashlight, const Image& client, const EngineClient& engine, const Entities& entities,
                               double multiplier) {
    g_engine = &engine;
    g_entities = &entities;
    cameraunlock::hooks::InstallHookOrThrow(updateFlashlight, &Deferred, &g_deferred, kUpdate);
    log::Line("flashlight: detoured the deferred light's UpdateFlashlight at RVA 0x%x; the local player's turns %.2f times as far as the "
              "head",
              static_cast<unsigned>(updateFlashlight - client.Base()), multiplier);
}

void FlashlightsLive() { g_live.store(true, std::memory_order_release); }

}  // namespace uht::source
