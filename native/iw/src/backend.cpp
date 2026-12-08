// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cstdio>
#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "aim_marker_overlay.h"
#include "config.h"
#include "discover.h"
#include "feature_log.h"
#include "hotkeys.h"
#include "lean.h"
#include "profile.h"
#include "reticle.h"
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

namespace uht::iw {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

template <class T, class Say>
void Report(const char* what, const found::Part<T>& part, Say&& say) {
    if (!part.value) {
        log::Line("game: no %s: %s", what, part.why.c_str());
        return;
    }
    char b[200];
    say(*part.value, b, sizeof b);
    log::Line("game: found %s (%s)", what, b);
}

void ReportAll(const found::Found& f) {
    const auto dvar = [](const found::Dvar& d, char* b, std::size_t n) {
        std::snprintf(b, n, "kept at %p, value +0x%X", reinterpret_cast<void*>(d.global), d.current);
    };
    Report("cl_paused", f.paused, dvar);
    Report("cg_fov", f.fov, dvar);
    Report("the crosshair's placement", f.crosshair, [](const found::Crosshair& c, char* b, std::size_t n) {
        std::snprintf(b, n, "%p, scales %g and %g", reinterpret_cast<void*>(c.calc), c.scaleX, c.scaleY);
    });
    Report("the player's sights", f.sights, [](const found::Sights& s, char* b, std::size_t n) {
#ifdef _WIN64
        std::snprintf(b, n, "the player's client at %p +0x%X, fraction up +0x%X", reinterpret_cast<void*>(s.entities), s.client, s.adsFraction);
#else
        std::snprintf(b, n, "player state %p, fraction up +0x%X", reinterpret_cast<void*>(s.playerState), s.adsFraction);
#endif
    });
    Report("the player's entity", f.life, [](const found::Life& l, char* b, std::size_t n) {
        std::snprintf(b, n, "entities %p of 0x%X bytes, client +0x%X, health +0x%X", reinterpret_cast<void*>(l.entities), l.size, l.client, l.health);
    });
    Report("the world trace", f.trace, [](const found::Trace& t, char* b, std::size_t n) {
#ifdef _WIN64
        std::snprintf(b, n, "%p, mask 0x%X, results' fraction +0x%X and normal +0x%X", reinterpret_cast<void*>(t.trace), t.mask, t.fraction, t.normal);
#else
        std::snprintf(b, n, "%p, skip %p, mask 0x%X, results' fraction +0x%X and normal +0x%X", reinterpret_cast<void*>(t.trace),
                      reinterpret_cast<void*>(t.skip), t.mask, t.fraction, t.normal);
#endif
    });
    Report("the HUD's projection of the world", f.hud, [](const found::HudProjection& h, char* b, std::size_t n) {
#ifdef _WIN64
        std::snprintf(b, n, "%p, the screen's size at +0x%X in its placement", reinterpret_cast<void*>(h.project), h.size);
#else
        std::snprintf(b, n, "%p, aspect at %p", reinterpret_cast<void*>(h.project), reinterpret_cast<void*>(h.aspect));
#endif
    });
#ifndef _WIN64
    Report("the name under the crosshair", f.namePopup, [](const found::NamePopup& p, char* b, std::size_t n) {
        std::snprintf(b, n, "%p, its text by %p", reinterpret_cast<void*>(p.draw), reinterpret_cast<void*>(p.text));
    });
    Report("the HUD's draw, just before the 3D view's", f.hudDraw, [](std::uintptr_t h, char* b, std::size_t n) {
        std::snprintf(b, n, "%p", reinterpret_cast<void*>(h));
    });
#endif
}

void SetupLean(const found::Found& f, const profile::Profile& p, view::Setup& setup) {
    if (!p.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!f.trace.value) feature::Off("lean-collision", "the game's world trace was not found: " + f.trace.why);
    else {
        setup.lean = lean::Query(*f.trace.value, p.collision.radiusCm);
        feature::On("lean-collision");
    }
}

void SetupSights(const found::Found& f, const profile::Profile& p, view::Setup& setup) {
    if (!f.sights.value) {
        feature::Off("ads", uht::profile::AdsOff(p, "the player's sights were not found: " + f.sights.why));
        return;
    }
    setup.sights = f.sights.value;
    feature::On("ads");
    if (!f.trace.value) {
        log::Line("view: no aim marker in free look down the sights: the game's world trace was not found: %s", f.trace.why.c_str());
        return;
    }
    setup.marker = true;
}

// A crosshair the profile does not say the game lacks ([game] crosshair = "none: ...") that
// is not found holds the head pose at the clean view.
void SetupCrosshair(const found::Found& f, const profile::Profile& p) {
    const auto missing = [&p](const std::string& why) {
        if (p.crosshair.rfind("none", 0) == 0) feature::Off("crosshair", p.crosshair);
        else hold::Missing("crosshair", why);
    };
    if (!f.crosshair.value) missing("the crosshair's placement was not found: " + f.crosshair.why);
    else if (!f.trace.value) missing("the game's world trace, which says where the shot lands, was not found: " + f.trace.why);
    else {
        reticle::Install(*f.crosshair.value, *f.trace.value);
        feature::On("crosshair");
    }
}

void SetupAbsent(const profile::Profile& p, const char* feature, const char* otherwise) {
    if (const auto it = p.absent.find(feature); it != p.absent.end()) feature::Off(feature, it->second);
    else feature::Off(feature, otherwise);
}

}  // namespace

