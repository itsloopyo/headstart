// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "discovery.h"
#include "hotkeys.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"
#include "view_hook.h"

namespace uht::four_a {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<uht::view::Trackers> g_trackers;

const IMAGE_NT_HEADERS64& Headers(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    return *reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    exe = exe.substr(exe.find_last_of(L"\\/") + 1);
    const profile::Profile prof = profile::Load(dir + L"\\profiles", exe);
    log::Line("profile: %s (%s)", prof.name.empty() ? "none" : prof.name.c_str(), prof.source.c_str());
    const Config config = config::Load(dir, uht::profile::Defaults(prof));

#ifdef UHT_DEV_INPUT
    // Before discovery, so a test can still drive a game whose discovery fails.
    cameraunlock::hooks::InitializeHooksOrThrow();
    dev::StartIsolatedInputIfAsked(dir);
#endif
    // Discovery reads the code of the running game, so there is nothing to
    // wait for and no retry.
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const IMAGE_NT_HEADERS64& nt = Headers(base);
    log::Line("discovery: %s is TimeDateStamp 0x%X, SizeOfImage 0x%X", uht::profile::Narrow(exe).c_str(), nt.FileHeader.TimeDateStamp,
              nt.OptionalHeader.SizeOfImage);
    const auto t0 = std::chrono::steady_clock::now();
    const Resolution r = Resolve({reinterpret_cast<const std::uint8_t*>(base), nt.OptionalHeader.SizeOfImage, base}, prof);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    if (!r.found) {
        log::Line("discovery: stopped after %lld ms: %s", static_cast<long long>(ms), r.why.c_str());
        throw std::runtime_error("discovery failed");
    }
    log::Line("discovery: complete in %lld ms: view builder RVA 0x%X, camera block RVA 0x%X, matrix narrowing RVA 0x%X",
              static_cast<long long>(ms), r.found->pipeline.viewBuilder, r.found->pipeline.cameraBlock, r.found->pipeline.narrow);
    for (const std::string& note : r.found->notes) log::Line("%s", note.c_str());

    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (prof.worldSpaceYaw) {
        uht::view::PinWorldSpaceYaw(*prof.worldSpaceYaw);
        log::Line("yaw: %s for this game (its profile)", *prof.worldSpaceYaw ? "world" : "camera-local");
    }
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    view::Install(*r.found, base, g_trackers->Of(0), prof, config.light.multiplier);
    hotkeys::Register(config, *g_trackers, prof.ads.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::four_a
