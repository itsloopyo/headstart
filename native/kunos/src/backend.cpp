// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#ifdef UHT_DEV_INPUT
#include <cameraunlock/hooks/hook_manager.h>

#include "dev_input.h"
#endif
#include "discovery.h"
#include "feature_log.h"
#include "hotkeys.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"
#include "view_hook.h"

namespace uht::kunos {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

std::uint32_t SizeOfImage(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    return nt->OptionalHeader.SizeOfImage;
}

std::wstring ExeName() {
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    return exe.substr(exe.find_last_of(L"\\/") + 1);
}

// Discovery reads the image's own bytes, which are all there from the moment
// it maps, so there is nothing to wait for and no retry.
Found DiscoverCameras(const profile::Profile& prof, std::uintptr_t base) {
    const auto t0 = std::chrono::steady_clock::now();
    const Resolution r = Resolve(reinterpret_cast<const std::uint8_t*>(base), SizeOfImage(base), base, prof.cameras);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    if (!r.found) {
        log::Line("discovery: stopped after %lld ms: %s", static_cast<long long>(ms), r.why.c_str());
        throw std::runtime_error("discovery failed");
    }
    log::Line("discovery: complete in %lld ms: %zu camera classes, slot %u, transform at output +0x%X", static_cast<long long>(ms),
              r.found->cameras.size(), r.found->slot, r.found->transformOffset);
    return *r.found;
}

void SetUpView(const Config& config, const profile::Profile& prof) {
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (prof.worldSpaceYaw) {
        uht::view::PinWorldSpaceYaw(*prof.worldSpaceYaw);
        log::Line("yaw: %s for this game (its profile)", *prof.worldSpaceYaw ? "world" : "camera-local");
    }
}

#ifdef UHT_DEV_INPUT
// The camera hook is a vtable write, so nothing else has started MinHook,
// which isolated input's detours go through.
void StartDevInput(const std::wstring& dir) {
    cameraunlock::hooks::InitializeHooksOrThrow();
    dev::StartIsolatedInputIfAsked(dir);
}
#endif

void LogFeaturesOff(const profile::Profile& prof) {
    feature::Off("head", "the backend finds no driver rig, so the driver's head does not turn");
    feature::Off("crosshair", "a car has no crosshair");
    feature::Off("light-follow", "nothing in a car is carried");
    feature::Off("lean-collision", "the backend has no world query, so a lean is held only by the tracker's position limits");
    feature::Off("zoom", "the game has no zoom; each camera view keeps its own FOV");
    feature::Off("ads", uht::profile::AdsOff(prof, "a car has no sights"));
    feature::Off("first-person", "the game draws its own cockpit view");
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const profile::Profile prof = profile::Load(dir + L"\\profiles", ExeName());
    log::Line("profile: %s (%s)", prof.name.c_str(), prof.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(prof);
    defaults.cutscenesOff = "the Kunos backend reads no [[gate]] of a profile's, so nothing tells a cutscene apart";
    const Config config = config::Load(dir, defaults);

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const Found found = DiscoverCameras(prof, base);
    SetUpView(config, prof);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    view::Install(found, base, g_trackers->Of(0), prof.position.horizon);
#ifdef UHT_DEV_INPUT
    StartDevInput(dir);
#endif
    LogFeaturesOff(prof);
    hotkeys::Register(config, *g_trackers, false);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::kunos
