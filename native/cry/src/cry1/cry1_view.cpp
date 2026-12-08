// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry1_view.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <intrin.h>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_math.h>

#include "cry1_frame.h"
#include "live_light.h"
#include "cry1_weapon.h"
#include "cry_punkbuster.h"
#include "game_fov.h"
#include "aim_hold.h"
#include "feature_log.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::cry1::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
namespace cam = ::cameraunlock::camera;
namespace cu = ::cameraunlock::unreal;
using Gate = cry::profile::Gate;

// ISystem::Render(): thiscall, no arguments. A __fastcall detour takes `this`
// from ECX and the unused EDX rides along.
using RenderFn = void(__fastcall*)(void* system, void* edx);
using BoolFn = bool(__fastcall*)(void* self, void* edx);
using ExecuteBufferFn = bool(__fastcall*)(void* self, void* edx, const char* buffer, int length);
struct CryVec3 {
    float x, y, z;
};
using PtrFn = std::uintptr_t(__fastcall*)(void* self, void* edx);
using GetCVarFn = std::uintptr_t(__fastcall*)(void* self, void* edx, const char* name, bool caseSensitive);
using IntFn = int(__fastcall*)(void* self, void* edx);
using FloatFn = float(__fastcall*)(void* self, void* edx);
using StringFn = const char*(__fastcall*)(void* self, void* edx);
using RayFn = int(__fastcall*)(void* self, void* edx, CryVec3 org, CryVec3 dir, int objtypes, unsigned flags, void* hits,
                               int maxHits, void* skip, void* skip2);

RenderFn g_render = nullptr;
// I3DEngine::AddDynamicLightSource(CDLight&, IEntityRender* owner, int id, const Matrix44*).
using AddLightFn = std::uintptr_t(__fastcall*)(void* self, void* edx, void* light, void* owner, int id, void* matrix);
using GetEntityFn = std::uintptr_t(__fastcall*)(void* self, void* edx, int id);
AddLightFn g_addLight = nullptr;
// IRenderer::SetCamera(const CCamera&).
using SetCameraFn = void(__fastcall*)(void* renderer, void* edx, std::uint8_t* camera);
SetCameraFn g_setCamera = nullptr;

struct State {
    Engine engine;
    cry::profile::Profile profile;
    std::optional<uht::view::PoseApplier> applier;
    // GameFov. The renderers draw a CCamera at fov * ratio high
    // (cry1_discovery.h NearPass), so its FOV is neither vertical nor
    // horizontal: GameFov is drawn as that height, and the FOV written is it
    // over the ratio.
    std::optional<uht::view::FovOverride> fov;
    cam::LineSweep sweep;
    cameraunlock::memory::ProcessMemory mem;
    // The CSystem fields holding IGame, IScriptSystem and IPhysicalWorld, once
    // a frame has shown which getter's object is which; 0 until then.
    std::uint32_t gameField = 0, scriptField = 0, physicsField = 0;
    std::uint32_t executeSlot = 0;
    bool resolveLogged = false;
    std::chrono::steady_clock::time_point resolveTried{};
    // Set while the pose is in the view camera.
    bool inRender = false;
    // Set while GameFov alone is in the view camera.
    bool inUnposed = false;
    unsigned frame = 0;
    bool reticleOn = false;
    bool reticleLive = false;
    bool reticleSeen = false;
    // The crosshair's Lua has not run yet, so the pose is held: a frame with the pose held
    // sends the wrapper again with the crosshair off every kRetryFrames, and its first run
    // lets the pose go.
    bool crosshairHeld = false;
    // The profile's [game] crosshair names this backend's, so a crosshair not drawn holds the pose.
    bool crosshairWanted = false;
    // The Lua failed on a posed frame after it had run: held, and let go after a wait to be
    // sent again on the next posed frame.
    uht::hold::Retry crosshairRetry{"crosshair"};
    std::chrono::steady_clock::time_point cameraLogged{};
    double fovDeg = 0;
    // The profile's Lua values ([values] recipe = "lua"), read this frame;
    // each nullopt when this frame's evaluation did not come back. The keys
    // stay from frame to frame, so a frame allocates no map nodes.
    std::map<std::string, std::optional<double>> lua;
    bool luaLogged = false;
    // The Lua chunk up to this frame's number, as made for luaHeadLight (it
    // changes only when the flashlight is given up), the console variable of
    // each recipe in the recipes' order, the buffers each frame's chunks are
    // made in, and the last values line logged (none yet: no line matches it,
    // so the first is written even when no value reads).
    std::string luaHead;
    bool luaHeadLight = false;
    std::vector<std::string> luaCVars;
    std::string luaChunk, crosshairChunk;
    std::string valuesLogged = "\n";
    // The flashlight (cry1_discovery.h Flashlight): on while discovery found
    // it, hooked once the 3D engine is up. lightDelta is the head's turn as the
    // view camera last drew it, as shared pitch, roll and yaw each negated into
    // the camera's angles (x pitch, y roll, z yaw). It is not the difference of
    // the drawn and clean Cry angles: in the engine's order (cry1_frame.h) a
    // pitch with a roll comes out partly as a Cry yaw, which the multiplier
    // would scale into a sideways swing of the beam.
    bool lightOn = false;
    bool lightHooked = false;
    std::uint32_t entityField = 0;
    std::uint32_t getEntitySlot = 0;  // IEntitySystem::GetEntity, once the entity system's getter is known
    std::optional<double> playerId;
    frame::CryVec lightDelta{};
    std::chrono::steady_clock::time_point lightDeltaAt{};
    unsigned lightTurned = 0;
    std::chrono::steady_clock::time_point lightLogged{};
    void* system = nullptr;
    // Hits whose normal at the discovered offset is not a unit vector.
    unsigned badNormals = 0;
    std::chrono::steady_clock::time_point badNormalLogged{};
    // The near pass's own view (cry1_weapon.h): while inRender, the clean
    // and drawn cameras it turns between.
    bool weaponOn = false;
    // The profile's [game] weapon names this backend's near pass, so a pass whose view matrix
    // disagrees with its camera holds the pose, and is let go after a wait to be checked again.
    bool weaponDeclared = false, weaponMatrixLogged = false;
    uht::hold::Retry weaponRetry{"weapon-view"};
    frame::CryVec cleanEye{}, drawnEye{}, drawnAngles{};
    weapon::Axes cleanAxes{}, drawnAxes{};
    unsigned weaponTurned = 0, weaponOther = 0, weaponOutside = 0;
    std::chrono::steady_clock::time_point weaponLogged{};
};
State g;

