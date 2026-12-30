// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Unity backend's native half: loaded into the game by Headstart, it waits
// for the game's Mono runtime, loads the managed host from
// host\<net35|net472|legacy>\ beside itself into the root domain and calls
// UniversalHeadTracking.Unity.Entry.Start. Everything else is managed but the
// log, which the host writes through this side, and the aim marker's overlay.

#include <Windows.h>

#include <cstdint>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "dev_frame9.h"
#include "host_choice.h"
#include "marks9.h"
#include "mono_api.h"
#include "paths.h"
#include "quit.h"
#include "renderer.h"
#include "stereo/stereo_d3d12.h"
#include "stereo/stereo_presenter.h"
#include "stereo/stereo_presenter_d3d9.h"
#include "swoop.h"
#include "unity_frame.h"
#include "unity_vr_frames.h"
#include "vr_calls.h"

namespace {

namespace log = cameraunlock::logging;
namespace fs = std::filesystem;

HMODULE g_self = nullptr;
const uht::mono::Api* g_api = nullptr;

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

// GetModuleFileName answers in the \\?\ form when the DLL was loaded by a path
// in that form (Headstart's backend folder comes from Tauri that way), and Mono's
// class libraries reject it: Outer Wilds' Path.Validate threw "path" from
// File.GetLastWriteTimeUtc on the config file.
std::wstring WithoutVerbatimPrefix(const std::wstring& p) {
    if (p.rfind(LR"(\\?\UNC\)", 0) == 0) return L"\\" + p.substr(7);
    if (p.rfind(LR"(\\?\)", 0) == 0) return p.substr(4);
    return p;
}

std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string Utf8(const fs::path& p) { return Utf8(p.wstring()); }

// Mono internal calls the host declares extern. A managed bool arrives as one byte.

// UniversalHeadTracking.Unity.Log.Native: every line the host logs, so the log
// has one writer whichever side the line comes from.
void LogLine(uht::mono::MonoString* text) { log::Text(uht::mono::Text(*g_api, text)); }

// UniversalHeadTracking.Unity.Log.NativeDevBuild: 1 in a dev build, whose host logs as often as a test needs.
int DevBuild() {
#ifdef UHT_DEV_INPUT
    return 1;
#else
    return 0;
#endif
}

// UniversalHeadTracking.Unity.Runtime.Marker.Start/Publish: the renderer the
// game draws with (SystemInfo.graphicsDeviceType), then the aim in the drawn
// view once a frame.
void MarkerStart(uht::mono::MonoString* graphicsDeviceType) {
    const std::string name = uht::mono::Text(*g_api, graphicsDeviceType);
    uht::view::StartAimMarker(uht::unity::RendererNamed(name), name.c_str());
}

void MarkerPublish(std::uint8_t visible, float ndcX, float ndcY, float opacity) {
    uht::view::PublishAimMarker(visible != 0, ndcX, ndcY, opacity);
}

// UniversalHeadTracking.Unity.Stereo: 3D (native/common stereo_presenter.h). One for the process,
// a rebuilt host included.
// Leaked, as the overlays are: taking them down at exit would run under the loader lock.
// g_frames is whichever of the presenters the game's renderer has, with g_stereo for Direct3D 12 as well.
uht::stereo::FramePlans* g_frames = nullptr;
uht::stereo::PresenterD3D11* g_stereo = nullptr;
uht::stereo::PresenterD3D9* g_stereo9 = nullptr;
uht::stereo::PresenterD3D12* g_stereo12 = nullptr;
bool g_stereoShown = false;

// StereoPicturesD3D12's textures. Two pairs: a frame drawn into the one before a change of the
// screen's size is on its way still when the other is made.
struct StereoPair {
    Microsoft::WRL::ComPtr<ID3D12Resource> eyes, hud;
    // The Present from which nothing uses it, 0 while it is in use.
    std::uint64_t goesAt = 0;
};
struct StereoSpent {
    Microsoft::WRL::ComPtr<ID3D12Resource> texture;
    std::uint64_t goesAt;
};
// More than the render thread and the GPU are ever behind the main thread.
constexpr std::uint64_t kPresentsOnTheWay = 60;
std::mutex g_stereoPairsLock;  // guards the three below
StereoPair* const g_stereoPairs = new StereoPair[2];
// Replaced while frames drawn into them may be on their way still.
std::vector<StereoSpent>& g_stereoSpent = *new std::vector<StereoSpent>;
std::uint64_t g_stereoPresents = 0;

struct StereoPlan {
    float horizon;
    float screenAt;
    float hud;
};

void Put(const uht::stereo::Depth& d, StereoPlan& out) {
    out.horizon = static_cast<float>(d.horizon);
    out.screenAt = static_cast<float>(d.screen);
}

bool StereoPresent(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const uht::view::Mark& mark) {
    // The block it would hand a headset's flat picture over in is the VR pictures' for as long as they go out.
    if (uht::unity::vr_frames::Showing()) return false;
    return g_stereo->Present(device, context, screen, mark);
}

void __stdcall StereoEvent(int id) {
    g_stereo->Took(static_cast<uht::stereo::PresenterD3D11::Step>(id % 3), id / 3);
}

bool StereoPresent9(IDirect3DDevice9* device, const uht::view::Mark& mark) {
    return !uht::unity::vr_frames::Showing() && g_stereo9->Present(device, mark);
}

void __stdcall StereoEvent9(int id) { g_stereo9->Took(static_cast<uht::stereo::PresenterD3D9::Step>(id % 3), id / 3); }

bool StereoPresent12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const uht::view::Mark& mark) {
    {
        const std::lock_guard<std::mutex> hold(g_stereoPairsLock);
        const std::uint64_t now = ++g_stereoPresents;
        for (int i = 0; i < 2; ++i)
            if (g_stereoPairs[i].goesAt && g_stereoPairs[i].goesAt <= now) g_stereoPairs[i] = {};
        std::erase_if(g_stereoSpent, [&](const StereoSpent& s) { return s.goesAt <= now; });
    }
    if (uht::unity::vr_frames::Present12(device, queue, screen)) return false;
    return g_stereo12 && g_stereo12->Present(device, queue, screen, mark);
}

