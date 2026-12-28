// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// A plugin for Euro Truck Simulator 2 and American Truck Simulator on SCS Software's own SDK.
// The game loads it from its plugins folder and asks it for input every frame, as it would a
// joystick; the inputs are the head pose, which the game's own head tracking draws. Nothing of
// the game is hooked or written until 3D or VR is on (two_eyes.h).

#ifdef _WIN32
#include <Windows.h>

#include "stereo/stereo_settings.h"
#include "two_eyes.h"
#else
#include <dlfcn.h>
#endif

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "backend_fatal.h"
#include "config.h"
#include "device.h"
#ifdef UHT_DEV_INPUT
#include <cameraunlock/hooks/hook_manager.h>

#include "dev_input.h"
#endif
#include "feature_log.h"
#include "hotkeys.h"
#include "paths.h"
#include "pose_applier.h"
#include "scssdk_input.h"
#include "trackers.h"
#include "truckersmp.h"

namespace uht::prism3d {
namespace {

namespace log = cameraunlock::logging;

std::unique_ptr<view::Trackers> g_trackers;
std::unique_ptr<view::PoseApplier> g_applier;
#ifdef _WIN32
// Never destroyed: its thread and what it holds on the graphics card go with the game's process.
TwoEyes* g_eyes = nullptr;
#endif
// The game's thread only, all of these.
bool g_started = false;
bool g_failed = false;
bool g_truckersmp = false;
Inputs g_frame;
std::size_t g_next = 0;
bool g_frame_read = true;

constexpr const char* kTruckersMp = "TruckersMP is running in the game, and it can ban players who use tools that change the game";

// Every letter acts in the game, and Ctrl and Shift change gear, so no chord is free. Page Up
// changes the radio station. End and Scroll Lock do nothing while driving (the stock
// controls.sii of Euro Truck Simulator 2 1.62).
GameDefaults Defaults() {
    GameDefaults d;
    d.toggleKey = "End";
    d.cycleTrackingModeKey = "ScrollLock";
    d.cutscenesOff = "the game turns its own head tracking on and off, and tells the plugin nothing of cutscenes";
    return d;
}

void LogFeatures() {
    feature::Off("head", "the SDK gives no way to turn the driver's head");
    feature::Off("crosshair", "a truck has no crosshair");
    feature::Off("light-follow", "nothing the player carries gives light");
    feature::Off("lean-collision", "the SDK has no world query, so a lean is held only by the lean limits");
    feature::Off("ads", "a truck has no sights");
    feature::Off("zoom", "the SDK does not tell a plugin the field of view");
    feature::Off("first-person", "the game draws its own view from the driver's seat");
}

Inputs ReadHead() {
    if (!g_truckersmp && truckersmp::Loaded()) {
        g_truckersmp = true;
        log::Line("plugin: %s, so head tracking is off until the game is started again", kTruckersMp);
    }
    if (g_truckersmp) return {};
    std::optional<Inputs> inside;
    const char* held = "";
#ifdef _WIN32
    if (g_eyes) inside = g_eyes->Head();
    if (inside) held = headset::kInside;
#endif
    // A clean view at the origin: only the pose the applier settles on is wanted.
    Vec3 location{};
    Rot rotation{};
    g_applier->Compute(1, location, rotation, view::DrawnFov(0.0), [held] { return std::string(held); }, {});
    if (inside) return *inside;
    pose::HeadPose head;
    return g_applier->Last(head) && pose::Finite(head) ? ToGame(head) : Inputs{};
}

SCSAPI_RESULT NextInput(scs_input_event_t* const event, const scs_u32_t flags, const scs_context_t) {
    // The game starts its reading over, with first_in_frame set, after every input whose value
    // changed. It gets the same pose until it has read the whole of it: a new one each time
    // changes again and the game's frame never ends (Euro Truck Simulator 2 1.62, 2026-12-21).
    if (flags & SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame) {
        g_next = 0;
        if (g_frame_read || flags & SCS_INPUT_EVENT_CALLBACK_FLAG_first_after_activation) g_frame = ReadHead();
        g_frame_read = false;
    }
    if (g_next >= kInputs) {
        g_frame_read = true;
        return SCS_RESULT_not_found;
    }
    event->input_index = static_cast<scs_u32_t>(g_next);
    if (g_next == 0)
        event->value_bool.value = g_frame.on ? 1 : 0;
    else
        event->value_float.value = g_frame.axes[g_next - 1];
    ++g_next;
    return SCS_RESULT_ok;
}

SCSAPI_VOID ActiveChanged(const scs_u8_t active, const scs_context_t) {
    if (active)
        log::Line("plugin: the game reads the head tracking device");
    else
        log::Line("plugin: the game stopped reading the head tracking device");
}

scs_result_t RegisterDevice(const scs_input_init_params_v100_t& params) {
    std::array<scs_input_device_input_t, kInputs> inputs{};
    for (std::size_t i = 0; i < kInputs; ++i) {
        inputs[i].name = kInputNames[i];
        inputs[i].display_name = kInputNames[i];
        inputs[i].value_type = i == 0 ? SCS_VALUE_TYPE_bool : SCS_VALUE_TYPE_float;
    }
    scs_input_device_t device{};
    device.name = kDeviceName;
    device.display_name = "HeadStart Head Tracking";
    // A generic device is taken for a new controller: the game stops to ask whether it should
    // move the mouse cursor.
    device.type = SCS_INPUT_DEVICE_TYPE_semantical;
    device.input_count = kInputs;
    device.inputs = inputs.data();
    device.input_active_callback = ActiveChanged;
    device.input_event_callback = NextInput;
    return params.register_device(&device);
}

// The game unloads its plugins as it closes, on `sdk reinit` and when they fail to start, with the
// tracker's and the hotkeys' threads still in this library, so it stays for as long as the game.
paths::Module Pin() {
#ifdef _WIN32
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<const wchar_t*>(&Pin), &self))
        throw std::runtime_error("GetModuleHandleExW failed, error " + std::to_string(GetLastError()));
    return self;
#else
    // By the name it was loaded by, which is how the loader knows it.
    Dl_info self{};
    if (!dladdr(reinterpret_cast<const void*>(&Pin), &self) || !dlopen(self.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE))
        throw std::runtime_error("the plugin could not keep itself loaded");
    return nullptr;
#endif
}

