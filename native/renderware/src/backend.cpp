// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#include "feature_log.h"
#include "memory.h"
#include "rw_camera.h"
#include "rw_entity_cull.h"
#include "rw_find.h"
#include "rw_frame_rate.h"
#include "rw_frame_view.h"
#include "rw_fxaa.h"
#include "rw_glow.h"
#include "rw_live.h"
#include "rw_profile.h"
#include "rw_types.h"
#include "rw_video_modes.h"
#include "rw_widescreen.h"
#include "rw_view.h"
#ifdef UHT_DEV_INPUT
#include <cameraunlock/hooks/hook_manager.h>

#include "dev_frame.h"
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "trackers.h"

namespace uht::rw {
namespace {

namespace log = cameraunlock::logging;

constexpr auto kWindowTimeout = std::chrono::seconds(120);
constexpr auto kCameraTimeout = std::chrono::seconds(180);
// Most games keep their scene camera in a global, found in a few ms; the heap
// is walked only once that has had time to turn up.
constexpr auto kFirstHeapWalk = std::chrono::seconds(20);
constexpr auto kHeapWalkEvery = std::chrono::seconds(10);

std::unique_ptr<uht::view::Trackers> g_trackers;

long long MsSince(std::chrono::steady_clock::time_point t0) {
    return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
}

// Code in the image, or the update callbacks the backend puts on a camera it
// has taken over, which then calls its updates through the backend.
discovery::IsCode CodeOrHook(const mem::Image& image) {
    return [&image](std::uintptr_t a) { return image.InCode(a) || view::IsHook(a); };
}

void LogCameras(const std::vector<discovery::Camera>& found, const char* where, const mem::Image& image) {
    for (const discovery::Camera& c : found) {
        std::string globals;
        for (const std::uintptr_t a : c.globals) {
            char text[24];
            std::snprintf(text, sizeof(text), " image+%X", static_cast<unsigned>(a - image.base));
            globals += text;
        }
        log::Line("discovery: RwCamera %p in %s, raster %dx%d type %u%s%s", reinterpret_cast<void*>(c.object), where, c.width,
                  c.height, c.rasterType, globals.empty() ? "" : ", pointed to from", globals.c_str());
    }
}

// The process's largest visible top-level window: the game's.
HWND GameWindow() {
    struct Search {
        DWORD pid;
        HWND best;
        LONG area;
    } search{GetCurrentProcessId(), nullptr, 0};
    EnumWindows(
        [](HWND window, LPARAM param) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(param);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            RECT r{};
            if (owner != s.pid || !IsWindowVisible(window) || !GetClientRect(window, &r)) return TRUE;
            const LONG area = (r.right - r.left) * (r.bottom - r.top);
            if (area > s.area) s.best = window, s.area = area;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.best;
}

HWND WaitForWindow() {
    const auto deadline = std::chrono::steady_clock::now() + kWindowTimeout;
    for (;;) {
        if (HWND w = GameWindow()) return w;
        if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error("the game showed no window within 120 s");
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

// One look for the scene camera; 0 with `why` when there is none yet, and
// each camera it looked at logged when there is. The heap is walked only when
// `heap` is set: it takes long enough to be rationed.
std::uintptr_t Discover(const mem::Image& image, bool heap, std::string& why) {
    RECT client{};
    if (HWND w = GameWindow()) GetClientRect(w, &client);
    const mem::RegionMap map;
    const discovery::IsReadable readable = [&map](std::uintptr_t a, std::size_t n) { return map.Readable(a, n); };
    const discovery::IsCode code = CodeOrHook(image);
    std::vector<std::pair<std::uintptr_t, std::size_t>> spans;
    for (const mem::Image::Section& s : image.sections)
        if (s.writable && !s.code) spans.emplace_back(s.start, s.end - s.start);
    std::vector<discovery::Camera> found = discovery::FromPointers(spans, readable, code);
    const char* where = "the image's globals";
    if (found.empty() && heap) {
        const auto t0 = std::chrono::steady_clock::now();
        // The heap, and the image's own data, where a game can keep a camera it never frees.
        auto regions = map.HeapRegions();
        regions.insert(regions.end(), spans.begin(), spans.end());
        std::size_t bytes = 0;
        for (const auto& r : regions) bytes += r.second;
        found = discovery::FromObjects(regions, readable, code);
        where = "the heap or the image's data";
        log::Line("discovery: walked %zu MB of heap and image data in %lld ms, %zu RwCameras", bytes >> 20, MsSince(t0), found.size());
        static bool counted = false;
        if (found.empty() && !counted) {
            counted = true;
            log::Line("discovery: of the objects that start with type 4, %s", discovery::Census(regions, readable, code).c_str());
        }
    }
    const std::uintptr_t scene = discovery::ChooseScene(found, client.right - client.left, client.bottom - client.top, why);
    if (scene) LogCameras(found, where, image);
    return scene;
}

// The camera the profile's [camera] pointer holds, or 0 with `why`. Some games
// make it only when a level loads and free it when the level ends (Manhunt's
// level start 0x473900 and end 0x473930), so 0 there means not yet.
std::uintptr_t FromPointer(const mem::Image& image, const std::string& pointer, std::string& why) {
    const std::optional<double> held = live::Number(pointer);
    const std::uintptr_t camera = held ? static_cast<std::uintptr_t>(*held) : 0;
    char text[160];
    if (!camera) {
        std::snprintf(text, sizeof(text), "%s holds no camera (a game that makes it when a level loads has not loaded one)",
                      pointer.c_str());
        why = text;
        return 0;
    }
    const discovery::IsReadable readable = [](std::uintptr_t a, std::size_t n) { return cameraunlock::memory::RangeReadable(a, n); };
    discovery::Camera c;
    // Not its raster's type: Manhunt draws its scene camera into a camera
    // texture for some frames, and each pass is checked as it begins.
    if (!discovery::LooksLikeCamera(camera, readable, CodeOrHook(image), c)) {
        std::snprintf(text, sizeof(text), "%s holds %p, which is not an RwCamera", pointer.c_str(), reinterpret_cast<void*>(camera));
        why = text;
        return 0;
    }
    c.object = camera;
    LogCameras({c}, pointer.c_str(), image);
    return camera;
}

// The scene camera: the one the profile's [camera] pointer holds when it names
// one, waited for as long as it holds none, or else the one discovery finds.
std::uintptr_t WaitForCamera(const mem::Image& image, const profile::Profile& p) {
    auto deadline = std::chrono::steady_clock::now() + kCameraTimeout;
    std::string lastWhy;
    auto nextHeapWalk = std::chrono::steady_clock::now() + kFirstHeapWalk;
    for (;;) {
        std::string why;
        const auto t0 = std::chrono::steady_clock::now();
        std::uintptr_t camera = 0;
        if (!p.cameraPointer.empty()) {
            camera = FromPointer(image, p.cameraPointer, why);
            // A menu can stay up for as long as the player likes.
            if (!camera && !live::Number(p.cameraPointer).value_or(0)) deadline = t0 + kCameraTimeout;
        } else {
            const bool heap = t0 >= nextHeapWalk;
            if (heap) nextHeapWalk = t0 + kHeapWalkEvery;
            camera = Discover(image, heap, why);
        }
        if (camera) {
            log::Line("discovery: the scene camera is RwCamera %p (%lld ms)", reinterpret_cast<void*>(camera), MsSince(t0));
            return camera;
        }
        if (why != lastWhy) {
            lastWhy = why;
            log::Line("discovery: no scene camera yet: %s", why.c_str());
        }
        if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error("no scene camera within 180 s: " + why);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
}

// The image's code as the profile's shapes search it: the readable pages of
// each code section, read where they lie.
find::Image CodeOf(const mem::Image& image) {
    find::Image out;
    out.base = static_cast<std::uint32_t>(image.base);
    out.size = image.size;
    out.bytes = reinterpret_cast<const std::uint8_t*>(image.base);
    const mem::RegionMap map;
    constexpr std::uintptr_t kPage = 0x1000;
    for (const mem::Image::Section& s : image.sections) {
        if (!s.code) continue;
        for (std::uintptr_t page = s.start; page < s.end; page += kPage) {
            const std::uintptr_t end = std::min(page + kPage, s.end);
            if (!map.Readable(page, end - page)) continue;
            if (!out.code.empty() && out.code.back().second == page) out.code.back().second = static_cast<std::uint32_t>(end);
            else out.code.emplace_back(static_cast<std::uint32_t>(page), static_cast<std::uint32_t>(end));
        }
    }
    return out;
}

// Runs the profile's shapes over the game's code as it is in memory (the game
// has a window by now) and returns the profile less what they did not find.
profile::Profile FindInCode(const profile::Profile& p, const mem::Image& image, std::map<std::string, std::string>& off) {
    const auto t0 = std::chrono::steady_clock::now();
    const find::Image code = CodeOf(image);
    std::size_t bytes = 0;
    for (const auto& [start, end] : code.code) bytes += end - start;
    find::Names found = find::Resolve(p.finds, code, [](const std::string& line) { log::Line("%s", line.c_str()); });
    log::Line("find: %zu shapes over %zu KB of code in %lld ms, %zu names found", p.finds.size(), bytes >> 10, MsSince(t0), found.size());
    for (const auto& [name, value] : found) log::Line("find: %s = %X", name.c_str(), value);
    live::Set(p.values, std::move(found));
    profile::Profile usable = live::Usable(p, off);
    const Layout layout = live::LayoutOf(usable);
    SetLayout(layout);
    SetWorldYUp(usable.yUp);
    log::Line("layout: RwFrame modelling +%zX, LTM +%zX, root +%zX, child +%zX, next +%zX; RwCamera view window +%zX, near plane +%zX; "
              "CColPoint normal +%zX; packed hierarchy count +%zX, matrices +%zX, nodes +%zX, node size %zX, flags +%zX, "
              "matrix size %zX; skinned hierarchy flags +%zX, count +%zX, matrices +%zX, nodes +%zX, parent frame +%zX, node size %zX, "
              "flags +%zX (a field this profile does not read shows 0)",
              layout.frameModelling, layout.frameLtm, layout.frameRoot, layout.frameChild, layout.frameNext, layout.cameraViewWindow,
              layout.cameraNearPlane, layout.colPointNormal, layout.hierarchyCount, layout.hierarchyMatrices,
              layout.hierarchyNodes, layout.hierarchyNodeSize, layout.hierarchyNodeFlags, layout.hierarchyMatrixSize, layout.hanimFlags,
              layout.hanimCount, layout.hanimMatrices, layout.hanimNodes, layout.hanimParentFrame, layout.hanimNodeSize, layout.hanimNodeFlags);
    return usable;
}

// The game may make its scene camera again (a video mode change, or each level
// in Manhunt), or have none yet; the hooks follow it to the new one.
void Watch(mem::Image image, profile::Profile p) {
    std::thread([image = std::move(image), p = std::move(p)] {
        const discovery::IsReadable readable = [](std::uintptr_t a, std::size_t n) { return cameraunlock::memory::RangeReadable(a, n); };
        const discovery::IsCode code = CodeOrHook(image);
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            if (live::Failed()) return;
            try {
                const std::uintptr_t camera = view::Camera();
                discovery::Camera c;
                const bool pointer = !p.cameraPointer.empty();
                const bool held = !pointer || static_cast<std::uintptr_t>(live::Number(p.cameraPointer).value_or(0)) == camera;
                if (camera && held && discovery::LooksLikeCamera(camera, readable, code, c) && (pointer || c.rasterType == kRasterTypeCamera)) {
                    view::Rebind(camera);
                    continue;
                }
                if (camera) {
                    log::Line("watch: the scene camera %p is gone; looking again", reinterpret_cast<void*>(camera));
                    view::Forget();
                    view::LetGoHeld();
                }
                view::Rebind(WaitForCamera(image, p));
            } catch (const std::exception& e) {
                live::Reject(std::string("following the scene camera failed: ") + e.what());
                view::LetGoHeld();
                return;
            }
        }
    }).detach();
}

// The game's defaults for the settings the profile gives it.
uht::GameDefaults DefaultsOf(const profile::Profile& p) {
    uht::GameDefaults defaults = uht::profile::Defaults(p);
    defaults.firstPerson = p.firstPerson.has_value();
    defaults.fxaa = p.fxaa.has_value();
    defaults.widescreen = p.widescreen.has_value();
    defaults.frameRateUnlock = p.frameRate.has_value();
    return defaults;
}

// One line for each shared feature: on, or off and why. `off` holds why for
// each the shapes took out.
void ReportFeatures(const profile::Profile& p, const std::map<std::string, std::string>& off) {
    const auto offOr = [&off](const char* feature, const char* why) { return off.count(feature) ? off.at(feature) : std::string(why); };
    if (p.head) feature::On("head");
    else feature::Off("head", offOr("head", "no profile names the player's head frame"));
    if (p.reticle) feature::On("crosshair");
    else if (off.count("crosshair")) uht::hold::Missing("crosshair", off.at("crosshair"));
    else feature::Off("crosshair", "no profile names the values the crosshair is drawn at");
    feature::Off("light-follow", "the RenderWare backend turns no light with the head");
    if (p.collision && p.collision->shared.enabled) feature::On("lean-collision");
    else feature::Off("lean-collision", offOr("lean-collision", "no profile names the game's line test, so a lean can go through walls"));
    if (!p.zoom.enabled) feature::Off("zoom", "the profile turns zoom compensation off");
    else if (!p.cameraFrame.empty() && p.cameraViewWindow.empty())
        feature::Off("zoom", offOr("zoom", "no profile names the [camera] view_window the frame path reads the FOV from"));
    else if (p.cameraFrame.empty() && !CurrentLayout().cameraViewWindow)
        feature::Off("zoom", offOr("zoom", "the scene camera's view window was not found, so the FOV is not known"));
    else feature::On("zoom");
    if (p.ads) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(p, offOr("ads", "no profile says when the sights are up")));
    if (p.firstPerson) feature::On("first-person");
    else feature::Off("first-person", offOr("first-person", "no profile names the player's head to put the eye at"));
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    exe = exe.substr(exe.find_last_of(L"\\/") + 1);
    const profile::Profile loaded = profile::Load(dir + L"\\profiles", exe);
    log::Line("profile: %s (%s)", loaded.source.c_str(), loaded.name.c_str());
    const Config config = config::Load(dir, DefaultsOf(loaded));

    const mem::Image image = mem::ThisImage();
    log::Line("image: base %p, PE stamp %08X, size %08X", reinterpret_cast<void*>(image.base), image.timeDateStamp,
              image.sizeOfImage);

#ifdef UHT_DEV_INPUT
    cameraunlock::hooks::InitializeHooksOrThrow();
    // Before isolated input, which takes a second: the game makes its device in its first seconds.
    dev::StartDevHooks(dir);
#endif

    WaitForWindow();
    std::map<std::string, std::string> off;
    // Kept for the session: the view, the lean and the hotkeys read it.
    const profile::Profile& gameProfile = *new profile::Profile(FindInCode(loaded, image, off));
    const auto offOr = [&off](const char* feature, const char* why) { return off.count(feature) ? off.at(feature) : std::string(why); };
    // Before the camera wait: the game asks for its video mode before it makes a camera.
    if (gameProfile.videoModes) video_modes::Start(*gameProfile.videoModes);
    if (gameProfile.widescreen) widescreen::Start(*gameProfile.widescreen, config.widescreen);
    else if (off.count("widescreen")) feature::Off("widescreen", off.at("widescreen"));
    if (gameProfile.entityCull) entity_cull::Start(*gameProfile.entityCull);
    if (gameProfile.glow) glow::Start(*gameProfile.glow, gameProfile.widescreen->device);
#ifdef UHT_DEV_INPUT
    // Manhunt's mode dialog crashes in USER32 with isolated input in, so it goes in once the game has its mode.
    if (gameProfile.videoModes)
        std::thread([dir] {
            const auto since = std::chrono::steady_clock::now();
            for (bool told = false; !video_modes::ModeSet(); std::this_thread::sleep_for(std::chrono::milliseconds(100)))
                if (!told && std::chrono::steady_clock::now() - since > std::chrono::seconds(30)) {
                    told = true;
                    log::Line("input: isolated input waits for the game's video mode, which is not set after 30 s");
                }
            try {
                uht::dev::StartIsolatedInputIfAsked(dir);
            } catch (const std::exception& e) {
                live::Reject(e.what());
            }
        }).detach();
    else
        uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    if (gameProfile.cameraFrame.empty()) {
        // A game that keeps its scene camera in [camera] pointer may make it only when a level loads (Manhunt): the
        // watch binds it then, and the hotkeys and the rest are up from the menu.
        const std::uintptr_t camera = gameProfile.cameraPointer.empty() ? WaitForCamera(image, gameProfile) : 0;
        g_trackers = std::make_unique<uht::view::Trackers>(config);
        view::Install(*g_trackers, config, gameProfile, camera);
        Watch(image, gameProfile);
    } else {
        g_trackers = std::make_unique<uht::view::Trackers>(config);
        frame_view::Install(*g_trackers, config, gameProfile);
    }
    // After the view is in, so the first-person key always finds it.
    std::function<void()> flipFirstPerson;
    if (gameProfile.firstPerson) flipFirstPerson = gameProfile.cameraFrame.empty() ? &view::FlipFirstPerson : &frame_view::FlipFirstPerson;
    hotkeys::Register(config, *g_trackers, gameProfile.ads.has_value(), flipFirstPerson);
    ReportFeatures(gameProfile, off);
    if (gameProfile.frameRate && config.frame_rate_unlock) frame_rate::Start(gameProfile, GameWindow, dir);
    else if (gameProfile.frameRate)
        feature::Off("frame-rate", "FrameRateUnlock is off for this game, so it keeps the frame rate the game holds itself to");
    else feature::Off("frame-rate", offOr("frame-rate", "no profile names the game's own frame limit"));
    // Last: it hooks from a thread of its own once the game has a device.
    if (gameProfile.fxaa) fxaa::Start(gameProfile, config.fxaa);
    else feature::Off("fxaa", offOr("fxaa", "no profile names where the game draws its HUD, which the FXAA pass goes on before"));
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::rw