constexpr double kRadToDeg = 57.29577951308232;
// Logged angles only.
constexpr float kRadToDegF = 57.29578f;

std::uintptr_t Field(void* system, std::uint32_t field) {
    return g.mem.Ptr(reinterpret_cast<std::uintptr_t>(system) + field);
}

// Which getter's object is the engine's IGame, IScriptSystem and
// IPhysicalWorld: the one whose vtable lies in CryGame.dll, CryScriptSystem.dll
// (and holds ExecuteBuffer) and CryPhysics.dll. Each must be the only such
// field; the objects are made while the engine starts, so a frame before then
// finds fewer and tries again later.
void Resolve(void* system) {
    if (g.gameField && g.scriptField && g.physicsField && (!g.lightOn || g.entityField)) return;
    const auto now = std::chrono::steady_clock::now();
    if (now - g.resolveTried < std::chrono::seconds(1)) return;
    g.resolveTried = now;
    std::vector<std::uint32_t> game, script, physics, entity;
    std::uint32_t slot = 0;
    for (const std::uint32_t f : g.engine.system.getterFields) {
        const std::uintptr_t obj = Field(system, f);
        if (!obj) continue;
        const std::uintptr_t vt = g.mem.Ptr(obj);
        if (g.engine.cryGame.Contains(vt)) game.push_back(f);
        if (g.engine.cryPhysics.Contains(vt)) physics.push_back(f);
        if (g.engine.cryEntity.Contains(vt)) entity.push_back(f);
        if (g.engine.cryScript.Contains(vt)) {
            for (std::uint32_t s = 0; s < 0x200; s += 4)
                if (g.mem.Ptr(vt + s) == g.engine.script.executeBuffer) {
                    script.push_back(f);
                    slot = s;
                    break;
                }
        }
    }
    const auto take = [](const std::vector<std::uint32_t>& found, std::uint32_t& field, const char* what) {
        if (field || found.size() != 1) return;
        field = found.front();
        log::Line("discovery: CSystem +0x%X holds the %s", field, what);
    };
    take(game, g.gameField, "IGame");
    take(script, g.scriptField, "IScriptSystem");
    take(physics, g.physicsField, "IPhysicalWorld");
    if (g.lightOn && !g.entityField) {
        take(entity, g.entityField, "IEntitySystem");
        // GetEntity is the slot the game calls with an id on what this field's
        // ISystem getter answers.
        std::optional<std::uint32_t> getterSlot, getEntity;
        for (const auto& [s, f] : g.engine.system.getterSlots)
            if (g.entityField && f == g.entityField) getterSlot = s;
        if (getterSlot) getEntity = g.engine.entitySlots.IdCallAfter(*getterSlot);
        if (getEntity) {
            g.getEntitySlot = *getEntity;
            log::Line("discovery: ISystem slot 0x%X answers the IEntitySystem; GetEntity is its slot 0x%X", *getterSlot, *getEntity);
        } else if (g.entityField) {
            g.lightOn = false;
            log::Line("light: no GetEntity for the IEntitySystem at CSystem +0x%X; the flashlight stays on the aim", g.entityField);
            feature::Off("light-follow", "the entity system's GetEntity was not found, so the player's flashlight cannot be told apart");
        }
    }
    if (script.size() == 1) g.executeSlot = slot;
    if (!g.resolveLogged && (game.size() > 1 || script.size() > 1 || physics.size() > 1)) {
        g.resolveLogged = true;
        log::Line("discovery: more than one CSystem field holds an object of one module (game %zu, script %zu, physics %zu)",
                  game.size(), script.size(), physics.size());
    }
}

// An IGame member that answers a bool, or nothing while the game object or its
// slot does not read.
std::optional<bool> GameBool(void* system, std::uint32_t slot) {
    if (!g.gameField || !slot) return std::nullopt;
    const std::uintptr_t game = Field(system, g.gameField);
    const std::uintptr_t vt = game ? g.mem.Ptr(game) : 0;
    const std::uintptr_t fn = vt ? g.mem.Ptr(vt + slot) : 0;
    if (!g.engine.cryGame.Contains(fn)) return std::nullopt;
    return reinterpret_cast<BoolFn>(fn)(reinterpret_cast<void*>(game), nullptr);
}

std::optional<double> ReadValue(void* system, const std::string& name) {
    const auto number = [](std::optional<bool> v) { return v ? std::optional<double>(*v ? 1.0 : 0.0) : std::nullopt; };
    if (name == "menu") return number(GameBool(system, g.engine.game.isInMenu));
    if (name == "multiplayer") return number(GameBool(system, g.engine.game.isMultiplayer));
    if (const auto v = g.lua.find(name); v != g.lua.end()) return v->second;
    return std::nullopt;
}

bool Aiming(void* system) {
    for (const std::string& path : g.profile.ads->aiming) {
        const auto v = ReadValue(system, path);
        if (v && *v != 0) return true;
    }
    return false;
}

// The engine's values, and the profile's Lua ones.
bool Readable(const std::string& path) { return path == "menu" || path == "multiplayer" || g.profile.recipes.count(path) != 0; }

std::string GateHolds(void* system, const Gate& gate) {
    const auto truthy = [&](const std::string& p) {
        const auto v = ReadValue(system, p);
        return v && *v != 0;
    };
    if (!gate.unless.empty() && std::all_of(gate.unless.begin(), gate.unless.end(), truthy)) return {};
    if (std::any_of(gate.unlessAny.begin(), gate.unlessAny.end(), truthy)) return {};
    const std::optional<double> v = ReadValue(system, gate.path);
    if (!v) return gate.unreadable == Gate::Unreadable::Block ? gate.reason + " (" + gate.path + " does not read)" : std::string{};
    return cry::profile::HoldsAt(gate, *v) && !::uht::profile::CutsceneLifted(gate) ? gate.reason : std::string{};
}

std::string HeldBy(void* system) {
    for (const Gate& gate : g.profile.gates)
        if (std::string held = GateHolds(system, gate); !held.empty()) return held;
    return {};
}

void* PhysicalWorld(void* system) {
    if (!g.physicsField) return nullptr;
    return reinterpret_cast<void*>(Field(system, g.physicsField));
}

void* t_system = nullptr;