void RunBackend(HMODULE self) {
    const auto started = GetTickCount64();
    const found::code::Code code(found::code::FromHeaders(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    const found::Found f = found::Discover(code);
    log::Line("game: found the draw of the 3D view (%p) and its refdef (%p) in %llu ms", reinterpret_cast<void*>(f.scene.drawActive),
              reinterpret_cast<void*>(f.scene.refdef), GetTickCount64() - started);
    ReportAll(f);

    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s", gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff = "the IW backend holds the pose while the game is paused and while the player is dead, and has no gate that tells a cutscene apart";
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    g_trackers = std::make_unique<uht::view::Trackers>(config);

    view::Setup setup;
    setup.scene = f.scene;
    setup.paused = f.paused.value;
    setup.fov = f.fov.value;
    setup.life = f.life.value;
    setup.trace = f.trace.value;
    if (!f.paused.value) log::Line("view: the pose is not held while the game is paused: %s", f.paused.why.c_str());
    if (!f.life.value) log::Line("view: the pose is not held while the player is dead: %s", f.life.why.c_str());
    if (!f.fov.value) log::Line("view: zoom is measured against the FOV drawn at longest, not cg_fov: %s", f.fov.why.c_str());
#ifndef _WIN64
    setup.hudDraw = f.hudDraw.value;
    if (!f.hudDraw.value)
        log::Line("view: the pose is worked out at the 3D view's draw, so a HUD drawn before it is placed with the last frame's pose: %s",
                  f.hudDraw.why.c_str());
#endif
    SetupLean(f, gameProfile, setup);
    SetupSights(f, gameProfile, setup);
    view::Install(*g_trackers, config, gameProfile, setup);
    // After the view's hook, which initialises MinHook for the overlay.
    if (setup.marker) uht::view::StartAimMarker(uht::view::Renderer::D3D9, "Direct3D 9");
    SetupCrosshair(f, gameProfile);
#ifndef _WIN64
    if (!f.namePopup.value) log::Line("reticle: the name under the crosshair stays at the screen's centre: %s", f.namePopup.why.c_str());
    else if (!f.crosshair.value || !f.trace.value) log::Line("reticle: the name under the crosshair stays at the screen's centre, as the crosshair is not moved");
    else reticle::InstallNamePopup(*f.namePopup.value);
#endif
    if (f.hud.value) reticle::InstallHud(*f.hud.value);
    else log::Line("reticle: what the HUD pins to the world stays where the clean view puts it: %s", f.hud.why.c_str());
    SetupAbsent(gameProfile, "light-follow", "the IW backend moves no light, and the profile names none the game has");
    SetupAbsent(gameProfile, "head", "the IW backend turns no character's head");
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, f.sights.value.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::iw
