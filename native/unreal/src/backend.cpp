// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/os/module_paths.h>

#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#if defined(_WIN64)
#include "discovery.h"
#endif
#include "hotkeys.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"
#include "ue3_discovery.h"
#include "ue3_path.h"
#include "ue3_reflection.h"
#include "ue3_view_hook.h"
#if defined(_WIN64)
#include "view_hook.h"
#endif

namespace uht {
namespace {

namespace log = cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

// Injected into a game still on its splash screen, the engine may not have
// loaded the classes discovery reads. Those early stages are asked again;
// anything later is a fact about the build and is reported at once.
constexpr auto kStartupWait = std::chrono::minutes(3);
constexpr auto kRetryEvery = std::chrono::seconds(2);

#if !defined(_WIN64)
// The line check USeqAct_Trace::Activated makes, read from the vtable of a
// live SeqAct_Trace (its class default object, at least, once Engine is
// loaded).
ue3::LineCheckResult TraceActionLineCheck(const cameraunlock::memory::Memory& mem, const ue3::Reflection& refl, const cameraunlock::memory::ModuleMap& map) {
    std::uintptr_t cls = 0;
    const std::int32_t count = refl.ObjectCount();
    for (std::int32_t i = 0; i < count && !cls; ++i) {
        const std::uintptr_t o = refl.Object(i);
        if (o && refl.Name(o) == "SeqAct_Trace" && refl.ClassName(o) == "Class") cls = o;
    }
    for (std::int32_t i = 0; i < count && cls; ++i) {
        const std::uintptr_t o = refl.Object(i);
        if (o && refl.Class(o) == cls) return ue3::FindTraceActionLineCheck(mem, map, mem.Ptr(o));
    }
    ue3::LineCheckResult r;
    r.why = std::string("the build registers no AActorexecTrace native, and ") +
            (cls ? "no SeqAct_Trace object" : "no SeqAct_Trace class") + " is loaded yet";
    r.retry = true;
    return r;
}
#endif

#if defined(_WIN64)
// What a build calls its view-point functions, for a stage that could not find
// the one it expected.
void LogViewPointCandidates(const cu::Objects& objects) {
    constexpr int kMostShown = 60;
    int shown = 0;
    objects.ForEach([&](std::uintptr_t obj) {
        const std::string name = objects.Name(obj);
        if (name.find("ViewPoint") == std::string::npos) return false;
        log::Line("  %s (%s)", objects.PathName(obj).c_str(), objects.ClassName(obj).c_str());
        return ++shown >= kMostShown;
    });
    log::Line("  %d objects named *ViewPoint*", shown);
}

// Vector's UStruct and whatever its first qwords point at, with the names any
// dword in those reads as, for a build whose property layout calibration does
// not know.
void LogVectorLayout(const cu::Objects& objects) {
    const std::uintptr_t vec = objects.FindPath("/Script/CoreUObject.Vector");
    if (!vec) {
        log::Line("  /Script/CoreUObject.Vector is not loaded");
        return;
    }
    const cameraunlock::memory::Memory& mem = *objects.mem;
    const auto names = [&](std::uintptr_t at, std::size_t size) {
        std::string out;
        for (std::size_t d = 0; d < size; d += 4) {
            const std::string n = cu::FNameToString(mem, objects.names, at + d);
            if (!n.empty() && n.size() < 40) out += " +" + std::to_string(d) + "=" + n;
        }
        return out;
    };
    log::Line("  Vector at 0x%llx", static_cast<unsigned long long>(vec));
    for (std::size_t off = 0; off < 0x90; off += 8) {
        const std::uintptr_t q = mem.Ptr(vec + off);
        log::Line("  Vector+0x%02zx = 0x%llx", off, static_cast<unsigned long long>(q));
        std::uint64_t probe = 0;
        if (q < 0x10000 || q % 8 || !mem.Read(q, &probe, sizeof(probe))) continue;
        std::string row;
        char buf[24];
        for (std::size_t k = 0; k < 0x50; k += 8) {
            std::snprintf(buf, sizeof(buf), " %llx", static_cast<unsigned long long>(mem.Ptr(q + k)));
            row += buf;
        }
        log::Line("    ->%s |%s", row.c_str(), names(q, 0x50).c_str());
        // A field's class, for a build whose FFieldClass does not open with its name.
        const std::uintptr_t cls = mem.Ptr(q + 8);
        if (cls < 0x10000 || cls % 8 || !mem.Read(cls, &probe, sizeof(probe))) continue;
        row.clear();
        for (std::size_t k = 0; k < 0x30; k += 8) {
            std::snprintf(buf, sizeof(buf), " %llx", static_cast<unsigned long long>(mem.Ptr(cls + k)));
            row += buf;
        }
        log::Line("    +8 ->%s |%s", row.c_str(), names(cls, 0x30).c_str());
    }
}

// A stage before Types, LocalPlayer, or any stage that stopped on an object
// the engine has not created yet (a backend loaded as the game's window first
// shows, before its class defaults exist) is asked again.
bool WorthRetrying(const ue::DiscoveryResult& result) {
    const ue::DiscoveryStage stage = result.reached;
    return result.notLoaded || stage == ue::DiscoveryStage::Names || stage == ue::DiscoveryStage::Objects ||
           stage == ue::DiscoveryStage::Types || stage == ue::DiscoveryStage::LocalPlayer;
}

#endif  // _WIN64

// The hook reads all of these for as long as the game runs.
std::unique_ptr<cameraunlock::memory::LoadedModule> g_module;
const cameraunlock::memory::ProcessMemory g_mem;
#if defined(_WIN64)
std::optional<ue::Discovery> g_discovery;
#endif
std::unique_ptr<view::Trackers> g_trackers;

std::optional<ue3::Discovery> g_ue3;
std::optional<ue3::Reflection> g_ue3Reflection;

// The class object named `name`; 0 when none is loaded.
std::uintptr_t ClassNamed(const ue3::Reflection& refl, const std::string& name) {
    for (std::int32_t i = 0, n = refl.ObjectCount(); i < n; ++i) {
        const std::uintptr_t o = refl.Object(i);
        if (o && refl.Name(o) == name && refl.ClassName(o) == "Class") return o;
    }
    return 0;
}

// [reticle] canvas's reflected half: the Canvas fields, the script function
// that draws the crosshair and the Vector property holding the point it
// marks. `retry` says whether a later look may find what is missing (a class
// not loaded yet).
std::optional<ue3view::CanvasCrosshair> CanvasFields(const ue3::Reflection& refl, const profile::Reticle& ret,
                                                     std::string& why, bool& retry) {
    retry = false;
    ue3view::CanvasCrosshair c;
    const std::uintptr_t canvas = ClassNamed(refl, "Canvas");
    const std::uintptr_t drawer = ClassNamed(refl, ret.drawnInClass);
    if (!canvas || !drawer) {
        why = std::string("no ") + (canvas ? ret.drawnInClass : "Canvas") + " class is loaded yet";
        retry = true;
        return std::nullopt;
    }
    const auto field = [&](const char* name, const char* type, std::int32_t& out) {
        const auto p = refl.FindProperty(canvas, name);
        if (!p || p->type != type) {
            why = std::string("the Canvas class has no ") + type + " " + name;
            return false;
        }
        out = p->offset;
        return true;
    };
    if (!field("CurX", "FloatProperty", c.curX) || !field("CurY", "FloatProperty", c.curY) ||
        !field("ClipX", "FloatProperty", c.clipX) || !field("ClipY", "FloatProperty", c.clipY) ||
        !field("SceneView", "StructProperty", c.sceneView))
        return std::nullopt;
    c.function = refl.FindFunction(drawer, ret.drawnInFunction);
    if (!c.function || refl.Outer(c.function) != drawer) {
        why = ret.drawnInClass + " has no function of its own named " + ret.drawnInFunction;
        return std::nullopt;
    }
    c.functionName = ret.drawnInClass + "." + ret.drawnInFunction;
    const auto point = refl.FindProperty(drawer, ret.point);
    if (!point || point->type != "StructProperty" || refl.Name(refl.Extra(*point)) != "Vector") {
        why = ret.drawnInClass + " has no Vector property " + ret.point;
        return std::nullopt;
    }
    c.point = point->offset;
    return c;
}

void RunUe3(const std::wstring& dir, const Config& config, bool aiming, const cameraunlock::memory::LoadedModule& module,
            profile::Profile gameProfile) {
    if (gameProfile.firstPerson && !gameProfile.firstPerson->hold.empty())
        throw std::runtime_error("profile " + gameProfile.source +
                                 ": [first_person] hold is UE4's and UE5's; Unreal Engine 3 faces the body with face_view");
    if (gameProfile.firstPerson && !gameProfile.firstPerson->thirdPersonWhile.empty())
        throw std::runtime_error("profile " + gameProfile.source + ": [first_person] third_person_while is UE4's and UE5's");
    if (!gameProfile.keepGameFov.empty())
        throw std::runtime_error("profile " + gameProfile.source +
                                 ": [view] keep_game_fov: the Unreal Engine 3 path never draws GameFov "
                                 "(ue3_view_hook.cpp sets no FOV), so the game keeps its own field of view already; take the key out");
    const auto started = std::chrono::steady_clock::now();
    for (int attempt = 1;; ++attempt) {
        const auto t0 = std::chrono::steady_clock::now();
        ue3::Result result = ue3::Discover(g_mem, module.Map(), module);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (result.found) {
            log::Line("discovery: Unreal Engine 3, complete in %lld ms (attempt %d) through %s", static_cast<long long>(ms),
                      attempt, result.found->natives.c_str());
            g_ue3 = std::move(result.found);
            break;
        }
        log::Line("discovery: Unreal Engine 3, stopped after %lld ms: %s", static_cast<long long>(ms), result.why.c_str());
        if (!result.retry || std::chrono::steady_clock::now() - started > kStartupWait)
            throw std::runtime_error("UE3 discovery failed");
        std::this_thread::sleep_for(kRetryEvery);
    }
    const std::uintptr_t base = module.Map().base;
    if (g_ue3->viewPointEvent)
        log::Line("CalcSceneView at RVA 0x%llx raises the GetPlayerViewPoint event itself, through the controller's "
                  "vtable slot 0x%x, and the call returns to RVA 0x%llx",
                  static_cast<unsigned long long>(g_ue3->calcSceneView - base), g_ue3->viewPointSlot,
                  static_cast<unsigned long long>(g_ue3->viewPointReturn - base));
    else if (g_ue3->getPlayerViewPoint)
        log::Line("CalcSceneView at RVA 0x%llx, GetPlayerViewPoint at RVA 0x%llx",
                  static_cast<unsigned long long>(g_ue3->calcSceneView - base),
                  static_cast<unsigned long long>(g_ue3->getPlayerViewPoint - base));
    else
        log::Line("CalcSceneView at RVA 0x%llx, GetPlayerViewPoint through the controller's vtable slot 0x%x, as "
                  "execGetPlayerViewPoint calls it",
                  static_cast<unsigned long long>(g_ue3->calcSceneView - base), g_ue3->viewPointSlot);

    const ue3::ProcessEventSlot slot = ue3::FindProcessEventSlot(g_mem, module.Map());
    std::optional<std::uint32_t> processEvent;
    if (slot.slot) {
        processEvent = slot.slot;
        log::Line("discovery: ProcessEvent is vtable slot 0x%x (%d event wrappers reach it, %d the next slot)", slot.slot,
                  slot.votes, slot.runnerUp);
    } else {
        log::Line("discovery: ProcessEvent's vtable slot was not found (%s), so profile paths cannot call functions",
                  slot.why.c_str());
    }
    // CalcSceneView's own event call names ProcessEvent's slot outright.
    if (g_ue3->viewPointEvent) {
        if (processEvent && *processEvent != g_ue3->viewPointSlot) {
            char why[160];
            std::snprintf(why, sizeof why,
                          "CalcSceneView raises its event through vtable slot 0x%x, and the event wrappers through 0x%x",
                          g_ue3->viewPointSlot, *processEvent);
            throw std::runtime_error(why);
        }
        if (!processEvent)
            log::Line("discovery: ProcessEvent is vtable slot 0x%x, the one CalcSceneView raises its event through",
                      g_ue3->viewPointSlot);
        processEvent = g_ue3->viewPointSlot;
    }
    ue3::CheckProfile(gameProfile, processEvent.has_value());

    for (int attempt = 1;; ++attempt) {
        const auto t0 = std::chrono::steady_clock::now();
        ue3::Calibration cal = ue3::Calibrate(g_mem, module.Map());
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (cal.layout) {
            const ue3::Layout& l = *cal.layout;
            log::Line("reflection: calibrated in %lld ms (attempt %d): names at 0x%llx%s, objects at 0x%llx; UObject "
                      "Outer +0x%x Name +0x%x Class +0x%x; UField Next +0x%x; UStruct Super +0x%x Children +0x%x "
                      "PropertiesSize +0x%x; UProperty ArrayDim +0x%x ElementSize +0x%x Offset +0x%x, its type's "
                      "object +0x%x; sizes and offsets %d bits wide, PropertiesSize %d",
                      static_cast<long long>(ms), attempt, static_cast<unsigned long long>(l.names),
                      l.namePools ? " (name pools)" : "", static_cast<unsigned long long>(l.objects), l.outer, l.name,
                      l.cls, l.next, l.super, l.children, l.propertiesSize, l.arrayDim, l.elementSize, l.offset,
                      l.propertyExtra, l.shortSizes ? 16 : 32,
                      l.shortSizes || l.shortPropertiesSize ? 16 : 32);
            g_ue3Reflection.emplace(g_mem, l);
            g_ue3Reflection->UseCode(module.Map());
            break;
        }
        log::Line("reflection: not calibrated after %lld ms: %s", static_cast<long long>(ms), cal.why.c_str());
        if (!cal.retry || std::chrono::steady_clock::now() - started > kStartupWait)
            throw std::runtime_error("UE3 reflection was not calibrated");
        std::this_thread::sleep_for(kRetryEvery);
    }

    // A virtual GetPlayerViewPoint is read from the local player's controller,
    // which the engine spawns with the first map, the front end included.
    for (int attempt = 1; !g_ue3->getPlayerViewPoint; ++attempt) {
        const ue3::Reflection& refl = *g_ue3Reflection;
        std::uintptr_t controller = 0;
        for (std::int32_t i = 0, n = refl.ObjectCount(); i < n && !controller; ++i) {
            const std::uintptr_t o = refl.Object(i);
            if (!o || !refl.IsA(o, "LocalPlayer") || refl.Name(o).rfind("Default__", 0) == 0) continue;
            if (const auto actor = refl.FindProperty(refl.Class(o), "Actor"))
                controller = g_mem.Ptr(o + static_cast<std::uintptr_t>(actor->offset));
        }
        if (controller) {
            g_ue3->getPlayerViewPoint = ue3::ViewPointThrough(g_mem, module.Map(), controller, g_ue3->viewPointSlot);
            const char* what = g_ue3->viewPointEvent ? "ProcessEvent" : "GetPlayerViewPoint";
            if (!g_ue3->getPlayerViewPoint)
                throw std::runtime_error(std::string("the local controller's vtable slot for ") + what +
#if defined(_WIN64)
                                         " is not a function in the game");
#else
                                         " is not a function in the game whose code is followed to every return, each "
                                         "popping its two arguments");
#endif
            log::Line("discovery: %s is RVA 0x%llx in the vtable of %s, the local player's controller (attempt %d)", what,
                      static_cast<unsigned long long>(g_ue3->getPlayerViewPoint - base), refl.Name(controller).c_str(),
                      attempt);
            break;
        }
        if (std::chrono::steady_clock::now() - started > kStartupWait)
            throw std::runtime_error("no local player had a controller to read GetPlayerViewPoint's vtable from");
        std::this_thread::sleep_for(kRetryEvery);
    }

    if (gameProfile.reticle && !gameProfile.reticle->hud.empty())
        throw std::runtime_error("profile " + gameProfile.source +
                                 ": [reticle] hud is UE4's; a UE3 HUD's crosshair is [reticle] canvas or draw");
    std::optional<ue3::LineCheck> lineCheck;
    // The lean's collision and the crosshair's aim line both trace through it.
    if (gameProfile.collision.enabled ||
        (gameProfile.reticle && (gameProfile.reticle->draw || gameProfile.reticle->eased ||
                                 gameProfile.reticle->gfxMovie || !gameProfile.reticle->invoke.empty() ||
                                 !gameProfile.reticle->native.empty()))) {
        for (int attempt = 1;; ++attempt) {
            ue3::LineCheckResult found = ue3::FindLineCheck(g_mem, module.Map(), module);
            const char* maker = "AActor::execTrace";
#if !defined(_WIN64)
            if (found.noNative) {
                maker = "USeqAct_Trace::Activated";
                found = TraceActionLineCheck(g_mem, *g_ue3Reflection, module.Map());
            }
#endif
            if (found.found) {
                lineCheck = std::move(found.found);
                std::string seed;
                for (const auto& [offset, value] : lineCheck->seed) {
                    char one[32];
                    std::snprintf(one, sizeof one, "%s+0x%x=0x%x", seed.empty() ? "" : " ", offset, value);
                    seed += one;
                }
                log::Line("discovery: the line check %s makes is at RVA 0x%llx, the world read from RVA 0x%llx, "
                          "FCheckResult Location +0x%x and Normal +0x%x, seeded %s, %zu arguments after the flags, "
                          "actors traced with flags 0x%x (attempt %d)",
                          maker, static_cast<unsigned long long>(lineCheck->fn - base),
                          static_cast<unsigned long long>(lineCheck->gWorld - base), lineCheck->location,
                          lineCheck->normal, seed.c_str(), lineCheck->tail.size(), lineCheck->traceActors, attempt);
                if (!lineCheck->seedWhy.empty())
                    log::Line("discovery: the line check's FCheckResult is seeded only as found: %s",
                              lineCheck->seedWhy.c_str());
                break;
            }
            log::Line("discovery: no line check for the lean or the crosshair: %s", found.why.c_str());
            if (!found.retry || std::chrono::steady_clock::now() - started > kStartupWait)
                throw std::runtime_error("the UE3 line check was not found; a profile with [collision] enabled = false "
                                         "and no [reticle] draw, eased, gfx_movie, invoke or native runs without it");
            std::this_thread::sleep_for(kRetryEvery);
        }
    }

