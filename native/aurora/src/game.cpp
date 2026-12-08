// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <map>

#include <cameraunlock/logging/file_log.h>

namespace uht::aurora::game {
namespace {

found::code::Range g_text;

bool Finite(const float* v, int n) {
    for (int i = 0; i < n; ++i)
        if (!std::isfinite(v[i])) return false;
    return true;
}

// A virtual read off a live object is called only when it lands in the exe's
// code: a pointer that reads but is not the object it was (one being let go)
// is refused here rather than jumped through.
bool InCode(std::uintptr_t fn) { return g_text.Holds(fn); }

}  // namespace

void Init(const found::code::Range& text) { g_text = text; }

std::uintptr_t Follow(std::uintptr_t from, const found::Path& path) {
    std::uintptr_t at = from;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        at = Read<std::uintptr_t>(at + path[i]).value_or(0);
        if (!at) return 0;
    }
    return at + path.back();
}

Play ReadPlay(const found::Client& c) {
    Play p;
    p.cutscene = c.cutsceneNone;
    const std::uintptr_t manager = Read<std::uintptr_t>(c.manager).value_or(0);
    const std::uintptr_t app = Read<std::uintptr_t>(manager + c.app).value_or(0);
    if (!manager || !app) return p;
    const std::optional<std::uintptr_t> module = Read<std::uintptr_t>(Follow(app, c.module));
    const std::optional<std::uint8_t> pause = Read<std::uint8_t>(Follow(app, c.pause));
    if (!module || !pause) return p;
    p.client = true;
    p.module = *module;
    p.pause = *pause;
    const std::uintptr_t gui = Read<std::uintptr_t>(Follow(app, c.gui)).value_or(0);
    p.fullScreenPanel = Read<std::uint8_t>(Follow(gui, c.fullScreen)).value_or(0) != 0;
    p.deathMenu = Read<std::uint32_t>(Follow(gui, c.deathMenu)).value_or(0) != 0;
    if (p.module) {
        p.camera = Read<std::uintptr_t>(p.module + c.moduleCamera).value_or(0);
        p.cutscene = Read<int>(p.module + c.cutscene).value_or(c.cutsceneNone);
    }
    return p;
}

std::optional<CameraFields> ReadCamera(const found::Camera& c, std::uintptr_t camera) {
    float position[3], orientation[4], fov, nearPlane, aspect;
    if (!cameraunlock::memory::SafeCopy(position, camera + c.position, sizeof position) || !cameraunlock::memory::SafeCopy(orientation, camera + c.orientation, sizeof orientation) ||
        !cameraunlock::memory::SafeCopy(&fov, camera + c.fov, sizeof fov) || !cameraunlock::memory::SafeCopy(&nearPlane, camera + c.nearPlane, sizeof nearPlane) ||
        !cameraunlock::memory::SafeCopy(&aspect, camera + c.aspect, sizeof aspect))
        return std::nullopt;
    if (!Finite(position, 3) || !Finite(orientation, 4) || !std::isfinite(fov) || !std::isfinite(nearPlane) || !std::isfinite(aspect)) return std::nullopt;
    CameraFields f;
    f.position = {position[0], position[1], position[2]};
    f.orientation = {orientation[0], orientation[1], orientation[2], orientation[3]};
    f.fov = fov;
    f.nearPlane = nearPlane;
    f.aspect = aspect;
    return f;
}

void WritePose(const found::Camera& c, std::uintptr_t camera, const V3& position, const Quat& orientation) {
    float* p = reinterpret_cast<float*>(camera + c.position);
    p[0] = static_cast<float>(position.x);
    p[1] = static_cast<float>(position.y);
    p[2] = static_cast<float>(position.z);
    float* q = reinterpret_cast<float*>(camera + c.orientation);
    q[0] = static_cast<float>(orientation.w);
    q[1] = static_cast<float>(orientation.x);
    q[2] = static_cast<float>(orientation.y);
    q[3] = static_cast<float>(orientation.z);
}

void WriteLens(const found::Camera& c, std::uintptr_t camera, double fov, double nearPlane) {
    *reinterpret_cast<float*>(camera + c.fov) = static_cast<float>(fov);
    *reinterpret_cast<float*>(camera + c.nearPlane) = static_cast<float>(nearPlane);
}

