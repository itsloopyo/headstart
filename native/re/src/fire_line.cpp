// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "fire_line.h"

#include <Windows.h>

#include <MinHook.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

namespace uht::re {
namespace {

namespace log = cameraunlock::logging;

// Calls the chain from the player component to the weapon. The game frees and
// makes weapons as they change, so a step can meet a stale one; one that does
// not read as the type its getter is asked of reads as no gun this frame.
bool CallChain(void* ctx, void* component, void* (*const* chain)(void*, void*), const rt::Type* const* types, std::size_t n,
               void*& weapon) {
    void* at = component;
    for (std::size_t i = 0; i < n && at; ++i) {
        if (!rt::Scene::IsA(at, types[i])) return false;
        at = chain[i](ctx, at);
    }
    weapon = at;
    return true;
}

using ShotMatrix = void* (*)(void* out, void* ctx, void* self, std::int32_t type);
ShotMatrix g_shotMatrix = nullptr;
std::int32_t g_cameraShot = 0;
ShotHold g_hold;

void* OnShotMatrix(void* out, void* ctx, void* self, std::int32_t type) {
    void* const answer = g_shotMatrix(out, ctx, self, type);
    if (type == g_cameraShot) g_hold.OnShot(self, *static_cast<Mat4*>(out));
    return answer;
}

}  // namespace

ShotHold& HeldShot() { return g_hold; }

FireLine::FireLine(const profile::Fire& fire, Player* player, rt::Scene& scene) : player_(player), sign_(fire.forward) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Type* at = nullptr;
    std::string path;
    if (fire.weapon) {
        weapon_.emplace(std::vector<profile::GateCheck>{*fire.weapon}, scene, "[reticle.fire]");
        at = weapon_->Answers();
        if (!at) throw std::runtime_error("fire: the type database does not give the type " + fire.weapon->singleton + "." + fire.weapon->method +
                                          " and its then getters answer");
        path = fire.weapon->singleton + "." + fire.weapon->method;
        for (const std::string& name : fire.weapon->then) path += "." + name;
    } else {
        at = &player->Type();
        path = tdb.FullName(*at);
        for (const std::string& name : fire.from) {
            const rt::Method m = tdb.FindMethod(*at, name, 0);
            if (!m.fn || m.isStatic) throw std::runtime_error("fire: " + tdb.FullName(*at) + " has no instance getter " + name + "() with code");
            if (!m.returnType || tdb.ObjectType(*m.returnType) == rt::kObjectTypeValue)
                throw std::runtime_error("fire: " + tdb.FullName(*at) + "." + name + " does not answer an object");
            chain_.push_back(reinterpret_cast<Getter>(m.fn));
            chainTypes_.push_back(at);
            at = m.returnType;
            path += "." + name;
        }
    }
    gun_ = tdb.FindType(fire.gun);
    if (!gun_) throw std::runtime_error("fire: the type database has no " + fire.gun);
    if (!tdb.Derives(gun_, *at)) throw std::runtime_error("fire: " + fire.gun + " is not a " + tdb.FullName(*at) + ", which " + path + " answers");
    std::string how;
    if (!fire.matrix.empty()) {
        const rt::Method m = tdb.FindMethod(*gun_, fire.matrix, 0);
        if (!m.fn || m.isStatic) throw std::runtime_error("fire: " + fire.gun + " has no instance method " + fire.matrix + "() with code");
        if (!m.returnType || tdb.FullName(*m.returnType) != "via.mat4") throw std::runtime_error("fire: " + fire.gun + "." + fire.matrix + " does not answer a via.mat4");
        matrix_ = reinterpret_cast<MatrixGetter>(m.fn);
        how = fire.matrix + "(), its row 2";
    } else {
        const rt::Method m = tdb.FindMethod(*gun_, fire.transform, 3);
        if (!m.fn || m.isStatic) throw std::runtime_error("fire: " + fire.gun + " has no instance method " + fire.transform + " taking three parameters with code");
        const std::vector<const rt::Type*> params = tdb.ParamTypes(m);
        const auto named = [&](std::size_t i, const char* name) { return params.size() > i && params[i] && tdb.FullName(*params[i]) == name; };
        const rt::Type* first = params.empty() ? nullptr : params[0];
        if (!first || !tdb.Parent(*first) || tdb.FullName(*tdb.Parent(*first)) != "System.Enum" || !named(1, "via.vec3") || !named(2, "via.Quaternion") ||
            !m.returnType || tdb.FullName(*m.returnType) != "System.Void")
            throw std::runtime_error("fire: " + fire.gun + "." + fire.transform + " does not take an enum, a via.vec3 and a via.Quaternion and answer nothing");
        transformArg_ = static_cast<std::uintptr_t>(tdb.EnumConstant(*first, fire.transformArg));
        transform_ = reinterpret_cast<TransformGetter>(m.fn);
        how = fire.transform + "(" + tdb.FullName(*first) + "." + fire.transformArg + "), the turned Z it writes";
    }
    log::Line("fire: the reticle follows the line a %s fires along, read with %s times %+.0f, while %s answers one, else the game's camera",
              fire.gun.c_str(), how.c_str(), sign_, path.c_str());
}