// On Unity's render thread, once for each frame: the pair times kSlots plus the slot, or 2 * kSlots
// for a frame that has no pictures.
void __stdcall StereoEvent12(int id) {
    constexpr int kSlots = uht::stereo::PresenterD3D11::kSlots;
    if (id >= 2 * kSlots) {
        g_stereo12->Drew({});
        return;
    }
    StereoPair pair;
    {
        const std::lock_guard<std::mutex> hold(g_stereoPairsLock);
        pair = g_stereoPairs[id / kSlots];
    }
    uht::stereo::Pictures12 frame;
    frame.eyes = pair.eyes.Get();
    frame.hud = pair.hud.Get();
    frame.slot = id % kSlots;
    g_stereo12->Drew(frame);
}

void* StereoEvents12() {
    if (!g_stereo12) g_stereo12 = new uht::stereo::PresenterD3D12(*g_stereo);
    return reinterpret_cast<void*>(&StereoEvent12);
}

// Null when Direct3D refuses it: an exception of ours has nobody to catch it in Mono.
void* StereoMake12(int pair, int which, ID3D12Resource* like) {
    try {
        Microsoft::WRL::ComPtr<ID3D12Device> device;
        if (FAILED(like->GetDevice(IID_PPV_ARGS(&device)))) throw std::runtime_error("a texture of the game's has no Direct3D 12 device");
        const D3D12_RESOURCE_DESC desc = like->GetDesc();
        const bool eyes = which == 0;
        Microsoft::WRL::ComPtr<ID3D12Resource> made =
            uht::stereo::MakeEyes(device.Get(), static_cast<UINT>(desc.Width) * (eyes ? 2 : 1), desc.Height, desc.Format);
        const std::lock_guard<std::mutex> hold(g_stereoPairsLock);
        StereoPair& into = g_stereoPairs[pair];
        into.goesAt = 0;
        Microsoft::WRL::ComPtr<ID3D12Resource>& texture = eyes ? into.eyes : into.hud;
        if (texture) g_stereoSpent.push_back({texture, g_stereoPresents + kPresentsOnTheWay});
        texture = made;
        return made.Get();
    } catch (const std::exception& e) {
        log::Line("3d: %s", e.what());
        return nullptr;
    }
}

void StereoFree12(int pair) {
    const std::lock_guard<std::mutex> hold(g_stereoPairsLock);
    if (g_stereoPairs[pair].eyes) g_stereoPairs[pair].goesAt = g_stereoPresents + kPresentsOnTheWay;
}

