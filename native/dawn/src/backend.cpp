// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "lean.h"
#include "profile.h"
#include "reticle.h"
#include "sights.h"
#include "trackers.h"
#include "view.h"

namespace uht::dawn {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;
// Whether the crosshair clip's DisplayInfo layout was found, so the
// collision manager may turn the crosshair on.
bool g_reticle = false;
// The profile's [game] crosshair names the backend's, so a part it needs that is not in
// place is reported as failed; otherwise it is only said off.
bool g_crosshairWanted = false;

// Where the profile does not name the crosshair it stays where the game put it; where
// it does, the hold line says what happens to it.
void LogNoRays(const std::string& why, bool collision) {
    if (g_crosshairWanted) log::Line("rays: %s%s", why.c_str(), collision ? "; the lean is not kept out of walls" : "");
    else log::Line("rays: %s; the crosshair stays where the game put it%s", why.c_str(), collision ? " and the lean is not kept out of walls" : "");
}

void CrosshairMissing(const std::string& why) {
    if (g_crosshairWanted) uht::hold::Missing("crosshair", why);
    else feature::Off("crosshair", why);
}

// Without the trace neither the crosshair nor the gun is put on what the aim meets.
void TraceMissing(const std::string& why) {
    lean::AwaitManager(false);
    CrosshairMissing(why);
    uht::hold::Missing("weapon-view", "what the gun is held on cannot be traced: " + why);
}

found::Image LoadedImage(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    return {reinterpret_cast<const std::uint8_t*>(base), nt->OptionalHeader.SizeOfImage, base};
}

// Reads how the game fills in a closest-hit query off its calls of it and
// hands the collision manager to the lean and the crosshair; without the
// layout both stay off.
void UseCollisionManager(std::uintptr_t base, found::Rays rays, bool collision) {
    std::string why;
    if (!found::FindQueryLayout(LoadedImage(base), rays, why)) {
        LogNoRays(why, collision);
        if (collision) feature::Off("lean-collision", why);
        TraceMissing(why);
        return;
    }
    const found::QueryLayout& q = rays.layout;
    log::Line("game: the closest-hit query takes its line's ends at +%X, its mask at +%X and its flags at +%X, and answers with the fraction at +%X, "
              "its list's end, pointer and word at +%X, +%X and +%X (inline bit %X) and what it met at +%X, let go of with +%X",
              q.ends, q.mask, q.flags, q.fraction, q.listEnd, q.list, q.listWord, q.listInline, q.owned, q.release);
    if (q.normal) log::Line("game: the closest-hit query answers with the surface's normal at +%X", *q.normal);
    else log::Line("game: the closest-hit query's normal was not found: %s; the lean measures surfaces with side rays", q.normalWhy.c_str());
    lean::Found(base, rays, g_reticle, g_crosshairWanted);
}

// What the game builds after the backend is loaded (its launcher is up):
// looked for every 2 s until found.
struct Pending {
    std::uintptr_t base = 0;
    std::optional<found::States> states;
    std::optional<found::Rays> rays;
    bool collision = false;
};

DWORD WINAPI WaitForTheGame(LPVOID arg) {
    std::unique_ptr<Pending> p(static_cast<Pending*>(arg));
    while (p->states || p->rays) {
        Sleep(2000);
        std::string why;
        if (p->states) {
            if (!found::FindStateContext(LoadedImage(p->base), *p->states, why)) {
                log::Line("game: %s; the pose stays held off", why.c_str());
                p->states.reset();
            } else if (p->states->context != 0) {
                log::Line("game: the game state manager is built (context +%X)", p->states->context);
                view::SetStateContext(p->states->context);
                p->states.reset();
            }
        }
        if (p->rays) {
            if (!found::FindCollisionManager(LoadedImage(p->base), *p->rays, why)) {
                LogNoRays(why, p->collision);
                if (p->collision) feature::Off("lean-collision", why);
                TraceMissing(why);
                p->rays.reset();
            } else if (p->rays->manager != 0) {
                lean::AwaitManager(false);
                log::Line("game: the collision manager is built (+%X, closest hit slot %d)", p->rays->manager, p->rays->closestHit);
                UseCollisionManager(p->base, *p->rays, p->collision);
                p->rays.reset();
            }
        }
    }
    return 0;
}

// Hands `pending` to a thread of its own when it still has something to wait for.
void WaitForTheGameIfPending(std::unique_ptr<Pending> pending) {
    if (!pending->states && !pending->rays) return;
    HANDLE t = CreateThread(nullptr, 0, WaitForTheGame, pending.get(), 0, nullptr);
    if (!t) throw std::runtime_error("cannot start the thread that waits for the game to build its state and collision managers");
    pending.release();
    CloseHandle(t);
}

// The collision layers a lean is stopped by, DXMD's (the one game on the Dawn
// backend): 1, 2 and 18. Cast one layer at a
// time from the eye in a rig run (e3, 2026-11-12, the Dubai save), these three
// met the walls, the floor 1.67 m below and a crate 7.3 m ahead, and never the
// player; layers 0, 14, 15 and 19 met something at the eye in every direction
// and layer 4 within 4 cm (the player), and the rest missed the crate.
constexpr std::uint32_t kLeanLayers = (1u << 1) | (1u << 2) | (1u << 18);
// What the clean aim is traced against for the crosshair: the same layers.
// In rig run f1 (2026-11-12) they met a wall 2.82 m and 0.29 m ahead where
// the view showed one. Whether they meet characters was not settled: a line
// through a character 1 m ahead in a conversation met nothing short of 4 m
// on any layer.
constexpr std::uint32_t kAimLayers = kLeanLayers;

void ReportFeatures(const profile::Profile& p, const found::Found& f) {
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!f.rays) feature::Off("lean-collision", "the engine's ray query was not found: " + f.raysWhy);
    else if (f.rays->manager == 0) feature::Off("lean-collision", "the game has not built its collision manager yet");
    // The crosshair is on once the collision manager, which traces the aim, is found (lean::Found).
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom off");
    if (f.sights) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(p, "the player's iron sight stance was not found: " + f.sightsWhy));
    const auto absent = [&](const char* name, const char* otherwise) {
        const auto it = p.absent.find(name);
        feature::Off(name, it != p.absent.end() ? it->second : otherwise);
    };
    absent("head", "the Dawn backend does not turn Adam Jensen's head");
    absent("light-follow", "the Dawn backend moves no light");
    feature::Off("first-person", "the game is played in first person; its cover and takedown cameras are its own");
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const found::Found f = found::Discover(LoadedImage(base));
    if (!f.cameraNode) throw std::runtime_error("the render graph's camera node was not found: " + f.cameraNodeWhy);
    if (!f.states) throw std::runtime_error("the game's state bits were not found: " + f.statesWhy);
    log::Line("game: found the camera node's render call (vtable +%X slot %d, camera rows at +%X, projection at +%X) and the game state "
              "bits (context +%X, array at +%X) in %llu ms",
              f.cameraNode->vtable, f.cameraNode->slot, f.cameraNode->matrix, f.cameraNode->projection, f.states->context, f.states->array,
              GetTickCount64() - started);

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    cameraunlock::hooks::InitializeHooksOrThrow();
    uht::view::LeanQuery leanQuery;
    auto pending = std::make_unique<Pending>();
    pending->base = base;
    pending->collision = gameProfile.collision.enabled;
    if (gameProfile.collision.enabled) leanQuery = lean::Query(kLeanLayers, gameProfile.collision.radiusCm);
    g_reticle = f.reticle && f.reticle->infoKnown;
    g_crosshairWanted = gameProfile.crosshair.rfind("backend:", 0) == 0;
    if (!f.reticle) CrosshairMissing("the HUD's crosshair was not found: " + f.reticleWhy);
    else if (!f.reticle->infoKnown) CrosshairMissing("the crosshair clip's DisplayInfo layout was not found: " + f.reticle->infoWhy);
    if (!f.rays) {
        LogNoRays("the engine's ray query was not found: " + f.raysWhy, gameProfile.collision.enabled);
        TraceMissing("the engine's ray query was not found: " + f.raysWhy);
    } else if (f.rays->manager != 0) UseCollisionManager(base, *f.rays, gameProfile.collision.enabled);
    else {
        if (g_crosshairWanted)
            log::Line("game: the collision manager is not built yet%s", gameProfile.collision.enabled ? "; the lean is not kept out of walls until it is" : "");
        else
            log::Line("game: the collision manager is not built yet; the crosshair stays where the game put it%s until it is",
                      gameProfile.collision.enabled ? ", and the lean is not kept out of walls," : "");
        lean::AwaitManager(g_reticle && g_crosshairWanted);
        if (g_reticle && g_crosshairWanted) uht::hold::Waiting("crosshair", "the game has not built its collision manager yet, which traces the aim");
        else if (g_reticle) feature::Off("crosshair", "the game has not built its collision manager yet, which traces the aim");
        pending->rays = f.rays;
    }
    if (f.sights) {
        if (!gameProfile.adsAbsent.empty())
            throw std::runtime_error(gameProfile.source + ": [absent] ads says the game has no sights, but the player's iron sight stance was found");
        sights::Install(base, *f.sights);
        log::Line("game: the sights are the player's stance state, %zu slots hooked, character at +%X +%X +%X", f.sights->slots.size(),
                  f.sights->context, f.sights->data, f.sights->character);
    }
    if (!f.firstPersonProjection)
        uht::hold::Missing("weapon-view", "the first-person pass's projection was not found: " + f.firstPersonProjectionWhy);
    view::Install(*g_trackers, config, gameProfile, base, *f.cameraNode, f.firstPersonProjection, *f.states, leanQuery, kAimLayers,
                  f.sights.has_value());
    if (f.reticle) {
        try {
            reticle::Install(LoadedImage(base), *f.reticle);
        } catch (const std::exception& e) {
            g_reticle = false;
            CrosshairMissing(std::string("the crosshair's update could not be hooked: ") + e.what());
        }
    }
    if (reticle::Hooked()) {
        log::Line("game: the crosshair's update is ZUIElement_Reticle slot %d, its clip at +%X, localToGlobal at +%X, the movie at +%X in the clip's object interface",
                  f.reticle->update, f.reticle->container, f.reticle->localToGlobal, f.reticle->movieRoot);
    }
    if (f.reticle && !f.reticle->infoKnown && !g_crosshairWanted)
        log::Line("game: the crosshair clip's DisplayInfo layout was not found: %s; the crosshair stays where the game put it", f.reticle->infoWhy.c_str());
    ReportFeatures(gameProfile, f);
    if (f.states->context == 0) {
        log::Line("game: the game state manager is not built yet (the launcher is up); the pose is held off until it is");
        pending->states = f.states;
    }
    WaitForTheGameIfPending(std::move(pending));
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, f.sights.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::dawn
