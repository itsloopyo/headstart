// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "combine/camera_hook.h"
#ifdef UHT_DEV_INPUT
#include "combine/dev_shot.h"
#include "combine/dev_shot_dxgi.h"
#endif
#include "combine/discovery.h"
#include "combine/eyes.h"
#include "combine/eyes_discovery.h"
#include "combine/mirror/mirror_renderer.h"
#include "config.h"
#include "dev_input.h"
#include "feature_log.h"
#include "game_memory.h"
#include "gs/discovery.h"
#include "gs/eyes.h"
#include "gs/hook.h"
#include "gs/sight.h"
#include "hotkeys.h"
#include "paths.h"
#include "profile.h"
#include "stereo/stereo_settings.h"
#include "trackers.h"

namespace uht::saber {
namespace {

namespace log = cameraunlock::logging;

std::wstring ModulePath(HMODULE module) {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring Directory(const std::wstring& path) { return path.substr(0, path.find_last_of(L"\\/")); }
std::wstring FileName(const std::wstring& path) { return path.substr(path.find_last_of(L"\\/") + 1); }

// A copy of every committed, readable page of the game's module, so discovery
// reads a stable image and never faults on a guard page.
std::vector<std::uint8_t> Snapshot(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    std::vector<std::uint8_t> image(nt->OptionalHeader.SizeOfImage);
    for (std::uintptr_t at = base; at < base + image.size();) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<const void*>(at), &region, sizeof(region)))
            throw std::runtime_error("module memory query failed (" + std::to_string(GetLastError()) + ")");
        const std::uintptr_t end =
            std::min(base + image.size(), reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize);
        if (region.State == MEM_COMMIT && ReadableProtection(region.Protect)) {
            SIZE_T read = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), image.data() + (at - base), end - at,
                                   &read) ||
                read != end - at)
                throw std::runtime_error("module snapshot failed (" + std::to_string(GetLastError()) + ")");
        }
        at = end;
    }
    return image;
}

long long MsSince(std::chrono::steady_clock::time_point started) {
    return static_cast<long long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
}

void StartEyes(x64::ImageView image, const combine::Discovery& camera, const std::wstring& settingsFile) {
    combine::eyes::Code found;
    combine::EyesCode& code = found.scene;
    std::string why;
    if (!combine::FindEyesCode(image, code, why)) return feature::Off("stereo", why);
    log::Line("3d: the world is drawn by RVA 0x%x", code.scene);
    if (code.history)
        log::Line("3d: anti-aliasing keeps its state at RVA 0x%x and its pictures at +0x%x and +0x%x of the renderer", code.history, code.kept,
                  code.keptDepth);
    else
        log::Line("3d: what temporal anti-aliasing keeps was not found (%s), so it mixes the two eyes; turn it off in the game", code.noHistory.c_str());
    if (combine::EffectsCode effects; combine::FindEffectsCode(image, code, effects, why)) {
        found.effects = effects;
        log::Line("3d: the quality settings are at RVA 0x%x, motion blur +0x%x, depth of field +0x%x, film grain +0x%x and post +0x%x of them, the vignette +0x%x of the renderer",
                  effects.quality, effects.motionBlur, effects.depthOfField, effects.filmGrain, effects.post, effects.vignette);
    } else {
        log::Line("3d: the game's motion blur and vignette cannot be left out (%s); turn motion blur off in the game", why.c_str());
    }
    found.hudCamera = combine::FindHudCamera(image, why);
    if (!found.hudCamera) log::Line("vr: the HUD's markers do not stand on what they mark (%s)", why.c_str());
    if (combine::SizeCode size; combine::FindSizeCode(image, size, why)) found.size = size;
    else log::Line("vr: the game cannot be made to draw at the headset's size (%s) and draws at its window's", why.c_str());
    combine::eyes::Install(camera, found, static_cast<std::uintptr_t>(image.base), settingsFile);
    feature::On("stereo");
}

// MudRunner and SnowRunner.
void StartCombine(x64::ImageView image, const std::wstring& stereoSettings, std::chrono::steady_clock::time_point started,
                  const profile::Profile& gameProfile, const Config& config, view::Trackers& trackers) {
    combine::Discovery found;
    if (!combine::Discover(image, found)) throw std::runtime_error("combine engine: " + found.error);
    // MudRunner draws through Direct3D 9 and builds its views with d3dx9;
    // SnowRunner draws through Direct3D 11 and sets them on the camera.
    const bool d3d11 = found.setLookAt != 0;
    log::Line("discovery: combine engine on Direct3D %s, complete in %lld ms", d3d11 ? "11" : "9", MsSince(started));
    if (d3d11)
        log::Line("  camera look-at setter RVA 0x%x, perspective setter RVA 0x%x (vertical FOV +0x%x)", found.setLookAt,
                  found.setPerspective, found.verticalFov);
    else
        log::Line("  %zu camera LookAt calls", found.lookAtReturns.size());
    log::Line("  camera projection +0x%x, inverse view +0x%x", found.projection, found.inverseView);
    if (!d3d11)
        log::Line("  camera vertical FOV +0x%x, aspect +0x%x, near clip +0x%x, far clip +0x%x", found.verticalFov,
                  found.aspect, found.nearClip, found.farClip);
    log::Line("  GUI_SYSTEM slot RVA 0x%x (SINGLETON_OBJECT base +%d)", found.guiSystemSlot, found.guiSystemBase);
    log::Line("  DRIVE_LOGIC slot RVA 0x%x, SPIN_TIRES slot RVA 0x%x", found.driveLogicSlot, found.spinTiresSlot);
    if (d3d11 && gameProfile.mirrors)
        throw std::runtime_error("[mirrors] is drawn through Direct3D 9 only, and this game draws through Direct3D 11");
    combine::Install(found, static_cast<std::uintptr_t>(image.base), gameProfile, trackers);
    if (d3d11) {
        StartEyes(image, found, stereoSettings);
        feature::Off("first-person", "the game draws its own cab view");
        feature::Off("mirrors", "the mirrors are drawn through Direct3D 9 only, and this game draws through Direct3D 11");
#ifdef UHT_DEV_INPUT
        combine::dev::StartDxgiShots();
#endif
        return;
    }
#ifdef UHT_DEV_INPUT
    combine::dev::StartShots();
#endif
    if (!gameProfile.mirrors) feature::Off("mirrors", "the profile leaves the mirrors as the game draws them");
    else if (!config.mirrors_enabled)
        feature::Off("mirrors", "MirrorsEnabled is off for this game, so the mirrors are left as the game draws them");
    else if (!combine::mirror::InstallMirrorRenderer(found))
        feature::Off("mirrors", "the mirror renderer could not be put in; the log above says why, and the head pose runs without it");
}