    std::optional<ue3::GfxFunctions> gfx;
#if !defined(_WIN64)
    if (gameProfile.reticle && !gameProfile.reticle->widgets.empty() && !gameProfile.reticle->script) {
        ue3::GfxResult found = ue3::FindGfxPosition(g_mem, module.Map());
        if (!found.found)
            throw std::runtime_error("[reticle] moves the crosshair through Scaleform, and its functions were not found: " +
                                     found.why);
        gfx = found.found;
        const auto rva = [&](std::uintptr_t a) { return static_cast<unsigned long long>(a - base); };
        log::Line("discovery: UGFxObject::SetPosition RVA 0x%llx, GetPosition RVA 0x%llx, the GFx value at +0x%x; "
                  "Scaleform's display character resolved by RVA 0x%llx, its parent +0x%x, world matrix RVA 0x%llx, "
                  "view RVA 0x%llx, projection RVA 0x%llx",
                  rva(gfx->setPosition), rva(gfx->getPosition), gfx->valueOffset, rva(gfx->resolveCharacter),
                  gfx->parentOffset, rva(gfx->worldMatrix), rva(gfx->viewMatrix), rva(gfx->projectionMatrix));
    }
    bool gfxCalls = gameProfile.reticle && !gameProfile.reticle->invoke.empty();
#ifdef UHT_DEV_INPUT
    gfxCalls = true;  // the dev Flash trace reads the calls' arguments too
#endif
    if (gfxCalls) {
        ue3::GfxValueResult found = ue3::FindGfxValue(g_mem, module.Map());
        if (found.found)
            log::Line("discovery: a Scaleform value is %d bytes, its kind in the dword at +0x%x (mask 0x%x), a number "
                      "(kind %u) a double at +0x%x; read off the switch at RVA 0x%llx",
                      found.found->size, found.found->type, found.found->mask, found.found->numberKind,
                      found.found->number, static_cast<unsigned long long>(found.found->kindSwitch - base));
        else
            log::Line("discovery: the Scaleform value layout was not found, so no Flash call's arguments are read: %s",
                      found.why.c_str());
        ue3view::UseGfxValue(std::move(found));
    }
#endif