void StereoStart(uht::mono::MonoString* graphicsDeviceType) {
    if (g_frames) return;
    const std::wstring settings = uht::stereo::SettingsFile(uht::paths::ForModule(g_self));
    if (uht::unity::RendererNamed(uht::mono::Text(*g_api, graphicsDeviceType)) == uht::view::Renderer::D3D9)
        g_frames = g_stereo9 = new uht::stereo::PresenterD3D9(settings, uht::stereo::HudLayer{}, &uht::view::PresentOurOwn);
    else
        g_frames = g_stereo = new uht::stereo::PresenterD3D11(settings, uht::stereo::HudLayer{}, &uht::view::PresentOurOwn);
}

void StereoUi(std::uint8_t linear, std::uint8_t alphaSquared) { g_frames->HudWrites({linear != 0, alphaSquared != 0}); }

void* StereoEvents() { return reinterpret_cast<void*>(&StereoEvent); }
void* StereoEvents9() { return reinterpret_cast<void*>(&StereoEvent9); }

// On Direct3D 11 and 12 the Present hook goes in with the first frame that wants it, so a game played with 3D and VR off
// never has it.
void SeeFrames() {
    if (g_stereoShown) return;
    g_stereoShown = true;
    if (g_stereo9) uht::view::ComposeD3D9Frames(&StereoPresent9);
    else if (g_stereo12 || uht::unity::vr_frames::Direct3D12()) uht::view::ComposeD3D12Frames(&StereoPresent12);
    else uht::view::ComposeD3D11Frames(&StereoPresent);
}

int StereoBegin(float screenM, StereoPlan* out) {
    if (!g_frames->Wanted()) return -1;
    SeeFrames();
    if (uht::view::AimMarkerSettled() && !uht::view::AimMarkerDraws()) {
        g_frames->Fail("3D: the overlay that shows it did not install");
        return -1;
    }
    const std::optional<uht::stereo::Plan> plan = g_frames->Begin(screenM);
    if (!plan) return -1;
    Put(plan->depth, *out);
    out->hud = static_cast<float>(plan->hud);
    return plan->slot;
}

void StereoAim(int slot, float x, float y, float distance, StereoPlan* out) { Put(g_frames->AimAt(slot, x, y, distance), *out); }

// UniversalHeadTracking.Unity.Runtime.Swoop.Step: the shared first-person swoop
// (native/common swoop.h), one flight per local player, in Unity's frame at the
// boundary. `view` is flight::Flight::View's value. Answers 1 while the camera
// is under way, with `out` set; 0 when it is not; -1 for a player out of range.
// `going` is the flight's way (Flight::Way) after the step.
constexpr int kSwoopPlayers = 4;
uht::flight::Flight g_flights[kSwoopPlayers];

struct SwoopCamera {
    uht::unity::Vector3 position;
    uht::unity::Quaternion rotation;
    float fov;
};

int SwoopStep(int player, double nowMs, int view, const SwoopCamera* game, const SwoopCamera* eye, SwoopCamera* out,
              int* going) {
    using uht::flight::Flight;
    using uht::flight::Flown;
    if (player < 0 || player >= kSwoopPlayers || view < 0 || view > static_cast<int>(Flight::View::Held)) return -1;
    const auto shared = [](const SwoopCamera& c) {
        return Flown{uht::unity::ToShared(c.position), uht::unity::ToShared(c.rotation), c.fov};
    };
    Flown flown;
    Flight& f = g_flights[player];
    const bool flying = f.Step(nowMs, static_cast<Flight::View>(view), shared(*game), shared(*eye), flown);
    *going = static_cast<int>(f.Going());
    if (!flying) return 0;
    out->position = uht::unity::FromShared(flown.location);
    out->rotation = uht::unity::FromShared(flown.rotation);
    out->fov = static_cast<float>(flown.fov);
    return 1;
}