std::wstring Folder([[maybe_unused]] paths::Module self) {
#ifdef _WIN32
    return cameraunlock::os::SelfModuleDirectory(self);
#else
    return cameraunlock::os::SelfModuleDirectory();
#endif
}

void Start(paths::Module self) {
    const std::wstring dir = Folder(self);
    const Config config = config::Load(dir, Defaults());
    view::SetTrackingEnabled(config.enable_on_startup);
    // The view rides in a cab that banks and climbs with the road, so the head turns and
    // leans in the cab.
    view::PinWorldSpaceYaw(false);
    g_trackers = std::make_unique<view::Trackers>(config);
    g_applier = std::make_unique<view::PoseApplier>(g_trackers->Of(0));
    g_applier->SetHorizonLean(false);
    g_applier->SetZoomCompensation(false);
    LogFeatures();
    hotkeys::Register(config, *g_trackers, false);
#ifdef _WIN32
    if (const char* const why = HeldBack(paths::ExeStem())) {
        feature::Off("stereo", why);
    } else {
        g_eyes = new TwoEyes(stereo::SettingsFile(paths::ForModule(self)));
        g_eyes->Start();
    }
#endif
    log::Line("plugin: ready, tracking %s; the game asks before it lets plugins run", config.enable_on_startup ? "on" : "off until the toggle key");
}

bool StartOnce() {
    if (g_started) return true;
    if (g_failed) return false;
    try {
        const paths::Module self = Pin();
        if (!paths::OpenGameLog(self)) return false;
        if (truckersmp::Loaded()) throw std::runtime_error(std::string(kTruckersMp) + ", so head tracking does not run");
        // Start leaves its threads running when it throws part way, so it is never run twice.
        g_failed = true;
        Start(self);
        g_started = true;
    } catch (const std::exception& e) {
        BackendFatal(e);
    }
    return g_started;
}

scs_result_t Init(const scs_u32_t version, const scs_input_init_params_t* const params) {
    if (version != SCS_INPUT_VERSION_1_00) return SCS_RESULT_unsupported;
    const auto& v100 = *static_cast<const scs_input_init_params_v100_t*>(params);
    if (!StartOnce()) {
        v100.common.log(SCS_LOG_TYPE_error, log::IsOpen() ? "[headstart] head tracking did not start; HeadStart's log for this game says why"
                                                          : "[headstart] head tracking did not start, as HeadStart's log for this game could not be opened");
        return SCS_RESULT_generic_error;
    }
    const scs_result_t registered = RegisterDevice(v100);
    if (registered != SCS_RESULT_ok) {
        log::Line("FATAL: the game refused the head tracking device, result %d", registered);
        return registered;
    }
    log::Line("backend: running, the game took the head tracking device");
    return SCS_RESULT_ok;
}

}  // namespace
}  // namespace uht::prism3d

// The two functions the game looks up by name: plugin.def exports them on Windows.
#ifdef _WIN32
#define UHT_SDK_ENTRY
#else
#define UHT_SDK_ENTRY __attribute__((visibility("default")))
#endif

UHT_SDK_ENTRY SCSAPI_RESULT scs_input_init(const scs_u32_t version, const scs_input_init_params_t* const params) {
    return uht::prism3d::Init(version, params);
}

UHT_SDK_ENTRY SCSAPI_VOID scs_input_shutdown(void) {}

#ifdef UHT_DEV_INPUT
namespace {

// The game asks the player about plugins before it calls scs_input_init, and a test has to answer.
DWORD WINAPI StartTestInput(LPVOID module) {
    const HMODULE self = static_cast<HMODULE>(module);
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    if (GetFileAttributesW((dir + L"\\CameraUnlockInput.txt").c_str()) == INVALID_FILE_ATTRIBUTES || !uht::paths::OpenGameLog(self)) return 0;
    try {
        cameraunlock::hooks::InitializeHooksOrThrow();
        uht::dev::StartIsolatedInputIfAsked(dir);
    } catch (const std::exception& e) {
        uht::BackendFatal(e);
    }
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH)
        if (const HANDLE thread = CreateThread(nullptr, 0, StartTestInput, module, 0, nullptr)) CloseHandle(thread);
    return TRUE;
}
#endif