    // [reticle] canvas: Canvas.DeProject carried onto the clean view and the
    // crosshair tile moved. Only a profile that asks for it gets the detours,
    // since they write through what the found calls are handed.
    std::optional<ue3view::CanvasCrosshair> canvas;
    if (gameProfile.reticle && gameProfile.reticle->canvas) {
        std::string why;
        for (int attempt = 1;; ++attempt) {
            bool retry = false;
            if (std::optional<ue3view::CanvasCrosshair> c =
                    CanvasFields(*g_ue3Reflection, *gameProfile.reticle, why, retry)) {
                ue3::CanvasDeprojectResult deproject = ue3::FindCanvasDeproject(g_mem, module.Map(), module, c->sceneView);
                ue3::ScriptNativeResult tile = ue3::FindScriptNative(g_mem, module.Map(), module, "UCanvasexecDrawMaterialTile");
                if (deproject.found && tile.found) {
                    c->deproject = *deproject.found;
                    c->drawTile = *tile.found;
                    canvas = std::move(c);
                    log::Line("discovery: UCanvas::execDeProject calls FSceneView::DeprojectFVector2D at RVA 0x%llx "
                              "with the canvas's SceneView (+0x%x); UCanvas::execDrawMaterialTile RVA 0x%llx reads "
                              "the FFrame's Code at +0x%x; Canvas CurX +0x%x CurY +0x%x ClipX +0x%x ClipY +0x%x; "
                              "%s at 0x%llx, %s +0x%x (attempt %d)",
                              static_cast<unsigned long long>(canvas->deproject.fn - base),
                              static_cast<unsigned>(canvas->sceneView),
                              static_cast<unsigned long long>(canvas->drawTile.fn - base),
                              static_cast<unsigned>(canvas->drawTile.frameCode), static_cast<unsigned>(canvas->curX),
                              static_cast<unsigned>(canvas->curY), static_cast<unsigned>(canvas->clipX),
                              static_cast<unsigned>(canvas->clipY), canvas->functionName.c_str(),
                              static_cast<unsigned long long>(canvas->function),
                              gameProfile.reticle->point.c_str(), static_cast<unsigned>(canvas->point), attempt);
                    break;
                }
                why = !deproject.found ? deproject.why : tile.why;
                retry = !deproject.found ? deproject.retry : tile.retry;
            }
            log::Line("discovery: [reticle] canvas, attempt %d: %s", attempt, why.c_str());
            if (!retry || std::chrono::steady_clock::now() - started > kStartupWait)
                throw std::runtime_error("[reticle] canvas: " + why);
            std::this_thread::sleep_for(kRetryEvery);
        }
    }