namespace {

using HitFn = int(__thiscall*)(void* scene, float ax, float ay, float az, float bx, float by, float bz, float* impact, void* query);
using CreatureFn = void*(__thiscall*)(void* app);
using SwitchModeFn = void(__thiscall*)(void* app, int mode);
using ModelFn = void*(__thiscall*)(void* object, int index, bool create);
using PartFn = int(__thiscall*)(void* model, const char* part, float* position, float* orientation);
using ScaleFn = int(__thiscall*)(void* model, const char* part, float scale);
// The quaternion as CAurObject's members take and give it: w, x, y, z.
struct GameQuat {
    float w, x, y, z;
};
using GetOrientationFn = GameQuat*(__thiscall*)(void* model, GameQuat* out);
using SetOrientationFn = GameQuat*(__thiscall*)(void* model, GameQuat* out, GameQuat orientation);

// Whether the function at `fn` pops `dwords` off the stack, read once per
// function off its code. One that pops another count is never called: the
// call would leave the game's stack unbalanced. Called from the draw alone.
bool Pops(std::uintptr_t fn, int dwords, const char* what) {
    static std::map<std::uintptr_t, bool> checked;
    if (const auto it = checked.find(fn); it != checked.end()) return it->second;
    const int pops = found::PopsOf(fn);
    const bool ok = pops == dwords;
    if (!ok)
        ::cameraunlock::logging::Line("game: %s at %p pops %d stack dwords, not the %d the backend passes; it is not called", what,
                                      reinterpret_cast<void*>(fn), pops, dwords);
    checked.emplace(fn, ok);
    return ok;
}

// The virtual member at `slot` of the object at `object`, when it lands in
// the exe's code and pops `dwords`.
std::uintptr_t Member(std::uintptr_t object, std::int32_t slot, int dwords, const char* what) {
    const std::uintptr_t vtable = Read<std::uintptr_t>(object).value_or(0);
    const std::uintptr_t fn = Read<std::uintptr_t>(vtable + slot).value_or(0);
    return InCode(fn) && Pops(fn, dwords, what) ? fn : 0;
}

std::optional<V3> Part(std::uintptr_t model, PartFn fn, const char* name) {
    float position[3] = {}, orientation[4] = {};
    if (!fn(reinterpret_cast<void*>(model), name, position, orientation) || !Finite(position, 3)) return std::nullopt;
    return V3{position[0], position[1], position[2]};
}

}  // namespace

RayResult Ray(const found::Camera& c, std::uintptr_t scene, const V3& a, const V3& b) {
    const std::uintptr_t vtable = Read<std::uintptr_t>(scene).value_or(0);
    const std::uintptr_t fn = Read<std::uintptr_t>(vtable + c.sceneHitCheck).value_or(0);
    if (!InCode(fn) || !Pops(fn, 8, "the scene's hit check")) return {};
    float impact[3] = {};
    // No query record of our own: the hit check then uses the game's default
    // one, whose settings are made once at start-up and leave the player out
    // (EnableHitCheckOnPlayer off). Nothing else in the exe writes them.
    const int met = reinterpret_cast<HitFn>(fn)(reinterpret_cast<void*>(scene), static_cast<float>(a.x), static_cast<float>(a.y),
                                                static_cast<float>(a.z), static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.z),
                                                impact, nullptr);
    if (met == c.hitNone) return {true, std::nullopt, false};
    if (!Finite(impact, 3)) return {};
    return {true, V3{impact[0], impact[1], impact[2]}, met == c.hitGeometry};
}

namespace {

// The player's body model, 0 with `why` set when there is none or it does
// not read.
std::uintptr_t PlayerModel(const found::Player& p, const found::Client& c, const char*& why) {
    const std::uintptr_t manager = Read<std::uintptr_t>(c.manager).value_or(0);
    const std::uintptr_t app = Read<std::uintptr_t>(manager + c.app).value_or(0);
    if (!manager || !app) {
        why = "there is no client app";
        return 0;
    }
    const std::uintptr_t creature = reinterpret_cast<std::uintptr_t>(reinterpret_cast<CreatureFn>(p.creature)(reinterpret_cast<void*>(app)));
    if (!creature) {
        why = "there is no player creature";
        return 0;
    }
    const std::uintptr_t modelFn = Member(creature, p.model, 2, "the creature's GetModel");
    if (!modelFn) {
        why = "the creature's GetModel does not read";
        return 0;
    }
    // With false the creature never builds a missing model for the call.
    const std::uintptr_t model = reinterpret_cast<std::uintptr_t>(reinterpret_cast<ModelFn>(modelFn)(reinterpret_cast<void*>(creature), p.body, false));
    if (!model) why = "the player creature has no body model";
    return model;
}

}  // namespace