// One line through the physical world's static geometry and terrain, the
// object types the engine's own System:RayTraceCheck asks for, so the player's
// own living entity is never met. Shared frame in, centimetres.
cam::LineHit LineCast(void*, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction, float length) {
    cam::LineHit out;
    void* world = PhysicalWorld(t_system);
    if (!world) return out;
    const std::uintptr_t vt = g.mem.Ptr(reinterpret_cast<std::uintptr_t>(world));
    const std::uintptr_t fn = vt ? g.mem.Ptr(vt + g.engine.physics.rayWorldIntersectionSlot) : 0;
    if (!g.engine.cryPhysics.Contains(fn)) return out;
    const frame::CryVec o = frame::PosFromShared(Vec3{start.x, start.y, start.z});
    const frame::CryVec d = frame::PosFromShared(Vec3{direction.x * length, direction.y * length, direction.z * length});
    alignas(16) std::uint8_t hits[0x100]{};
    const int n = reinterpret_cast<RayFn>(fn)(world, nullptr, CryVec3{o.x, o.y, o.z}, CryVec3{d.x, d.y, d.z},
                                             static_cast<int>(g.engine.physics.objectTypes), g.engine.physics.flags, hits, 1,
                                             nullptr, nullptr);
    out.queried = true;
    if (n > 0) {
        float dist = 0;
        frame::CryVec normal{};
        std::memcpy(&dist, hits, sizeof dist);
        std::memcpy(&normal, hits + g.engine.rayHit.normal, sizeof normal);
        if (std::isfinite(dist) && dist >= 0) {
            out.hit = true;
            out.distance = dist * 100.0f;
            const double len = std::sqrt(double(normal.x) * normal.x + double(normal.y) * normal.y + double(normal.z) * normal.z);
            if (std::isfinite(len) && std::fabs(len - 1.0) < 0.01) {
                const Vec3 s = frame::DirToShared(normal);
                out.normal = {static_cast<float>(s.x), static_cast<float>(s.y), static_cast<float>(s.z)};
            } else {
                // The sweep then measures the surface with more casts, which
                // holds the eye further off than the radius: say so each time.
                ++g.badNormals;
                const auto now = std::chrono::steady_clock::now();
                if (now - g.badNormalLogged > std::chrono::seconds(5)) {
                    g.badNormalLogged = now;
                    log::Line("lean: a hit's normal at +0x%X reads (%.3f, %.3f, %.3f), not a unit vector (%u such hits so far); "
                              "the lean is measured with more casts and stops short",
                              g.engine.rayHit.normal, normal.x, normal.y, normal.z, g.badNormals);
                }
            }
        }
    }
    return out;
}

// The script system whose ExecuteBuffer is the one discovery found, or 0.
std::uintptr_t ScriptSystem(void* system) {
    if (!g.scriptField || !g.executeSlot) return 0;
    const std::uintptr_t script = Field(system, g.scriptField);
    const std::uintptr_t vt = script ? g.mem.Ptr(script) : 0;
    const std::uintptr_t fn = vt ? g.mem.Ptr(vt + g.executeSlot) : 0;
    return fn == g.engine.script.executeBuffer ? script : 0;
}

// `lua` is NUL-terminated, `length` long.
bool Execute(void* system, const char* lua, std::size_t length) {
    const std::uintptr_t script = ScriptSystem(system);
    if (!script) return false;
    return reinterpret_cast<ExecuteBufferFn>(g.engine.script.executeBuffer)(reinterpret_cast<void*>(script), nullptr, lua, static_cast<int>(length));
}

bool Execute(void* system, const std::string& lua) { return Execute(system, lua.c_str(), lua.size()); }

// The console variable `name`, as a number, or nothing when it does not read:
// ISystem::GetIConsole, IConsole::GetCVar and the getter of the variable's type
// (cry1_discovery.h Console).
std::optional<double> CVar(void* system, const char* name) {
    const Console& c = g.engine.console;
    const auto slot = [](std::uintptr_t obj, std::uint32_t at) -> std::uintptr_t {
        const std::uintptr_t vt = obj ? g.mem.Ptr(obj) : 0;
        return vt ? g.mem.Ptr(vt + at) : 0;
    };
    const std::uintptr_t getConsole = slot(reinterpret_cast<std::uintptr_t>(system), c.systemConsoleSlot);
    if (!g.engine.crySystem.Contains(getConsole)) return std::nullopt;
    const std::uintptr_t console = reinterpret_cast<PtrFn>(getConsole)(system, nullptr);
    const std::uintptr_t getCVar = slot(console, c.getCVarSlot);
    if (!g.engine.crySystem.Contains(getCVar)) return std::nullopt;
    const std::uintptr_t var = reinterpret_cast<GetCVarFn>(getCVar)(reinterpret_cast<void*>(console), nullptr, name, true);
    if (!var) return std::nullopt;
    void* const v = reinterpret_cast<void*>(var);
    const std::uintptr_t getType = slot(var, c.typeSlot);
    if (!g.engine.crySystem.Contains(getType)) return std::nullopt;
    switch (reinterpret_cast<IntFn>(getType)(v, nullptr)) {
        case 1:
            if (const std::uintptr_t f = slot(var, c.intSlot); g.engine.crySystem.Contains(f))
                return reinterpret_cast<IntFn>(f)(v, nullptr);
            break;
        case 2:
            if (const std::uintptr_t f = slot(var, c.floatSlot); g.engine.crySystem.Contains(f))
                return reinterpret_cast<FloatFn>(f)(v, nullptr);
            break;
        case 3:
            if (const std::uintptr_t f = slot(var, c.stringSlot); g.engine.crySystem.Contains(f)) {
                const char* text = reinterpret_cast<StringFn>(f)(v, nullptr);
                if (!text) break;
                char* end = nullptr;
                const double d = std::strtod(text, &end);
                if (end != text) return d;
            }
            break;
        default: break;
    }
    return std::nullopt;
}

// Each Lua value goes into a console variable of its own (uht_v_<name>), set
// through Game:SetVariable, with this frame's number in uht_v__frame last: a
// chunk that fails part way leaves an older number there, and then the frame
// reads none of its values.
const std::string& LuaHead() {
    if (!g.luaHead.empty() && g.luaHeadLight == g.lightOn) return g.luaHead;
    // The guard is set last, so a first run that fails part way makes them all again.
    std::string& lua = g.luaHead;
    lua = "if not __uht_vars then Game:CreateVariable(\"uht_v__frame\", \"0\") ";
    for (const auto& [name, recipe] : g.profile.recipes) lua += "Game:CreateVariable(\"uht_v_" + name + "\", \"0\") ";
    if (g.lightOn) lua += "Game:CreateVariable(\"uht_v__player\", \"0\") ";
    lua += "__uht_vars = 1 end local v ";
    if (g.lightOn)
        lua += "v = _localplayer and _localplayer.id if type(v) ~= \"number\" then v = 0 end Game:SetVariable(\"uht_v__player\", v) ";
    for (const auto& [name, recipe] : g.profile.recipes)
        lua += "v = (" + recipe.lua + ") if type(v) ~= \"number\" then if v then v = 1 else v = 0 end end Game:SetVariable(\"uht_v_" +
               name + "\", v) ";
    lua += "Game:SetVariable(\"uht_v__frame\", ";
    g.luaHeadLight = g.lightOn;
    return lua;
}