#ifdef UHT_DEV_INPUT
// Dev builds only: with CameraUnlockInput.txt beside this DLL, the game takes its
// keyboard and mouse from that command file. The detours live in core's
// CameraUnlockIsolatedInput.dll, which Start-IsolatedGame -ModHost managed copies
// here, as for the fleet's C# mods (cameraunlock-core Dev/IsolatedInput.cs).
void StartIsolatedInputIfAsked(const fs::path& dir) {
    const fs::path commandFile = dir / L"CameraUnlockInput.txt";
    if (!fs::exists(commandFile)) return;
    const fs::path host = dir / L"CameraUnlockIsolatedInput.dll";
    HMODULE module = LoadLibraryW(host.c_str());
    if (!module) {
        throw std::runtime_error("isolated input was asked for and its host DLL did not load: " + Utf8(host) +
                                 ", Win32 error " + std::to_string(GetLastError()));
    }
    using Start = int(__cdecl*)(const wchar_t*);
    const auto start = reinterpret_cast<Start>(GetProcAddress(module, "CameraUnlockStartIsolatedInput"));
    if (!start) throw std::runtime_error("the isolated input host has no CameraUnlockStartIsolatedInput export: " + Utf8(host));
    const int result = start(commandFile.c_str());
    if (result != 0) {
        throw std::runtime_error("the isolated input host did not start (it answered " + std::to_string(result) +
                                 "; CameraUnlockIsolatedInput.log beside it has the reason)");
    }
    log::Line("isolated input: the game takes its keyboard and mouse from %s, not from the real devices",
              Utf8(commandFile).c_str());
}
#endif

// A game built with managed code stripping can ship an mscorlib without types every
// assembly the host loads names. Mono aborts the whole game on the first one it cannot
// resolve (mono_assembly_load_friends), so they are asked for before anything is loaded.
// Dorfromantik's corlib lacks all of these. The net35 host carries no
// TargetFrameworkAttribute, which the legacy runtime's corlib does not have.
void RequireFullCorlib(const uht::mono::Api& api) {
    struct Needed {
        const char* space;
        const char* name;
        bool net472Only;
    };
    static const Needed kNeeded[] = {
        {"System.Runtime.CompilerServices", "CompilationRelaxationsAttribute", false},
        {"System.Diagnostics", "DebuggableAttribute", false},
        {"System.Reflection", "AssemblyTitleAttribute", false},
        {"System.Reflection", "MethodBody", false},
        {"System.Runtime.Versioning", "TargetFrameworkAttribute", true},
    };
    uht::mono::MonoImage* corlib = api.get_corlib();
    std::string missing;
    for (const Needed& t : kNeeded) {
        if ((t.net472Only && !api.bleedingEdge) || api.class_from_name(corlib, t.space, t.name)) continue;
        missing += missing.empty() ? "" : ", ";
        missing += std::string(t.space) + "." + t.name;
    }
    if (missing.empty()) return;
    throw std::runtime_error("this game ships a stripped mscorlib (managed code stripping removed " + missing +
                             "), which the managed host and Harmony need; loading the host would abort the game, so "
                             "it is not loaded");
}

// UniversalHeadTracking.Unity.RenderThread.Watch/Mark of the Unity 4 host (marks9.h).
std::uint8_t WatchClears(IUnknown* texture) {
    try {
        uht::unity::marks9::Watch(texture);
        return 1;
    } catch (const std::exception& e) {
        log::Line("render: %s", e.what());
        return 0;
    }
}

float MarkClear(void* call, int id) { return uht::unity::marks9::Mark(reinterpret_cast<uht::unity::marks9::EventFn>(call), id); }

