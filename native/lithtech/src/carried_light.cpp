// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "carried_parts.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_math.h>

#include "carried.h"
#include "frame.h"
#include "game_object.h"
#include "live_light.h"

namespace uht::lithtech::carried {
namespace {

namespace log = ::cameraunlock::logging;

// Where the carried light is, once the finder thread has it.
struct LightFound {
    Located owner;
    std::uintptr_t vtable = 0;  // the light class's
    std::uintptr_t member = 0;  // the owner's pointer to the light
};

struct Turned {
    lt::Object light;
    lt::RigidTransform aimed;
};

struct State {
    const Engine* engine = nullptr;
    std::optional<CarriedLight> light;
    double multiplier = 0;
    bool fear2 = false;
    std::atomic<const LightFound*> found{nullptr};
    // F.E.A.R. 2: the player's light as the game's update of it last handed it
    // over, taken by the next draw (the direct scene view, once a frame; the
    // weapon pass does not turn lights). Both run on the game thread, so a light
    // the game frees (a level change) is never turned after its last update.
    std::atomic<std::uintptr_t> playerLight{0};
    // The game thread's: the light last handed over, and how many times it has
    // changed. Each change is logged up to kLightChangesLogged, so two lights
    // that both lead back, and so take turns, show in the log without filling it.
    std::uintptr_t lastPlayerLight = 0;
    unsigned playerLightChanges = 0;
    bool drawLogged = false;
    std::vector<Turned> turned;
    // The engine lights LiveLights found this frame, kept to reuse its storage.
    std::vector<lt::Object> lights;
    bool lightBroken = false;
    bool lightOn = false;
    bool notCameraLogged = false;
    // Each time the light comes on: the first frame it is turned at least
    // kReportTurnDeg off the game's aim, then the first back within
    // kBackOnAimDeg of it with the farthest turn between; and the first failed
    // read or write.
    bool turnReported = false;
    bool backReported = false;
    double farthestOff = 0, farthestView = 0;
    bool readFailReported = false;
    bool writeFailReported = false;
    // While the light is on: how many engine lights it had to turn last frame,
    // so having none is logged once each time it starts, and the effect as last
    // logged, logged again on each change since the effect can start an update
    // after the light.
    std::optional<std::size_t> lightsShown;
    std::optional<std::tuple<std::uintptr_t, std::size_t, std::size_t>> effectShown;
    std::optional<std::string> refused;
};
State g;

// The light or the game's update of it could not be found in the game code:
// the light stays on the game's aim, and the rest of the backend goes on.
void Refuse(const std::string& why) {
    log::Line("light: %s, so the carried light stays on the game's aim", why.c_str());
    g.refused = why;
    g.light.reset();
}

constexpr std::uintptr_t kOwnerScanBytes = 0x400;
constexpr double kReportTurnDeg = 5.0;
constexpr double kBackOnAimDeg = 1.0;
constexpr unsigned kMaxEffects = 64;
constexpr unsigned kLightChangesLogged = 8;

void FindLight(std::vector<Module> modules, CarriedLight light) {
    for (int pass = 0;; ++pass) {
        if (pass == 1)
            log::Line("light: no %s holding a %s yet; looking again every 2 s", light.owner.c_str(), light.className.c_str());
        if (std::optional<Located> owner = Locate(modules, light.owner)) {
            const Module* in = nullptr;
            for (const Module& m : modules)
                if (m.name == owner->module) in = &m;
            const std::uintptr_t vtable = FindVtable(*in, Rtti(light.className));
            const std::uintptr_t live = owner->Live();
            const std::uintptr_t member = vtable && live ? FindMember(live, vtable, kOwnerScanBytes) : 0;
            if (member) {
                log::Line("light: the %s is at +0x%X on the %s in %s (light vtable 0x%08X)", light.className.c_str(),
                          static_cast<unsigned>(member), light.owner.c_str(), owner->module.c_str(), static_cast<unsigned>(vtable));
                g.found.store(new LightFound{std::move(*owner), vtable, member}, std::memory_order_release);
                return;
            }
        }
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
}

// F.E.A.R. 2: the game's update of a carried light, `this` in ECX and the
// frame's time on the stack (ret 4).
using LightUpdateFn = void(__fastcall*)(void* self, void* edx, float dt);
LightUpdateFn g_lightUpdate = nullptr;

void __fastcall LightUpdateDetour(void* self, void* edx, float dt) {
    g_lightUpdate(self, edx, dt);
    const auto light = reinterpret_cast<std::uintptr_t>(self);
    if (!LeadsBack(light, g.light->player)) return;
    if (light != g.lastPlayerLight) {
        g.lastPlayerLight = light;
        ++g.playerLightChanges;
        if (g.playerLightChanges <= kLightChangesLogged)
            log::Line("light: the game updates the player's light 0x%08X on thread %lu%s", static_cast<unsigned>(light),
                      GetCurrentThreadId(), g.playerLightChanges == kLightChangesLogged ? "; further changes are not logged" : "");
    }
    g.playerLight.store(light, std::memory_order_release);
}

// F.E.A.R. 2: the function the game updates every carried light with, found in
// the game modules by its loop over the light handles; 0 with `why` when
// there is none or more than one.
std::uintptr_t FindLightUpdateIn(const std::vector<Module>& modules, std::string& in, std::string& why) {
    std::uintptr_t found = 0;
    const CarriedLight& l = *g.light;
    const auto setOffset = static_cast<std::uint32_t>(lt::fear2::client_slot::SetObjectTransform * 4);
    const std::string loop = "a loop over handles " + std::to_string(l.stride) + " bytes apart, counted at +" + std::to_string(l.count);
    for (const Module& m : modules) {
        for (const Holder& h : FindHolders(m, lt::kClientName)) {
            if (h.version) continue;
            const LightUpdate u = FindLightUpdate(m, h.var, setOffset, l.stride, l.count);
            if (u.several || (found && u.at && found != u.at)) {
                why = "two game functions update carried lights by " + loop;
                return 0;
            }
            if (!u.at) continue;
            found = u.at;
            in = m.name;
        }
    }
    if (!found) why = "no game module updates a carried light by " + loop + ", as its TurnOn and TurnOff lay them out";
    return found;
}

void LightBroken(const char* what) {
    log::Line("light: %s, so the %s stays on the aim from now on", what, g.light->className.c_str());
    g.lightBroken = true;
}

// Adds the engine lights of the carried light's running effects of the
// light effect's type, and logs what the effect runs whenever that changes.
void AddEffectLights(std::uintptr_t object, std::vector<lt::Object>& out) {
    const CarriedLight::Effect& e = g.light->effect;
    const auto instance = Read<std::uint32_t>(object + e.instance);
    if (!instance) {
        LightBroken("the light's effect pointer cannot be read where the game code keeps it");
        return;
    }
    EffectList list;
    if (*instance) list = Effects(*instance, e.list, kMaxEffects);
    if (!list.error.empty()) {
        LightBroken(("the light's effect " + list.error).c_str());
        return;
    }
    const std::size_t before = out.size();
    std::uint32_t types[kMaxEffects] = {};
    for (std::size_t i = 0; i < list.effects.size(); ++i) {
        const std::uintptr_t effect = list.effects[i];
        const auto type = Read<std::uint32_t>(effect + e.typeOffset);
        if (!type) {
            LightBroken("an effect of the light cannot be read at its type");
            return;
        }
        types[i] = *type;
        if (*type != e.type) continue;
        const auto handle = Read<std::uint32_t>(effect + e.light);
        if (!handle) {
            LightBroken("a light effect of the light cannot be read at its light handle");
            return;
        }
        const auto light = reinterpret_cast<lt::Object>(static_cast<std::uintptr_t>(*handle));
        // Turned twice, a light would be put back on its first turn.
        if (light && std::find(out.begin(), out.end(), light) == out.end()) out.push_back(light);
    }
    const auto shown = std::make_tuple(static_cast<std::uintptr_t>(*instance), list.effects.size(), out.size() - before);
    if (g.effectShown == shown) return;
    g.effectShown = shown;
    if (!*instance) {
        log::Line("light: the %s runs no effect", g.light->className.c_str());
        return;
    }
    if (list.effects.empty()) {
        log::Line("light: the %s's effect instance 0x%08X runs no effects", g.light->className.c_str(),
                  static_cast<unsigned>(*instance));
        return;
    }
    std::string named;
    for (std::size_t i = 0; i < list.effects.size(); ++i) named += (i ? ", " : "") + std::to_string(types[i]);
    log::Line("light: the %s's effect instance 0x%08X runs %u effect(s) of type %s; %u light handle(s) of type %u to turn",
              g.light->className.c_str(), static_cast<unsigned>(*instance), static_cast<unsigned>(list.effects.size()),
              named.c_str(), static_cast<unsigned>(out.size() - before), static_cast<unsigned>(e.type));
}

// The player's carried light object as it is now, or 0 while there is none.
std::uintptr_t LightObject() {
    if (g.fear2) {
        const std::uintptr_t light = g.playerLight.exchange(0, std::memory_order_acquire);
        return light && LeadsBack(light, g.light->player) ? light : 0;
    }
    const LightFound* f = g.found.load(std::memory_order_acquire);
    if (!f) return 0;
    const std::uintptr_t owner = f->owner.Live();
    const auto object = owner ? Read<std::uint32_t>(owner + f->member) : std::nullopt;
    const auto head = object && *object ? Read<std::uint32_t>(*object) : std::nullopt;
    return head && *head == f->vtable ? *object : 0;
}

// The engine lights of the carried light while it is on and, in F.E.A.R.,
// follows `camera`, into `out`, which is emptied first.
void LiveLights(lt::Object camera, std::vector<lt::Object>& out) {
    out.clear();
    if (g.lightBroken) return;
    const std::uintptr_t object = LightObject();
    if (!object) return;
    const CarriedLight& l = *g.light;
    const auto on = Read<std::uint8_t>(object + l.on);
    const auto count = Read<std::uint32_t>(object + l.count);
    if (!on || !count) return;
    if (*on > 1 || *count > l.max) {
        LightBroken("the light is not laid out the way its game code reads it (on or count out of range)");
        return;
    }
    const bool lit = *on && *count > 0;
    if (lit != g.lightOn) {
        g.lightOn = lit;
        g.turnReported = g.backReported = g.readFailReported = g.writeFailReported = false;
        g.lightsShown.reset();
        g.effectShown.reset();
        log::Line("light: the %s is %s (%u engine light(s))", l.className.c_str(), lit ? "on" : "off", static_cast<unsigned>(*count));
    }
    if (!lit) return;
    // F.E.A.R. 2 has no camera object: the player's light is the one its path leads back to.
    if (!g.fear2) {
        const auto follows = Read<std::uint32_t>(object + l.follows);
        if (!follows) return;
        if (*follows != reinterpret_cast<std::uintptr_t>(camera)) {
            if (!g.notCameraLogged)
                log::Line("light: the %s follows 0x%08X, not the camera drawn (0x%p); it is left on the aim", l.className.c_str(),
                          static_cast<unsigned>(*follows), camera);
            g.notCameraLogged = true;
            return;
        }
        g.notCameraLogged = false;
    }
    for (std::uint32_t i = 0; i < *count; ++i) {
        const auto handle = Read<std::uint32_t>(object + l.lights + i * l.stride);
        if (handle && *handle) out.push_back(reinterpret_cast<lt::Object>(static_cast<std::uintptr_t>(*handle)));
    }
    AddEffectLights(object, out);
    if (g.lightBroken) {
        out.clear();
        return;
    }
    if (out.empty() && g.lightsShown != std::size_t{0})
        log::Line("light: the %s is on, but none of its %u light(s) and none of its effect's has an engine object, so there is "
                  "nothing to turn",
                  l.className.c_str(), static_cast<unsigned>(*count));
    g.lightsShown = out.size();
}

void LogEffectLayout(const EffectLayout& e) {
    log::Line("light: read the light effect off %s's code (fxDelete 0x%08X, the light effect's constructor 0x%08X): an effect's "
              "type is at +0x%X, the light effect's is %u and its engine light is at +0x%X",
              e.module.c_str(), static_cast<unsigned>(e.remove), static_cast<unsigned>(e.constructor), e.typeOffset, e.type, e.light);
}

}  // namespace

void InstallLight(const Engine& engine, const Profile& profile, const std::vector<Module>& gameModules, double lightMultiplier) {
    g.engine = &engine;
    g.light = profile.light;
    g.multiplier = lightMultiplier;
    g.fear2 = engine.Generation() == lt::Generation::Fear2;
    if (g.light && g.fear2) {
        const Fear2LightFound found = FindFear2Light(gameModules);
        if (!found.light) {
            Refuse(found.why);
            return;
        }
        const EffectLayoutFound effects = FindEffectLayout(gameModules);
        if (!effects.layout) {
            Refuse(effects.why);
            return;
        }
        const Fear2Light& f = *found.light;
        const EffectLayout& e = *effects.layout;
        CarriedLight& l = *g.light;
        l.player = f.player;
        l.on = f.on;
        l.lights = f.lights;
        l.stride = f.stride;
        l.count = f.count;
        l.max = f.max;
        l.effect = {f.sequence + f.link, f.effectList, e.typeOffset, e.type, e.light};
        log::Line("light: read the Flashlight off %s's code (TurnOn 0x%08X, TurnOff 0x%08X, the sequence's Loop 0x%08X): on +0x%X, "
                  "%u engine light(s) at most from +0x%X, 0x%X apart, counted at +0x%X; its ClientFX sequence at +0x%X keeps the "
                  "running instance at +0x%X, whose effect list is at +0x%X",
                  f.module.c_str(), static_cast<unsigned>(f.turnOn), static_cast<unsigned>(f.turnOff), static_cast<unsigned>(f.loop),
                  l.on, l.max, l.lights, l.stride, l.count, f.sequence, l.effect.instance, l.effect.list);
        LogEffectLayout(e);
        std::string in, why;
        const std::uintptr_t update = FindLightUpdateIn(gameModules, in, why);
        if (!update) {
            Refuse(why);
            return;
        }
        void* const target = reinterpret_cast<void*>(update);
        cameraunlock::hooks::InstallHookOrThrow(target, reinterpret_cast<void*>(&LightUpdateDetour), reinterpret_cast<void**>(&g_lightUpdate),
                                                "the game's update of its carried lights");
        const std::vector<std::uint32_t>& p = g.light->player;
        log::Line("light: detoured the game's update of its carried lights at 0x%p in %s; the player's is the one +0x%X, +0x%X, "
                  "+0x%X lead back to, and it follows the head at %.2f times its turn",
                  target, in.c_str(), p[0], p[1], p[2], g.multiplier);
    } else if (g.light) {
        const FearLightFound found = FindFearLight(gameModules);
        if (!found.light) {
            Refuse(found.why);
            return;
        }
        const EffectLayoutFound effects = FindEffectLayout(gameModules);
        if (!effects.layout) {
            Refuse(effects.why);
            return;
        }
        const FearLight& f = *found.light;
        const EffectLayout& e = *effects.layout;
        CarriedLight& l = *g.light;
        l.follows = f.follows;
        l.on = f.on;
        l.lights = f.lights;
        l.stride = f.stride;
        l.count = f.count;
        l.max = f.max;
        l.effect = {f.sequence + f.link, f.effectList, e.typeOffset, e.type, e.light};
        log::Line("light: read the %s off %s's code (TurnOn 0x%08X, TurnOff 0x%08X, the sequence's Loop 0x%08X): it follows "
                  "+0x%X, on +0x%X, %u engine light(s) at most from +0x%X, 0x%X apart, counted at +0x%X; its ClientFX sequence "
                  "at +0x%X keeps the running instance at +0x%X, whose effect list is at +0x%X",
                  l.className.c_str(), f.module.c_str(), static_cast<unsigned>(f.turnOn), static_cast<unsigned>(f.turnOff),
                  static_cast<unsigned>(f.loop), l.follows, l.on, l.max, l.lights, l.stride, l.count, f.sequence,
                  l.effect.instance, l.effect.list);
        LogEffectLayout(e);
        log::Line("light: the %s on the game's %s follows the head at %.2f times its turn", l.className.c_str(), l.owner.c_str(),
                  g.multiplier);
        std::thread(FindLight, gameModules, l).detach();
    } else {
        log::Line("light: the profile names no [light]; no carried light follows the head");
    }
}

const std::optional<std::string>& LightRefused() { return g.refused; }

void TurnLights(lt::Object camera, const lt::RigidTransform& clean, const lt::RigidTransform& drawn) {
    if (!g.light) return;
    LiveLights(camera, g.lights);
    if (g.lights.empty()) return;
    if (g.fear2 && !g.drawLogged) log::Line("light: the draw turns the player's light on thread %lu", GetCurrentThreadId());
    g.drawLogged = true;
    const cu::FQuat4d c = ToSharedQuat(clean.rot);
    const cu::FQuat4d local = cu::QuatMul(cu::QuatInv(c), ToSharedQuat(drawn.rot));
    const lt::Rotation turn =
        FromSharedQuat(cu::QuatNormalized(cu::QuatMul(cu::QuatMul(c, cu::QuatScaleTurn(local, uht::view::LightMultiplier())), cu::QuatInv(c))));
    const lt::Vector moved{drawn.pos.x - clean.pos.x, drawn.pos.y - clean.pos.y, drawn.pos.z - clean.pos.z};
    for (const lt::Object light : g.lights) {
        lt::RigidTransform aimed{};
        if (!g.engine->GetTransform(light, aimed)) {
            if (!g.readFailReported) log::Line("light: the engine refused the transform of light 0x%p; it is not turned", light);
            g.readFailReported = true;
            continue;
        }
        lt::RigidTransform turned{{aimed.pos.x + moved.x, aimed.pos.y + moved.y, aimed.pos.z + moved.z}, Normalized(Mul(turn, aimed.rot))};
        if (!g.engine->SetTransform(light, turned)) {
            if (!g.writeFailReported) log::Line("light: the engine refused the turned transform of light 0x%p", light);
            g.writeFailReported = true;
            continue;
        }
        g.turned.push_back({light, aimed});
        const double off = AngleBetween(Forward(aimed.rot), Forward(turned.rot));
        const double view = AngleBetween(Forward(clean.rot), Forward(drawn.rot));
        if (g.turnReported && !g.backReported && off > g.farthestOff) g.farthestOff = off, g.farthestView = view;
        if (!g.turnReported && off >= kReportTurnDeg) {
            g.turnReported = true;
            g.farthestOff = off, g.farthestView = view;
            lt::RigidTransform back{};
            const bool read = g.engine->GetTransform(light, back);
            const Rot a = ToShared(aimed.rot), t = ToShared(turned.rot), b = ToShared(back.rot);
            log::Line("light: light 0x%p turned %.1f degrees off the game's aim (view %.1f): aimed yaw %.1f pitch %.1f, "
                      "written yaw %.1f pitch %.1f, %s yaw %.1f pitch %.1f",
                      light, off, view, a.yaw, a.pitch, t.yaw, t.pitch,
                      read ? "reads back" : "no read back", b.yaw, b.pitch);
        } else if (g.turnReported && !g.backReported && off < kBackOnAimDeg) {
            g.backReported = true;
            log::Line("light: light 0x%p is back on the game's aim, %.1f degrees off it (view %.1f); it was turned up to %.1f "
                      "degrees off the aim, with the view %.1f off",
                      light, off, view, g.farthestOff, g.farthestView);
        }
    }
}

void RestoreLights() {
    for (const Turned& t : g.turned) g.engine->SetTransform(t.light, t.aimed);
    g.turned.clear();
}

}  // namespace uht::lithtech::carried