void EvaluateLua(void* system) {
    for (auto& [name, v] : g.lua) v.reset();
    g.playerId.reset();
    if (g.profile.recipes.empty() && !g.lightOn) return;
    const unsigned stamp = g.frame % 1000000u;
    g.luaChunk.assign(LuaHead());
    g.luaChunk += std::to_string(stamp);
    g.luaChunk += ") ";
    const bool ran = Execute(system, g.luaChunk);
    const auto frame = ran ? CVar(system, "uht_v__frame") : std::nullopt;
    if (!frame || *frame != static_cast<double>(stamp)) {
        if (!g.luaLogged) {
            g.luaLogged = true;
            log::Line("values: this frame's Lua values did not come back (%s); they read as unreadable until they do",
                      !ran ? "the script did not run" : !frame ? "uht_v__frame does not read" : "uht_v__frame holds an older frame's number");
        }
        return;
    }
    auto cvar = g.luaCVars.begin();
    for (const auto& [name, recipe] : g.profile.recipes) {
        if (const auto v = CVar(system, cvar->c_str())) g.lua[name] = *v;
        ++cvar;
    }
    if (g.lightOn) g.playerId = CVar(system, "uht_v__player");
    if (g.luaLogged) {
        g.luaLogged = false;
        log::Line("values: the Lua values read again");
    }
    // Checked as often as before, written only when a value changed.
    if (g.frame % 600 == 1) {
        std::string line;
        for (const auto& [name, v] : g.lua)
            if (v) line += " " + name + "=" + std::to_string(*v);
        if (line != g.valuesLogged) {
            log::Line("values:%s", line.c_str());
            g.valuesLogged = std::move(line);
        }
    }
}

// The game draws its crosshair in Lua, BasicWeapon.DrawCrosshair(self, r, g,
// b, accuracy, x, y), on its 800 by 600 HUD, at (x, y) when a caller gives
// one and at the centre otherwise. The wrapper puts it where the shot lands in
// the frame drawn: the game's own aim point (the player's GetViewIntersection,
// a trace along the player's own view, which the head pose never reaches),
// projected through the camera the frame was drawn from, or the aim's
// direction where the trace meets nothing. __uht holds that camera, written
// before each frame is drawn; on = 0 leaves the crosshair as the game puts it.
constexpr const char* kCrosshairLua =
    "if not __uht_wrap then "
    "__uht_wrap = function(self, r, g, b, accuracy, xpos, ypos) "
    "local u = __uht "
    "if u and u.on == 1 and not ypos then "
    "local x, y = u.ix, u.iy "
    "local p = nil "
    "if _localplayer and _localplayer.cnt and _localplayer.cnt.GetViewIntersection then p = _localplayer.cnt:GetViewIntersection() end "
    "if p and p.x then "
    "local vx, vy, vz = p.x - u.ex, p.y - u.ey, p.z - u.ez "
    "local f = vx * u.fx + vy * u.fy + vz * u.fz "
    "if f > 0.05 then "
    "x = 400 + (vx * u.rx + vy * u.ry + vz * u.rz) / f * u.kx "
    "y = 300 - (vx * u.ux + vy * u.uy + vz * u.uz) / f * u.ky "
    "end "
    "end "
    "xpos, ypos = x, y "
    "end "
    "return __uht_dc(self, r, g, b, accuracy, xpos, ypos) "
    "end "
    "end "
    "if BasicWeapon and BasicWeapon.DrawCrosshair and BasicWeapon.DrawCrosshair ~= __uht_wrap then "
    "__uht_dc = BasicWeapon.DrawCrosshair "
    "BasicWeapon.DrawCrosshair = __uht_wrap "
    "end ";

constexpr char kCrosshairOff[] = "if __uht then __uht.on = 0 end";

void TakeCrosshairDown(void* system) {
    if (g.reticleLive) Execute(system, kCrosshairOff, sizeof kCrosshairOff - 1);
    g.reticleLive = false;
}

struct Basis {
    cu::FVector fwd, right, up;
};

Basis BasisOf(const Rot& r) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll);
    return {cu::QuatRotateVec(q, {1, 0, 0}), cu::QuatRotateVec(q, {0, 1, 0}), cu::QuatRotateVec(q, {0, 0, 1})};
}

constexpr unsigned kRetryFrames = 30;

void CrosshairRan() {
    g.crosshairHeld = false;
    if (!g.crosshairWanted || g.reticleSeen) return;
    g.reticleSeen = true;
    hold::Installed("crosshair");
}

