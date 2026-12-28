// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud_texture.h"

#include <Windows.h>

#include <memory>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/unreal/ue_call.h>
#include "ue_engine.h"
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>
#include <cameraunlock/unreal/ue_params.h>

namespace uht::reticle {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
namespace cu = ::cameraunlock::unreal;

// AHUD::DrawTexture and AHUD::DrawTextureSimple, with the arguments their
// UFunctions reflect, in order (checked at install). The tint, a 16-byte
// FLinearColor, is passed by address; RotPivot, a FVector2D of two floats, in
// one 8-byte slot, forwarded as its bits.
using DrawFn = void(__fastcall*)(std::uintptr_t hud, void* texture, float x, float y, float w, float h, float u,
                                 float v, float uw, float vh, const void* tint, std::uint8_t blend, float scale,
                                 bool scalePosition, float rotation, std::uint64_t pivot);
using SimpleFn = void(__fastcall*)(std::uintptr_t hud, void* texture, float x, float y, float scale, bool scalePosition);

DrawFn g_draw = nullptr;
SimpleFn g_simple = nullptr;

// Draws by the named HUD that are not the crosshair, logged to tell which
// quad is, the first this many.
constexpr int kUnmatchedLogged = 8;
// A move is logged the first time, and again once this long has gone by.
constexpr std::uint64_t kMoveLoggedEveryMs = 5000;

struct State {
    const cu::Objects* objects = nullptr;
    const cu::Reflection* refl = nullptr;
    std::vector<std::string> patterns;
    cu::ScriptFunction project;
    std::size_t projectReal = 4;
    std::int32_t hudCanvas = -1, clipX = -1, clipY = -1;
    // By class address, with the name it had: a class unloaded with its map
    // can leave its address to another.
    std::unordered_map<std::uintptr_t, std::pair<std::string, bool>> classMatches;
    HudAim aim;
    int unmatched = 0;
    bool loggedMove = false, loggedBehind = false;
    std::uint64_t sampleMs = 0;
};
State* g = nullptr;
SRWLOCK g_lock = SRWLOCK_INIT;

bool HudMatches(std::uintptr_t hud) {
    const cu::Objects& o = *g->objects;
    const std::uintptr_t cls = o.Class(hud);
    if (!cls) return false;
    const std::string name = o.Name(cls);
    if (const auto it = g->classMatches.find(cls); it != g->classMatches.end() && it->second.first == name)
        return it->second.second;
    const bool match = cu::ClassMatches(o, *g->refl, cls, g->patterns);
    g->classMatches[cls] = {name, match};
    if (match) log::Line("crosshair: %s draws the crosshair", name.c_str());
    return match;
}

// Moves `q` onto the aim when `hud` is drawing the crosshair; false to leave
// it where the game puts it.
bool MoveOntoAim(std::uintptr_t hud, Quad& q, const char* how) {
    AcquireSRWLockExclusive(&g_lock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&g_lock); }
    } unlock;
    if (!g || !hud || !HudMatches(hud)) return false;
    const cameraunlock::memory::Memory& mem = *g->objects->mem;
    const std::uintptr_t canvas = mem.Ptr(hud + static_cast<std::uintptr_t>(g->hudCanvas));
    if (!canvas) return false;
    const float clipX = mem.Or0<float>(canvas + static_cast<std::uintptr_t>(g->clipX));
    const float clipY = mem.Or0<float>(canvas + static_cast<std::uintptr_t>(g->clipY));
    if (!IsCentredQuad(q, clipX, clipY)) {
        if (g->unmatched < kUnmatchedLogged) {
            ++g->unmatched;
            log::Line("crosshair: %s drew a %.0f x %.0f quad at %.0f %.0f (scale %.2f%s) on a %.0f x %.0f canvas, not "
                      "the crosshair",
                      how, q.w * q.scale, q.h * q.scale, q.x, q.y, q.scale, q.scalePosition ? ", position scaled" : "",
                      clipX, clipY);
        }
        return false;
    }
    const HudAim::By by = g->aim.Now(GetTickCount64());
    if (by == HudAim::By::Game) return false;
    if (by == HudAim::By::Away) {
        const auto [mx, my] = MoveOffCanvas(q, clipX, clipY);
        q.x += mx, q.y += my;
        return true;
    }

    // The HUD's own Project: through the scene view the canvas draws, which
    // is the tracked view, in canvas pixels; depth 0 behind the eye.
    cu::ScriptFunction::Frame f(g->project);
    cu::SetVector(f, "Location", g->projectReal, g->aim.Aim());
    f.Call(hud);
    const AimMove move = MoveToAim(cu::GetVector(f, "ReturnValue", g->projectReal), clipX, clipY);
    const float dx = move.dx, dy = move.dy;
    if (move.behind && !g->loggedBehind) {
        g->loggedBehind = true;
        log::Line("crosshair: the aim is behind the drawn view, so the crosshair is drawn off the canvas (logged "
                  "the first time only)");
    }
    const auto [mx, my] = PositionMove(q, dx, dy);
    const std::uint64_t now = GetTickCount64();
    if (!g->loggedMove || now - g->sampleMs >= kMoveLoggedEveryMs) {
        log::Line("crosshair: %s quad %.0f x %.0f moved %+.1f %+.1f px on a %.0f x %.0f canvas", how, q.w * q.scale,
                  q.h * q.scale, dx, dy, clipX, clipY);
        g->loggedMove = true;
        g->sampleMs = now;
    }
    q.x += mx, q.y += my;
    return true;
}