void FireLine::HookCameraShots(const profile::Fire& fire) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Method m = tdb.FindMethod(*gun_, fire.matrix, 1);
    if (!m.fn || m.isStatic || !m.returnType || tdb.FullName(*m.returnType) != "via.mat4")
        throw std::runtime_error("fire: " + fire.gun + " has no instance method " + fire.matrix + " taking one parameter and answering a via.mat4");
    const std::vector<const rt::Type*> params = tdb.ParamTypes(m);
    const rt::Type* kind = params.empty() ? nullptr : params[0];
    if (!kind || !tdb.Parent(*kind) || tdb.FullName(*tdb.Parent(*kind)) != "System.Enum")
        throw std::runtime_error("fire: " + fire.gun + "." + fire.matrix + " does not take an enum");
    g_cameraShot = static_cast<std::int32_t>(tdb.EnumConstant(*kind, fire.cameraShot));
    if (MH_CreateHook(m.fn, reinterpret_cast<void*>(&OnShotMatrix), reinterpret_cast<void**>(&g_shotMatrix)) != MH_OK)
        throw std::runtime_error("fire: " + fire.gun + "." + fire.matrix + " could not be hooked");
    if (MH_EnableHook(m.fn) != MH_OK) {
        MH_RemoveHook(m.fn);
        throw std::runtime_error("fire: " + fire.gun + "." + fire.matrix + " could not be hooked");
    }
}

void FireLine::HoldToView(bool held, const Mat4& camera) {
    if (!held) return g_hold.Release();
    if (g_hold.Hold(camera) && !saidHeld_) {
        saidHeld_ = true;
        log::Line("fire: in first person the shot starts on the view's line, %.2f m across and %.2f m up from where the game starts it (said once)",
                  -g_hold.Moved().across, -g_hold.Moved().up);
    }
}

bool FireLine::Weapon(void* ctx, void*& weapon) const {
    if (weapon_) {
        weapon = weapon_->Object(ctx);
        return true;
    }
    weapon = nullptr;
    void* component = player_->Component(ctx);
    if (!component) return true;
    return CallChain(ctx, component, chain_.data(), chainTypes_.data(), chain_.size(), weapon);
}

bool FireLine::ReadMatrix(void* ctx, void* gun, Mat4& m) const {
    if (matrix_) {
        matrix_(&m, ctx, gun);
        return true;
    }
    // Left as they are, a start that is no number and a turn of no length are
    // refused, so a method that wrote nothing is not taken for a line.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    alignas(16) float position[4] = {nan, nan, nan, 0.f};
    EngineQuat rotation{0.f, 0.f, 0.f, 0.f};
    transform_(ctx, gun, transformArg_, position, &rotation);
    const double length = rotation.x * rotation.x + rotation.y * rotation.y + rotation.z * rotation.z + rotation.w * rotation.w;
    if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2]) || !(std::fabs(length - 1.0) < 0.01)) return false;
    m = TransformMatrix(position, rotation);
    return true;
}

std::optional<FireLine::Line> FireLine::Read(void* ctx, const Mat4& camera) {
#ifdef UHT_DEV_INPUT
    lastGun_ = nullptr;
#endif
    void* weapon = nullptr;
    alignas(16) Mat4 m{};
    const bool called = Weapon(ctx, weapon);
    const bool gun = called && rt::Scene::IsA(weapon, gun_);
    g_hold.SetGun(gun ? weapon : nullptr);
    if (called && !gun) return std::nullopt;
    if (!called) {
        if (!saidFault_)
            log::Line("fire: an object on the way to the equipped gun did not read as the type asked of it, so the reticle follows the game's camera on "
                      "the frames it does not (said once)");
        saidFault_ = true;
        return std::nullopt;
    }
    if (!ReadMatrix(ctx, weapon, m)) {
        if (!saidUnwritten_)
            log::Line("fire: the gun wrote no start and turn for its shot, so the reticle follows the game's camera on the frames it does not (said once)");
        saidUnwritten_ = true;
        return std::nullopt;
    }
    // The engine's axes come across as (-z, x, y) (re_frame.h).
    const double fx = -m.m[2][2] * sign_, fy = m.m[2][0] * sign_, fz = m.m[2][1] * sign_;
    const double length = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (!(length > 1e-3) || !std::isfinite(length)) return std::nullopt;
    // A camera looks down its negative row 2 (re_frame.h).
    const double cx = camera.m[2][0], cy = camera.m[2][1], cz = camera.m[2][2];
    const double cameraLength = std::sqrt(cx * cx + cy * cy + cz * cz);
    const double off = std::acos(std::clamp(-(m.m[2][0] * cx + m.m[2][1] * cy + m.m[2][2] * cz) * sign_ / (length * cameraLength), -1.0, 1.0)) * kRadToDeg;
    if (!(off <= kMostOffCameraDeg)) {
        if (!saidOff_)
            log::Line("fire: the gun's fire line turned %.0f degrees from where the game's camera looks, so the reticle follows the game's camera "
                      "while it does; a gun lowered at the hip can do this, but if it holds with the sights up the profile's [reticle.fire] forward is wrong (said once)",
                      off);
        saidOff_ = true;
        return std::nullopt;
    }
#ifdef UHT_DEV_INPUT
    lastGun_ = weapon;
    lastMatrix_ = m;
#endif
    Line line;
    line.origin = {-m.m[3][2] * 100.0, m.m[3][0] * 100.0, m.m[3][1] * 100.0};
    line.direction = {std::atan2(fz, std::sqrt(fx * fx + fy * fy)) * kRadToDeg, std::atan2(fy, fx) * kRadToDeg, 0.0};
    return line;
}