void SendCrosshair(void* system, bool on, const Vec3& eye, const Rot& drawn, const Rot& clean, float fovRad, float projRatio) {
    if (!g.reticleOn) return;
    g.crosshairRetry.Tick();
    char buf[640];
    if (!on || !(fovRad > 0) || !(projRatio > 0)) {
        if (g.crosshairHeld && g.frame % kRetryFrames == 0) {
            g.crosshairChunk = "__uht = {on = 0} ";
            g.crosshairChunk += kCrosshairLua;
            if (Execute(system, g.crosshairChunk)) CrosshairRan();
        }
        return TakeCrosshairDown(system);
    }
    const Basis d = BasisOf(drawn), c = BasisOf(clean);
    const weapon::Tangents t = weapon::HalfTangents(fovRad, projRatio);
    const double kx = 400.0 / t.x, ky = 300.0 / t.y;
    // The aim at infinity: the clean forward seen in the drawn basis.
    const double f = c.fwd.X * d.fwd.X + c.fwd.Y * d.fwd.Y + c.fwd.Z * d.fwd.Z;
    double ix = 400, iy = 300;
    if (f > 1e-3) {
        ix = 400 + (c.fwd.X * d.right.X + c.fwd.Y * d.right.Y + c.fwd.Z * d.right.Z) / f * kx;
        iy = 300 - (c.fwd.X * d.up.X + c.fwd.Y * d.up.Y + c.fwd.Z * d.up.Z) / f * ky;
    }
    const frame::CryVec e = frame::PosFromShared(eye);
    const auto dir = [](const cu::FVector& v) { return frame::DirFromShared(Vec3{v.X, v.Y, v.Z}); };
    const frame::CryVec F = dir(d.fwd), R = dir(d.right), U = dir(d.up);
    const double all[] = {e.x, e.y, e.z, F.x, F.y, F.z, R.x, R.y, R.z, U.x, U.y, U.z, kx, ky, ix, iy};
    bool finite = true;
    for (const double v : all) finite = finite && std::isfinite(v);
    // A "nan" or a cut-off table in the Lua would draw the cross at a wrong place,
    // so such a frame draws none.
    const int n = finite ? std::snprintf(buf, sizeof buf,
                  "__uht = {on = 1, ex = %.5f, ey = %.5f, ez = %.5f, fx = %.6f, fy = %.6f, fz = %.6f, rx = %.6f, ry = %.6f, rz = %.6f, "
                  "ux = %.6f, uy = %.6f, uz = %.6f, kx = %.4f, ky = %.4f, ix = %.3f, iy = %.3f} ",
                  e.x, e.y, e.z, F.x, F.y, F.z, R.x, R.y, R.z, U.x, U.y, U.z, kx, ky, ix, iy) : -1;
    if (n < 0 || n >= static_cast<int>(sizeof buf)) return TakeCrosshairDown(system);
    bool ran = false;
    if (g.frame % 30 == 0 || !g.reticleLive) {
        g.crosshairChunk.assign(buf, static_cast<std::size_t>(n));
        g.crosshairChunk += kCrosshairLua;
        ran = Execute(system, g.crosshairChunk);
    } else {
        ran = Execute(system, buf, static_cast<std::size_t>(n));
    }
    // The last table stays in Lua with on = 1: take the cross down, and send
    // the whole wrapper again on the next frame.
    if (ran) {
        g.reticleLive = true;
        CrosshairRan();
        g.crosshairRetry.Worked();
        return;
    }
    if (g.crosshairWanted) {
        const char* why = ScriptSystem(system) ? "the game's script system did not run the crosshair's Lua"
                                               : "the game's script system, which draws the crosshair, is not reached";
        if (g.reticleSeen) {
            g.crosshairRetry.Failed(why);
        } else {
            g.crosshairHeld = true;
            hold::Missing("crosshair", why);
        }
    }
    TakeCrosshairDown(system);
}

void LogCamera(const frame::CryVec& pos, const frame::CryVec& ang, float fov, float ratio, float w, float h) {
    // Every 5 s whatever the camera does: the rigs read the position from it to tell a level is in.
    const auto now = std::chrono::steady_clock::now();
    if (now - g.cameraLogged < std::chrono::seconds(5)) return;
    g.cameraLogged = now;
    log::Line("camera: at (%.2f, %.2f, %.2f) angles (%.1f, %.1f, %.1f) fov %.1f deg, projection ratio %.4f (%.1f deg high), %.0fx%.0f",
              pos.x, pos.y, pos.z, ang.x, ang.y, ang.z, fov * kRadToDegF, ratio, fov * ratio * kRadToDegF, w, h);
}

// Render with the pose in the view camera, and the game's own place and facing
// back after it whatever happens inside.
void RenderPosed(void* system, void* edx, std::uint8_t* camera, const frame::CryVec& drawnPos, const frame::CryVec& drawnAng,
                 float drawnFov, const frame::CryVec& pos, const frame::CryVec& ang, float fov) {
    std::memcpy(camera + g.engine.camera.position, &drawnPos, sizeof drawnPos);
    std::memcpy(camera + g.engine.camera.angles, &drawnAng, sizeof drawnAng);
    std::memcpy(camera + g.engine.nearPass.fov, &drawnFov, sizeof drawnFov);
    g.inRender = true;
    __try {
        g_render(system, edx);
    } __finally {
        g.inRender = false;
        std::memcpy(camera + g.engine.camera.position, &pos, sizeof pos);
        std::memcpy(camera + g.engine.camera.angles, &ang, sizeof ang);
        std::memcpy(camera + g.engine.nearPass.fov, &fov, sizeof fov);
    }
}

// A frame with no head pose, drawn at GameFov's `drawnFov` where that is not
// the game's `fov`. The near pass is left as the game draws it.
void RenderUnposed(void* system, void* edx, std::uint8_t* camera, float drawnFov, float fov) {
    if (drawnFov == fov) return g_render(system, edx);
    std::memcpy(camera + g.engine.nearPass.fov, &drawnFov, sizeof drawnFov);
    g.inUnposed = true;
    __try {
        g_render(system, edx);
    } __finally {
        g.inUnposed = false;
        std::memcpy(camera + g.engine.nearPass.fov, &fov, sizeof fov);
    }
}

// The camera FOV to draw at for the game's own `fov` and projection ratio.
float DrawnFov(void* system, float fov, float ratio) {
    if (!(g.fovDeg > 0)) return fov;
    const double drawn = g.fov->Draw(g.fovDeg, g.profile.ads && Aiming(system), ::cameraunlock::camera::FovAxis::Vertical, 1.0 / ratio);
    if (drawn == g.fovDeg) return fov;
    return static_cast<float>(drawn / kRadToDeg / ratio);
}

void LogWeapon() {
    const auto now = std::chrono::steady_clock::now();
    if (now - g.weaponLogged < std::chrono::seconds(30)) return;
    g.weaponLogged = now;
    log::Line("weapon: %u near passes drawn from the weapon's own view so far; %u on a camera other than the drawn view and %u "
              "outside ISystem::Render, left as they are",
              g.weaponTurned, g.weaponOther, g.weaponOutside);
}

void SetCameraTurned(void* renderer, void* edx, std::uint8_t* camera, float* matrix, const float* turned) {
    float saved[16];
    std::memcpy(saved, matrix, sizeof saved);
    std::memcpy(matrix, turned, sizeof saved);
    __try {
        g_setCamera(renderer, edx, camera);
    } __finally {
        std::memcpy(matrix, saved, sizeof saved);
    }
}

void WeaponViewMismatch(const float* matrix) {
    constexpr const char* kWhy = "the near pass's view matrix is not the one its camera's place and angles give";
    if (!g.weaponDeclared) {
        g.weaponOn = false;
        feature::Off("weapon-view", kWhy);
    } else {
        g.weaponRetry.Failed(kWhy);
    }
    if (g.weaponMatrixLogged) return;
    g.weaponMatrixLogged = true;
    float want[16];
    weapon::ViewMatrix(g.drawnEye, g.drawnAxes, want);
    std::string have, built;
    for (int i = 0; i < 16; ++i) {
        char b[24];
        std::snprintf(b, sizeof b, " %.4f", matrix[i]);
        have += b;
        std::snprintf(b, sizeof b, " %.4f", want[i]);
        built += b;
    }
    log::Line("weapon: the near pass's view matrix at +0x%X reads%s, and its camera's place and angles give%s%s",
              g.engine.nearPass.viewMatrix, have.c_str(), built.c_str(),
              g.weaponDeclared ? "" : "; the weapon is drawn as the game draws it for the rest of this run");
}

