// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "follow.h"

#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <utility>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_math.h>

#include "hooks.h"
#include <cameraunlock/memory/process_memory.h>
#include "screen_beam.h"
#include "view_hook.h"
#include "live_light.h"

namespace uht::exported::follow {
namespace {

namespace cu = ::cameraunlock::unreal;
namespace log = ::cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

struct Hooked {
    const BoundFollow* follow = nullptr;
    std::size_t positionOfShape = 0;
    float own[3] = {};
    float alsoOwn[hooks::kArgs][3] = {};
    bool logged = false;
};
Hooked g_hooked[hooks::kSlots];
frame::Map g_map;
// The class chain each light was last seen with, by its object and vtable.
// The direction and place setters may run on different threads.
std::map<std::pair<std::uintptr_t, std::uintptr_t>, bool> g_classes;
SRWLOCK g_classesLock = SRWLOCK_INIT;

// A beam on the screen: where PlaceScreen last wrote, what the game had
// written there, and what PlaceScreen put in its place.
struct Screen {
    const BoundFollow* follow = nullptr;
    bool placed = false;
    std::uintptr_t at[2] = {};
    float game[2] = {}, wrote[2] = {};
    bool logged = false;
    // The class check's last object, its vtable and the answer.
    std::uintptr_t classObject = 0, classVtable = 0;
    bool classMatch = false;
};
std::vector<Screen> g_screens;

bool OfClass(const BoundFollow& f, std::uintptr_t object) {
    if (f.spec.classes.empty()) return true;
    const auto key = std::make_pair(object, g_mem.Ptr(object));
    AcquireSRWLockShared(&g_classesLock);
    const auto it = g_classes.find(key);
    const std::optional<bool> known = it != g_classes.end() ? std::optional<bool>(it->second) : std::nullopt;
    ReleaseSRWLockShared(&g_classesLock);
    if (known) return *known;
    const bool match = code::ChainHasAny(code::ClassChain(g_mem, object), f.spec.classes);
    AcquireSRWLockExclusive(&g_classesLock);
    if (g_classes.size() > 4096) g_classes.clear();
    g_classes[key] = match;
    ReleaseSRWLockExclusive(&g_classesLock);
    return match;
}

cu::FVector Shared(const float game[3]) {
    const double d[3] = {game[0], game[1], game[2]};
    return frame::ToShared(g_map, d);
}

cu::FVector SharedCm(const float game[3]) {
    const double d[3] = {game[0], game[1], game[2]};
    return frame::ToSharedCm(g_map, d);
}

// The light's place, in the shared frame's centimetres.
bool PlaceOf(Hooked& h, std::uintptr_t object, const std::uint64_t* hookArgs, cu::FVector& out) {
    float place[4] = {};
    if (h.follow->positionAt) {
        const auto at = h.follow->positionAt->Address(view::RuntimeFor(hookArgs, h.follow->params.size()));
        if (!at || !g_mem.Read(*at, place, 3 * sizeof(float))) return false;
    } else {
        std::uint64_t args[hooks::kArgs] = {object, reinterpret_cast<std::uint64_t>(place)};
        if (!hooks::CallOn(h.follow->positionOf->address, h.positionOfShape, args)) return false;
    }
    out = SharedCm(place);
    return true;
}

bool InReach(const BoundFollow& f, const view::Drawn& d, const cu::FVector& place) {
    const double dx = place.X - d.cleanLocation.x, dy = place.Y - d.cleanLocation.y, dz = place.Z - d.cleanLocation.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz) <= f.spec.reachM * 100.0;
}

std::uint64_t DirectionHook(int slot, std::uint64_t* args) {
    Hooked& h = g_hooked[slot];
    const BoundFollow& f = *h.follow;
    const auto drawn = view::LastDrawn();
    const auto object = static_cast<std::uintptr_t>(args[f.spec.object]);
    const auto dirAt = static_cast<std::uintptr_t>(args[f.spec.direction]);
    float dir[3];
    if (!drawn || !object || !g_mem.Read(dirAt, dir, sizeof(dir)) || !OfClass(f, object)) return hooks::CallOriginal(slot, args);
    cu::FVector place;
    if (!PlaceOf(h, object, args, place) || !InReach(f, *drawn, place)) return hooks::CallOriginal(slot, args);
    const double sign = f.spec.backward ? -1.0 : 1.0;
    const cu::FVector aim = frame::Unit(Shared(dir));
    const cu::FVector light{aim.X * sign, aim.Y * sign, aim.Z * sign};
    if (frame::Dot(light, frame::LookOf(drawn->cleanRotation)) < std::cos(f.spec.withinDeg * ::cameraunlock::math::kPi / 180.0)) return hooks::CallOriginal(slot, args);

    const cu::FQuat4d turn = ::cameraunlock::effects::FollowTurn(
        cu::QuatFromEulerDeg(drawn->cleanRotation.pitch, drawn->cleanRotation.yaw, drawn->cleanRotation.roll),
        cu::QuatFromEulerDeg(drawn->rotation.pitch, drawn->rotation.yaw, drawn->rotation.roll), uht::view::LightMultiplier());
    const cu::FVector turned = cu::QuatRotateVec(turn, light);
    double game[3];
    frame::FromShared(g_map, {turned.X * sign, turned.Y * sign, turned.Z * sign}, game);
    for (int i = 0; i < 3; ++i) h.own[i] = static_cast<float>(game[i]);
    for (const int a : f.spec.also) {
        float v[3];
        if (!g_mem.Read(static_cast<std::uintptr_t>(args[a]), v, sizeof(v))) return hooks::CallOriginal(slot, args);
        frame::FromShared(g_map, cu::QuatRotateVec(turn, Shared(v)), game);
        for (int i = 0; i < 3; ++i) h.alsoOwn[a][i] = static_cast<float>(game[i]);
    }
    for (const int a : f.spec.also) args[a] = reinterpret_cast<std::uint64_t>(h.alsoOwn[a]);
    args[f.spec.direction] = reinterpret_cast<std::uint64_t>(h.own);
    if (!h.logged) {
        h.logged = true;
        log::Line("follow: %s turns a carried light %.2fx the head", f.spec.hook.c_str(), uht::view::LightMultiplier());
    }
    return hooks::CallOriginal(slot, args);
}

std::uint64_t PositionHook(int slot, std::uint64_t* args) {
    Hooked& h = g_hooked[slot];
    const BoundFollow& f = *h.follow;
    const auto drawn = view::LastDrawn();
    const auto object = static_cast<std::uintptr_t>(args[f.spec.object]);
    const auto at = static_cast<std::uintptr_t>(args[f.spec.position]);
    float place[3];
    if (!drawn || !object || !g_mem.Read(at, place, sizeof(place)) || !OfClass(f, object)) return hooks::CallOriginal(slot, args);
    if (!InReach(f, *drawn, SharedCm(place))) return hooks::CallOriginal(slot, args);
    double lean[3];
    frame::FromSharedCm(g_map,
                        {drawn->location.x - drawn->cleanLocation.x, drawn->location.y - drawn->cleanLocation.y,
                         drawn->location.z - drawn->cleanLocation.z},
                        lean);
    for (int i = 0; i < 3; ++i) h.own[i] = static_cast<float>(place[i] + lean[i]);
    args[f.spec.position] = reinterpret_cast<std::uint64_t>(h.own);
    return hooks::CallOriginal(slot, args);
}

// Where the beam's floats are this view: its object resolved and of a class
// the follow names, and both addresses read. The class is kept per beam, on
// the view thread, apart from the hooked lights' cache.
bool Resolve(Screen& s, const Runtime& rt, std::uintptr_t at[2], float now[2]) {
    const BoundFollow& f = *s.follow;
    const auto object = f.component->Evaluate(rt);
    const auto x = f.screenX->Address(rt), y = f.screenY->Address(rt);
    if (!object || !object->bits || !x || !y) return false;
    const auto o = static_cast<std::uintptr_t>(object->bits);
    if (!f.spec.classes.empty()) {
        const std::uintptr_t vtable = g_mem.Ptr(o);
        if (o != s.classObject || vtable != s.classVtable) {
            s.classObject = o;
            s.classVtable = vtable;
            s.classMatch = code::ChainHasAny(code::ClassChain(g_mem, o), f.spec.classes);
        }
        if (!s.classMatch) return false;
    }
    at[0] = *x;
    at[1] = *y;
    return g_mem.Read(at[0], &now[0], sizeof(float)) && g_mem.Read(at[1], &now[1], sizeof(float));
}

// Gives the game's own place back where the beam still holds what was
// written, when the same object still resolves to the same floats; a beam
// whose object has gone is forgotten without a write.
void Clear(Screen& s, const Runtime& rt) {
    if (!s.placed) return;
    s.placed = false;
    std::uintptr_t at[2];
    float now[2];
    if (!Resolve(s, rt, at, now) || at[0] != s.at[0] || at[1] != s.at[1]) return;
    for (int i = 0; i < 2; ++i)
        if (now[i] == s.wrote[i]) std::memcpy(reinterpret_cast<void*>(at[i]), &s.game[i], sizeof(float));
}

void Place(Screen& s, const Runtime& rt, const Rot& clean, const Rot& drawn) {
    const BoundFollow& f = *s.follow;
    std::uintptr_t at[2];
    float now[2];
    if (!Resolve(s, rt, at, now)) {
        s.placed = false;
        return;
    }
    // What the game placed the beam at: what is there, unless it is still
    // what was written last time, when the game has not placed it since.
    float game[2];
    for (int i = 0; i < 2; ++i)
        game[i] = s.placed && s.at[i] == at[i] && now[i] == s.wrote[i] ? s.game[i] : now[i];
    if (!std::isfinite(game[0]) || !std::isfinite(game[1])) return Clear(s, rt);
    const screen_beam::Tangents t = screen_beam::Lead(clean, drawn, uht::view::LightMultiplier());
    const float wrote[2] = {static_cast<float>(game[0] + f.spec.screenXPer * t.right),
                            static_cast<float>(game[1] + f.spec.screenYPer * t.up)};
    for (int i = 0; i < 2; ++i) {
        std::memcpy(reinterpret_cast<void*>(at[i]), &wrote[i], sizeof(float));
        s.at[i] = at[i];
        s.game[i] = game[i];
        s.wrote[i] = wrote[i];
    }
    s.placed = true;
    if (!s.logged) {
        s.logged = true;
        log::Line("follow: the beam on the screen at %s leads the head %.2fx (first: %.3f, %.3f from %.3f, %.3f)",
                  f.spec.screenX->text.c_str(), uht::view::LightMultiplier(), wrote[0], wrote[1], game[0], game[1]);
    }
}

}  // namespace