// The detours run inside the engine's draw: nothing may unwind through it.
bool MoveSafely(std::uintptr_t hud, Quad& q, const char* how) {
    const Quad was = q;
    try {
        return MoveOntoAim(hud, q, how);
    } catch (const std::exception& e) {
        static bool logged = false;
        if (!logged) log::Line("crosshair: moving the %s quad failed, so it is drawn where the game puts it: %s", how, e.what());
        logged = true;
    }
    q = was;
    return false;
}

void __fastcall DrawDetour(std::uintptr_t hud, void* texture, float x, float y, float w, float h, float u, float v,
                           float uw, float vh, const void* tint, std::uint8_t blend, float scale, bool scalePosition,
                           float rotation, std::uint64_t pivot) {
    Quad q{x, y, w, h, scale, scalePosition};
    MoveSafely(hud, q, "DrawTexture");
    g_draw(hud, texture, q.x, q.y, w, h, u, v, uw, vh, tint, blend, scale, scalePosition, rotation, pivot);
}

void __fastcall SimpleDetour(std::uintptr_t hud, void* texture, float x, float y, float scale, bool scalePosition) {
    // No size: the texture's own, which IsCentredQuad then takes as a point.
    Quad q{x, y, 0, 0, scale, scalePosition};
    MoveSafely(hud, q, "DrawTextureSimple");
    g_simple(hud, texture, q.x, q.y, scale, scalePosition);
}

// Throws unless `fn`'s reflected parameters are `names` with these sizes, in
// order: the arguments the detour declares.
void CheckParams(const cu::Reflection& refl, std::uintptr_t fn, const char* path,
                 std::initializer_list<std::pair<const char*, std::int32_t>> names) {
    std::int32_t last = -1;
    for (const auto& [name, size] : names) {
        const auto f = refl.Find(fn, name);
        if (!f || f->size != size || f->offset <= last)
            throw std::runtime_error(std::string(path) + " does not take " + name + " (" + std::to_string(size) +
                                     " bytes) where this build's detour expects it");
        last = f->offset;
    }
}

// Other HUD natives: what their thunks also call on the HUD is a helper
// every draw runs (IsCanvasValid_WarnIfNot), not the function one wraps,
// which a thunk that inlined its function would otherwise hand back.
constexpr const char* kOtherHudNatives[] = {"/Script/Engine.HUD:DrawRect", "/Script/Engine.HUD:DrawText",
                                            "/Script/Engine.HUD:DrawLine", "/Script/Engine.HUD:DrawMaterial",
                                            "/Script/Engine.HUD:DrawMaterialSimple"};

std::uintptr_t Native(const ue::Discovery& d, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code, const char* path) {
    const std::uintptr_t fn = d.objects.FindPath(path);
    if (!fn) throw std::runtime_error(std::string(path) + " is not loaded");
    std::set<std::uintptr_t> helpers;
    int others = 0;
    for (const char* other : kOtherHudNatives) {
        const std::uintptr_t o = d.objects.FindPath(other);
        if (!o) continue;
        ++others;
        const auto calls = ue::ThisCallsOf(*d.objects.mem, code, code.Map(), refl.NativeFunc(o));
        helpers.insert(calls.begin(), calls.end());
    }
    if (others < 2) throw std::runtime_error("fewer than two other HUD natives are loaded to tell its helpers by");
    std::string why;
    const std::uintptr_t target = ue::FindThisCall(*d.objects.mem, code, code.Map(), refl.NativeFunc(fn), helpers, why);
    if (!target) throw std::runtime_error(std::string(path) + ": " + why);
    return target;
}

}  // namespace