void RegisterInternalCalls(const uht::mono::Api& api) {
    api.add_internal_call("UniversalHeadTracking.Unity.Log::Native", reinterpret_cast<const void*>(&LogLine));
    api.add_internal_call("UniversalHeadTracking.Unity.Log::NativeDevBuild", reinterpret_cast<const void*>(&DevBuild));
    api.add_internal_call("UniversalHeadTracking.Unity.Host::LeaveDpiToWindows", reinterpret_cast<const void*>(&uht::unity::LeaveDpiToWindows));
    api.add_internal_call("UniversalHeadTracking.Unity.Host::GiveDpiBack", reinterpret_cast<const void*>(&uht::unity::GiveDpiBack));
    api.add_internal_call("UniversalHeadTracking.Unity.Runtime.Marker::Start", reinterpret_cast<const void*>(&MarkerStart));
    api.add_internal_call("UniversalHeadTracking.Unity.Runtime.Marker::Publish", reinterpret_cast<const void*>(&MarkerPublish));
    api.add_internal_call("UniversalHeadTracking.Unity.Runtime.Swoop::Step", reinterpret_cast<const void*>(&SwoopStep));
    api.add_internal_call("UniversalHeadTracking.Unity.RenderThread::Watch", reinterpret_cast<const void*>(&WatchClears));
    api.add_internal_call("UniversalHeadTracking.Unity.RenderThread::Mark", reinterpret_cast<const void*>(&MarkClear));
    api.add_internal_call("UniversalHeadTracking.Unity.Stereo::Start", reinterpret_cast<const void*>(&StereoStart));
    api.add_internal_call("UniversalHeadTracking.Unity.Stereo::Ui", reinterpret_cast<const void*>(&StereoUi));
    api.add_internal_call("UniversalHeadTracking.Unity.StereoPicturesD3D11::Events", reinterpret_cast<const void*>(&StereoEvents));
    api.add_internal_call("UniversalHeadTracking.Unity.StereoPicturesD3D9::Events", reinterpret_cast<const void*>(&StereoEvents9));
    api.add_internal_call("UniversalHeadTracking.Unity.StereoPicturesD3D12::Events", reinterpret_cast<const void*>(&StereoEvents12));
    api.add_internal_call("UniversalHeadTracking.Unity.StereoPicturesD3D12::Make", reinterpret_cast<const void*>(&StereoMake12));
    api.add_internal_call("UniversalHeadTracking.Unity.StereoPicturesD3D12::Free", reinterpret_cast<const void*>(&StereoFree12));
    api.add_internal_call("UniversalHeadTracking.Unity.Stereo::Begin", reinterpret_cast<const void*>(&StereoBegin));
    api.add_internal_call("UniversalHeadTracking.Unity.Stereo::Aim", reinterpret_cast<const void*>(&StereoAim));
    uht::unity::vr_calls::Register(api);
    uht::unity::vr_frames::Hooks hooks;
    hooks.standAside = [] {
        if (g_stereo12) g_stereo12->Release();
        else if (g_stereo) g_stereo->LetGo();
        else if (g_stereo9) g_stereo9->LetGo();
    };
    hooks.compose12 = &SeeFrames;
    uht::unity::vr_frames::Begin(hooks);
}

// Loads the managed host in `hostDir` into the domain and answers its Entry.Start.
uht::mono::MonoMethod* LoadHost(const uht::mono::Api& api, uht::mono::MonoDomain* domain, const fs::path& hostDir) {
    const fs::path host = hostDir / L"UniversalHeadTracking.Unity.dll";
    if (!fs::is_regular_file(host)) throw std::runtime_error("the managed host is missing: " + Utf8(host));

    // Mono resolves an assembly's references among those already loaded into the
    // domain, so the host's dependencies go in first.
    std::vector<fs::path> dependencies;
    for (const fs::directory_entry& e : fs::directory_iterator(hostDir)) {
        if (e.path().extension() == L".dll" && e.path() != host) dependencies.push_back(e.path());
    }
    for (const fs::path& dll : dependencies) {
        if (!api.domain_assembly_open(domain, Utf8(dll).c_str())) throw std::runtime_error("Mono could not load " + Utf8(dll));
    }
    uht::mono::MonoAssembly* assembly = api.domain_assembly_open(domain, Utf8(host).c_str());
    if (!assembly) throw std::runtime_error("Mono could not load " + Utf8(host));
    uht::mono::MonoClass* entry = api.class_from_name(api.assembly_get_image(assembly), "UniversalHeadTracking.Unity", "Entry");
    if (!entry) throw std::runtime_error("UniversalHeadTracking.Unity.Entry is not in the host");
    uht::mono::MonoMethod* start = api.class_get_method_from_name(entry, "Start", 3);
    if (!start) throw std::runtime_error("Entry.Start(string, string, string) is not in the host");
    return start;
}

void StartHost(const uht::mono::Api& api, uht::mono::MonoDomain* domain, uht::mono::MonoMethod* start, const fs::path& dir) {
    // The settings file is where uht::paths puts it, which the managed host can't work out.
    const std::wstring settings = uht::paths::ForModule(g_self).Settings(uht::paths::ExeStem());
    void* args[3] = {api.string_new(domain, Utf8(dir).c_str()), api.string_new(domain, Utf8(settings).c_str()),
                     api.string_new(domain, Utf8(WithoutVerbatimPrefix(ModulePath(nullptr))).c_str())};
    uht::mono::MonoObject* exception = nullptr;
    api.runtime_invoke(start, nullptr, args, &exception);
    if (exception) throw std::runtime_error("Entry.Start threw: " + uht::mono::Describe(api, exception));
}

