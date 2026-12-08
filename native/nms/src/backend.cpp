// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <cstdio>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#include "cull.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "discovery.h"
#include "feature_log.h"
#include "hotkeys.h"
#include "profile.h"
#include "reticle.h"
#include "state.h"
#include "torch.h"
#include "trackers.h"
#include "view_hook.h"

namespace uht::nms {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

const IMAGE_NT_HEADERS64& Headers(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    return *reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
}

std::wstring ExeName() {
    const std::wstring path = cameraunlock::os::ModuleFilePath(nullptr);
    return path.substr(path.find_last_of(L"\\/") + 1);
}

std::string Hex(const char* fmt, std::uint32_t v) {
    char b[32];
    std::snprintf(b, sizeof(b), fmt, v);
    return b;
}

void LogFound(const Resolved& f, long long ms) {
    const std::string fov = f.fovField ? Hex("+0x%X", *f.fovField) : "unconfirmed";
    log::Line("discovery: complete in %lld ms: globals pointer RVA 0x%X, camera manager +0x%X, rows drawn at camera +0x%X, FOV field %s scaled by "
              "RVA 0x%X, graphics manager pointer RVA 0x%X, %zu camera commit(s)",
              ms, f.globals, f.manager, f.renderRows, fov.c_str(), f.fovScale, f.graphics, f.commits.size());
    for (const std::string& note : f.notes) log::Line("%s", note.c_str());
    if (f.menuPage) log::Line("discovery: menu page at globals +0x%X", *f.menuPage);
    if (f.players)
        log::Line("discovery: player slots at globals +0x%X..+0x%X, connected at +0x%X >= %u", f.players->begin, f.players->end, f.players->connected,
                  f.players->atLeast);
    if (f.ship) log::Line("discovery: the player at globals +0x%X, its ship from RVA 0x%X", f.ship->player, f.ship->getter);
    if (f.torch)
        log::Line("discovery: the torch update at RVA 0x%X, its direction at player +0x%X", f.torch->update, f.torch->direction);
    if (f.walking) {
        std::string states;
        for (const std::int32_t s : f.walking->noHorizon) states += (states.empty() ? "" : ", ") + std::to_string(s);
        log::Line("discovery: the body's up at player +0x%X; the character at [[player +0x%X] +0x%X], its state at +0x%X, with no walking horizon in "
                  "states %s",
                  f.walking->bodyUp, f.walking->holder, f.walking->character, f.walking->state, states.c_str());
    }
    if (f.cullView)
        log::Line("discovery: the play state's cull camera at +0x%X and drawn view at +0x%X, tested against each other at RVA 0x%X before the renderer gets them", f.cullView->cull,
                  f.cullView->drawn, f.cullView->at);
    if (f.crosshair) {
        const NGuiLayout& l = f.crosshair->layout;
        log::Line("discovery: the crosshair gui at HUD +0x%X, drawn by RVA 0x%X from the call returning to RVA 0x%X", f.crosshair->gui,
                  f.crosshair->render, f.crosshair->ret);
        log::Line("discovery: NGui element parent +0x%X, data +0x%X, child count +0x%X, children +0x%X; data name +0x%X, hidden +0x%X, x +0x%X, y +0x%X, "
                  "width +0x%X, height +0x%X, relative position +0x%X, width +0x%X, height +0x%X",
                  l.parent, l.data, l.childCount, l.children, l.name, l.hidden, l.x, l.y, l.width, l.height, l.positionRelative, l.widthRelative,
                  l.heightRelative);
        const CanvasRule& c = f.crosshair->canvas;
        log::Line("discovery: the crosshair's canvas is the gui's own size at +0x%X when its byte +0x%X is set, else the size RVA 0x%X writes from "
                  "globals +0x%X when its byte +0x%X is set, else %.0f x %.0f",
                  c.customSize, c.customFlag, c.sizeFn, c.sizeArg, c.screenFlag, c.fixedWidth, c.fixedHeight);
    }
    if (f.renderSize) log::Line("discovery: render size at graphics manager +0x%X by +0x%X", f.renderSize->width, f.renderSize->height);
}

// Everything the backend uses, found in the running game's own image; throws
// when the camera is not found.
Resolved Discover(const std::wstring& exe, std::uintptr_t base) {
    const IMAGE_NT_HEADERS64& nt = Headers(base);
    log::Line("discovery: %s is TimeDateStamp 0x%X, SizeOfImage 0x%X", uht::profile::Narrow(exe).c_str(), nt.FileHeader.TimeDateStamp,
              nt.OptionalHeader.SizeOfImage);
    const auto t0 = std::chrono::steady_clock::now();
    Resolution r = Resolve({reinterpret_cast<const std::uint8_t*>(base), nt.OptionalHeader.SizeOfImage, base});
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    if (!r.found) {
        log::Line("discovery: stopped after %lld ms: %s", static_cast<long long>(ms), r.why.c_str());
        throw std::runtime_error("discovery failed");
    }
    LogFound(*r.found, static_cast<long long>(ms));
    return std::move(*r.found);
}

// A gate whose value discovery did not find reads nothing, and holds or
// passes by its unreadable rule on every frame: said here, once, rather than
// left to look like tracking that never starts or a gate that never holds.
void SayUnreadableGates(const profile::Profile& prof, const Resolved& f) {
    for (const auto& g : prof.gates) {
        const char* missing = g.path == "menu_open" && !f.menuPage        ? "the menu page"
                              : g.path == "other_players" && !f.players  ? "the player slots"
                              : g.path == "in_play" && f.states.empty()  ? "the application states"
                              : g.path == "in_play" && !f.stateSlot      ? "the state machine's slot"
                                                                          : nullptr;
        if (!missing) continue;
        if (g.unreadable == uht::profile::BasicGate<std::string>::Unreadable::Block)
            log::Line("view: the %s gate has nothing to read (discovery did not find %s), so head tracking stays held off", g.path.c_str(), missing);
        else
            log::Line("view: the %s gate has nothing to read (discovery did not find %s), and its unreadable rule lets head tracking through",
                      g.path.c_str(), missing);
    }
}

void ApplyViewSettings(const Config& config, const profile::Profile& prof) {
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (prof.worldSpaceYaw) {
        uht::view::PinWorldSpaceYaw(*prof.worldSpaceYaw);
        log::Line("yaw: %s for this game (its profile)", *prof.worldSpaceYaw ? "world" : "camera-local");
    }
}

void InstallCrosshair(const Resolved& f, std::uintptr_t base) {
    if (f.crosshair && f.ship && f.renderSize && f.fovField) {
        reticle::Install(*f.crosshair, f.globals, base);
        uht::hold::Installed("crosshair");
    } else if (!f.crosshair) {
        uht::hold::Missing("crosshair", "discovery did not find the crosshair's draw");
    } else if (!f.fovField) {
        uht::hold::Missing("crosshair", "discovery could not confirm the camera's FOV field, so the aim cannot be projected onto the drawn frame");
    } else if (!f.renderSize) {
        uht::hold::Missing("crosshair", "discovery did not find the graphics manager's render size, so the aim cannot be projected onto the drawn "
                                        "frame");
    } else {
        uht::hold::Missing("crosshair", "discovery did not find the ship getter, so the crosshair cannot tell the cockpit's sights, which "
                                        "the game lays out itself, from the multi-tool's");
    }
}

// The commits, the torch and the cull camera share the debug registers, so
// their traps are armed together, commits first.
void InstallTraps(const Resolved& f, std::uintptr_t base, const profile::Profile& prof) {
    std::vector<breakpoint::Trap> traps = view::Install(f, base, g_trackers->Of(0), prof);
    if (prof.follows.empty()) {
        feature::Off("light-follow", "the profile names no [[follow]], so the torch stays on the aim");
    } else if (!f.torch) {
        feature::Off("light-follow", "discovery did not find the torch update, so the torch stays on the aim");
    } else {
        traps.push_back(torch::Install(*f.torch, base));
        feature::On("light-follow");
    }
    if (f.cullView) traps.push_back(cull::Install(*f.cullView, base));
    else log::Line("cull: discovery did not find the play state's cull camera, so what the head turns to past the clean view can be culled");
    if (traps.empty() || traps.size() > std::size(breakpoint::kSlot)) throw std::invalid_argument("breakpoint: one to four traps");
    for (std::size_t i = 0; i < traps.size(); ++i) ::cameraunlock::hooks::hw_breakpoint::Set(breakpoint::kSlot[i], traps[i].at, traps[i].handler);
    log::Line("breakpoint: %zu trap(s) set", traps.size());
}

void ReportFeatures(const profile::Profile& prof, const Resolved& f) {
    if (prof.gates.empty()) feature::Off("gates", "the profile names no gate, so the pose is on in menus and loads too");
    else feature::On("gates");
    feature::Off("head", "the No Man's Sky backend does not turn the explorer's head bones yet");
    feature::Off("lean-collision", "the No Man's Sky backend has no world query yet, so a lean can pass into a wall");
    if (!prof.zoom.enabled) feature::Off("zoom", "the profile turns zoom compensation off");
    else if (!f.fovField) feature::Off("zoom", "discovery could not confirm the camera's FOV field, so a zoom goes uncompensated");
    else feature::On("zoom");
    feature::Off("ads", uht::profile::AdsOff(prof, "the No Man's Sky backend reads no aim state yet; the multi-tool's zoom is compensated as a zoom"));
    feature::Off("first-person", "the game draws its own first-person view, on foot and in the cockpit");
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = ExeName();
    const profile::Profile prof = profile::Load(dir + L"\\profiles", exe);
    log::Line("profile: %s (%s)", prof.name.empty() ? "none" : prof.name.c_str(), prof.source.c_str());
    if (prof.pvpGatesLifted) log::Line("profile: %zu PvP gate(s) lifted: the game has no anti-cheat", prof.pvpGatesLifted);
    const Config config = config::Load(dir, uht::profile::Defaults(prof));

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const Resolved f = Discover(exe, base);
    state::Install(f, base);
    log::Line("state: %s", state::Describe().c_str());
    SayUnreadableGates(prof, f);

    ApplyViewSettings(config, prof);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    cameraunlock::hooks::InitializeHooksOrThrow();
    InstallCrosshair(f, base);
    InstallTraps(f, base, prof);
    ReportFeatures(prof, f);
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, false);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::nms