    const bool firstPerson = gameProfile.firstPerson.has_value();
    g_trackers = std::make_unique<view::Trackers>(config, view::Trackers::kMaxPlayers);
#ifdef UHT_DEV_INPUT
    ue3view::DevWatchFrom(dir);
#endif
    ue3view::Install(*g_ue3, module, *g_trackers, config, *g_ue3Reflection, processEvent, std::move(lineCheck),
                     gfx, std::move(canvas), std::move(gameProfile));
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#else
    (void)dir;
#endif
    hotkeys::Register(config, *g_trackers, aiming, firstPerson ? std::function<void()>(&ue3view::ToggleFirstPerson) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

#if defined(_WIN64)
// Asked again while the engine may still be loading what a stage reads. Each
// stage is logged the first time it completes, so a discovery that takes
// minutes on a large image shows how far it has got.
ue::Discovery DiscoverUe4(const cameraunlock::memory::LoadedModule& module) {
    const auto started = std::chrono::steady_clock::now();
    std::set<ue::DiscoveryStage> heard;
    for (int attempt = 1;; ++attempt) {
        const auto t0 = std::chrono::steady_clock::now();
        ue::DiscoveryResult result = ue::Discover(g_mem, module.Map(), module, [&](ue::DiscoveryStage stage, long long ms) {
            if (heard.insert(stage).second)
                log::Line("discovery: %s found in %lld ms (attempt %d)", ue::StageName(stage), ms, attempt);
        });
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        std::string stages;
        for (const auto& [stage, took] : result.timings)
            stages += std::string(stages.empty() ? "" : ", ") + ue::StageName(stage) + " " + std::to_string(took);
        if (result.found) {
            log::Line("discovery: complete in %lld ms (attempt %d; ms per stage: %s)", static_cast<long long>(ms),
                      attempt, stages.c_str());
            return std::move(*result.found);
        }
        log::Line("discovery: stopped at %s after %lld ms (ms per stage: %s): %s", ue::StageName(result.reached),
                  static_cast<long long>(ms), stages.c_str(), result.why.c_str());
        if (!WorthRetrying(result) || std::chrono::steady_clock::now() - started > kStartupWait) {
            if (result.partial && result.reached == ue::DiscoveryStage::Reflection) LogVectorLayout(*result.partial);
            else if (result.partial) LogViewPointCandidates(*result.partial);
            throw std::runtime_error(std::string("discovery failed at ") + ue::StageName(result.reached));
        }
        std::this_thread::sleep_for(kRetryEvery);
    }
}

void RunUe4(const std::wstring& dir, const Config& config, bool aiming, const cameraunlock::memory::LoadedModule& module,
            profile::Profile gameProfile) {
    profile::RefuseUe3Only(gameProfile);
    g_discovery = DiscoverUe4(module);
    for (const std::string& line : ue::Describe(*g_discovery, module.Map())) log::Line("%s", line.c_str());

    const bool firstPerson = gameProfile.firstPerson.has_value();
    // Split screen takes its players from the engine's LocalPlayers, as many as there are trackers.
    g_trackers = std::make_unique<view::Trackers>(config, view::Trackers::kMaxPlayers);
#ifdef UHT_DEV_INPUT
    view::DevConsoleFrom(dir);
#endif
    view::Install(*g_discovery, module, *g_trackers, config, std::move(gameProfile));
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#else
    (void)dir;
#endif
    hotkeys::Register(config, *g_trackers, aiming, firstPerson ? std::function<void()>(&view::ToggleFirstPerson) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}
#endif  // _WIN64

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    exe = exe.substr(exe.find_last_of(L"\\/") + 1);
    profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe);
    if (gameProfile.pvpGatesLifted)
        log::Line("profile: %zu gates marked pvp lifted, as the game has no anti-cheat", gameProfile.pvpGatesLifted);
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.firstPerson = gameProfile.firstPerson.has_value();
    if (defaults.firstPerson) defaults.firstPersonKey = gameProfile.firstPerson->key;
    const Config config = config::Load(dir, defaults);
    const bool aiming = gameProfile.ads.has_value();

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    g_module = std::make_unique<cameraunlock::memory::LoadedModule>(base);
    const cameraunlock::memory::LoadedModule& module = *g_module;
    const cameraunlock::memory::ProcessMemory& mem = g_mem;
    log::Line("module: base 0x%llx, size 0x%llx, %zu code and %zu writable sections",
              static_cast<unsigned long long>(base), static_cast<unsigned long long>(module.Map().end - base),
              module.Map().code.size(), module.Map().writable.size());

    if (ue3::LooksLikeUe3(mem, module.Map())) {
        RunUe3(dir, config, aiming, module, std::move(gameProfile));
        return;
    }
#if !defined(_WIN64)
    throw std::runtime_error("the image registers no ULocalPlayer script native, so this 32-bit game is not Unreal "
                             "Engine 3, and the 32-bit backend covers only Unreal Engine 3");
#else
    RunUe4(dir, config, aiming, module, std::move(gameProfile));
#endif  // _WIN64
}

}  // namespace uht
