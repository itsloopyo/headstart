// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The 32-bit build of the Cry backend is CryEngine 1's (Far Cry, 2004). The
// later CryEngines it shares a profile format with are 64-bit only.

#include <Windows.h>

#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include <cameraunlock/diagnostics/crash_handler.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "cry1_discovery.h"
#include "cry1_view.h"
#include "cry_profile.h"
#include "feature_log.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "hotkeys.h"
#include <cameraunlock/memory/process_memory.h>
#include "trackers.h"

namespace uht {
namespace {

namespace log = cameraunlock::logging;

// Injected while the game is still starting, the engine's DLLs may not all be loaded yet.
constexpr auto kStartupWait = std::chrono::minutes(3);
constexpr auto kRetryEvery = std::chrono::seconds(1);

const cameraunlock::memory::ProcessMemory g_mem;
std::unique_ptr<view::Trackers> g_trackers;

struct Loaded {
    std::unique_ptr<cameraunlock::memory::LoadedModule> image;
    cry1::view::ModuleSpan span;
};

std::optional<Loaded> Module(const wchar_t* name) {
    const HMODULE h = GetModuleHandleW(name);
    if (!h) return std::nullopt;
    Loaded l;
    l.image = std::make_unique<cameraunlock::memory::LoadedModule>(reinterpret_cast<std::uintptr_t>(h));
    l.span = {l.image->Map().base, l.image->Map().end};
    return l;
}

template <class T>
T Need(const cry1::Found<T>& f, const char* what) {
    if (!f.value) throw std::runtime_error(std::string(what) + ": " + f.why);
    return *f.value;
}

// The engine's DLLs, each loaded.
struct Modules {
    Loaded sys, game, script, physics, entity, engine3d, renderer;
};

Modules WaitForModules() {
    const auto started = std::chrono::steady_clock::now();
    for (;;) {
        std::optional<Loaded> sys = Module(L"CrySystem.dll");
        std::optional<Loaded> game = Module(L"CryGame.dll");
        std::optional<Loaded> script = Module(L"CryScriptSystem.dll");
        std::optional<Loaded> physics = Module(L"CryPhysics.dll");
        std::optional<Loaded> entity = Module(L"CryEntitySystem.dll");
        std::optional<Loaded> engine3d = Module(L"Cry3DEngine.dll");
        // r_Driver picks the renderer the game loads. The renderer's SetCamera
        // is where a CCamera's projection is read from (the crosshair and the
        // zoom need it) and its near pass is what draws the weapon, so the
        // backend needs one of the two that draw: XRenderNULL draws nothing.
        std::optional<Loaded> renderer = Module(L"XRenderD3D9.dll");
        if (!renderer) renderer = Module(L"XRenderOGL.dll");
        if (sys && game && script && physics && entity && engine3d && renderer)
            return {std::move(*sys),    std::move(*game),     std::move(*script),  std::move(*physics),
                    std::move(*entity), std::move(*engine3d), std::move(*renderer)};
        if (std::chrono::steady_clock::now() - started > kStartupWait)
            throw std::runtime_error("CrySystem, CryGame, CryScriptSystem, CryPhysics, CryEntitySystem, Cry3DEngine and a renderer "
                                     "(XRenderD3D9 or XRenderOGL) are not all loaded after 3 minutes");
        std::this_thread::sleep_for(kRetryEvery);
    }
}

cry1::view::Engine DiscoverEngine(const Modules& m) {
    cry1::view::Engine engine;
    engine.system = Need(cry1::FindSystem(g_mem, m.sys.image->Map()), "CrySystem.dll");
    engine.game = Need(cry1::FindGameSlots(g_mem, m.game.image->Map()), "CryGame.dll");
    engine.script = Need(cry1::FindScript(g_mem, m.script.image->Map()), "CryScriptSystem.dll");
    engine.physics = Need(cry1::FindPhysics(g_mem, m.sys.image->Map()), "CrySystem.dll");
    engine.rayHit = Need(cry1::FindRayHit(g_mem, m.sys.image->Map()), "CrySystem.dll");
    engine.console = Need(cry1::FindConsole(g_mem, m.game.image->Map()), "CryGame.dll");
    engine.nearPass = Need(cry1::FindNearPass(g_mem, m.renderer.image->Map()), "the renderer");
    engine.camera = Need(cry1::FindCameraLayout(g_mem, m.engine3d.image->Map()), "Cry3DEngine.dll");
    engine.renderer = m.renderer.span;
    engine.crySystem = m.sys.span;
    engine.cryEntity = m.entity.span;
    engine.cry3DEngine = m.engine3d.span;
    // The flashlight is an extra: without it the view still works.
    const auto light = cry1::FindFlashlight(g_mem, m.game.image->Map());
    const auto slots = cry1::FindEntitySlots(g_mem, m.game.image->Map());
    if (light.value && slots.value) {
        engine.flashlight = light.value;
        engine.entitySlots = *slots.value;
        log::Line("discovery: flashlight: GetI3DEngine slot 0x%X, AddDynamicLightSource 0x%X returning to CryGame +0x%X, "
                  "projector angles +0x%X; %zu ISystem getters called with an entity id",
                  light.value->system3DEngineSlot, light.value->addLightSlot,
                  static_cast<unsigned>(light.value->addLightReturn - m.game.span.begin), light.value->projectorAngles,
                  slots.value->idCalls.size());
    } else {
        engine.flashlightWhy = !light.value ? light.why : slots.why;
    }
    engine.cryGame = m.game.span;
    engine.cryScript = m.script.span;
    engine.cryPhysics = m.physics.span;
    return engine;
}

void LogEngine(const cry1::view::Engine& engine, const Modules& m, long long ms) {
    const std::uintptr_t base = m.sys.span.begin;
    log::Line("discovery: CryEngine 1 in %lld ms; CSystem vtable +0x%X, Render slot 0x%X, view camera +0x%X, %zu field getters",
              ms, static_cast<unsigned>(engine.system.vtable - base), engine.system.renderSlot,
              engine.system.cameraOffset, engine.system.getterFields.size());
    log::Line("discovery: IGame IsInMenu slot 0x%X, IsMultiplayer 0x%X; ExecuteBuffer CryScriptSystem +0x%X; "
              "RayWorldIntersection slot 0x%X (objtypes 0x%X, flags 0x%X, hit normal +0x%X); console slot 0x%X, GetCVar 0x%X, ICVar type 0x%X int 0x%X float 0x%X string 0x%X",
              engine.game.isInMenu, engine.game.isMultiplayer, static_cast<unsigned>(engine.script.executeBuffer - m.script.span.begin),
              engine.physics.rayWorldIntersectionSlot, engine.physics.objectTypes, engine.physics.flags, engine.rayHit.normal,
              engine.console.systemConsoleSlot,
              engine.console.getCVarSlot, engine.console.typeSlot, engine.console.intSlot, engine.console.floatSlot, engine.console.stringSlot);

    log::Line("discovery: renderer near pass: GetCamera slot 0x%X, SetCamera slot 0x%X at renderer +0x%X, called back to +0x%X with "
              "the FOV times %.4f; SetCamera reads the view matrix at +0x%X, the FOV at +0x%X and the projection ratio at +0x%X",
              engine.nearPass.getCameraSlot, engine.nearPass.setCameraSlot,
              static_cast<unsigned>(engine.nearPass.setCamera - m.renderer.span.begin),
              static_cast<unsigned>(engine.nearPass.setCameraReturn - m.renderer.span.begin), engine.nearPass.fovScale,
              engine.nearPass.viewMatrix, engine.nearPass.fov, engine.nearPass.projRatio);
    log::Line("discovery: CCamera::Update keeps the place at +0x%X, the angles at +0x%X and the viewport at +0x%X and +0x%X",
              engine.camera.position, engine.camera.angles, engine.camera.width, engine.camera.height);
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exePath = cameraunlock::os::ModuleFilePath(nullptr);
    const std::wstring exe = exePath.substr(exePath.find_last_of(L"\\/") + 1);
    const uht::profile::ExeFacts facts = uht::profile::RunningExe();
    const cry::profile::Profile gameProfile = cry::profile::Load(dir + L"\\profiles", exe, [&] { return facts; });
    const Config config = config::Load(dir, uht::profile::Defaults(gameProfile));
    log::Line("profile: %s %s (product '%s')", gameProfile.source.c_str(), gameProfile.name.c_str(), facts.product.c_str());
#ifdef UHT_DEV_INPUT
    // First, so a rig can drive the game's menus while the engine loads.
    cameraunlock::hooks::InitializeHooksOrThrow();
    dev::StartIsolatedInputIfAsked(dir);
#endif

    const Modules modules = WaitForModules();
    const auto t0 = std::chrono::steady_clock::now();
    const cry1::view::Engine engine = DiscoverEngine(modules);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    LogEngine(engine, modules, static_cast<long long>(ms));

    ::cameraunlock::diagnostics::InstallCrashHandler();
    g_trackers = std::make_unique<view::Trackers>(config);
#ifdef UHT_DEV_INPUT
    cry1::view::SetDevLuaFile(dir + L"\\CameraUnlockLua.txt");
#endif
    cry1::view::Install(engine, g_trackers->Of(0), config, gameProfile);
    hotkeys::Register(config, *g_trackers, gameProfile.ads.has_value());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht
