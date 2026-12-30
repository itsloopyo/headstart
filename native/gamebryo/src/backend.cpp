// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "feature_log.h"
#include "frame_rate.h"
#include "frame_rate_scan.h"
#include "gamebryo_discovery.h"
#include "gamebryo_profile.h"
#include "gamebryo_view.h"
#ifdef UHT_DEV_INPUT
#include <cameraunlock/hooks/hook_manager.h>

#include "dev_frame.h"
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "live.h"
#include "paths.h"
#include "stereo/stereo_settings.h"
#include "trackers.h"
#include "view_eyes.h"

namespace uht::gamebryo {
namespace {

namespace log = cameraunlock::logging;

constexpr auto kWindowTimeout = std::chrono::seconds(120);
constexpr auto kPollEvery = std::chrono::milliseconds(250);

std::unique_ptr<uht::view::Trackers> g_trackers;

bool HasWindow() {
    struct Search {
        DWORD pid;
        bool found;
    } search{GetCurrentProcessId(), false};
    EnumWindows(
        [](HWND window, LPARAM param) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(param);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner != s.pid || !IsWindowVisible(window)) return TRUE;
            s.found = true;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

// The game's window is up once its engine has started; discovery reads the
// running image, so it waits for that.
void WaitForWindow() {
    const auto deadline = std::chrono::steady_clock::now() + kWindowTimeout;
    while (!HasWindow()) {
        if (std::chrono::steady_clock::now() > deadline)
            throw std::runtime_error("the game showed no window within 120 s, so discovery never ran");
        std::this_thread::sleep_for(kPollEvery);
    }
}

bool ReadOwn(const void* address, void* out, std::size_t size) {
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), address, out, size, &read) && read == size;
}

// A copy of the running image, its committed and readable pages filled.
std::vector<std::uint8_t> Snapshot(std::uint32_t& base) {
    const auto* image = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    base = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(image));
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS32 nt{};
    if (!ReadOwn(image, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < static_cast<LONG>(sizeof(dos)) ||
        dos.e_lfanew > 0x100000 || !ReadOwn(image + dos.e_lfanew, &nt, sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.FileHeader.Machine != IMAGE_FILE_MACHINE_I386 || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        nt.OptionalHeader.SizeOfImage < 4096 || nt.OptionalHeader.SizeOfImage > 512u * 1024 * 1024)
        throw std::runtime_error("the game's image header is not a 32-bit PE");
    std::vector<std::uint8_t> copy(nt.OptionalHeader.SizeOfImage);
    std::size_t offset = 0;
    while (offset < copy.size()) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(image + offset, &memory, sizeof(memory)) || memory.AllocationBase != image)
            throw std::runtime_error("the game's image allocation does not cover its SizeOfImage");
        const std::size_t count = std::min<std::size_t>(copy.size() - offset, memory.RegionSize);
        if (memory.State == MEM_COMMIT && !(memory.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
            !ReadOwn(image + offset, copy.data() + offset, count))
            throw std::runtime_error("the game's image changed while it was copied");
        offset += count;
    }
    return copy;
}

// The render hooks take Present from a probe device of our own. Made 2 s after
// the game's window, during the intro, the game never presented a frame; made
// once the world camera exists, it starts as it does without the backend.
void WaitForWorldCamera() {
    const auto deadline = std::chrono::steady_clock::now() + kWindowTimeout;
    for (;;) {
        auto* scene = *reinterpret_cast<std::uint8_t* const*>(live::A().sceneGraphBase);
        if (scene && *reinterpret_cast<std::uint8_t* const*>(scene + live::L().sceneCamera)) break;
        if (std::chrono::steady_clock::now() > deadline)
            throw std::runtime_error("the game made no world camera within 120 s of discovery, so nothing was hooked");
        std::this_thread::sleep_for(kPollEvery);
    }
    if (!live::Camera()) throw std::runtime_error("the world camera is not the NiCamera discovery found");
    log::Line("backend: the world camera is up");
}

void LogDiscovery(const Bindings& bindings, std::uint32_t base, long long ms) {
    const Addresses& a = bindings.addr;
    const Layout& l = bindings.layout;
    log::Line("discovery: complete in %lld ms; image 0x%08X, PE %08X %08X %08X", ms, base, a.timeDateStamp, a.sizeOfImage,
              a.checkSum);
    log::Line("discovery: player 0x%08X, scene graph 0x%08X, interface 0x%08X, camera +0x%X (transform +0x%X, frustum +0x%X)",
              static_cast<unsigned>(a.playerBase), static_cast<unsigned>(a.sceneGraphBase),
              static_cast<unsigned>(a.interfaceManager), l.sceneCamera, l.cameraTransform, l.cameraFrustum);
    for (const auto& [name, id] : bindings.menus) log::Line("discovery: menu %s is type %u", name.c_str(), id);
    log::Line("discovery: world trace 0x%08X on 0x%08X (%s), query %u bytes: start +0x%X, end +0x%X, filter +0x%X, "
              "fraction +0x%X, keys +0x%X +0x%X, %.9g physics units per unit",
              static_cast<unsigned>(a.castRay), static_cast<unsigned>(a.tesWorld),
              a.castRayTakesFlag ? "ray and flag" : "ray only", l.raySize, l.rayStart, l.rayEnd, l.rayFilter,
              l.rayFraction, l.rayShapeKey, l.rayRootShapeKey, l.worldToHavok);
    log::Line("discovery: setting value +0x%X, frustum %u bytes, side planes +0x%X, NiCamera %u bytes; node name +0x%X, "
              "children +0x%X, count +0x%X",
              l.settingValue, l.frustumBytes, l.sidePlanes, l.cameraSize, l.objectName, l.nodeChildren, l.nodeChildCount);
}

// The frame timer to unlock, found in the same copy of the image discovery
// read; nothing, with `why` set, when the unlock stays off.
std::optional<frame_rate::Timer> FrameRateUnlock(const profile::Profile& profile, const Config& config,
                                                 const std::wstring& exeDir, const std::vector<std::uint8_t>& image,
                                                 std::uint32_t base, std::string& why) {
    if (!profile.frameRate) {
        why = "no profile names the game's frame timer";
        return std::nullopt;
    }
    if (!config.frame_rate_unlock) {
        why = "FrameRateUnlock is off for this game, so it keeps the frame rate the game holds itself to";
        return std::nullopt;
    }
    if (const auto others = frame_rate::OtherFrameRateMods(exeDir, profile.frameRate->mods); !others.empty()) {
        why = "another frame-rate mod is in this game, so the frame rate is left to it:";
        for (const std::string& other : others) why += " " + other + ";";
        why.pop_back();
        return std::nullopt;
    }
    frame_rate::Timer timer;
    std::string timerWhy;
    if (frame_rate::Find(image.data(), image.size(), base, profile.frameRate->timerClamp, profile.frameRate->physicsStep,
                         live::L().settingValue, timer, timerWhy))
        return timer;
    why = "discovery did not find the game's frame timer, so the game keeps its own frame rate: " + timerWhy;
    return std::nullopt;
}

void LogFeatures(const profile::Profile& profile) {
    if (profile.head) feature::On("head");
    else feature::Off("head", "no profile names the player's head bone");
    feature::On("crosshair");
    feature::Off("light-follow", "the Gamebryo backend turns no light with the head");
    if (profile.collision) feature::On("lean-collision");
    else feature::Off("lean-collision", "the profile turns the wall check off");
    if (profile.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (profile.ads) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(profile, "the profile names no aiming test, so the sights up hand the lean to the skeleton in every mode"));
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exePath = cameraunlock::os::ModuleFilePath(nullptr);
    const std::size_t slash = exePath.find_last_of(L"\\/");
    const std::wstring exeDir = exePath.substr(0, slash);
    const std::wstring exe = exePath.substr(slash + 1);
    profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe);
    log::Line("profile: %s (%s)", gameProfile.source.c_str(), gameProfile.name.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.frameRateUnlock = gameProfile.frameRate.has_value();
    const Config config = config::Load(dir, defaults);

#ifdef UHT_DEV_INPUT
    // A lab run drives the main menu into a save, so its input has to play
    // before the game is in front of anyone.
    cameraunlock::hooks::InitializeHooksOrThrow();
    uht::dev::StartIsolatedInputIfAsked(dir);
    dev::SetFrameFolder(dir);
#endif

    WaitForWindow();
    const auto t0 = std::chrono::steady_clock::now();
    std::uint32_t base = 0;
    const std::vector<std::uint8_t> image = Snapshot(base);
    Bindings bindings;
    std::string why;
    if (!Discover(image.data(), image.size(), base, profile::DiscoveryRequest(gameProfile), bindings, why))
        throw std::runtime_error("discovery: " + why);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    LogDiscovery(bindings, base, static_cast<long long>(ms));
    live::Set(std::move(bindings));

    // Found before the hooks go on, from the same copy of the image; put on
    // after the render hooks, once the world camera is up.
    std::string frameRateWhy;
    const std::optional<frame_rate::Timer> unlock = FrameRateUnlock(gameProfile, config, exeDir, image, base, frameRateWhy);

    WaitForWorldCamera();
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    view::Install(*g_trackers, config, profile::Profile(gameProfile));
    LogFeatures(gameProfile);
    const std::string flat = !gameProfile.stereo.off.empty() ? gameProfile.stereo.off : live::B().noRenderFrame;
    if (flat.empty()) {
        view::eyes::Install(uht::stereo::SettingsFile(uht::paths::ForModule(self)));
        feature::On("stereo");
        if (live::B().noSeenRooms.empty())
            log::Line("discovery: what the camera sees is forgotten by 0x%08X and asked for by 0x%08X and 0x%08X", static_cast<unsigned>(live::A().forgetSeen),
                      static_cast<unsigned>(live::A().seeOccluders), static_cast<unsigned>(live::A().seeRooms));
        else
            log::Line("3d: rooms and groups of objects off to the side of the game's own view may be missing: %s", live::B().noSeenRooms.c_str());
        if (!live::L().hudScope) log::Line("vr: the HUD's flag for a scope was not found, so a scope covers the view and has no glass of its own");
    } else {
        feature::Off("stereo", flat);
    }
    hotkeys::Register(config, *g_trackers, gameProfile.ads.has_value());
    if (unlock) {
        // The render hooks are live by now, so a timer that cannot be hooked leaves the frame rate
        // to the game and the rest running.
        try {
            frame_rate::Install(*unlock);
            feature::On("frame-rate");
        } catch (const std::exception& e) {
            feature::Off("frame-rate", std::string("the game keeps its own frame rate: ") + e.what());
        }
    } else {
        feature::Off("frame-rate", frameRateWhy);
    }
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::gamebryo