// RoadCraft.
void StartGsEyes(x64::ImageView image, const std::wstring& settings, const gs::DiscoveryResult& found) {
    gs::EyesCode code;
    if (!gs::DiscoverEyes(image, code)) return feature::Off("stereo", code.error);
    log::Line("3d: views are made by RVA 0x%x, drawn by 0x%x and put on the screen by 0x%x", code.makeView, code.drawView, code.toScreen);
    gs::SightCode sight;
    if (!gs::DiscoverSight(image, sight)) log::Line("3d: in VR the HUD's marks are not over what they are of: %s", sight.error.c_str());
    gs::eyes::Install(found, code, sight, static_cast<std::uintptr_t>(image.base), settings);
    feature::On("stereo");
}

void StartGs(x64::ImageView image, const std::wstring& stereoSettings, std::chrono::steady_clock::time_point started, const profile::Profile& gameProfile,
             view::Trackers& trackers) {
    if (gameProfile.mirrors) throw std::runtime_error("[mirrors] is drawn in the combine engine only, and this game runs on gs");
    gs::DiscoveryResult found;
    if (!gs::DiscoverRuntime(image, found)) throw std::runtime_error("gs engine: " + found.error);
    const gs::Offsets& o = found.offsets;
    log::Line("discovery: gs engine, complete in %lld ms", MsSince(started));
    log::Line("  Camera::SetTransform RVA 0x%x, camera system returns 0x%x / 0x%x", o.camera_set_transform_rva,
              o.camera_system_return_a_rva, o.camera_system_return_b_rva);
    log::Line("  camera object 0x%x bytes: FOV +0x%x / +0x%x, aspect +0x%x", found.camera_size, o.camera_horizontal_fov,
              o.camera_vertical_fov, found.camera_aspect);
    log::Line("  loading screen global RVA 0x%x", o.loading_screen_global_rva);
    gs::Install(found, static_cast<std::uintptr_t>(image.base), gameProfile, trackers);
    // Head tracking goes on without 3D, whatever keeps it out.
    try {
        StartGsEyes(image, stereoSettings, found);
    } catch (const std::exception& e) {
        feature::Off("stereo", e.what());
    }
    feature::Off("mirrors", "the Saber backend draws mirrors only in the combine engine on Direct3D 9");
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = Directory(ModulePath(self));
    const std::wstring exe = FileName(ModulePath(nullptr));
    const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe);
    log::Line("profile: %s", gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.mirrors = gameProfile.mirrors;
    defaults.cutscenesOff = "the Saber backend reads no [[gate]] of a profile's, so nothing tells a cutscene apart";
    const Config config = config::Load(dir, defaults);

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto started = std::chrono::steady_clock::now();
    const std::vector<std::uint8_t> image = Snapshot(base);

    static view::Trackers trackers(config);
    view::SetTrackingEnabled(config.enable_on_startup);
    view::SetWorldSpaceYaw(config.world_space_yaw);
    if (gameProfile.worldSpaceYaw) view::PinWorldSpaceYaw(*gameProfile.worldSpaceYaw);

    const x64::ImageView module{image.data(), image.size(), base};
    if (combine::IsCombineImage(module)) StartCombine(module, stereo::SettingsFile(paths::ForModule(self)), started, gameProfile, config, trackers);
    else StartGs(module, stereo::SettingsFile(paths::ForModule(self)), started, gameProfile, trackers);
    if (gameProfile.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, trackers, gameProfile.ads.has_value());
    log::Line("lean collision: not built for Saber yet; the lean is held only by the PositionLimit settings");
    feature::Off("head", "the Saber backend does not turn the driver's head");
    feature::Off("crosshair", "the Saber backend moves no crosshair");
    feature::Off("light-follow", "the Saber backend turns no light with the head");
    feature::Off("lean-collision", "the Saber backend has no wall check; the lean is held only by the position limits");
    feature::Off("ads", uht::profile::AdsOff(gameProfile, "the Saber backend reads no aiming state"));
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::saber