HudTexture::HudTexture(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
                       const profile::Reticle& reticle)
    : distanceCm_(reticle.distanceCm) {
    if (g) throw std::logic_error("the HUD's texture draws are detoured once");
    const cu::Objects& o = discovery.objects;
    auto state = std::make_unique<State>();
    state->objects = &o;
    state->refl = &refl;
    state->patterns = {reticle.hud};
    state->project = cu::ScriptFunction(refl, discovery.processEvent, "/Script/Engine.HUD:Project");
    {
        const std::int32_t loc = state->project.Param("Location").size, ret = state->project.Param("ReturnValue").size;
        if (loc != ret || (loc != 12 && loc != 24))
            throw std::runtime_error("HUD.Project does not take and return one vector (" + std::to_string(loc) + " and " +
                                     std::to_string(ret) + " bytes)");
        state->projectReal = static_cast<std::size_t>(loc) / 3;
    }
    const auto types = o.FindPaths({"/Script/Engine.HUD", "/Script/Engine.Canvas", "/Script/Engine.HUD:DrawTexture",
                                    "/Script/Engine.HUD:DrawTextureSimple"});
    if (!types[0] || !types[1]) throw std::runtime_error("the HUD or Canvas class is not loaded");
    const auto canvas = refl.Find(types[0], "Canvas");
    const auto clipX = refl.Find(types[1], "ClipX");
    const auto clipY = refl.Find(types[1], "ClipY");
    if (!canvas || !clipX || !clipY || clipX->size != 4 || clipY->size != 4)
        throw std::runtime_error("HUD.Canvas, or a float Canvas.ClipX and ClipY, is not reflected");
    state->hudCanvas = canvas->offset, state->clipX = clipX->offset, state->clipY = clipY->offset;
    if (!types[2] || !types[3]) throw std::runtime_error("HUD.DrawTexture or HUD.DrawTextureSimple is not loaded");
    CheckParams(refl, types[2], "HUD.DrawTexture",
                {{"Texture", 8}, {"ScreenX", 4}, {"ScreenY", 4}, {"ScreenW", 4}, {"ScreenH", 4}, {"TextureU", 4},
                 {"TextureV", 4}, {"TextureUWidth", 4}, {"TextureVHeight", 4}, {"TintColor", 16}, {"BlendMode", 1},
                 {"Scale", 4}, {"bScalePosition", 1}, {"Rotation", 4}, {"RotPivot", 8}});
    CheckParams(refl, types[3], "HUD.DrawTextureSimple",
                {{"Texture", 8}, {"ScreenX", 4}, {"ScreenY", 4}, {"Scale", 4}, {"bScalePosition", 1}});
    const std::uintptr_t draw = Native(discovery, refl, code, "/Script/Engine.HUD:DrawTexture");
    const std::uintptr_t simple = Native(discovery, refl, code, "/Script/Engine.HUD:DrawTextureSimple");
    if (draw == simple) throw std::runtime_error("HUD.DrawTexture and DrawTextureSimple's thunks call one function");

    auto& hm = hooks::HookManager::Instance();
    cameraunlock::hooks::InitializeHooksOrThrow();
    cameraunlock::hooks::CreateHookOrThrow(draw, &DrawDetour, &g_draw, "AHUD::DrawTexture");
    try {
        cameraunlock::hooks::CreateHookOrThrow(simple, &SimpleDetour, &g_simple, "AHUD::DrawTextureSimple");
    } catch (...) {
        hm.RemoveHook(reinterpret_cast<void*>(draw));
        throw;
    }
    // The state is in place before either detour can run.
    g = state.release();
    for (std::uintptr_t t : {draw, simple}) {
        if (const auto s = hm.EnableHook(reinterpret_cast<void*>(t)); s != hooks::HookStatus::Ok) {
            // Disabled and left made, with the state: a thread may be inside the one that went in.
            hm.DisableHook(reinterpret_cast<void*>(draw));
            throw std::runtime_error(std::string("a HUD texture detour was not enabled: ") + hooks::HookStatusToString(s));
        }
    }
    log::Line("crosshair: AHUD::DrawTexture at RVA 0x%llx and DrawTextureSimple at RVA 0x%llx detoured; a small quad a "
              "%s draws at the middle of its canvas goes where the aim lands, traced up to %.0f m out",
              static_cast<unsigned long long>(draw - code.Map().base),
              static_cast<unsigned long long>(simple - code.Map().base), reticle.hud.c_str(), distanceCm_ / 100.0);
}

void HudTexture::Update(const cu::FVector& aim) {
    AcquireSRWLockExclusive(&g_lock);
    g->aim.Set(aim, GetTickCount64());
    ReleaseSRWLockExclusive(&g_lock);
}

void HudTexture::PutAway() {
    AcquireSRWLockExclusive(&g_lock);
    g->aim.PutAway(GetTickCount64());
    ReleaseSRWLockExclusive(&g_lock);
}

void HudTexture::Clear() {
    AcquireSRWLockExclusive(&g_lock);
    g->aim.Clear();
    ReleaseSRWLockExclusive(&g_lock);
}

}  // namespace uht::reticle
