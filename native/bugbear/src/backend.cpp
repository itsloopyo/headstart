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
#include "dev_input.h"
#endif
#include "discovery.h"
#include "driver_head.h"
#include "feature_log.h"
#include "hook.h"
#include "hotkeys.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"
#include "view_hook.h"

namespace uht::bugbear {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

std::uint32_t SizeOfImage(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    return nt->OptionalHeader.SizeOfImage;
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    exe = exe.substr(exe.find_last_of(L"\\/") + 1);
    const profile::Profile prof = profile::Load(dir + L"\\profiles", exe);
    log::Line("profile: %s (%s)", prof.name.c_str(), prof.source.c_str());
    const Config config = config::Load(dir, uht::profile::Defaults(prof));

    // Discovery reads the image's own bytes, which are all there from the
    // moment it maps, so there is nothing to wait for and no retry.
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto t0 = std::chrono::steady_clock::now();
    const Resolution r = Resolve({reinterpret_cast<const std::uint8_t*>(base), SizeOfImage(base), base}, prof);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    if (!r.found) {
        log::Line("discovery: stopped after %lld ms: %s", static_cast<long long>(ms), r.why.c_str());
        throw std::runtime_error("discovery failed");
    }
    log::Line("discovery: complete in %lld ms", static_cast<long long>(ms));
    for (const std::string& note : r.found->notes) log::Line("%s", note.c_str());

    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (prof.worldSpaceYaw) {
        uht::view::PinWorldSpaceYaw(*prof.worldSpaceYaw);
        log::Line("yaw: %s for this game (its profile)", *prof.worldSpaceYaw ? "world" : "camera-local");
    }
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    view::Install(*r.found, base, g_trackers->Of(0), prof);
    if (r.found->driverRig) head::Install(*r.found->driverRig, *prof.head, base, view::Applier(), &view::RenderCameraPosition);
    EnableHooks();
    log::Line("backend: %zu hooks enabled", g_madeHooks.size());
    if (r.found->driverRig) feature::On("head");
    else if (!prof.head) feature::Off("head", "no profile names the driver's neck and head bones");
    else feature::Off("head", "the driver rig was not found in this build");
    feature::Off("crosshair", "the Bugbear backend moves no crosshair");
    feature::Off("light-follow", "the Bugbear backend turns no light with the head");
    feature::Off("lean-collision", "the Bugbear backend has no wall check, so nothing stops a lean");
    feature::Off("zoom", "the Bugbear backend reads no FOV");
    feature::Off("ads", uht::profile::AdsOff(prof, "the Bugbear backend reads no aiming state"));
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, prof.ads.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::bugbear
