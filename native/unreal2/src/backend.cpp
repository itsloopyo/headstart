// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "backend.h"

#include <chrono>
#include <cstdio>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "calibrate.h"
#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_console.h"
#include "dev_input.h"
#endif
#include "discovery.h"
#include "hotkeys.h"
#include "image.h"
#include "player_view.h"
#include "pose_applier.h"
#include "profile.h"
#include "reflection.h"
#include "reticle.h"

namespace uht::ue2 {
namespace {

namespace log = cameraunlock::logging;

constexpr auto kCalibrateFor = std::chrono::minutes(5);
constexpr auto kControllerLog = std::chrono::seconds(30);
constexpr auto kPollEvery = std::chrono::milliseconds(500);
constexpr std::uintptr_t kArrayBytes = 12;  // TArray: {Data, Num, Max}
constexpr std::uint32_t kVtableSlots = 256;

// Milliseconds since it was made, for the log.
class Stopwatch {
public:
    long long Ms() const { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_).count(); }

private:
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

struct Module {
    HMODULE handle = nullptr;
    Span image;
    std::vector<Span> writable;
};

Module Sections(HMODULE handle) {
    Module m;
    m.handle = handle;
    const auto base = reinterpret_cast<std::uintptr_t>(handle);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    m.image = {base, base + nt->OptionalHeader.SizeOfImage};
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s)
        if (s->Characteristics & IMAGE_SCN_MEM_WRITE)
            m.writable.push_back({base + s->VirtualAddress, base + s->VirtualAddress + s->Misc.VirtualSize});
    return m;
}

std::string FileOf(HMODULE m) {
    const std::wstring path = cameraunlock::os::ModuleFilePath(m);
    return profile::Narrow(path.substr(path.find_last_of(L"\\/") + 1));
}

Layout CalibrateWhenReady(const std::vector<Span>& names, const std::vector<Span>& objects) {
    const auto started = std::chrono::steady_clock::now();
    std::string last;
    while (true) {
        const Stopwatch took;
        const Calibration c = Calibrate(names, objects);
        if (c.layout) {
            log::Line("calibration: done in %lld ms", took.Ms());
            return *c.layout;
        }
        if (!c.retry) throw std::runtime_error("calibration: " + c.why);
        if (c.why != last) log::Line("calibration: not yet (%s); trying again", c.why.c_str());
        last = c.why;
        if (std::chrono::steady_clock::now() - started > kCalibrateFor)
            throw std::runtime_error("calibration: the engine was not ready within 5 minutes: " + c.why);
        std::this_thread::sleep_for(kPollEvery);
    }
}

// The controller the viewport draws for: a PlayerController in UE2, the
// PlayerPawn itself in UE1, with a Player (its viewport) set.
std::uintptr_t WaitForController(const Reflection& refl) {
    auto lastLog = std::chrono::steady_clock::now() - kControllerLog;
    while (true) {
        const std::int32_t count = refl.ObjectCount();
        for (std::int32_t i = 0; i < count; ++i) {
            const std::uintptr_t o = refl.Object(i);
            if (!o || !(refl.IsA(o, "PlayerController") || refl.IsA(o, "PlayerPawn"))) continue;
            const auto player = refl.FindProperty(refl.Class(o), "Player");
            if (!player || !Ptr(o + player->offset)) continue;
            log::Line("view: the viewport's controller is %s (%s)", refl.PathName(o).c_str(), refl.ClassName(o).c_str());
            return o;
        }
        if (std::chrono::steady_clock::now() - lastLog >= kControllerLog) {
            log::Line("view: no player controller with a viewport yet; looking every %lld ms", static_cast<long long>(kPollEvery.count()));
            lastLog = std::chrono::steady_clock::now();
        }
        std::this_thread::sleep_for(kPollEvery);
    }
}

std::unique_ptr<view::Trackers> g_trackers;

std::uintptr_t Export(HMODULE module, const char* name) {
    const FARPROC p = GetProcAddress(module, name);
    if (!p) throw std::runtime_error(FileOf(module) + " does not export " + name);
    return reinterpret_cast<std::uintptr_t>(p);
}

// Stock Core.dll exports UObject's vtable and ProcessEvent; its slot is where
// the one meets the other.
std::uint32_t ExportedProcessEventSlot(HMODULE core) {
    const std::uintptr_t pe = Body(Export(core, "?ProcessEvent@UObject@@UAEXPAVUFunction@@PAX1@Z"));
    const auto* vtable = reinterpret_cast<const std::uintptr_t*>(Export(core, "??_7UObject@@6B@"));
    for (std::uint32_t i = 0; i < kVtableSlots; ++i)
        if (Body(vtable[i]) == pe) {
            log::Line("discovery: ProcessEvent is UObject's vtable +0x%x (Core.dll exports)", i * 4);
            return i * 4;
        }
    throw std::runtime_error("ProcessEvent is not among the first 256 entries of UObject's exported vtable");
}

// Unreal Engine 2 makes its player's view as an FCameraSceneNode; Unreal
// Engine 1 has Render.dll make a master frame. Render.dll is loaded by the
// engine as it starts, so this waits for a controller with a viewport first.
player_view::Entry StockEntry(HMODULE engineDll) {
    if (const FARPROC p = GetProcAddress(engineDll, "??0FCameraSceneNode@@QAE@PAVUViewport@@PAVAActor@@VFVector@@VFRotator@@M@Z"))
        return {player_view::Entry::Kind::CameraSceneNode, Body(reinterpret_cast<std::uintptr_t>(p)), "FCameraSceneNode constructor (Engine.dll)"};
    const HMODULE render = GetModuleHandleW(L"Render.dll");
    if (!render) throw std::runtime_error("Engine.dll exports no FCameraSceneNode constructor and Render.dll is not loaded");
    return {player_view::Entry::Kind::MasterFrame,
            Body(Export(render, "?CreateMasterFrame@URender@@UAEPAUFSceneNode@@PAVUViewport@@VFVector@@VFRotator@@PAUFScreenBounds@@@Z")),
            "URender::CreateMasterFrame (Render.dll)"};
}

// Thief: Deadly Shadows links the engine into an executable that names no
// scene node type. Its FCameraSceneNode constructor takes a viewport, view
// actor, eye, rotation and FOV (kCameraSceneNodePops) and reads the viewport actor's
// RendMap. PlayerController's script properties are linked once Engine's
// package loads, which can be after calibration.
player_view::Entry CameraSceneNodeByRendMap(const Reflection& refl, const source::Image& image) {
    const auto started = std::chrono::steady_clock::now();
    std::optional<Property> rendMap;
    while (true) {
        if (const std::uintptr_t controller = refl.FindObject("Class", "PlayerController")) rendMap = refl.FindProperty(controller, "RendMap");
        if (rendMap) break;
        if (std::chrono::steady_clock::now() - started > kCalibrateFor)
            throw std::runtime_error("PlayerController.RendMap, which FCameraSceneNode is found by, was not loaded within 5 minutes");
        refl.Forget();
        std::this_thread::sleep_for(kPollEvery);
    }
    const Stopwatch took;
    const std::vector<std::uint32_t> readers = FindReaders(image, static_cast<std::uint32_t>(rendMap->offset), kCameraSceneNodePops);
    log::Line("discovery: %lld ms for the functions that read PlayerController.RendMap (+0x%x)", took.Ms(), rendMap->offset);
    char what[160];
    if (readers.size() != 1) {
        std::snprintf(what, sizeof(what), " functions pop 0x24 bytes and read PlayerController.RendMap (+0x%x), not one FCameraSceneNode constructor",
                      rendMap->offset);
        throw std::runtime_error(std::to_string(readers.size()) + what);
    }
    std::snprintf(what, sizeof(what), "FCameraSceneNode constructor (RVA 0x%x, reads RendMap +0x%x)", readers[0] - image.Base(), rendMap->offset);
    return {player_view::Entry::Kind::CameraSceneNode, readers[0], what};
}

void LogLayout(const Layout& l, const Reflection& r, const Module& core) {
    log::Line("  names at RVA 0x%x (%d, %s text at +0x%x), objects at RVA 0x%x (%d)", l.names - core.image.begin, r.NameCount(),
              l.wideNames ? "UTF-16" : "ASCII", l.nameText, l.objects - core.image.begin, r.ObjectCount());
    log::Line("  UObject: Outer +0x%x, Name +0x%x (%d bytes), Class +0x%x", l.outer, l.name, l.nameSize, l.cls);
    log::Line("  UField Next +0x%x, UStruct SuperField +0x%x, Children +0x%x", l.next, l.super, l.children);
    log::Line("  UProperty: ArrayDim +0x%x, ElementSize +0x%x, PropertyFlags +0x%x, Offset +0x%x, the next field +0x%x", l.arrayDim,
              l.elementSize, l.flags, l.offset, l.propertyExtra);
}

// Where calibration looks for the name array and the object array. Stock
// Core.dll exports both; an engine linked into the executable is searched for
// them through its writable sections.
struct ArraySpans {
    std::vector<Span> names, objects;
};

ArraySpans FindArraySpans(HMODULE coreDll, const Module& core) {
    if (coreDll) {
        const std::uintptr_t n = Export(coreDll, "?Names@FName@@0V?$TArray@PAUFNameEntry@@@@A");
        const std::uintptr_t o = Export(coreDll, "?GObjObjects@UObject@@0V?$TArray@PAVUObject@@@@A");
        return {{{n, n + kArrayBytes}}, {{o, o + kArrayBytes}}};
    }
    if (core.writable.empty()) throw std::runtime_error(FileOf(core.handle) + " has no writable section to search for the name and object arrays");
    return {core.writable, core.writable};
}

std::uint32_t FindSlot(HMODULE coreDll, const source::Image& engineImage) {
    if (coreDll) return ExportedProcessEventSlot(coreDll);
    const Stopwatch took;
    const ProcessEventSlot found = FindProcessEventSlot(engineImage);
    log::Line("discovery: %lld ms", took.Ms());
    for (const std::string& line : Describe(found, engineImage)) log::Line("  %s", line.c_str());
    return found.offset;
}

// An engine linked into the executable exports nothing: the scene node the
// player's view is made as is found by its RTTI, or with none by RendMap.
player_view::Entry LinkedEntry(const Profile& gameProfile, const Reflection& refl, const source::Image& engineImage) {
    const std::vector<Constructor> players = FindConstructors(engineImage, kPlayerSceneNodeType, kLeastSceneNodePops);
    if (gameProfile.cameraSceneNode) {
        // An FPlayerSceneNode constructor stores the FCameraSceneNode vtable too, on its way; the plain
        // camera's constructors are the ones that do not also make a player's node.
        std::vector<Constructor> cameras;
        for (const Constructor& c : FindConstructors(engineImage, kCameraSceneNodeType, kLeastSceneNodePops)) {
            bool player = false;
            for (const Constructor& p : players) player = player || p.entry == c.entry;
            if (!player) cameras.push_back(c);
        }
        return player_view::FromConstructors(cameras, "FCameraSceneNode (the profile's scene_node)");
    }
    if (!players.empty()) return player_view::FromConstructors(players, "FPlayerSceneNode");
    if (!engineImage.Vtables(kCameraSceneNodeType).empty())
        return player_view::FromConstructors(FindConstructors(engineImage, kCameraSceneNodeType, kLeastSceneNodePops), "FCameraSceneNode");
    if (engineImage.Vtables(kPlayerSceneNodeType).empty()) return CameraSceneNodeByRendMap(refl, engineImage);
    throw std::runtime_error("the executable names FPlayerSceneNode but no constructor of it stores its vtable");
}

player_view::Entry FindEntry(const Profile& gameProfile, HMODULE engineDll, const Reflection& refl, const source::Image& engineImage) {
    if (!engineDll) return LinkedEntry(gameProfile, refl, engineImage);
    if (gameProfile.cameraSceneNode)
        throw std::runtime_error("[view] scene_node = \"camera\" is for a game with its engine in the exe; this one has Engine.dll, "
                                 "whose exported constructor is taken");
    WaitForController(refl);
    return StockEntry(engineDll);
}

// What the profile's [reticle] is moved through, found for its kind.
reticle::Hooks FindReticleHooks(const Profile& gameProfile, HMODULE engineDll, const Module& engine, const source::Image& engineImage) {
    reticle::Hooks hooks;
    if (!gameProfile.reticle) return hooks;
    const Reticle& reticle = *gameProfile.reticle;
    if (reticle.material) {
        if (!engineDll) throw std::runtime_error("[reticle] material needs Engine.dll's exported UCanvas::DrawTile, and this game has no Engine.dll");
        hooks.canvasDrawTile = Body(Export(engineDll, "?DrawTile@UCanvas@@UAEXPAVUMaterial@@MMMMMMMMMVFPlane@@1@Z"));
    }
    if (reticle.window) {
        const HMODULE extension = GetModuleHandleW(L"Extension.dll");
        if (!extension) throw std::runtime_error("[reticle] window needs Extension.dll's exported XWindow::ConfigureChild, and Extension.dll is not loaded");
        hooks.windowConfigureChild = Body(Export(extension, "?ConfigureChild@XWindow@@QAEXMMMM@Z"));
    }
    if (reticle.flash) {
        const Stopwatch took;
        const std::vector<std::uint32_t> found = FindSwfSetVariable(engineImage);
        if (found.size() != 1)
            throw std::runtime_error("[reticle] flash_clip needs gameswf's one set_variable(const char*, const char*), and " + FileOf(engine.handle) +
                                     " has " + std::to_string(found.size()));
        hooks.swfSetVariable = found[0];
        log::Line("discovery: %lld ms for gameswf's set_variable (RVA 0x%x)", took.Ms(),
                  static_cast<unsigned>(hooks.swfSetVariable - engineImage.Base()));
    }
    return hooks;
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const HMODULE exe = GetModuleHandleW(nullptr);
    const std::wstring exePath = cameraunlock::os::ModuleFilePath(exe);
    Profile gameProfile = Load(dir + L"\\profiles", exePath.substr(exePath.find_last_of(L"\\/") + 1));
    log::Line("game: profile %s%s%s", gameProfile.source.c_str(), gameProfile.name.empty() ? "" : ", ", gameProfile.name.c_str());
    const Config config = config::Load(dir, uht::profile::Defaults(gameProfile));
    const bool aiming = gameProfile.ads.has_value();

    // Unreal Engine 1 and 2 ship the engine as Core.dll and Engine.dll beside
    // the game's executable; BioShock links it all into the executable.
    const HMODULE coreDll = GetModuleHandleW(L"Core.dll");
    const HMODULE engineDll = GetModuleHandleW(L"Engine.dll");
    const Module core = Sections(coreDll ? coreDll : exe);
    const Module engine = Sections(engineDll ? engineDll : exe);
    log::Line("engine: Core in %s, Engine in %s", FileOf(core.handle).c_str(), FileOf(engine.handle).c_str());

    const ArraySpans arrays = FindArraySpans(coreDll, core);
    const Layout layout = CalibrateWhenReady(arrays.names, arrays.objects);
    static const Reflection refl(layout);
    LogLayout(layout, refl, core);

    const source::Image engineImage(reinterpret_cast<std::uintptr_t>(engine.handle));
    const std::uint32_t slot = FindSlot(coreDll, engineImage);
    const player_view::Entry entry = FindEntry(gameProfile, engineDll, refl, engineImage);
    const reticle::Hooks reticleHooks = FindReticleHooks(gameProfile, engineDll, engine, engineImage);

    g_trackers = std::make_unique<view::Trackers>(config);
    view::SetTrackingEnabled(config.enable_on_startup);
    view::SetWorldSpaceYaw(config.world_space_yaw);
    player_view::Install(refl, entry, slot, *g_trackers, std::move(gameProfile), config.light.multiplier, reticleHooks);
    hotkeys::Register(config, *g_trackers, aiming);
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
    dev_console::From(dir);
#endif
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::ue2