#ifdef UHT_DEV_INPUT
namespace {

struct ProbeCalls {
    using Int = int (*)(void*, void*);
    using Bool = bool (*)(void*, void*);
    using Target = void* (*)(void* out, void* ctx, void* self, float distance);
    using Matrix = void* (*)(void* out, void* ctx, void* self);
    Int type = nullptr, rounds = nullptr;
    Bool muzzleOk = nullptr;
    Target target = nullptr;
    Matrix muzzle = nullptr;
};

struct ProbeRead {
    int type = -1, rounds = -1;
    bool muzzleOk = false;
    float target[4] = {};
    Mat4 muzzle{};
};

void CallProbe(const ProbeCalls& c, void* ctx, void* gun, ProbeRead& r) {
    if (c.type) r.type = c.type(ctx, gun);
    if (c.rounds) r.rounds = c.rounds(ctx, gun);
    if (c.muzzleOk) r.muzzleOk = c.muzzleOk(ctx, gun);
    alignas(16) float t[4] = {};
    if (c.target) c.target(t, ctx, gun, 100.f);
    for (int i = 0; i < 4; ++i) r.target[i] = t[i];
    alignas(16) Mat4 m{};
    if (c.muzzle) c.muzzle(&m, ctx, gun);
    r.muzzle = m;
}

ProbeCalls FindProbe(const rt::Type& gun) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const auto fn = [&](const char* name, int n) { return tdb.FindMethod(gun, name, n).fn; };
    ProbeCalls c;
    c.type = reinterpret_cast<ProbeCalls::Int>(fn("get_FireBulletType", 0));
    c.rounds = reinterpret_cast<ProbeCalls::Int>(fn("getBulletNumber", 0));
    c.muzzleOk = reinterpret_cast<ProbeCalls::Bool>(fn("isPossibleFireFromMuzzle", 0));
    c.target = reinterpret_cast<ProbeCalls::Target>(fn("getFireTargetPosition", 1));
    c.muzzle = reinterpret_cast<ProbeCalls::Matrix>(fn("get_MuzzleJointWorldMatrix", 0));
    return c;
}

}  // namespace

void FireLine::Probe(void* ctx, const Mat4& camera, const std::optional<Vec3>& reticle) {
    if (!lastGun_) return;
    static const ProbeCalls calls = FindProbe(*gun_);
    ProbeRead r;
    if (!rt::Scene::IsA(lastGun_, gun_)) {
        log::Line("fire(dev): the gun no longer reads as one, so it is not probed");
        return;
    }
    CallProbe(calls, ctx, lastGun_, r);
    const unsigned long long now = GetTickCount64();
    const bool fired = lastRounds_ >= 0 && r.rounds >= 0 && r.rounds < lastRounds_;
    lastRounds_ = r.rounds;
    if (!fired && now - lastProbe_ < 1000) return;
    lastProbe_ = now;
    const Mat4& f = lastMatrix_;
    char at[64] = "none";
    if (reticle) std::snprintf(at, sizeof at, "%.1f %.1f %.1f", reticle->x, reticle->y, reticle->z);
    log::Line("fire(dev): %s type %d muzzleOk %d rounds %d | camera at %.3f %.3f %.3f row2 %.3f %.3f %.3f | fire at %.3f %.3f %.3f row2 %.3f %.3f %.3f "
              "row1 %.3f %.3f %.3f | target(100) %.3f %.3f %.3f | muzzle at %.3f %.3f %.3f row2 %.3f %.3f %.3f | reticle on (shared cm) %s",
              fired ? "FIRED" : "every 1 s", r.type, r.muzzleOk ? 1 : 0, r.rounds, camera.m[3][0], camera.m[3][1], camera.m[3][2], camera.m[2][0],
              camera.m[2][1], camera.m[2][2], f.m[3][0], f.m[3][1], f.m[3][2], f.m[2][0], f.m[2][1], f.m[2][2], f.m[1][0], f.m[1][1], f.m[1][2],
              r.target[0], r.target[1], r.target[2], r.muzzle.m[3][0], r.muzzle.m[3][1], r.muzzle.m[3][2], r.muzzle.m[2][0], r.muzzle.m[2][1],
              r.muzzle.m[2][2], at);
}
#endif

}  // namespace uht::re