std::optional<V3> PlayerEyes(const found::Player& p, const found::Client& c, const char*& part, const char*& why) {
    const std::uintptr_t model = PlayerModel(p, c, why);
    if (!model) return std::nullopt;
    const std::uintptr_t partFn = Member(model, p.partPosition, 3, "the model's GetPartPosition");
    if (!partFn) {
        why = "the model's GetPartPosition does not read";
        return std::nullopt;
    }
    const auto fn = reinterpret_cast<PartFn>(partFn);
    const std::optional<V3> left = Part(model, fn, "lefteye"), right = Part(model, fn, "righteye");
    if (left && right) {
        part = "lefteye and righteye";
        return V3{(left->x + right->x) / 2, (left->y + right->y) / 2, (left->z + right->z) / 2};
    }
    part = "head_g";
    const std::optional<V3> head = Part(model, fn, "head_g");
    if (!head) why = "the model has no lefteye, righteye or head_g part";
    return head;
}

std::optional<V3> PlayerPart(const found::Player& p, const found::Client& c, const char* part, const char*& why) {
    const std::uintptr_t model = PlayerModel(p, c, why);
    if (!model) return std::nullopt;
    const std::uintptr_t partFn = Member(model, p.partPosition, 3, "the model's GetPartPosition");
    if (!partFn) {
        why = "the model's GetPartPosition does not read";
        return std::nullopt;
    }
    const std::optional<V3> at = Part(model, reinterpret_cast<PartFn>(partFn), part);
    if (!at) why = "the model has no such part";
    return at;
}

std::optional<Quat> PlayerOrientation(const found::Player& p, const found::Client& c, const char*& why) {
    const std::uintptr_t model = PlayerModel(p, c, why);
    if (!model) return std::nullopt;
    const std::uintptr_t fn = Member(model, p.getOrientation, 1, "the model's GetOrientation");
    if (!fn) {
        why = "the model's GetOrientation does not read";
        return std::nullopt;
    }
    GameQuat q{};
    reinterpret_cast<GetOrientationFn>(fn)(reinterpret_cast<void*>(model), &q);
    const float v[4] = {q.w, q.x, q.y, q.z};
    if (!Finite(v, 4)) {
        why = "the model's orientation is not finite";
        return std::nullopt;
    }
    return Quat{q.w, q.x, q.y, q.z};
}

bool SetPlayerOrientation(const found::Player& p, const found::Client& c, const Quat& orientation, const char*& why) {
    const std::uintptr_t model = PlayerModel(p, c, why);
    if (!model) return false;
    // The out pointer and the four floats of the quaternion.
    const std::uintptr_t fn = Member(model, p.setOrientation, 5, "the model's SetOrientation");
    if (!fn) {
        why = "the model's SetOrientation does not read";
        return false;
    }
    GameQuat out{};
    const GameQuat q{static_cast<float>(orientation.w), static_cast<float>(orientation.x), static_cast<float>(orientation.y),
                     static_cast<float>(orientation.z)};
    reinterpret_cast<SetOrientationFn>(fn)(reinterpret_cast<void*>(model), &out, q);
    return true;
}

bool ScalePlayerPart(const found::Player& p, const found::Client& c, const char* part, float scale, const char*& why) {
    const std::uintptr_t model = PlayerModel(p, c, why);
    if (!model) return false;
    const std::uintptr_t fn = Member(model, p.partScale, 2, "the model's SetPartScale");
    if (!fn) {
        why = "the model's SetPartScale does not read";
        return false;
    }
    if (!reinterpret_cast<ScaleFn>(fn)(reinterpret_cast<void*>(model), part, scale)) {
        why = "the model has no such part";
        return false;
    }
    return true;
}

std::optional<int> CameraMode(const found::CameraMode& m) { return Read<int>(m.setting); }

bool SwitchCameraMode(const found::CameraMode& m, const found::Client& c, int mode, const char*& why) {
    const std::uintptr_t manager = Read<std::uintptr_t>(c.manager).value_or(0);
    const std::uintptr_t app = Read<std::uintptr_t>(manager + c.app).value_or(0);
    if (!manager || !app) {
        why = "there is no client app";
        return false;
    }
    // The switch opens the game's tutorial panel on the camera mode, which
    // pauses the game until it is clicked away, whenever the mode it is given
    // differs from the one stored (rig run q1, 2026-11-25). Storing it first
    // leaves only the camera's own set-up to the switch.
    *reinterpret_cast<int*>(m.setting) = mode;
    reinterpret_cast<SwitchModeFn>(m.switchMode)(reinterpret_cast<void*>(app), mode);
    return true;
}

}  // namespace uht::aurora::game