// The near pass hands the renderer the world's camera with its FOV scaled
// down; while the pose is in the view camera, it gets the weapon's own view
// for that call. Any other camera (a reflection's, the camera the pass puts
// back after) is left alone.
void __fastcall SetCameraDetour(void* renderer, void* edx, std::uint8_t* camera) {
    const auto ret = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const NearPass& np = g.engine.nearPass;
    if (ret != np.setCameraReturn || !g.weaponOn || !camera) return g_setCamera(renderer, edx, camera);
    if (!g.inRender) {
        // Tracking off or held, or a near pass drawn after Render: the log tells them apart by the pose lines.
        ++g.weaponOutside;
        LogWeapon();
        return g_setCamera(renderer, edx, camera);
    }
    frame::CryVec pos{}, ang{};
    float fov = 0, ratio = 0;
    std::memcpy(&pos, camera + g.engine.camera.position, sizeof pos);
    std::memcpy(&ang, camera + g.engine.camera.angles, sizeof ang);
    std::memcpy(&fov, camera + np.fov, sizeof fov);
    std::memcpy(&ratio, camera + np.projRatio, sizeof ratio);
    const auto same = [](const frame::CryVec& a, const frame::CryVec& b) {
        return std::fabs(a.x - b.x) <= 1e-3f && std::fabs(a.y - b.y) <= 1e-3f && std::fabs(a.z - b.z) <= 1e-3f;
    };
    const double tanRatio = weapon::TanRatio(fov, ratio, np.fovScale);
    if (!same(pos, g.drawnEye) || !same(ang, g.drawnAngles) || !std::isfinite(tanRatio) || !(tanRatio > 0)) {
        ++g.weaponOther;
        LogWeapon();
        return g_setCamera(renderer, edx, camera);
    }
    float* const matrix = reinterpret_cast<float*>(camera + np.viewMatrix);
    if (!weapon::IsViewOf(matrix, g.drawnEye, g.drawnAxes)) {
        WeaponViewMismatch(matrix);
        return g_setCamera(renderer, edx, camera);
    }
    g.weaponRetry.Worked();
    float turned[16];
    weapon::WeaponView(g.cleanEye, g.cleanAxes, g.drawnEye, g.drawnAxes, tanRatio, turned);
    if (g.weaponTurned++ == 0)
        log::Line("weapon: the near pass draws at %.1f deg high, %.3f times narrower than the world; it is drawn from a view of its "
                  "own so the clean aim lands where the world puts it",
                  fov * ratio * kRadToDegF, tanRatio);
    LogWeapon();
    SetCameraTurned(renderer, edx, camera, matrix, turned);
}

// The local player's entity: IEntitySystem::GetEntity of the id Lua last gave
// as _localplayer.id, or nothing.
std::uintptr_t LocalPlayerEntity() {
    if (!g.system || !g.entityField || !g.getEntitySlot || !g.playerId || !(*g.playerId > 0) || *g.playerId > 0xFFFF) return 0;
    const std::uintptr_t es = Field(g.system, g.entityField);
    const std::uintptr_t vt = es ? g.mem.Ptr(es) : 0;
    const std::uintptr_t fn = vt ? g.mem.Ptr(vt + g.getEntitySlot) : 0;
    if (!g.engine.cryEntity.Contains(fn)) return 0;
    const std::uintptr_t entity = reinterpret_cast<GetEntityFn>(fn)(reinterpret_cast<void*>(es), nullptr, static_cast<int>(*g.playerId));
    // The player is a CryEntitySystem object; anything else means the slot is
    // not GetEntity, and it is not called again.
    const std::uintptr_t evt = entity ? g.mem.Ptr(entity) : 0;
    if (entity && !g.engine.cryEntity.Contains(evt)) {
        g.getEntitySlot = 0;
        g.lightOn = false;
        log::Line("light: IEntitySystem slot answered 0x%p, not an entity; the flashlight stays on the aim", reinterpret_cast<void*>(entity));
        feature::Off("light-follow", "the entity system's GetEntity did not answer an entity, so the player's flashlight cannot be told apart");
        return 0;
    }
    return entity;
}

// The game places every flashlight in CPlayer::ProceedFLight and hands it to
// the 3D engine, which copies it; the local player's goes in with the head's
// turn, times the light multiplier, added to its projector angles, and comes
// back out as the game left it. Its projector angles are the player entity's
// as (y roll, x pitch, z yaw - 90), so the camera's turn goes on the same way.
// The head's turn is the one the view was last drawn with, a frame behind.
std::uintptr_t __fastcall AddLightDetour(void* self, void* edx, void* light, void* owner, int id, void* matrix) {
    const auto ret = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto now = std::chrono::steady_clock::now();
    const bool fresh = now - g.lightDeltaAt < std::chrono::milliseconds(250);
    if (ret != g.engine.flashlight->addLightReturn || !light || !owner || !fresh ||
        reinterpret_cast<std::uintptr_t>(owner) != LocalPlayerEntity())
        return g_addLight(self, edx, light, owner, id, matrix);
    float* const angles = reinterpret_cast<float*>(static_cast<std::uint8_t*>(light) + g.engine.flashlight->projectorAngles);
    float saved[3];
    std::memcpy(saved, angles, sizeof saved);
    const float k = uht::view::LightMultiplier();
    angles[0] = saved[0] + g.lightDelta.y * k;
    angles[1] = saved[1] + g.lightDelta.x * k;
    angles[2] = saved[2] + g.lightDelta.z * k;
    ++g.lightTurned;
    if (now - g.lightLogged > std::chrono::seconds(30)) {
        g.lightLogged = now;
        log::Line("light: flashlight turned by (pitch %.1f, roll %.1f, yaw %.1f) deg x %.2f, %u times in all", g.lightDelta.x,
                  g.lightDelta.y, g.lightDelta.z, k, g.lightTurned);
    }
    std::uintptr_t out = 0;
    __try {
        out = g_addLight(self, edx, light, owner, id, matrix);
    } __finally {
        std::memcpy(angles, saved, sizeof saved);
    }
    return out;
}

