// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "weapon.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/logging/file_log.h>

#include "eyes.h"
#include "game.h"
#include "rtti.h"
#include "view.h"
#include "weapon_view.h"

namespace uht::red::weapon {
namespace {

namespace log = cameraunlock::logging;
namespace wv = weapon_view;

// The player's animated root, the parent of the camera's bone slot, the arms
// and the weapon's attachment slots; nothing else writes its local transform
// (cyberpunk-2077-headtracking modules/camera.lua RIG_COMPONENT).
constexpr const char* kRig = "root";

// TweakDBID of "AttachmentSlots.WeaponRight": its CRC-32 and its length
// (RED4ext.SDK TweakDB.hpp), the slot the held weapon sits in.
constexpr std::uint32_t Crc32(std::string_view text) {
    std::uint32_t c = 0xFFFFFFFFu;
    for (const char ch : text) {
        c ^= static_cast<std::uint8_t>(ch);
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}
static_assert(Crc32("123456789") == 0xCBF43926u);
constexpr std::string_view kWeaponSlotName = "AttachmentSlots.WeaponRight";
constexpr std::uint64_t kWeaponSlot = Crc32(kWeaponSlotName) | (static_cast<std::uint64_t>(kWeaponSlotName.size()) << 32);

// Below this the two zooms are the same and nothing is turned.
constexpr double kSameRatio = 1e-4;
// A weapon origin nearer than this along the aim has no direction to turn to
// (the same mod's WEAPON_VIEW_MIN_DEPTH).
constexpr double kMinDepthM = 0.01;
// A local transform read back within this of what was written is still ours:
// it is compared with its own read-back, so only float rounding is allowed.
constexpr double kOursDot = 1e-9, kOursM = 1e-5;

struct Fns {
    void* findComponent = nullptr;   // entEntity.FindComponentByName(CName)
    void* fppCamera = nullptr;       // PlayerPuppet.GetFPPCameraComponent()
    void* itemInSlot = nullptr;      // gameTransactionSystem.GetItemInSlot(GameObject, TweakDBID)
    int objectAt = -1, slotAt = -1;
    bool objectWeak = false;
    void* weaponPosition = nullptr;  // entEntity.GetWorldPosition()
    void* localToWorld = nullptr;    // entIPlacedComponent.GetLocalToWorld()
    void* getOrientation = nullptr;  // entIPlacedComponent.GetLocalOrientation()
    void* getPosition = nullptr;     // entIPlacedComponent.GetLocalPosition()
    void* setOrientation = nullptr;  // entIPlacedComponent.SetLocalOrientation(Quaternion)
    void* setPosition = nullptr;     // entIPlacedComponent.SetLocalPosition(Vector4)
};
Fns g_fns;
bool g_off = false;

void* Need(void* cls, const char* name, int params, std::uint32_t returns) {
    void* f = rtti::Function(cls, name, params);
    if (!f) throw std::runtime_error(std::string("the game has no ") + name + " of " + std::to_string(params) + " arguments");
    void* ret = rtti::ReturnType(f);
    if (returns && (!ret || rtti::TypeSize(ret) != returns))
        throw std::runtime_error(std::string(name) + " does not return " + std::to_string(returns) + " bytes");
    if (!returns && ret) throw std::runtime_error(std::string(name) + " returns something");
    return f;
}

void Resolve(void* player) {
    void* placed = rtti::Class("entIPlacedComponent");
    void* entity = rtti::Class("entEntity");
    if (!placed || !entity) throw std::runtime_error("the reflection has no entIPlacedComponent or entEntity");
    Fns f;
    f.findComponent = rtti::Function(entity, "FindComponentByName", 1);
    if (!f.findComponent || !rtti::ReturnType(f.findComponent) || rtti::TypeKind(rtti::ReturnType(f.findComponent)) != rtti::Kinds().handle)
        throw std::runtime_error("entEntity has no FindComponentByName(CName) returning a reference");
    f.fppCamera = rtti::Function(rtti::ClassOf(player), "GetFPPCameraComponent", 0);
    if (!f.fppCamera) throw std::runtime_error("the player has no GetFPPCameraComponent");
    // The held weapon is the item in the right hand's weapon slot, as the
    // transaction system answers for it. No class had a static
    // GetActiveWeapon(GameObject) through this reflection in 2.5 (sessions s2, s3).
    void* transactions = rtti::Class("gameTransactionSystem");
    if (!transactions) throw std::runtime_error("the reflection has no gameTransactionSystem");
    f.itemInSlot = rtti::Function(transactions, "GetItemInSlot", 2);
    if (!f.itemInSlot || !rtti::ReturnType(f.itemInSlot) || rtti::TypeKind(rtti::ReturnType(f.itemInSlot)) != rtti::Kinds().handle)
        throw std::runtime_error("the transaction system has no GetItemInSlot(GameObject, TweakDBID) returning a reference");
    for (int i = 0; i < 2; ++i) {
        void* t = rtti::ParamType(f.itemInSlot, i);
        if (rtti::TypeName(t) == rtti::Name("TweakDBID")) f.slotAt = i;
        else if (rtti::TypeKind(t) == rtti::Kinds().handle) f.objectAt = i;
        else if (rtti::TypeKind(t) == rtti::Kinds().weakHandle) f.objectAt = i, f.objectWeak = true;
    }
    if (f.slotAt < 0 || f.objectAt < 0 || f.slotAt == f.objectAt)
        throw std::runtime_error("GetItemInSlot does not take an object and a TweakDBID");
    f.weaponPosition = Need(entity, "GetWorldPosition", 0, 16);
    f.localToWorld = Need(placed, "GetLocalToWorld", 0, 64);
    f.getOrientation = Need(placed, "GetLocalOrientation", 0, 16);
    f.getPosition = Need(placed, "GetLocalPosition", 0, 16);
    f.setOrientation = Need(placed, "SetLocalOrientation", 1, 0);
    f.setPosition = Need(placed, "SetLocalPosition", 1, 0);
    if (rtti::TypeSize(rtti::ParamType(f.setOrientation, 0)) != 16 || rtti::TypeSize(rtti::ParamType(f.setPosition, 0)) != 16)
        throw std::runtime_error("SetLocalOrientation or SetLocalPosition does not take four floats");
    g_fns = f;
}

struct alignas(16) F4 {
    float v[4]{};
};
struct alignas(16) F16 {
    float v[16]{};
};

wv::V3 Axis(const float* row) {
    const wv::V3 a{row[0], row[1], row[2]};
    const double n = std::sqrt(wv::Dot(a, a));
    return wv::Scale(a, 1.0 / n);
}

wv::Xf World(void* component) {
    F16 m;
    rtti::Call(component, g_fns.localToWorld, m.v, {});
    for (float x : m.v)
        if (!std::isfinite(x)) throw std::runtime_error("a component's world transform is not finite");
    return {wv::FromAxes(Axis(m.v), Axis(m.v + 4), Axis(m.v + 8)), {m.v[12], m.v[13], m.v[14]}};
}

wv::Xf Local(void* component) {
    F4 q, p;
    rtti::Call(component, g_fns.getOrientation, q.v, {});
    rtti::Call(component, g_fns.getPosition, p.v, {});
    return {wv::Normalized({q.v[0], q.v[1], q.v[2], q.v[3]}), {p.v[0], p.v[1], p.v[2]}};
}

void SetLocal(void* component, const wv::Xf& x) {
    F4 q{{static_cast<float>(x.rot.x), static_cast<float>(x.rot.y), static_cast<float>(x.rot.z), static_cast<float>(x.rot.w)}};
    F4 p{{static_cast<float>(x.pos.x), static_cast<float>(x.pos.y), static_cast<float>(x.pos.z), 1.0f}};
    rtti::Call(component, g_fns.setOrientation, nullptr, {q.v});
    rtti::Call(component, g_fns.setPosition, nullptr, {p.v});
}

bool Same(const wv::Xf& a, const wv::Xf& b) {
    const double dq = std::fabs(a.rot.x * b.rot.x + a.rot.y * b.rot.y + a.rot.z * b.rot.z + a.rot.w * b.rot.w);
    const wv::V3 d = wv::Sub(a.pos, b.pos);
    return dq > 1.0 - kOursDot && std::sqrt(wv::Dot(d, d)) < kOursM;
}

// What this holds: the rig and the camera it turned, the local transforms the
// game keeps for them, and what it wrote over those.
struct Held {
    bool on = false;
    rtti::Weak rig, camera;
    wv::Xf rigGame, cameraGame, rigWrote, cameraWrote;
};
Held g_held;

// For the log, since the last line.
struct Stats {
    std::uint32_t frames = 0;
    double maxTurn = 0, maxDrift = 0, maxDriftCm = 0;
    double ratio = 1;
};
Stats g_stats;
std::uint64_t g_loggedAt = 0;
constexpr std::uint64_t kLogEveryMs = 60000;

// What the game keeps in a local transform this holds: the value it had when
// taken, unless the game has written it since.
wv::Xf GameLocal(const wv::Xf& now, const wv::Xf& wrote, const wv::Xf& game, const char* what, bool& logged) {
    if (Same(now, wrote)) return game;
    if (!logged) log::Line("weapon: the game wrote the %s's local transform while it was turned, and its value is taken (logged once)", what);
    logged = true;
    return now;
}

// Puts the rig and the camera back where the game keeps them, each only while
// it still holds what this wrote, and lets go.
void Release(void* rig, void* camera) {
    if (!g_held.on) return;
    if (rig && g_held.rig.Is(rig) && Same(Local(rig), g_held.rigWrote)) SetLocal(rig, g_held.rigGame);
    if (camera && g_held.camera.Is(camera) && Same(Local(camera), g_held.cameraWrote)) SetLocal(camera, g_held.cameraGame);
    g_held = {};
}

void ReleaseFromPlayer() {
    if (!g_held.on) return;
    rtti::Handle rig = g_held.rig.Lock(), camera = g_held.camera.Lock();
    Release(rig.get(), camera.get());
}

void LogNow() {
    const std::uint64_t now = GetTickCount64();
    if (now - g_loggedAt < kLogEveryMs) return;
    g_loggedAt = now;
    if (!g_stats.frames) return;
    log::Line("weapon: %u frames turned onto the aim, the last at a zoom ratio %.4f, at most %.2f deg; the camera at most %.3f deg and %.2f cm off the clean view",
              g_stats.frames, g_stats.ratio, g_stats.maxTurn, g_stats.maxDrift, g_stats.maxDriftCm);
    g_stats = {};
}

// The item in the player's right-hand weapon slot, as the transaction system
// answers for it. `weakPlayer` is the caller's, so the weak reference the call
// is handed is let go when the caller's frame ends.
rtti::Handle HeldWeapon(rtti::Handle& player, rtti::Weak& weakPlayer) {
    void* transactions = rtti::System("gameTransactionSystem");
    if (!transactions) throw std::runtime_error("the game has a player and no transaction system");
    std::uint64_t slot = kWeaponSlot;
    if (g_fns.objectWeak) weakPlayer = rtti::Weak::Of(player.get());
    void* args[2];
    args[g_fns.slotAt] = &slot;
    args[g_fns.objectAt] = g_fns.objectWeak ? weakPlayer.Storage() : player.Storage();
    return rtti::CallForHandle(transactions, g_fns.itemInSlot, {args[0], args[1]});
}

// The camera as the game placed it against the clean view the camera publish
// read: they part only when the camera does not hang off the rig.
void NoteDrift(const wv::Xf& cameraWorld, const wv::Q& clean, const wv::V3& cleanEye) {
    const wv::Q d = wv::Mul(wv::Conj(cameraWorld.rot), clean);
    const wv::V3 e = wv::Sub(cameraWorld.pos, cleanEye);
    g_stats.maxDrift = std::max(g_stats.maxDrift, wv::AngleDeg(d));
    g_stats.maxDriftCm = std::max(g_stats.maxDriftCm, std::sqrt(wv::Dot(e, e)) * 100.0);
}

// Writes the placement and holds what it wrote. What is held is recorded
// before the writes, so a call that throws between them still leaves Off what
// to put back. Until the read-back the written values stand in for it: one
// that did not land reads as the game's and is left alone.
void Write(void* rig, void* camera, const wv::Xf& rigGame, const wv::Xf& cameraGame, const wv::Placement& p) {
    if (!g_held.on) {
        g_held.rig = rtti::Weak::Of(rig);
        g_held.camera = rtti::Weak::Of(camera);
        g_held.on = true;
    }
    g_held.rigGame = rigGame;
    g_held.cameraGame = cameraGame;
    g_held.rigWrote = p.rigLocal;
    g_held.cameraWrote = p.cameraLocal;
    SetLocal(rig, p.rigLocal);
    SetLocal(camera, p.cameraLocal);
    g_held.rigWrote = Local(rig);
    g_held.cameraWrote = Local(camera);
}

}  // namespace

void Tick() {
    if (g_off) return;
    LogNow();
    view::Last v;
    const game::Zoom zoom = game::CameraZoom();
    if (!zoom.missing.empty()) throw std::runtime_error(std::string(zoom.missing));
    const double ratio = zoom.world > 0 ? zoom.weapon / zoom.world : 1.0;
    if (view::TickView(v) != view::Snapshot::Posed || std::fabs(ratio - 1.0) < kSameRatio || game::Seated() || eyes::Inside()) {
        ReleaseFromPlayer();
        return;
    }
    rtti::Handle player = game::LocalPlayer();
    if (!player) {
        ReleaseFromPlayer();
        return;
    }
    if (!g_fns.findComponent) Resolve(player.get());
    std::uint64_t rigName = rtti::Name(kRig);
    rtti::Handle rig = rtti::CallForHandle(player.get(), g_fns.findComponent, {&rigName});
    rtti::Handle camera = rtti::CallForHandle(player.get(), g_fns.fppCamera, {});
    if (!rig || !camera) {
        static bool logged = false;
        if (!logged) log::Line("weapon: the player has no %s", rig ? "first-person camera" : "root component");
        logged = true;
        ReleaseFromPlayer();
        return;
    }
    if (g_held.on && (!g_held.rig.Is(rig.get()) || !g_held.camera.Is(camera.get()))) ReleaseFromPlayer();
    rtti::Weak weakPlayer;
    const rtti::Handle weapon = HeldWeapon(player, weakPlayer);
    if (!weapon) {
        Release(rig.get(), camera.get());
        return;
    }

    const wv::Xf rigWorld = World(rig.get()), cameraWorld = World(camera.get());
    const wv::Xf rigNow = Local(rig.get()), cameraNow = Local(camera.get());
    static bool rigLogged = false, cameraLogged = false;
    const wv::Xf rigGame = g_held.on ? GameLocal(rigNow, g_held.rigWrote, g_held.rigGame, "rig", rigLogged) : rigNow;
    const wv::Xf cameraGame = g_held.on ? GameLocal(cameraNow, g_held.cameraWrote, g_held.cameraGame, "camera", cameraLogged) : cameraNow;
    const wv::Frames frames = wv::FramesOf(rigWorld, rigNow, cameraWorld, cameraNow);

    const wv::Q clean{v.clean[0], v.clean[1], v.clean[2], v.clean[3]}, drawn{v.drawn[0], v.drawn[1], v.drawn[2], v.drawn[3]};
    const wv::V3 cleanEye{v.cleanEye[0], v.cleanEye[1], v.cleanEye[2]}, drawnEye{v.drawnEye[0], v.drawnEye[1], v.drawnEye[2]};
    const wv::V3 forward = wv::Turn(clean, {0, 1, 0});
    NoteDrift(cameraWorld, clean, cleanEye);

    F4 at;
    rtti::Call(weapon.get(), g_fns.weaponPosition, at.v, {});
    const double depth = wv::Dot(wv::Sub({at.v[0], at.v[1], at.v[2]}, cleanEye), forward);
    if (!std::isfinite(depth) || depth - wv::Dot(wv::Sub(drawnEye, cleanEye), forward) < kMinDepthM) {
        Release(rig.get(), camera.get());
        return;
    }
    const wv::Q turn = wv::TurnFor(drawn, drawnEye, cleanEye, forward, depth, ratio);
    const wv::Placement p = wv::Place(frames.rigParent, rigGame, frames.cameraParentInRig, cameraGame, turn, drawnEye);
    Write(rig.get(), camera.get(), rigGame, cameraGame, p);
    ++g_stats.frames;
    g_stats.ratio = ratio;
    g_stats.maxTurn = std::max(g_stats.maxTurn, wv::AngleDeg(turn));
}

void Off() {
    if (g_off) return;
    g_off = true;
    ReleaseFromPlayer();
}

}  // namespace uht::red::weapon