void PlaceScreen(const Runtime& rt, const Rot& clean, const Rot& drawn) {
    for (Screen& s : g_screens) Place(s, rt, clean, drawn);
}

void ClearScreen(const Runtime& rt) {
    for (Screen& s : g_screens) Clear(s, rt);
}

int Install(const std::vector<BoundFollow>& follows, const frame::Map& map, int firstSlot) {
    g_map = map;
    int slot = firstSlot;
    const auto take = [&](const BoundFollow& f, bool position) {
        hooks::Reserve(slot, 1);
        Hooked& h = g_hooked[slot];
        h.follow = &f;
        if (f.positionOf)
            h.positionOfShape = hooks::ShapeOf({types::kThis, types::kPtr}, types::kPtr,
                                               f.positionOf->undecorated);
        const Symbol& fn = position ? *f.positionHook : f.hook;
        const auto& params = position ? f.positionParams : f.params;
        hooks::Hook(slot, fn.address, position ? f.positionRoute : f.route, hooks::ShapeOf(params, fn.sig.type, fn.undecorated),
                    position ? &PositionHook : &DirectionHook, fn.undecorated);
        log::Line("follow: %s hooked", fn.undecorated.c_str());
        ++slot;
    };
    for (const BoundFollow& f : follows) {
        if (f.screenX) {
            g_screens.push_back({&f});
            log::Line("follow: a beam on the screen at %s and %s, placed after each tracked view", f.spec.screenX->text.c_str(),
                      f.spec.screenY->text.c_str());
            continue;
        }
        take(f, false);
        if (f.positionHook) take(f, true);
    }
    return slot;
}

}  // namespace uht::exported::follow