// Detours I3DEngine::AddDynamicLightSource once the 3D engine is up.
void HookLight(void* system) {
    if (!g.lightOn || g.lightHooked) return;
    const Flashlight& f = *g.engine.flashlight;
    const std::uintptr_t svt = g.mem.Ptr(reinterpret_cast<std::uintptr_t>(system));
    const std::uintptr_t get3d = svt ? g.mem.Ptr(svt + f.system3DEngineSlot) : 0;
    if (!g.engine.crySystem.Contains(get3d)) return;
    const std::uintptr_t engine3d = reinterpret_cast<PtrFn>(get3d)(system, nullptr);
    const std::uintptr_t evt = engine3d ? g.mem.Ptr(engine3d) : 0;
    if (!g.engine.cry3DEngine.Contains(evt)) return;
    const std::uintptr_t add = evt ? g.mem.Ptr(evt + f.addLightSlot) : 0;
    if (!g.engine.cry3DEngine.Contains(add)) return;
    g.lightHooked = true;
    auto& hm = hooks::HookManager::Instance();
    void* const target = reinterpret_cast<void*>(add);
    if (const auto s = hm.CreateHook(target, reinterpret_cast<void*>(&AddLightDetour), reinterpret_cast<void**>(&g_addLight));
        s != hooks::HookStatus::Ok) {
        g.lightOn = false;
        log::Line("light: no detour on I3DEngine::AddDynamicLightSource (%s); the flashlight stays on the aim",
                  hooks::HookStatusToString(s));
        feature::Off("light-follow", "the 3D engine's AddDynamicLightSource could not be detoured");
        return;
    }
    if (const auto s = hm.EnableHook(target); s != hooks::HookStatus::Ok) {
        g.lightOn = false;
        log::Line("light: the detour on I3DEngine::AddDynamicLightSource did not enable (%s); the flashlight stays on the aim",
                  hooks::HookStatusToString(s));
        feature::Off("light-follow", "the 3D engine's AddDynamicLightSource could not be detoured");
        return;
    }
    log::Line("light: detoured I3DEngine::AddDynamicLightSource at 0x%p; ProceedFLight's call returns to 0x%p", target,
              reinterpret_cast<void*>(f.addLightReturn));
}

#ifdef UHT_DEV_INPUT
std::wstring g_devLua;

void RunDevLua(void* system) {
    if (g_devLua.empty() || g.frame % 15 != 0) return;
    HANDLE f = CreateFileW(g_devLua.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    std::string text;
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(f, buf, sizeof buf, &got, nullptr) && got) text.append(buf, got);
    CloseHandle(f);
    const std::wstring done = g_devLua + L".done";
    DeleteFileW(done.c_str());
    MoveFileW(g_devLua.c_str(), done.c_str());
    const bool ran = Execute(system, text);
    log::Line("dev: ran %zu bytes of Lua from the rig: %s", text.size(), ran ? "ok" : "the script system refused it");
}
#endif

void __fastcall RenderDetour(void* system, void* edx) {
    ++g.frame;
    g.weaponRetry.Tick();
    uht::cry::WatchPunkBuster(g.frame);
    Resolve(system);
    g.system = system;
#ifdef UHT_DEV_INPUT
    RunDevLua(system);
#endif
    HookLight(system);
    auto* camera = static_cast<std::uint8_t*>(system) + g.engine.system.cameraOffset;
    frame::CryVec pos{}, ang{};
    float fov = 0, width = 0, height = 0;
    std::memcpy(&pos, camera + g.engine.camera.position, sizeof pos);
    std::memcpy(&ang, camera + g.engine.camera.angles, sizeof ang);
    std::memcpy(&fov, camera + g.engine.nearPass.fov, sizeof fov);
    std::memcpy(&width, camera + g.engine.camera.width, sizeof width);
    std::memcpy(&height, camera + g.engine.camera.height, sizeof height);
    float ratio = 0;
    std::memcpy(&ratio, camera + g.engine.nearPass.projRatio, sizeof ratio);
    LogCamera(pos, ang, fov, ratio, width, height);
    const bool finite = std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z) && std::isfinite(ang.x) &&
                        std::isfinite(ang.y) && std::isfinite(ang.z) && std::isfinite(fov) && std::isfinite(ratio);
    // Render skips the 3D engine while the camera sits at the origin (a menu
    // with no level, a load), and so does the pose.
    const bool placed = std::fabs(pos.x) > 1e-3f || std::fabs(pos.y) > 1e-3f || std::fabs(pos.z) > 1e-3f;
    if (g.inRender || g.inUnposed || !finite || !placed) {
        SendCrosshair(system, false, {}, {}, {}, 0, 0);
        return g_render(system, edx);
    }
    // The height of the view: the renderers draw a CCamera at fov * ratio
    // high (cry1_discovery.h NearPass).
    g.fovDeg = fov > 0.05f && fov < 3.0f && ratio > 0.1f && ratio < 2.0f ? fov * ratio * kRadToDeg : 0.0;
    EvaluateLua(system);
    const Vec3 cleanLoc = frame::PosToShared(pos);
    const Rot cleanRot = frame::AngToShared(ang);
    Vec3 location = cleanLoc;
    Rot rotation = cleanRot;
    uht::view::LeanQuery lean;
    t_system = system;
    if (g.profile.collision.enabled && g.physicsField) lean = {&cam::LineSweepTravelQuery, &g.sweep};
    // The applier is given the game's own FOV: zoom compensation is a ratio of
    // tangents, the same at any GameFov.
    g.applier->Compute(reinterpret_cast<std::uintptr_t>(system), location, rotation, g.fovDeg, [&] { return HeldBy(system); },
                       lean, g.profile.ads ? std::function<bool()>([system] { return Aiming(system); }) : std::function<bool()>());
    const float drawnFov = DrawnFov(system, fov, ratio);
    pose::HeadPose last;
    if (!g.applier->Last(last)) {
        g.lightDelta = {};
        SendCrosshair(system, false, {}, {}, {}, 0, 0);
        return RenderUnposed(system, edx, camera, drawnFov, fov);
    }
    const frame::CryVec drawnPos = frame::PosFromShared(location);
    const frame::CryVec drawnAng = frame::AngFromShared(rotation, ang);
    g.lightDelta = {static_cast<float>(cleanRot.pitch - rotation.pitch), static_cast<float>(cleanRot.roll - rotation.roll),
                    static_cast<float>(std::remainder(cleanRot.yaw - rotation.yaw, 360.0))};
    g.lightDeltaAt = std::chrono::steady_clock::now();
    SendCrosshair(system, true, location, rotation, cleanRot, drawnFov, ratio);
    g.cleanEye = pos;
    g.cleanAxes = weapon::AxesOf(cleanRot);
    g.drawnEye = drawnPos;
    g.drawnAngles = drawnAng;
    g.drawnAxes = weapon::AxesOf(frame::AngToShared(drawnAng));
    RenderPosed(system, edx, camera, drawnPos, drawnAng, drawnFov, pos, ang, fov);
}