// host\legacy is the Unity host built against Unity 4, whose Camera has no onPreCull. Which host a
// game on the .NET 3.5 runtime gets is read off the game's own Managed\UnityEngine.dll.
const wchar_t* ChooseHost(const uht::mono::Api& api, uht::mono::MonoDomain* domain) {
    if (api.bleedingEdge) return uht::unity::HostFolder(true, false, std::nullopt);
    const fs::path exe = WithoutVerbatimPrefix(ModulePath(nullptr));
    const fs::path managed = exe.parent_path() / (exe.stem().wstring() + L"_Data") / L"Managed";
    const fs::path engine = managed / L"UnityEngine.dll";
    if (!fs::is_regular_file(engine))
        throw std::runtime_error("the game has no " + Utf8(engine) + ", so which Unity this is cannot be told; no managed host is loaded");
    if (fs::is_regular_file(managed / L"UnityEngine.CoreModule.dll")) return uht::unity::HostFolder(false, true, std::nullopt);
    uht::mono::MonoAssembly* assembly = api.domain_assembly_open(domain, Utf8(engine).c_str());
    if (!assembly) throw std::runtime_error("Mono could not open " + Utf8(engine) + ", so which Unity this is cannot be told; no managed host is loaded");
    uht::mono::MonoClass* camera = api.class_from_name(api.assembly_get_image(assembly), "UnityEngine", "Camera");
    std::optional<bool> onPreCull;
    if (camera) onPreCull = api.class_get_field_from_name(camera, "onPreCull") != nullptr;
    const wchar_t* folder = uht::unity::HostFolder(false, false, onPreCull);
    if (!*onPreCull) log::Line("discovery: UnityEngine.Camera has no onPreCull (Unity 4), so the Unity 4 host");
    return folder;
}

void Attach(const uht::mono::Api& api, uht::mono::MonoDomain* domain, const fs::path& dir) {
    log::Line("discovery: %s (%s class libraries)", Utf8(api.moduleName).c_str(), api.bleedingEdge ? ".NET 4.x" : ".NET 3.5");
    api.thread_attach(domain);
    RequireFullCorlib(api);
    g_api = &api;
    cameraunlock::hooks::InitializeHooksOrThrow();
    RegisterInternalCalls(api);

    const fs::path hostDir = dir / L"host" / ChooseHost(api, domain);
    uht::mono::MonoMethod* start = LoadHost(api, domain, hostDir);
    log::Line("backend: managed host %s", Utf8(hostDir).c_str());
    StartHost(api, domain, start, dir);
}

void Run(const fs::path& dir) {
    log::Line("backend: Unity, %s", Utf8(ModulePath(nullptr)).c_str());
#ifdef UHT_DEV_INPUT
    StartIsolatedInputIfAsked(dir);
    uht::view::ReadD3D9Frames([](void* device) {
        static const std::wstring folder = fs::path(ModulePath(g_self)).parent_path();
        uht::dev::SaveFrameIfAsked(static_cast<IDirect3DDevice9*>(device), folder);
    });
#endif
    if (GetModuleHandleW(L"GameAssembly.dll")) {
        throw std::runtime_error("this is an IL2CPP build (GameAssembly.dll is loaded); the Unity backend runs Mono games only");
    }

    if (!uht::mono::Up()) log::Line("discovery: waiting for the Mono runtime");
    uht::mono::WhenUp([&](const uht::mono::Api& api, uht::mono::MonoDomain* domain) { Attach(api, domain, dir); });
}

DWORD WINAPI Main(LPVOID) {
    if (!uht::paths::OpenGameLog(g_self)) return 0;
    const fs::path dir = fs::path(WithoutVerbatimPrefix(ModulePath(g_self))).parent_path();
    try {
        Run(dir);
    } catch (const std::exception& e) {
        log::Line("FATAL: %s", e.what());
    }
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = module;
        DisableThreadLibraryCalls(module);
        // Module enumeration and the Mono calls may not run under the loader lock.
        if (HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr)) CloseHandle(thread);
    }
    return TRUE;
}