// What only a later CryEngine has, in a CryEngine 1 profile, is a mistake in
// the profile, not something to stand aside for.
void RefuseLaterEngines(const cry::profile::Profile& p) {
    for (const Gate& gate : p.gates) {
        for (const std::string& path : cry::profile::Reads(gate))
            if (!Readable(path))
                throw std::runtime_error("value '" + path + "' is read, and CryEngine 1 gives only menu, multiplayer and the profile's Lua values");
        if (gate.kind == Gate::Kind::Class || gate.kind == Gate::Kind::ViewNear)
            throw std::runtime_error("a CryEngine 1 [[gate]] reads a value; '" + gate.reason + "' is of a kind it has none for");
    }
    if (p.ads) {
        if (p.ads->aiming.empty()) throw std::runtime_error("[ads] names no value that says the sights are up");
        for (const auto& a : p.ads->aiming)
            if (!Readable(a))
                throw std::runtime_error("[ads] reads '" + a + "', and CryEngine 1 gives only menu, multiplayer and the profile's Lua values");
    }
    if (!p.follows.empty())
        throw std::runtime_error("[[follow]] names a carried light; CryEngine 1's flashlight is the engine's own, found without a profile");
    for (const auto& [name, recipe] : p.recipes)
        if (recipe.lua.empty())
            throw std::runtime_error("[values." + name + "] is an expansion state, a later CryEngine's; CryEngine 1's values are Lua expressions");
    if (p.hudCursor || p.hudProjection || p.flashReticle || p.headLight || p.tracked || p.magnetism || p.body || !p.cvars.empty() ||
        p.passInfo)
        throw std::runtime_error("the profile names a later CryEngine's HUD, light, tracked call, body or console variable, which "
                                 "CryEngine 1 has none of");
}

void LogFeatures(const cry::profile::Profile& p) {
    // A crosshair the profile names says on when its Lua first runs (CrosshairRan).
    if (p.crosshair.rfind("backend:", 0) != 0) feature::On("crosshair");
    feature::On("weapon-view");
    if (p.collision.enabled) feature::On("lean-collision");
    else feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (p.ads) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(p, "no profile says when the sights are up"));
    feature::Off("head", "the CryEngine 1 backend does not turn the character's head yet");
    if (g.lightOn) feature::On("light-follow");
    else feature::Off("light-follow", "the flashlight stays on the aim: " + g.engine.flashlightWhy);
    feature::Off("first-person", "the game is first person");
}

}  // namespace

#ifdef UHT_DEV_INPUT
void SetDevLuaFile(const std::wstring& path) { g_devLua = path; }
#endif

void Install(const Engine& engine, uht::view::Session& session, const Config& config, const cry::profile::Profile& profile) {
    g.engine = engine;
    g.profile = profile;
    g.weaponDeclared = profile.weapon.rfind("backend:", 0) == 0;
    const cry::profile::Profile& p = g.profile;
    RefuseLaterEngines(p);
    // The FOV the renderer reads is a field of its own, apart from the place,
    // angles and viewport the 3D engine's Update keeps: one read inside another
    // is a misread, and the posed render would write over it.
    const CameraLayout& c = engine.camera;
    const std::uint32_t fov = engine.nearPass.fov;
    const auto inside = [&](std::uint32_t at, std::uint32_t size) { return fov + 4 > at && fov < at + size; };
    if (inside(c.position, 12) || inside(c.angles, 12) || inside(c.width, 4) || inside(c.height, 4))
        throw std::runtime_error("the renderer reads a CCamera's FOV at +" + std::to_string(fov) +
                                 ", inside the place, angles or viewport the 3D engine keeps");
    g.applier.emplace(session);
    g.fov.emplace("the view", p.keepGameFov);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (p.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*p.worldSpaceYaw);
    g.applier->SetHorizonLean(p.position.horizon);
    g.applier->SetZoomCompensation(p.zoom.enabled);
    g.sweep.cast = &LineCast;
    g.sweep.settings.radius = static_cast<float>(p.collision.radiusCm);
    g.reticleOn = true;
    g.crosshairWanted = p.crosshair.rfind("backend:", 0) == 0;
    g.crosshairHeld = g.crosshairWanted;
    if (g.crosshairWanted) hold::Require("crosshair");
    g.lightOn = engine.flashlight.has_value();
    // The ISystem slots called with no check of their own must be CSystem's
    // plain field getters, which cannot do anything but answer.
    const auto isGetter = [&](std::uint32_t slot) {
        for (const auto& [s, f] : engine.system.getterSlots)
            if (s == slot) return true;
        return false;
    };
    if (!isGetter(engine.console.systemConsoleSlot))
        throw std::runtime_error("ISystem slot " + std::to_string(engine.console.systemConsoleSlot) +
                                 ", taken for GetIConsole, is not one of CSystem's field getters");
    if (g.lightOn && !isGetter(engine.flashlight->system3DEngineSlot)) {
        g.lightOn = false;
        g.engine.flashlightWhy = "ISystem slot " + std::to_string(engine.flashlight->system3DEngineSlot) +
                                 ", taken for GetI3DEngine, is not one of CSystem's field getters";
    }
    for (const auto& [name, recipe] : p.recipes) g.luaCVars.push_back("uht_v_" + name);

    cameraunlock::hooks::InitializeHooksOrThrow();
    cameraunlock::hooks::InstallHookOrThrow(engine.system.render, &RenderDetour, &g_render, "ISystem::Render");
    log::Line("view: detoured ISystem::Render at 0x%p; the view camera is CSystem +0x%X",
              reinterpret_cast<void*>(engine.system.render), engine.system.cameraOffset);
    cameraunlock::hooks::InstallHookOrThrow(engine.nearPass.setCamera, &SetCameraDetour, &g_setCamera, "IRenderer::SetCamera");
    g.weaponOn = true;
    log::Line("weapon: detoured IRenderer::SetCamera at 0x%p; the near pass's call returns to 0x%p",
              reinterpret_cast<void*>(engine.nearPass.setCamera),
              reinterpret_cast<void*>(engine.nearPass.setCameraReturn));
    for (const Gate& gate : p.gates) log::Line("profile: gate %s holds the pose off as '%s'", gate.path.c_str(), gate.reason.c_str());

    LogFeatures(p);
}

}  // namespace uht::cry1::view
