// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_view_hook.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/camera/viewmodel_fov.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/game_window.h>

#include "ue3_carry.h"
#include "ue3_draw_scope.h"
#include "ue3_first_person.h"
#include "ue3_hud_matrix.h"
#include "first_person_flight.h"
#include "aim_hold.h"
#include "feature_log.h"
#include "vr/headset.h"
#include "pose_applier.h"
#include "ue3_lean.h"
#include "ue3_path.h"
#include "ue3_holds.h"
#include "ue3_reticle.h"
#include "ue3_stereo.h"
#include "ue3_wide_view.h"
#include "ue_path.h"
#include "live_light.h"

namespace uht::ue3view {

namespace viewmodel = ::cameraunlock::camera::viewmodel;
namespace cu = ::cameraunlock::unreal;

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = ::cameraunlock::logging;

// A placement sample (crosshair, marker, HUD projection) is logged once, and again every
// 2 s only in a dev build, where rig runs read them.
#ifdef UHT_DEV_INPUT
constexpr bool kRepeatSamples = true;
#else
constexpr bool kRepeatSamples = false;
#endif

// UE3 keeps a rotator as three int32 in 65536ths of a turn.
constexpr double kUnitsPerDegree = 65536.0 / 360.0;

#if defined(_WIN64)
using ViewPointFn = void(__fastcall*)(std::uintptr_t controller, float* outLocation, std::int32_t* outRotation);
// ULocalPlayer::CalcSceneView(FSceneViewFamily*, FVector&, FRotator&, FViewport*,
// FViewElementDrawer*). Two more slots are passed through untouched, so a
// build that added an argument still gets it.
using CalcSceneViewFn = void*(__fastcall*)(std::uintptr_t player, void* family, void* outLocation, void* outRotation,
                                           void* viewport, void* drawer, void* extra1, void* extra2);
// UObject::ProcessEvent(UFunction*, void* Parms, void* Result).
using ProcessEventFn = void(__fastcall*)(std::uintptr_t object, std::uintptr_t function, void* params, void* result);
#else
// The 32-bit engine's member functions are thiscall: `this` in ecx, the rest
// on the stack, popped by the callee. A __fastcall function with an unused
// second argument (edx) and the same stack arguments takes and pops them the
// same way, and a callee that pops must be given exactly as many as it takes.
using ViewPointFn = void(__fastcall*)(std::uintptr_t controller, void* edx, float* outLocation, std::int32_t* outRotation);
using CalcSceneViewFn = void*(__fastcall*)(std::uintptr_t player, void* edx, void* family, void* outLocation,
                                           void* outRotation, void* viewport, void* drawer);
// Mirror's Edge's CalcSceneView takes no FViewElementDrawer.
using CalcSceneViewNoDrawerFn = void*(__fastcall*)(std::uintptr_t player, void* edx, void* family, void* outLocation,
                                                   void* outRotation, void* viewport);
using ProcessEventFn = void(__fastcall*)(std::uintptr_t object, void* edx, std::uintptr_t function, void* params,
                                         void* result);
// Aliens: Colonial Marines' ProcessEvent takes two more after Result, which
// its event wrappers pass as nulls, and pops 20 bytes.
using ProcessEvent5Fn = void(__fastcall*)(std::uintptr_t object, void* edx, std::uintptr_t function, void* params,
                                          void* result, void* extra1, void* extra2);
ProcessEvent5Fn g_processEvent5Original = nullptr;
// Aliens: Colonial Marines' CalcSceneView takes a stereo pass after the drawer.
using CalcSceneViewStereoFn = void*(__fastcall*)(std::uintptr_t player, void* edx, void* family, void* outLocation,
                                                 void* outRotation, void* viewport, void* drawer, std::int32_t stereoPass);
CalcSceneViewNoDrawerFn g_calcSceneViewNoDrawerOriginal = nullptr;
CalcSceneViewStereoFn g_calcSceneViewStereoOriginal = nullptr;
// Where the frame's draw returns to from a CalcSceneView that takes no drawer.
std::uintptr_t g_drawReturn = 0;
#endif

ViewPointFn g_viewPointOriginal = nullptr;
CalcSceneViewFn g_calcSceneViewOriginal = nullptr;

struct State {
    std::uintptr_t viewPointReturn = 0;
    // The view point comes from CalcSceneView's own ProcessEvent call
    // (ue3::Discovery::viewPointEvent), which returns to viewPointReturn.
    bool viewPointEvent = false;
    std::uintptr_t base = 0;
    const ue3::Reflection* refl = nullptr;
    std::unique_ptr<ue3::PathReader> paths;
    profile::Profile profile;
    // The streamed level PlayedWorldInfo last resolved, and its WorldInfo.
    std::uintptr_t streamedLevel = 0, streamedWorldInfo = 0;
    const cameraunlock::memory::ModuleMap* module = nullptr;
    const cameraunlock::memory::CodeMap* code = nullptr;
};
State g;
// One applier per local player, each on its own tracker. Player one's is made
// by Install; another player's on the game thread, at that player's first frame.
view::Trackers* g_trackers = nullptr;
std::array<std::optional<view::PoseApplier>, view::Trackers::kMaxPlayers> g_appliers;
// The engine whose GamePlayers say which local player a view is; 0 where none was found.
std::uintptr_t g_engine = 0;
ue3::Stereo* g_stereo = nullptr;
void StartStereo();

view::PoseApplier& ApplierOf(int player) {
    auto& a = g_appliers[static_cast<std::size_t>(player)];
    if (!a) {
        a.emplace(g_trackers->Of(player));
        a->SetHorizonLean(g.profile.position.horizon);
        if (g.profile.adsForwardStopM > 0) a->SetForwardStop(static_cast<float>(g.profile.adsForwardStopM));
        a->SetZoomCompensation(g.profile.zoom.enabled);
    }
    return *a;
}

// The local player whose view `controller` draws: player one where the engine
// does not say, -1 for one past the last tracker, which takes no pose.
int PlayerOf(std::uintptr_t controller) {
    // The engine is made before any view, but a backend loaded early may not have found it at Install.
    static bool lookedAgain = false;
    if (!g_engine && !lookedAgain) {
        lookedAgain = true;
        g_engine = ue3::FindEngine(*g.refl);
        if (g_engine) log::Line("view: local players are told apart by %s's GamePlayers", g.refl->Name(g_engine).c_str());
        StartStereo();
    }
    const int player = ue3::LocalPlayerOf(*g.refl, g_engine, controller, view::Trackers::kMaxPlayers);
    if (player == ue3::kPlayerUnread) return 0;
    if (player > 0) {
        static std::array<bool, view::Trackers::kMaxPlayers> said{};
        if (!said[static_cast<std::size_t>(player)])
            log::Line("view: player %d's view takes player %d's tracker; the crosshair, world markers, first person, "
                      "carried lights, the head and the weapon stay player one's",
                      player + 1, player + 1);
        said[static_cast<std::size_t>(player)] = true;
    } else if (player < 0) {
        static bool said = false;
        if (!said)
            log::Line("view: %s draws a view for a local player past the %d this game tracks; it keeps the game's view",
                      g.refl->Name(controller).c_str(), view::Trackers::kMaxPlayers);
        said = true;
    }
    return player;
}

std::optional<ue3lean::Trace> g_lean;
std::optional<ue3lean::Trace> g_vrAimTrace;
ProcessEventFn g_processEventOriginal = nullptr;
// The ProcessEvent that is detoured. An actor's can be a wrapper of its own
// around the object's (Mass Effect Legendary Edition), so an object whose
// vtable holds another is not seen through it.
std::uintptr_t g_processEventTarget = 0;
std::optional<ue3carry::HeadTurner> g_headTurner;
std::optional<ue3carry::BoneTurner> g_boneTurner;
std::optional<ue3carry::LightCarrier> g_lights;
// [[follow]] lights hung from a bone, turned there, by bone name.
std::map<std::string, ue3carry::HeadTurner> g_hungLights;
ue3carry::Invoke g_carryInvoke;
// [weapon]: its parts turned for the draw, and the last reason each was not.
std::optional<ue3carry::WeaponTurner> g_weapon;
std::vector<std::string> g_weaponWhy;
std::string g_weaponFovWhy;
// The weapon FOV read last frame, and those logged, in tenths of a degree.
double g_weaponFovLast = 0;
std::set<int> g_weaponFovsLogged;
// With no [weapon]: the pawn's meshes and its weapon's drawn at a FOV of
// their own, found each frame, the ones turned last frame, and why none were
// turned (empty while some are), said when that turns on or off.
bool g_weaponFound = false;
// [game] weapon says the backend keeps the held gun on the aim: a miss holds the pose.
bool g_gunDeclared = false;
std::optional<ue3holds::GunHolds> g_gunHolds;
ue3holds::GunMiss g_weaponFoundMiss = ue3holds::GunMiss::None;
std::vector<std::uintptr_t> g_weaponFoundParts;
std::optional<std::string> g_weaponFoundWhy;
// The HUD whose PostRender the viewport raises once the frame's scene has
// gone to the renderer, and that event's name: the weapon's turned parts get
// the game's own place back there (WeaponTurner::PutBack). Matched by name,
// as for the crosshair's draw event: the UFunction raised need not be the one
// FindCallable finds. 0 until found.
std::atomic<std::uintptr_t> g_drawnHud{0};
std::atomic<std::int32_t> g_postRenderName{0};
// By HUD class: its PostRender, or why it has none to put the weapon back at.
std::map<std::uintptr_t, std::pair<std::uintptr_t, std::string>> g_hudPostRender;
std::string g_hudDrawWhy;
bool g_noHudYet = false;  // that is why, and one may come
std::optional<std::string> g_weaponPutBackWhy;
std::vector<ue3carry::OwnFov> g_ownFovs;  // while the player is inside the game
std::string g_ownFovWhy;
#ifdef UHT_DEV_INPUT
int g_weaponProbe = 0;
double g_weaponExtraYaw = 0;
#endif
// The last reason the head or each light was not carried, said once a change.
std::string g_headWhy;
std::vector<std::string> g_lightWhy;
std::uint32_t g_processEventSlot = 0;
bool g_haveProcessEvent = false;
// First person writes the eye into the camera's cached view (EyeCache below).
// Dev builds turn it off with a CameraUnlockNoEyeCache.txt beside the DLL, to
// see the shot without it in the same session.
bool g_eyeCacheWanted = true;

#if !defined(_WIN64)
// The bytes each ProcessEvent read from a vtable pops, 12 or 20, learned the
// first time it is called; 0 for one that pops anything else, which is never
// called.
std::map<std::uintptr_t, std::uint32_t> g_processEventPops;
std::mutex g_processEventPopsLock;

std::uint32_t ProcessEventPops(std::uintptr_t target) {
    const std::lock_guard<std::mutex> lock(g_processEventPopsLock);
    const auto it = g_processEventPops.find(target);
    if (it != g_processEventPops.end()) return it->second;
    const std::optional<std::uint32_t> pops = ue3::ReturnPops(g.refl->Mem(), *g.module, target);
    // A walk that cannot tell (a body that ends in a jump) leaves the engine's
    // own three arguments, as every 32-bit UE3 build was called before
    // Colonial Marines' five; a definite other count is never called.
    const std::uint32_t known = !pops ? 12 : (*pops == 12 || *pops == 20) ? *pops : 0;
    if (known && pops)
        log::Line("view: ProcessEvent at RVA 0x%llx takes %u stack arguments", static_cast<unsigned long long>(target - g.base),
                  known / 4);
    else if (known)
        log::Line("view: ProcessEvent at RVA 0x%llx does not return the same way everywhere, so it is called with "
                  "UE3's own 3 stack arguments", static_cast<unsigned long long>(target - g.base));
    else
        log::Line("view: ProcessEvent at RVA 0x%llx pops %u bytes, neither 3 nor 5 arguments, so no script function "
                  "is called through it", static_cast<unsigned long long>(target - g.base), *pops);
    g_processEventPops[target] = known;
    return known;
}
#endif

// UObject::ProcessEvent(function, params) on `object`, through its vtable.
void CallProcessEvent(std::uintptr_t object, std::uintptr_t function, void* params) {
    const auto vtable = *reinterpret_cast<const std::uintptr_t*>(object);
    const auto target = *reinterpret_cast<const std::uintptr_t*>(vtable + g_processEventSlot);
#if defined(_WIN64)
    reinterpret_cast<ProcessEventFn>(target)(object, function, params, nullptr);
#else
    switch (ProcessEventPops(target)) {
    case 12: reinterpret_cast<ProcessEventFn>(target)(object, nullptr, function, params, nullptr); break;
    case 20:
        reinterpret_cast<ProcessEvent5Fn>(target)(object, nullptr, function, params, nullptr, nullptr, nullptr);
        break;
    default: break;
    }
#endif
}

// [first_person]: the eye, whether the player has it on, and the camera's
// flight between the game's camera and the eye. Game thread but for the switch.
std::optional<ue3fp::Eye> g_eye;
std::atomic<bool> g_firstPersonOn{false};
struct Flight {
    enum class Way { None, In, Out } way = Way::None;
    double at = 0;  // 0 the game's camera, 1 the eye
    double ms = 0;
    first_person::Flown eye{};
};
Flight g_flight;
// The last drawn frame was from the eye with the camera there, so every other
// caller of the view point (aim, use, Project) is given the eye too.
std::atomic<bool> g_firstPersonSettled{false};
std::uintptr_t g_firstPersonController = 0;
// Why the last drawn frame was the game's camera; empty when it was the eye.
std::optional<std::string> g_firstPersonWhy;

// The view the frame's draw was given, from the view point call to the end of
// the CalcSceneView it was made in. Game thread.
struct DrawnView {
    bool valid = false;
    Vec3 cleanEye, eye;
    Rot clean, view;
    bool inside = false;  // of a player inside the game, whose HUD has the clean view
};
DrawnView g_drawn;
// The local player whose view the CalcSceneView running now draws: the
// crosshair is placed after player one's alone.
int g_viewPlayer = 0;

// The views recent frames were drawn from, by the FSceneView CalcSceneView
// built for each (one per local player in split screen). The HUD's canvas
// keeps its frame's FSceneView, and Canvas.DeProject runs through it after
// CalcSceneView has returned. Game thread.
struct SceneViewFrame {
    std::uintptr_t view = 0;
    std::uint64_t ms = 0;  // when it was drawn: an FSceneView's address is reused once freed
    bool posed = false;  // false: the frame was drawn from the clean view
    Vec3 cleanEye, eye;
    Rot clean, drawn;
    double tanH = 0, tanV = 0;  // this view's field, which a split screen's views do not share
};
constexpr std::size_t kSceneViewFrames = 8;
std::array<SceneViewFrame, kSceneViewFrames> g_sceneViews{};
std::size_t g_sceneViewNext = 0;

// FSceneView::DeprojectFVector2D as UCanvas::execDeProject calls it.
#if defined(_WIN64)
using DeprojectFn = std::uintptr_t(__fastcall*)(std::uintptr_t view, const float* screen, float* origin,
                                                float* direction);
#else
using DeprojectFn = std::uintptr_t(__fastcall*)(std::uintptr_t view, void* edx, const float* screen, float* origin,
                                                float* direction);
#endif
DeprojectFn g_deprojectOriginal = nullptr;
std::uintptr_t g_deprojectReturn = 0;
bool g_deprojectCarriedLogged = false, g_deprojectUnknownLogged = false, g_deprojectBadLogged = false;
// A frame record older than this is another view's at a reused address.
constexpr std::uint64_t kSceneViewFreshMs = 250;

// The projection the FSceneView carries, found once by its shape, and the
// tangents of the last frame drawn with it.
constexpr std::size_t kSceneViewSearch = 0x400;
std::optional<std::size_t> g_projectionAt;
int g_projectionMisses = 0;
bool g_projectionLost = false;
double g_tanH = 0, g_tanV = 0;
// The view's rectangle in the same FSceneView, found once by its shape, and
// the back buffer and picture of the last frame drawn with it: where a 3D
// picture held to an aspect of its own sits between bars.
std::optional<std::size_t> g_viewRectAt, g_viewRectLogged;
std::optional<::cameraunlock::rendering::DrawnPicture> g_picture;
int g_viewRectMisses = 0;
bool g_viewRectLost = false;

#if !defined(_WIN64)
using GetPositionFn = std::int32_t(__fastcall*)(std::uintptr_t object, void* edx, float* x, float* y);
using SetPositionFn = void(__fastcall*)(std::uintptr_t object, void* edx, float x, float y);
using ResolveFn = std::uintptr_t(__fastcall*)(std::uintptr_t handle, void* edx, std::uintptr_t movieRoot);
using WorldMatrixFn = void(__fastcall*)(std::uintptr_t character, void* edx, float* out);
using MatrixFn = const float*(__fastcall*)(std::uintptr_t character, void* edx, std::int32_t inherit);

// The game's own crosshair: every live object of a [reticle] widget class
// whose GFx value is a display object, moved each drawn frame by the
// Scaleform function the game moves it with. Where the game left it is read
// back first: a position other than the one last set is the game's own, and
// becomes the one the move is made from.
struct Crosshair {
    std::uintptr_t object = 0;
    std::int32_t index = -1;
    // The GFxMoviePlayer it belongs to, and where that keeps its Scaleform
    // movie, which is null once the movie is closed.
    std::uintptr_t player = 0;
    std::int32_t movieAt = 0;
    bool placed = false, gameMoveLogged = false;
    float cleanX = 0, cleanY = 0;
    float lastX = 0, lastY = 0;  // as read back after the last move
};
struct Crosshairs {
    ue3::GfxFunctions fn;
    std::vector<std::string> classes;
    double distance = 0;
    std::vector<Crosshair> live;
    std::int32_t sweepNext = 0;
    std::size_t reported = static_cast<std::size_t>(-1);
    std::uint64_t lastSampleMs = 0;
    bool unmovedLogged = false;
    int unmovedFrames = 0;
    std::map<std::uintptr_t, bool> classMatches;  // cleared each pass, as classes unload with levels
    std::set<std::uintptr_t> unplayable;
};
std::optional<Crosshairs> g_crosshairs;
// Objects of GObjects looked at per drawn frame while finding crosshairs.
constexpr std::int32_t kSweepPerFrame = 8192;

// [reticle] invoke: a crosshair the game places with an ActionScript call it
// makes each frame, through its movie's Invoke(method, result, args, count).
// A call of that method that puts it at the centre of the screen has it
// moved to where the shot through the clean view's centre lands on the drawn
// one.
using GfxInvokeFn = std::uintptr_t(__fastcall*)(std::uintptr_t movie, void* edx, const char* method, void* result,
                                                const std::uint8_t* args, unsigned count);
GfxInvokeFn g_gfxInvokeOriginal = nullptr;
struct InvokeReticle {
    std::string method;  // the end of the method's name
    unsigned x = 0, y = 0;
    std::uint64_t lastTryMs = 0, lastSampleMs = 0;
    std::string tryFailed;
    bool movedReported = false, traceReported = false, offCentreReported = false, kindReported = false;
};
std::optional<InvokeReticle> g_invokeReticle;
// The game's Scaleform value layout (ue3::FindGfxValue), found before Invoke
// is detoured.
std::optional<ue3::GfxValue> g_gfxValue;
std::string g_gfxValueWhy = "the layout was not looked for";
// No more arguments than this are read from one call.
constexpr unsigned kMaxGfxArgs = 16;
std::uint32_t GfxKind(const std::uint8_t* args, unsigned i) {
    std::uint32_t type = 0;
    std::memcpy(&type, args + i * g_gfxValue->size + g_gfxValue->type, 4);
    return type & g_gfxValue->mask;
}
std::uint8_t* GfxNumber(std::uint8_t* args, unsigned i) { return args + i * g_gfxValue->size + g_gfxValue->number; }
// Empty when the movie's Invoke is detoured; otherwise why not, with
// `lasting` set when trying again later will not help.
std::string EnsureGfxInvokeDetour(bool& lasting);
#ifdef UHT_DEV_INPUT
// "CameraUnlockGfx.txt", one piece of an ActionScript method's name a line
// ("*" for every method once): each call the game makes into its Flash
// through the movie's Invoke whose method holds one is logged with its
// arguments (the first 60 of each method, then every 600th).
SRWLOCK g_gfxTraceLock = SRWLOCK_INIT;
std::vector<std::string> g_gfxTrace;
std::map<std::string, std::uint64_t> g_gfxTraceCounts;
// "CameraUnlockGfxSet.txt", lines "<piece of a method name> <argument> <number>":
// that numeric argument of each matching call is replaced, for measuring what
// an argument does on screen.
struct GfxSet {
    std::string method;
    unsigned arg = 0;
    double value = 0;
};
std::vector<GfxSet> g_gfxSets;
#endif
#endif

SRWLOCK g_callersLock = SRWLOCK_INIT;
std::unordered_set<std::uintptr_t> g_callersSeen;

// The view point CalcSceneView asks for when it has not drawn a frame in this
// many calls means the draw is not being recognised, which the log must say.
constexpr int kCallsBeforeNoDrawReport = 600;
std::atomic<int> g_undrawnCalls{0};

std::int32_t ToUnits(double degrees) { return static_cast<std::int32_t>(std::lround(degrees * kUnitsPerDegree)); }

// An object property of `object` by name; 0 when the class has none or it is null.
std::uintptr_t ObjectAt(std::uintptr_t object, const char* name) {
    if (!object) return 0;
    const auto p = g.refl->FindProperty(g.refl->Class(object), name);
    return p ? g.refl->Mem().Ptr(object + static_cast<std::uintptr_t>(p->offset)) : 0;
}

// The WorldInfo of the level being played. When the first streaming level is
// a LevelStreamingPersistent with a level loaded, that level's WorldInfo, as
// UWorld::GetWorldInfo(TRUE) answers it: Outlast streams every chapter into
// its front end's world this way, and the front end's WorldInfo says
// bIsMenuLevel all session (outlast-headtracking src/game_state.cpp:172-185).
// Otherwise `worldInfo`, the persistent level's. A streamed level is found
// once, by the WorldInfo whose Outer it is.
std::uintptr_t PlayedWorldInfo(std::uintptr_t worldInfo) {
    if (!worldInfo) return 0;
    const auto streaming = g.refl->FindProperty(g.refl->Class(worldInfo), "StreamingLevels");
    if (!streaming) return worldInfo;
    const std::uintptr_t at = worldInfo + static_cast<std::uintptr_t>(streaming->offset);
    if (g.refl->Mem().Or0<std::int32_t>(at + sizeof(std::uintptr_t)) <= 0) return worldInfo;
    const std::uintptr_t first = g.refl->Mem().Ptr(g.refl->Mem().Ptr(at));
    if (!first || !g.refl->IsA(first, "LevelStreamingPersistent")) return worldInfo;
    const std::uintptr_t level = ObjectAt(first, "LoadedLevel");
    if (!level) return worldInfo;
    if (level != g.streamedLevel) {
        g.streamedLevel = level;
        g.streamedWorldInfo = 0;
        const std::int32_t count = g.refl->ObjectCount();
        for (std::int32_t i = 0; i < count && !g.streamedWorldInfo; ++i) {
            const std::uintptr_t o = g.refl->Object(i);
            if (o && g.refl->Outer(o) == level && g.refl->IsA(o, "WorldInfo")) g.streamedWorldInfo = o;
        }
        log::Line("view: the world streams in %s; %s", g.refl->Name(level).c_str(),
                  g.streamedWorldInfo ? ("world_info is its " + g.refl->Name(g.streamedWorldInfo)).c_str()
                                      : "no live WorldInfo has it as Outer, so world_info reads null");
    }
    return g.streamedWorldInfo;
}

// worldInfo is the controller's own, the persistent level's, which holds Game,
// GRI and Pauser as script sets them.
struct Roots {
    std::uintptr_t controller = 0, pawn = 0, camera = 0, worldInfo = 0;
};

std::uintptr_t RootOf(const ue::Path& path, const Roots& r) {
    if (path.root == "controller") return r.controller;
    if (path.root == "pawn") return r.pawn;
    if (path.root == "camera_manager") return r.camera;
    if (path.root == "world_info") return PlayedWorldInfo(r.worldInfo);
    if (path.root == "game_mode") return ObjectAt(r.worldInfo, "Game");
    return ObjectAt(r.worldInfo, "GRI");
}

bool AllTruthy(const std::vector<ue::Path>& paths, const Roots& r) {
    for (const ue::Path& path : paths) {
        std::string why;
        const auto v = g.paths->Read(path, RootOf(path, r), why);
        if (!v || !v->Truthy()) return false;
    }
    return true;
}

bool AnyTruthy(const std::vector<ue::Path>& paths, const Roots& r) {
    for (const ue::Path& path : paths) {
        std::string why;
        const auto v = g.paths->Read(path, RootOf(path, r), why);
        if (v && v->Truthy()) return true;
    }
    return false;
}

bool ClassChainMatches(std::uintptr_t c, const std::vector<std::string>& patterns) {
    for (int depth = 0; c && depth < 64; ++depth, c = g.refl->Super(c))
        for (const std::string& p : patterns)
            if (::cameraunlock::unreal::NameMatches(p, g.refl->Name(c))) return true;
    return false;
}

// For a class gate: whether `object`'s class or one it extends matches. A
// class itself (the value of a class<> property, WorldInfo.GRI.GameClass) is
// matched by its own chain, so a gate can name the game mode a client is told of.
bool GateClassMatches(std::uintptr_t object, const std::vector<std::string>& patterns) {
    return ClassChainMatches(g.refl->ClassName(object) == "Class" ? object : g.refl->Class(object), patterns);
}

bool ClassMatches(std::uintptr_t object, const std::vector<std::string>& patterns) {
    return ClassChainMatches(g.refl->Class(object), patterns);
}

// Empty when the gate lets the pose through, otherwise why not.
std::string GateHolds(const profile::Gate& gate, const Roots& r) {
    if (!gate.unless.empty() && AllTruthy(gate.unless, r)) return {};
    if (AnyTruthy(gate.unlessAny, r)) return {};
    std::string why;
    bool missing = false;
    const std::optional<ue::Value> v = g.paths->Read(gate.path, RootOf(gate.path, r), why, &missing);
    const auto unreadable = [&](const std::string& what) {
        const bool pass = gate.unreadable == profile::Gate::Unreadable::Pass ||
                          (gate.unreadable == profile::Gate::Unreadable::PassIfMissing && missing);
        return pass ? std::string{} : gate.reason + " (" + what + ")";
    };
    if (!v) return unreadable("unreadable: " + why);
    const double x = v->kind == ue::Value::Kind::Real ? v->real : static_cast<double>(v->i);
    bool block = false;
    switch (gate.kind) {
        case profile::Gate::Kind::WhileTrue: block = v->Truthy(); break;
        case profile::Gate::Kind::WhileFalse: block = !v->Truthy(); break;
        case profile::Gate::Kind::WhileAbove: block = x > gate.value; break;
        case profile::Gate::Kind::WhileBelow: block = x < gate.value; break;
        case profile::Gate::Kind::WhileEquals: block = x == gate.value; break;
        case profile::Gate::Kind::UnlessEquals: block = x != gate.value; break;
        case profile::Gate::Kind::Class:
            if (v->kind != ue::Value::Kind::Object || !v->object) return unreadable(gate.path.text + " is no object");
            block = (!gate.forbid.empty() && GateClassMatches(v->object, gate.forbid)) ||
                    (!gate.require.empty() && !GateClassMatches(v->object, gate.require));
            break;
        case profile::Gate::Kind::ViewNear: break;  // refused by CheckProfile
    }
    return block && !::uht::profile::CutsceneLifted(gate) ? gate.reason : std::string{};
}

Roots RootsOf(std::uintptr_t controller) {
    Roots r;
    r.controller = controller;
    r.pawn = ObjectAt(controller, "Pawn");
    r.camera = ObjectAt(controller, "PlayerCamera");
    r.worldInfo = ObjectAt(controller, "WorldInfo");
    return r;
}

// [reticle] on UE3: the event the crosshair is drawn in and the line that
// finds what the aim is on while the view leans.
struct ReticleState {
    ue::Path drawOn;  // the draw path without its event
    std::int32_t drawName = -1;
    std::uintptr_t gWorld = 0;  // where the line check reads the world from
    std::optional<ue3lean::Trace> trace;
    bool inDraw = false;
    bool invoke = false;  // [reticle] invoke: no draw event
    bool native = false;  // [reticle] native: no draw event
    // The last reason the draw object or each position did not read, said once a reason.
    std::string drawFailed;
    std::vector<std::string> failed, halvesFailed;
    std::string screenFailed;
    bool fieldReported = false, traceReported = false, movedReported = false;
};
std::optional<ReticleState> g_reticle;

// A local player's frame just drawn, for the crosshair its HUD draws after it:
// the clean view and the one the pose put on screen, as the engine was handed
// them. Kept only for the world it was drawn in.
struct Frame {
    std::uintptr_t controller = 0, world = 0, drawObject = 0;
    bool fresh = false;  // drawn since its crosshair last was
    Roots roots;
    Vec3 cleanEye, drawnEye;
    Rot clean, drawn;
    std::uint64_t drawnMs = 0;  // GetTickCount64 when its view was last drawn
};
std::vector<Frame> g_frames;
// The thread the views are drawn on, which the game's frame runs on.
DWORD g_viewThread = 0;

// Why the pose is held off this frame; empty when it applies.
std::string HeldBy(const Roots& r) {
    if (g.profile.pausedGate && ObjectAt(r.worldInfo, "Pauser")) return "game paused";
    for (const profile::Gate& gate : g.profile.gates)
        if (std::string held = GateHolds(gate, r); !held.empty()) return held;
    return {};
}

#ifdef UHT_DEV_INPUT
// Dev builds: once a second each line of CameraUnlockWatch.txt is read as a
// profile path and its value logged when it changes; CameraUnlockConsole.txt's
// lines run through controller.ConsoleCommand and the file is deleted. Both
// sit beside the backend. Game thread, inside the frame's view point call.
std::wstring g_devDir;

std::string DevValue(const std::optional<ue::Value>& v, const std::string& why) {
    if (!v) return "(" + why + ")";
    if (v->kind == ue::Value::Kind::Object)
        return v->object ? g.refl->Name(v->object) + " (" + g.refl->ClassName(v->object) + ")" : "null";
    return v->ToString();
}

std::string DevReadFile(const std::wstring& path) {
    std::string text;
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return text;
    char buf[512];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
    std::fclose(f);
    return text;
}

std::vector<std::string> DevLines(const std::string& text) {
    std::vector<std::string> lines;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line[0] != '#') lines.push_back(line);
        at = end + 1;
    }
    return lines;
}

std::uintptr_t RootOf(const ue::Path& path, const Roots& r);

// Throws when a dev path starts from no UE3 root or calls a function with no
// ProcessEvent to call it through.
void DevCheckPath(const ue::Path& path) {
    ue3::CheckPath(path);
    bool root = false;
    for (const char* name : ue3::kRoots) root = root || path.root == name;
    if (!root) throw std::invalid_argument("'" + path.root + "' is not a UE3 root");
    if (g_haveProcessEvent) return;
    for (const ue::Path::Segment& seg : path.segments)
        if (seg.step == ue::Path::Segment::Step::Call)
            throw std::invalid_argument("it calls a function, and this build's ProcessEvent was not found");
}

// A field's value at `a`, for show; empty for a kind not shown.
std::string DevField(const std::string& kind, std::uintptr_t prop, std::uintptr_t a) {
    const cameraunlock::memory::Memory& mem = g.refl->Mem();
    char buf[320];
    if (kind == "BoolProperty") {
        ue3::Property p;
        p.at = prop;
        const auto m = g.refl->BoolMask(p);
        return m ? ((mem.Or0<std::uint32_t>(a) & *m) ? "true" : "false") : "?";
    }
    if (kind == "IntProperty") return std::to_string(mem.Or0<std::int32_t>(a));
    if (kind == "ByteProperty") return std::to_string(mem.Or0<std::uint8_t>(a));
    if (kind == "NameProperty") return g.refl->NameOf(mem.Or0<std::int32_t>(a));
    if (kind == "FloatProperty") {
        std::snprintf(buf, sizeof buf, "%g", mem.Or0<float>(a));
        return buf;
    }
    if (kind == "ObjectProperty" || kind == "ClassProperty" || kind == "ComponentProperty") {
        const std::uintptr_t o = mem.Ptr(a);
        return o ? g.refl->Name(o) + " (" + g.refl->ClassName(o) + ")" : "null";
    }
    if (kind == "StructProperty") {
        // Rotators and vectors, as three numbers: ints for a rotator, floats otherwise.
        ue3::Property p;
        p.at = prop;
        const std::string s = g.refl->Name(g.refl->Extra(p));
        if (s == "Rotator")
            std::snprintf(buf, sizeof buf, "(%d %d %d)", mem.Or0<std::int32_t>(a), mem.Or0<std::int32_t>(a + 4),
                          mem.Or0<std::int32_t>(a + 8));
        else if (s == "Vector")
            std::snprintf(buf, sizeof buf, "(%g %g %g)", mem.Or0<float>(a), mem.Or0<float>(a + 4), mem.Or0<float>(a + 8));
        else if (s == "Quat")
            std::snprintf(buf, sizeof buf, "(%.4f %.4f %.4f %.4f)", mem.Or0<float>(a), mem.Or0<float>(a + 4),
                          mem.Or0<float>(a + 8), mem.Or0<float>(a + 12));
        else if (s == "Matrix") {
            // Its three axes and its origin.
            std::snprintf(buf, sizeof buf, "x (%.3f %.3f %.3f) y (%.3f %.3f %.3f) z (%.3f %.3f %.3f) at (%.1f %.1f %.1f)",
                          mem.Or0<float>(a), mem.Or0<float>(a + 4), mem.Or0<float>(a + 8), mem.Or0<float>(a + 16),
                          mem.Or0<float>(a + 20), mem.Or0<float>(a + 24), mem.Or0<float>(a + 32), mem.Or0<float>(a + 36),
                          mem.Or0<float>(a + 40), mem.Or0<float>(a + 48), mem.Or0<float>(a + 52), mem.Or0<float>(a + 56));
        } else
            return "struct " + s;
        return buf;
    }
    return {};
}

// Every field of the struct or class `type` (and the ones it extends) of the
// value at `base`, one line each, prefixed. Arrays show their count, and up to
// 24 elements when the elements are structs or objects.
// Set by "showdeep": structs are opened and arrays shown whole.
bool g_devDeep = false;
// Set while the dev hold writes, so its setprop lines are not logged.
bool g_devQuiet = false;
void DevShowFields(std::uintptr_t type, std::uintptr_t base, const std::string& prefix, int depth) {
    const cameraunlock::memory::Memory& mem = g.refl->Mem();
    const ue3::Layout& l = g.refl->Offsets();
    // Capped, as a hand-typed path can land on an object that is not one.
    int supers = 0;
    for (std::uintptr_t s = type; s && supers < 64; s = g.refl->Super(s), ++supers) {
        int fields = 0;
        for (std::uintptr_t f = mem.Ptr(s + l.children); f && fields < 4096; f = mem.Ptr(f + l.next), ++fields) {
            const std::string kind = g.refl->ClassName(f);
            if (kind.size() < 8 || kind.compare(kind.size() - 8, 8, "Property") != 0) continue;
            const std::uintptr_t a = base + static_cast<std::uintptr_t>(g.refl->Size(f + l.offset));
            const std::string name = g.refl->Name(f);
            if (kind == "ArrayProperty") {
                const std::uintptr_t data = mem.Ptr(a);
                const std::int32_t count = mem.Or0<std::int32_t>(a + sizeof(std::uintptr_t));
                log::Line("show: %s%s = array of %d", prefix.c_str(), name.c_str(), count);
                ue3::Property ap;
                ap.at = f;
                const std::uintptr_t inner = g.refl->Extra(ap);
                const std::string innerKind = inner ? g.refl->ClassName(inner) : "";
                const std::int32_t size = inner ? g.refl->Size(inner + l.elementSize) : 0;
                if (!data || size <= 0 || depth > (g_devDeep ? 8 : 2)) continue;
                for (std::int32_t i = 0; i < count && i < (g_devDeep ? 4096 : 24); ++i) {
                    const std::uintptr_t e = data + static_cast<std::uintptr_t>(i) * static_cast<std::uintptr_t>(size);
                    const std::string at = prefix + name + "[" + std::to_string(i) + "].";
                    if (innerKind == "StructProperty") {
                        ue3::Property ip;
                        ip.at = inner;
                        DevShowFields(g.refl->Extra(ip), e, at, depth + 1);
                    } else if (const std::string v = DevField(innerKind, inner, e); !v.empty()) {
                        log::Line("show: %s%s[%d] = %s", prefix.c_str(), name.c_str(), i, v.c_str());
                    }
                }
                continue;
            }
            if (g_devDeep && kind == "StructProperty" && depth < 8) {
                ue3::Property sp;
                sp.at = f;
                if (const std::uintptr_t inner = g.refl->Extra(sp)) {
                    DevShowFields(inner, a, prefix + name + ".", depth + 1);
                    continue;
                }
            }
            const std::string v = DevField(kind, f, a);
            if (!v.empty())
                log::Line("show: %s%s @0x%x = %s", prefix.c_str(), name.c_str(),
                          static_cast<unsigned>(g.refl->Size(f + l.offset)), v.c_str());
        }
    }
}

// "show <path>": every field of the object at the end of the path. "find
// <Class>": the live objects of that class, with their Outer, at most 40.
void DevCommand(const std::string& line, const Roots& r) {
    if (line.rfind("bones ", 0) == 0 || line.rfind("hidebone ", 0) == 0 || line.rfind("unhidebone ", 0) == 0) {
        // "bones <path to a skeletal mesh>": its bone names (GetBoneName) and
        // each one's parent (GetParentBone). "hidebone <path> <bone>" and
        // "unhidebone <path> <bone>": HideBoneByName and UnHideBoneByName on it.
        const std::string verb = line.substr(0, line.find(' '));
        std::string rest = line.substr(verb.size() + 1);
        std::string bone;
        if (verb != "bones") {
            const std::size_t space = rest.rfind(' ');
            if (space == std::string::npos) throw std::invalid_argument(verb + " takes a mesh path and a bone");
            bone = rest.substr(space + 1);
            rest = rest.substr(0, space);
        }
        const ue::Path path = ue::ParsePath(rest);
        DevCheckPath(path);
        std::string why;
        const auto v = g.paths->Read(path, RootOf(path, r), why);
        if (!v || v->kind != ue::Value::Kind::Object || !v->object) throw std::invalid_argument("no object: " + why);
        if (!g_haveProcessEvent) throw std::invalid_argument("no ProcessEvent to call through");
        const auto call = [&](std::uintptr_t fn, std::vector<std::uint8_t>& params) {
        CallProcessEvent(v->object, fn, params.data());
        };
        if (const std::uintptr_t parent = ue3carry::BonesFrom(*g.refl, v->object))
            throw std::invalid_argument(path.text + " takes its bones from " + g.refl->Name(parent) +
                                        "; the engine asserts on a bone call there, so ask that one");
        const std::uintptr_t cls = g.refl->Class(v->object);
        if (verb != "bones") {
            std::string no;
            const std::uintptr_t fn = g.refl->FindCallable(cls, verb == "hidebone" ? "HideBoneByName" : "UnHideBoneByName", no);
            if (!fn) throw std::invalid_argument(no);
            const auto name = g.refl->FindProperty(fn, "BoneName");
            const std::int32_t id = g.refl->FindName(bone);
            if (!name || id < 0) throw std::invalid_argument("no " + verb + " function, or no name " + bone);
            std::vector<std::uint8_t> params(static_cast<std::size_t>(g.refl->PropertiesSize(fn)) + 16, 0);
            const std::int32_t at[2] = {id, 0};
            std::memcpy(params.data() + name->offset, at, sizeof(at));
            call(fn, params);
            log::Line("bones: %s %s on %s", verb.c_str(), bone.c_str(), path.text.c_str());
            return;
        }
        std::string no;
        const std::uintptr_t fn = g.refl->FindCallable(cls, "GetBoneName", no);
        if (!fn) throw std::invalid_argument(no);
        const auto index = g.refl->FindProperty(fn, "BoneIndex");
        const auto ret = fn ? g.refl->FindProperty(fn, "ReturnValue") : std::nullopt;
        if (!index || !ret) throw std::invalid_argument("no GetBoneName(BoneIndex) to call");
        const std::uintptr_t parentFn = g.refl->FindCallable(cls, "GetParentBone", no);
        const auto parentIn = parentFn ? g.refl->FindProperty(parentFn, "BoneName") : std::nullopt;
        const auto parentOut = parentFn ? g.refl->FindProperty(parentFn, "ReturnValue") : std::nullopt;
        std::string names;
        int n = 0;
        for (std::int32_t i = 0; i < 512; ++i) {
            std::vector<std::uint8_t> params(static_cast<std::size_t>(g.refl->PropertiesSize(fn)) + 16, 0);
            std::memcpy(params.data() + index->offset, &i, sizeof(i));
            call(fn, params);
            std::int32_t name[2] = {};
            std::memcpy(name, params.data() + ret->offset, sizeof(name));
            if (name[0] <= 0) break;  // NAME_None past the last bone
            names += (names.empty() ? "" : ", ") + std::to_string(i) + " " + g.refl->NameOf(name[0]);
            if (parentIn && parentOut) {
                std::vector<std::uint8_t> asked(static_cast<std::size_t>(g.refl->PropertiesSize(parentFn)) + 16, 0);
                std::memcpy(asked.data() + parentIn->offset, name, sizeof(name));
                call(parentFn, asked);
                std::int32_t parent = 0;
                std::memcpy(&parent, asked.data() + parentOut->offset, sizeof(parent));
                names += " < " + (parent > 0 ? g.refl->NameOf(parent) : std::string("none"));
            }
            ++n;
        }
        log::Line("bones: %s has %d: %s%s", path.text.c_str(), n, names.c_str(),
                  parentIn && parentOut ? "" : (", parents not shown: " + (parentFn ? std::string("GetParentBone has no BoneName or ReturnValue") : no)).c_str());
        return;
    }
    if (line.rfind("callname ", 0) == 0) {
        // "callname <object name> <Function> [numbers...]": the function called
        // on the live object of that name, its parameters filled in order from
        // the numbers (a float, int or bool takes one, a struct of floats one
        // per float), then every parameter logged as the call left it.
        std::istringstream in(line.substr(9));
        std::string objectName, name;
        if (!(in >> objectName >> name)) throw std::invalid_argument("callname takes an object name, a function and numbers");
        // A string parameter takes one word as it is; every other takes numbers.
        std::vector<std::string> words;
        for (std::string w; in >> w;) words.push_back(w);
        std::vector<double> numbers;
        for (const std::string& w : words) numbers.push_back(std::strtod(w.c_str(), nullptr));
        std::uintptr_t object = 0;
        for (std::int32_t i = 0; i < g.refl->ObjectCount() && !object; ++i) {
            const std::uintptr_t o = g.refl->Object(i);
            if (o && g.refl->Name(o) == objectName) object = o;
        }
        if (!object) throw std::invalid_argument("no live object is named " + objectName);
        std::string why;
        const std::uintptr_t fn = g.refl->FindCallable(g.refl->Class(object), name, why);
        if (!fn) throw std::invalid_argument(why);
        const cameraunlock::memory::Memory& mem = g.refl->Mem();
        const ue3::Layout& l = g.refl->Offsets();
        std::vector<std::uint8_t> params(static_cast<std::size_t>(g.refl->PropertiesSize(fn)) + 64, 0);
        struct Param {
            std::string name, type;
            std::int32_t offset, size;
            std::uint32_t mask;
        };
        std::vector<Param> list;
        std::size_t next = 0;
        int fields = 0;
        for (std::uintptr_t f = mem.Ptr(fn + static_cast<std::uintptr_t>(l.children)); f && fields < 64;
             f = mem.Ptr(f + static_cast<std::uintptr_t>(l.next)), ++fields) {
            const std::string type = g.refl->ClassName(f);
            if (type.size() < 8 || type.compare(type.size() - 8, 8, "Property") != 0) continue;
            ue3::Property p;
            p.at = f;
            Param one{g.refl->Name(f), type, g.refl->Size(f + static_cast<std::uintptr_t>(l.offset)),
                      g.refl->Size(f + static_cast<std::uintptr_t>(l.elementSize)), 0};
            if (one.offset < 0 || one.size <= 0 || static_cast<std::size_t>(one.offset + one.size) > params.size() - 64)
                throw std::invalid_argument(name + "'s parameter " + one.name + " lies outside its parameter block");
            std::uint8_t* at = params.data() + one.offset;
            if (type == "BoolProperty") {
                one.mask = g.refl->BoolMask(p).value_or(1u);
                if (next < numbers.size() && numbers[next++] != 0) std::memcpy(at, &one.mask, 4);
            } else if (type == "FloatProperty") {
                if (next < numbers.size()) {
                    const float v = static_cast<float>(numbers[next++]);
                    std::memcpy(at, &v, 4);
                }
            } else if (type == "IntProperty" || type == "ByteProperty") {
                if (next < numbers.size()) {
                    const std::int32_t v = static_cast<std::int32_t>(numbers[next++]);
                    std::memcpy(at, &v, type == "ByteProperty" ? 1 : 4);
                }
            } else if (type == "StrProperty") {
                if (next < words.size()) {
                    // Leaked, as the engine may keep it: dev builds only.
                    auto* wide = new std::wstring(words[next].begin(), words[next].end());
                    ++next;
                    struct {
                        wchar_t* data;
                        std::int32_t num, max;
                    } str{wide->data(), static_cast<std::int32_t>(wide->size() + 1),
                          static_cast<std::int32_t>(wide->size() + 1)};
                    std::memcpy(at, &str, sizeof str);
                }
            } else if (type == "StructProperty") {
                for (std::int32_t k = 0; k + 4 <= one.size && next < numbers.size(); k += 4) {
                    const float v = static_cast<float>(numbers[next++]);
                    std::memcpy(at + k, &v, 4);
                }
            }
            list.push_back(one);
        }
        if (!g_haveProcessEvent) throw std::invalid_argument("no ProcessEvent to call through");
        CallProcessEvent(object, fn, params.data());
        std::string out;
        for (const Param& one : list) {
            const std::uint8_t* at = params.data() + one.offset;
            char text[400];
            if (one.type == "BoolProperty") {
                std::uint32_t v = 0;
                std::memcpy(&v, at, 4);
                std::snprintf(text, sizeof text, "%s=%d", one.name.c_str(), (v & one.mask) ? 1 : 0);
            } else if (one.type == "FloatProperty") {
                float v = 0;
                std::memcpy(&v, at, 4);
                std::snprintf(text, sizeof text, "%s=%g", one.name.c_str(), v);
            } else if (one.type == "IntProperty") {
                std::int32_t v = 0;
                std::memcpy(&v, at, 4);
                std::snprintf(text, sizeof text, "%s=%d", one.name.c_str(), v);
            } else if (one.type == "ObjectProperty") {
                std::uintptr_t v = 0;
                std::memcpy(&v, at, sizeof v);
                std::snprintf(text, sizeof text, "%s=%s", one.name.c_str(), v ? g.refl->Name(v).c_str() : "null");
            } else if (one.type == "StrProperty") {
                struct {
                    const wchar_t* data;
                    std::int32_t num, max;
                } str{};
                std::memcpy(&str, at, sizeof str);
                std::string narrow;
                for (std::int32_t k = 0; str.data && k + 1 < str.num && k < 200; ++k)
                    narrow += static_cast<char>(str.data[k] < 128 ? str.data[k] : '?');
                std::snprintf(text, sizeof text, "%s='%s'", one.name.c_str(), narrow.c_str());
            } else if (one.type == "StructProperty" && one.size <= 64) {
                std::string floats;
                for (std::int32_t k = 0; k + 4 <= one.size; k += 4) {
                    float v = 0;
                    std::memcpy(&v, at + k, 4);
                    char f[24];
                    std::snprintf(f, sizeof f, "%s%g", floats.empty() ? "" : " ", v);
                    floats += f;
                }
                std::snprintf(text, sizeof text, "%s=(%s)", one.name.c_str(), floats.c_str());
            } else {
                std::snprintf(text, sizeof text, "%s=<%s %d bytes>", one.name.c_str(), one.type.c_str(), one.size);
            }
            out += std::string(out.empty() ? "" : ", ") + text;
        }
        log::Line("dev console: %s.%s called: %s", objectName.c_str(), name.c_str(), out.c_str());
        return;
    }
    if (line.rfind("callbool ", 0) == 0) {
        // "callbool <path> <Function> <0|1>": the function called on the
        // object at the path with its first parameter, a bool, set.
        std::istringstream in(line.substr(9));
        std::string at, name;
        int value = 0;
        if (!(in >> at >> name >> value)) throw std::invalid_argument("callbool takes a path, a function and 0 or 1");
        const ue::Path path = ue::ParsePath(at);
        DevCheckPath(path);
        std::string why;
        const auto v = g.paths->Read(path, RootOf(path, r), why);
        if (!v || v->kind != ue::Value::Kind::Object || !v->object) throw std::invalid_argument("no object: " + why);
        const std::uintptr_t fn = g.refl->FindCallable(g.refl->Class(v->object), name, why);
        if (!fn) throw std::invalid_argument(why);
        const std::uintptr_t first = g.refl->Mem().Ptr(fn + static_cast<std::uintptr_t>(g.refl->Offsets().children));
        ue3::Property bp;
        bp.at = first;
        const auto mask = first ? g.refl->BoolMask(bp) : std::nullopt;
        if (!first || g.refl->ClassName(first) != "BoolProperty" || !mask)
            throw std::invalid_argument(name + "'s first parameter is no bool");
        std::vector<std::uint8_t> params(static_cast<std::size_t>(g.refl->PropertiesSize(fn)) + 16, 0);
        const std::uint32_t bits = value ? *mask : 0u;
        std::memcpy(params.data() + g.refl->Size(first + g.refl->Offsets().offset), &bits, sizeof bits);
        if (!g_haveProcessEvent) throw std::invalid_argument("no ProcessEvent to call through");
        CallProcessEvent(v->object, fn, params.data());
        log::Line("dev console: %s.%s(%d) called", path.text.c_str(), name.c_str(), value);
        return;
    }
    if (line.rfind("propowner ", 0) == 0) {
        // "propowner <Property>": the fields of that name and what declares
        // each (a class, a struct or a function), at most 40.
        const std::string want = line.substr(10);
        int shown = 0;
        for (std::int32_t i = 0; i < g.refl->ObjectCount() && shown < 40; ++i) {
            const std::uintptr_t o = g.refl->Object(i);
            if (!o || g.refl->Name(o) != want) continue;
            const std::string kind = g.refl->ClassName(o);
            if (kind.size() < 8 || kind.compare(kind.size() - 8, 8, "Property") != 0) continue;
            ++shown;
            log::Line("propowner: %s (%s) in %s", want.c_str(), kind.c_str(), g.refl->Name(g.refl->Outer(o)).c_str());
        }
        log::Line("propowner: %s: %d shown", want.c_str(), shown);
        return;
    }
    if (line.rfind("setprop ", 0) == 0) {
        // "setprop <path to an object> <Property> <number>": a bool, byte,
        // int or float property of that object written.
        std::istringstream in(line.substr(8));
        std::string at, name;
        double value = 0;
        if (!(in >> at >> name >> value)) throw std::invalid_argument("setprop takes a path, a property and a number");
        // "@<name>" is the live object of that name, for one no path reaches.
        std::uintptr_t object = 0;
        if (at.rfind('@', 0) == 0) {
            for (std::int32_t i = 0; i < g.refl->ObjectCount() && !object; ++i) {
                const std::uintptr_t o = g.refl->Object(i);
                if (o && g.refl->Name(o) == at.substr(1)) object = o;
            }
            if (!object) throw std::invalid_argument("no live object is named " + at.substr(1));
        } else {
            const ue::Path path = ue::ParsePath(at);
            DevCheckPath(path);
            std::string why;
            const auto v = g.paths->Read(path, RootOf(path, r), why);
            if (!v || v->kind != ue::Value::Kind::Object || !v->object) throw std::invalid_argument("no object: " + why);
            object = v->object;
        }
        // A dotted property ("MovementPlayer.HackHackHackFirstPerson",
        // "Poses[0].Movement.Style") is followed through the structs and
        // arrays of structs it names.
        const cameraunlock::memory::Memory& mem = g.refl->Mem();
        const ue3::Layout& l = g.refl->Offsets();
        std::uintptr_t type = g.refl->Class(object);
        std::uintptr_t base = object;
        std::optional<ue3::Property> p;
        for (std::size_t from = 0;;) {
            const std::size_t dot = name.find('.', from);
            std::string part = name.substr(from, dot == std::string::npos ? std::string::npos : dot - from);
            long index = -1;
            if (const std::size_t open = part.find('['); open != std::string::npos) {
                index = std::strtol(part.c_str() + open + 1, nullptr, 10);
                part = part.substr(0, open);
            }
            p = g.refl->FindProperty(type, part);
            if (!p) throw std::invalid_argument(g.refl->Name(type) + " has no " + part);
            if (index >= 0) {
                if (p->type != "ArrayProperty") throw std::invalid_argument(part + " is a " + p->type + ", not an array");
                const std::uintptr_t a = base + static_cast<std::uintptr_t>(p->offset);
                const std::int32_t count = mem.Or0<std::int32_t>(a + sizeof(std::uintptr_t));
                if (index >= count) throw std::invalid_argument(part + " has " + std::to_string(count) + " elements");
                const std::uintptr_t inner = g.refl->Extra(*p);
                if (!inner || g.refl->ClassName(inner) != "StructProperty")
                    throw std::invalid_argument(part + " is not an array of structs");
                ue3::Property ip;
                ip.at = inner;
                base = mem.Ptr(a) + static_cast<std::uintptr_t>(index) *
                                        static_cast<std::uintptr_t>(g.refl->Size(inner + l.elementSize));
                type = g.refl->Extra(ip);
                if (dot == std::string::npos) throw std::invalid_argument(part + "[" + std::to_string(index) + "] is a struct, not a value");
                from = dot + 1;
                continue;
            }
            if (dot == std::string::npos) break;
            if (p->type != "StructProperty") throw std::invalid_argument(part + " is a " + p->type + ", not a struct");
            base += static_cast<std::uintptr_t>(p->offset);
            type = g.refl->Extra(*p);
            from = dot + 1;
        }
        const auto a = reinterpret_cast<std::uint8_t*>(base + static_cast<std::uintptr_t>(p->offset));
        if (p->type == "BoolProperty") {
            const std::uint32_t mask = g.refl->BoolMask(*p).value();
            std::uint32_t bits = 0;
            std::memcpy(&bits, a, 4);
            bits = value != 0 ? (bits | mask) : (bits & ~mask);
            std::memcpy(a, &bits, 4);
        } else if (p->type == "ByteProperty") {
            if (!(value >= 0 && value <= 255)) throw std::invalid_argument(name + " is a byte, 0 to 255");
            *a = static_cast<std::uint8_t>(value);
        } else if (p->type == "IntProperty") {
            if (!(value >= INT32_MIN && value <= INT32_MAX)) throw std::invalid_argument(name + " is a 32-bit int");
            const std::int32_t n = static_cast<std::int32_t>(value);
            std::memcpy(a, &n, 4);
        } else if (p->type == "FloatProperty") {
            const float f = static_cast<float>(value);
            std::memcpy(a, &f, 4);
        } else {
            throw std::invalid_argument(name + " is a " + p->type + ", which setprop does not write");
        }
        if (!g_devQuiet) log::Line("dev console: %s.%s = %g", at.c_str(), name.c_str(), value);
        return;
    }
    if (line.rfind("names ", 0) == 0) {
        // "names <piece> [class]": live objects whose name holds the piece,
        // any case, of that class if one is given (the first 300).
        std::istringstream in(line.substr(6));
        std::string piece, cls;
        if (!(in >> piece)) throw std::invalid_argument("names takes a piece of a name and maybe a class");
        in >> cls;
        const auto lower = [](std::string s) {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        const std::string want = lower(piece);
        int shown = 0;
        for (std::int32_t i = 0; i < g.refl->ObjectCount() && shown < 300; ++i) {
            const std::uintptr_t o = g.refl->Object(i);
            if (!o) continue;
            const std::string name = g.refl->Name(o);
            if (lower(name).find(want) == std::string::npos) continue;
            const std::string kind = g.refl->ClassName(o);
            if (!cls.empty() && kind != cls) continue;
            ++shown;
            log::Line("names: %s (%s) in %s", name.c_str(), kind.c_str(), g.refl->Name(g.refl->Outer(o)).c_str());
        }
        log::Line("names: %s: %d shown", piece.c_str(), shown);
        return;
    }
    if (line.rfind("members ", 0) == 0) {
        // "members <outer>": what that class, struct or function declares
        // (properties with their offset and size, functions with whether
        // they have code to call).
        const std::string outer = line.substr(8);
        const ue3::Layout& l = g.refl->Offsets();
        int shown = 0;
        for (std::int32_t i = 0; i < g.refl->ObjectCount() && shown < 300; ++i) {
            const std::uintptr_t o = g.refl->Object(i);
            if (!o || g.refl->Name(g.refl->Outer(o)) != outer) continue;
            const std::string kind = g.refl->ClassName(o);
            ++shown;
            if (kind.size() > 8 && kind.compare(kind.size() - 8, 8, "Property") == 0) {
                log::Line("members: %s %s at +0x%x, %d bytes", kind.c_str(), g.refl->Name(o).c_str(),
                          g.refl->Size(o + static_cast<std::uintptr_t>(l.offset)),
                          g.refl->Size(o + static_cast<std::uintptr_t>(l.elementSize)));
            } else if (kind == "Function") {
                std::string why;
                const std::uintptr_t cls = g.refl->Outer(o);
                const bool callable = g.refl->FindCallable(cls, g.refl->Name(o), why) != 0;
                log::Line("members: Function %s: %s", g.refl->Name(o).c_str(), callable ? "has code" : why.c_str());
            } else {
                log::Line("members: %s %s", kind.c_str(), g.refl->Name(o).c_str());
            }
        }
        log::Line("members: %s: %d shown", outer.c_str(), shown);
        return;
    }
    if (line.rfind("find ", 0) == 0) {
        const std::string cls = line.substr(5);
        int shown = 0;
        for (std::int32_t i = 0; i < g.refl->ObjectCount() && shown < 40; ++i) {
            const std::uintptr_t o = g.refl->Object(i);
            if (!o || !g.refl->IsA(o, cls)) continue;
            const std::string name = g.refl->Name(o);
            if (name.rfind("Default__", 0) == 0 || g.refl->ClassName(o) == "Class") continue;
            ++shown;
            log::Line("find: %s %s (%s) in %s", cls.c_str(), name.c_str(), g.refl->ClassName(o).c_str(),
                      g.refl->Name(g.refl->Outer(o)).c_str());
        }
        log::Line("find: %s: %d shown", cls.c_str(), shown);
        return;
    }
    if (line.rfind("funcs ", 0) == 0) {
        // The script functions a class declares (their outer is the class).
        const std::string cls = line.substr(6);
        std::string names;
        int n = 0;
        for (std::int32_t i = 0; i < g.refl->ObjectCount(); ++i) {
            const std::uintptr_t o = g.refl->Object(i);
            if (!o || g.refl->ClassName(o) != "Function" || g.refl->Name(g.refl->Outer(o)) != cls) continue;
            names += (names.empty() ? "" : ", ") + g.refl->Name(o);
            ++n;
        }
        log::Line("funcs: %s declares %d: %s", cls.c_str(), n, names.c_str());
        return;
    }
    if (line.rfind("script ", 0) == 0) {
        // "script <Function> <Class>": the function's own bytes as hex and,
        // for every word in its compiled script that is a live object, that
        // object's name, and every name a virtual call (0x1b) asks for.
        // For reading which functions and fields a script function reaches.
        std::istringstream in(line.substr(7));
        std::string name, outer;
        if (!(in >> name >> outer)) throw std::invalid_argument("script takes a function and its class");
        const cameraunlock::memory::Memory& mem = g.refl->Mem();
        std::uintptr_t fn = 0;
        std::unordered_map<std::uintptr_t, std::int32_t> live;
        for (std::int32_t i = 0; i < g.refl->ObjectCount(); ++i) {
            const std::uintptr_t o = g.refl->Object(i);
            if (!o) continue;
            live[o] = i;
            if (!fn && g.refl->ClassName(o) == "Function" && g.refl->Name(o) == name && g.refl->Name(g.refl->Outer(o)) == outer)
                fn = o;
        }
        if (!fn) throw std::invalid_argument("no function " + outer + "." + name);
        std::uint8_t head[0xa0] = {};
        mem.Read(fn, head, sizeof head);
        std::string hex;
        char b[8];
        for (std::size_t i = 0; i < sizeof head; ++i) {
            std::snprintf(b, sizeof b, "%02x%s", head[i], (i % 4 == 3) ? " " : "");
            hex += b;
        }
        log::Line("script: %s.%s at %p: %s", outer.c_str(), name.c_str(), reinterpret_cast<void*>(fn), hex.c_str());
        const std::int32_t from = g.refl->Offsets().propertiesSize + 4;
        constexpr std::int32_t kPtr = static_cast<std::int32_t>(sizeof(std::uintptr_t));
        for (std::int32_t at = from; at + kPtr + 8 <= static_cast<std::int32_t>(sizeof head); at += 4) {
            std::uintptr_t data = 0;
            std::int32_t num = 0, max = 0;
            std::memcpy(&data, head + at, kPtr);
            std::memcpy(&num, head + at + kPtr, 4);
            std::memcpy(&max, head + at + kPtr + 4, 4);
            if (!data || num <= 0 || num > 65536 || max < num || max > 262144) continue;
            std::vector<std::uint8_t> code(static_cast<std::size_t>(num));
            if (!mem.Read(data, code.data(), code.size())) continue;
            log::Line("script: a byte array of %d at +0x%x", num, at);
            for (std::size_t i = 0; i < code.size(); i += 64) {
                std::string row;
                for (std::size_t j = i; j < code.size() && j < i + 64; ++j) {
                    std::snprintf(b, sizeof b, "%02x", code[j]);
                    row += b;
                }
                log::Line("script: +%04zx %s", i, row.c_str());
            }
            for (std::size_t i = 0; i + 4 <= code.size(); ++i) {
                std::uintptr_t v = 0;
                std::memcpy(&v, code.data() + i, i + sizeof v <= code.size() ? sizeof v : 4);
                if (const auto it = live.find(v); it != live.end())
                    log::Line("script: +%04zx object %s (%s) in %s", i, g.refl->Name(v).c_str(), g.refl->ClassName(v).c_str(),
                              g.refl->Name(g.refl->Outer(v)).c_str());
                if (i > 0 && code[i - 1] == 0x1b && v < 1000000)
                    log::Line("script: +%04zx virtual call %s", i - 1, g.refl->NameOf(static_cast<std::int32_t>(v)).c_str());
            }
        }
        return;
    }
    if (line.rfind("showdeep ", 0) == 0) {
        // "showdeep <name> [outer]": showname with structs opened and arrays whole.
        g_devDeep = true;
        try {
            DevCommand("showname " + line.substr(9), r);
        } catch (...) {
            g_devDeep = false;
            throw;
        }
        g_devDeep = false;
        return;
    }
    if (line.rfind("showname ", 0) == 0) {
        // The live object of that name, for one no path reaches (an element of
        // an array); "showname <name> <outer>" for the one inside that outer.
        const std::string rest = line.substr(9);
        const std::size_t space = rest.find(' ');
        const std::string name = rest.substr(0, space);
        const std::string outer = space == std::string::npos ? std::string{} : rest.substr(space + 1);
        for (std::int32_t i = 0; i < g.refl->ObjectCount(); ++i) {
            const std::uintptr_t o = g.refl->Object(i);
            if (!o || g.refl->Name(o) != name) continue;
            if (!outer.empty() && g.refl->Name(g.refl->Outer(o)) != outer) continue;
            log::Line("show: %s (%s) in %s", name.c_str(), g.refl->ClassName(o).c_str(), g.refl->Name(g.refl->Outer(o)).c_str());
            DevShowFields(g.refl->Class(o), o, "", 0);
            return;
        }
        log::Line("show: no live object is named %s%s%s", name.c_str(), outer.empty() ? "" : " in ", outer.c_str());
        return;
    }
    const ue::Path path = ue::ParsePath(line.substr(5));
    DevCheckPath(path);
    std::string why;
    std::optional<ue::Value> v;
    if (path.segments.empty()) {
        v.emplace();
        v->kind = ue::Value::Kind::Object;
        v->object = RootOf(path, r);
    } else {
        v = g.paths->Read(path, RootOf(path, r), why);
    }
    if (!v || v->kind != ue::Value::Kind::Object || !v->object) {
        log::Line("show: %s is no object (%s)", path.text.c_str(), DevValue(v, why).c_str());
        return;
    }
    log::Line("show: %s is %s (%s)", path.text.c_str(), g.refl->Name(v->object).c_str(),
              g.refl->ClassName(v->object).c_str());
    DevShowFields(g.refl->Class(v->object), v->object, "", 0);
}

// "CameraUnlockTrace.txt", one function or class name a line: every
// ProcessEvent call of a function of that name, or on an object of that
// class, is logged with its parameters (the first 40 of each function, then
// every 500th). For finding which event carries what the game draws.
SRWLOCK g_traceLock = SRWLOCK_INIT;
std::set<std::string> g_traceNames;
std::map<std::uintptr_t, std::uint64_t> g_traceCounts;
// "CameraUnlockHold.txt": a first line of function names, then setprop
// lines run (quietly) before every ProcessEvent call of one of them, with
// $camx and $camy replaced by the calling pawn's controller yaw as a unit
// direction. For holding a value the game rewrites every tick.
std::set<std::string> g_holdFunctions;
std::vector<std::string> g_holdLines;
void DevCommand(const std::string& line, const Roots& r);
void DevHold(std::uintptr_t object, std::uintptr_t function) {
    AcquireSRWLockShared(&g_traceLock);
    const bool hit = !g_holdFunctions.empty() && g_holdFunctions.count(g.refl->Name(function));
    const std::vector<std::string> lines = hit ? g_holdLines : std::vector<std::string>{};
    ReleaseSRWLockShared(&g_traceLock);
    if (lines.empty()) return;
    double yaw = 0;
    if (const auto c = g.refl->FindProperty(g.refl->Class(object), "Controller")) {
        const std::uintptr_t controller = g.refl->Mem().Ptr(object + static_cast<std::uintptr_t>(c->offset));
        if (const auto rot = controller ? g.refl->FindProperty(g.refl->Class(controller), "Rotation") : std::nullopt)
            if (const auto y = rot->type == "StructProperty" ? g.refl->FindProperty(g.refl->Extra(*rot), "Yaw") : std::nullopt)
                yaw = g.refl->Mem().Or0<std::int32_t>(controller + static_cast<std::uintptr_t>(rot->offset + y->offset)) *
                      (3.14159265358979 / 32768.0);
    }
    Roots none;
    none.pawn = object;
    g_devQuiet = true;
    for (std::string line : lines) {
        for (const auto& [token, value] : {std::pair<std::string, double>{"$camx", std::cos(yaw)}, {"$camy", std::sin(yaw)}}) {
            if (const std::size_t at = line.find(token); at != std::string::npos) line.replace(at, token.size(), std::to_string(value));
        }
        try {
            DevCommand(line, none);
        } catch (const std::exception& e) {
            g_devQuiet = false;
            log::Line("hold: %s: %s", line.c_str(), e.what());
            AcquireSRWLockExclusive(&g_traceLock);
            g_holdFunctions.clear();
            ReleaseSRWLockExclusive(&g_traceLock);
            return;
        }
    }
    g_devQuiet = false;
}
void DevTrace(std::uintptr_t object, std::uintptr_t function, void* params) {
    if (object && function) DevHold(object, function);
    AcquireSRWLockShared(&g_traceLock);
    const bool any = !g_traceNames.empty();
    ReleaseSRWLockShared(&g_traceLock);
    if (!any || !object || !function) return;
    const std::string fn = g.refl->Name(function);
    const std::string cls = g.refl->ClassName(object);
    AcquireSRWLockExclusive(&g_traceLock);
    const bool hit = g_traceNames.count(fn) || g_traceNames.count(cls);
    const std::uint64_t n = hit ? ++g_traceCounts[function] : 0;
    ReleaseSRWLockExclusive(&g_traceLock);
    if (!hit || (n > 40 && n % 500 != 0)) return;
    log::Line("trace: #%llu %s (%s).%s of %s", static_cast<unsigned long long>(n), g.refl->Name(object).c_str(),
              cls.c_str(), fn.c_str(), g.refl->Name(g.refl->Outer(function)).c_str());
    if (params) DevShowFields(function, reinterpret_cast<std::uintptr_t>(params), "  ", 1);
}
void EnsureProcessEventDetour(std::uintptr_t object, const char* why);


void DevWatch(const Roots& r) {
    static std::uint64_t lastLook = 0;
    static std::string lastText;
    static std::vector<std::pair<ue::Path, std::string>> watched;  // path, last value logged
    const std::uint64_t now = GetTickCount64();
    if (g_devDir.empty() || now - lastLook < 1000) return;
    lastLook = now;
    const std::string text = DevReadFile(g_devDir + L"/CameraUnlockWatch.txt");
    if (text != lastText) {
        lastText = text;
        watched.clear();
        for (const std::string& line : DevLines(text)) {
            try {
                ue::Path path = ue::ParsePath(line);
                DevCheckPath(path);
                watched.emplace_back(std::move(path), std::string("\x01"));
            } catch (const std::exception& e) {
                log::Line("watch: %s is not a path: %s", line.c_str(), e.what());
            }
        }
        log::Line("watch: %zu paths", watched.size());
    }
    for (auto& [path, last] : watched) {
        std::string why;
        const std::string value = DevValue(g.paths->Read(path, RootOf(path, r), why), why);
        if (value == last) continue;
        last = value;
        log::Line("watch: %s = %s", path.text.c_str(), value.c_str());
    }
    static std::string lastTrace;
    if (const bool wanted = GetFileAttributesW((g_devDir + L"/CameraUnlockNoEyeCache.txt").c_str()) ==
                            INVALID_FILE_ATTRIBUTES;
        wanted != g_eyeCacheWanted) {
        g_eyeCacheWanted = wanted;
        log::Line("dev: the eye in the camera's cache %s", wanted ? "on" : "off");
    }
    static std::string lastHold;
    if (const std::string hold = DevReadFile(g_devDir + L"/CameraUnlockHold.txt"); hold != lastHold) {
        lastHold = hold;
        std::set<std::string> functions;
        std::vector<std::string> lines = DevLines(hold);
        if (!lines.empty()) {
            std::istringstream in(lines.front());
            for (std::string w; in >> w;) functions.insert(w);
            lines.erase(lines.begin());
        }
        AcquireSRWLockExclusive(&g_traceLock);
        g_holdFunctions = functions;
        g_holdLines = lines;
        ReleaseSRWLockExclusive(&g_traceLock);
        log::Line("hold: %zu lines before %zu functions", lines.size(), functions.size());
        try {
            if (!functions.empty()) EnsureProcessEventDetour(r.controller, "the dev hold");
        } catch (const std::exception& e) {
            log::Line("hold: ProcessEvent could not be detoured: %s", e.what());
        }
    }
    const std::string trace = DevReadFile(g_devDir + L"/CameraUnlockTrace.txt");
    if (trace != lastTrace) {
        lastTrace = trace;
        std::set<std::string> names;
        for (const std::string& line : DevLines(trace)) names.insert(line);
        AcquireSRWLockExclusive(&g_traceLock);
        g_traceNames = names;
        g_traceCounts.clear();
        ReleaseSRWLockExclusive(&g_traceLock);
        log::Line("trace: %zu names", names.size());
        try {
            if (!names.empty()) EnsureProcessEventDetour(r.controller, "the dev trace");
        } catch (const std::exception& e) {
            log::Line("trace: ProcessEvent could not be detoured: %s", e.what());
        }
    }
#if !defined(_WIN64)
    static std::string lastGfx;
    const std::string gfx = DevReadFile(g_devDir + L"/CameraUnlockGfx.txt");
    if (gfx != lastGfx) {
        lastGfx = gfx;
        std::vector<std::string> names = DevLines(gfx);
        AcquireSRWLockExclusive(&g_gfxTraceLock);
        g_gfxTrace = names;
        g_gfxTraceCounts.clear();
        ReleaseSRWLockExclusive(&g_gfxTraceLock);
        log::Line("gfx: %zu names", names.size());
        bool lasting = false;
        if (const std::string why = names.empty() ? std::string{} : EnsureGfxInvokeDetour(lasting); !why.empty()) {
            log::Line("gfx: Invoke could not be detoured: %s", why.c_str());
            if (!lasting) lastGfx.clear();
        }
    }
    static std::string lastSet;
    const std::string set = DevReadFile(g_devDir + L"/CameraUnlockGfxSet.txt");
    if (set != lastSet) {
        lastSet = set;
        std::vector<GfxSet> sets;
        for (const std::string& line : DevLines(set)) {
            GfxSet one;
            char method[128] = {};
            if (std::sscanf(line.c_str(), "%127s %u %lf", method, &one.arg, &one.value) == 3) {
                one.method = method;
                sets.push_back(one);
            } else {
                log::Line("gfx: '%s' is not '<method> <argument> <number>'", line.c_str());
            }
        }
        AcquireSRWLockExclusive(&g_gfxTraceLock);
        g_gfxSets = sets;
        ReleaseSRWLockExclusive(&g_gfxTraceLock);
        log::Line("gfx: %zu arguments replaced", sets.size());
    }
#endif
    const std::wstring consoleFile = g_devDir + L"/CameraUnlockConsole.txt";
    const std::string commands = DevReadFile(consoleFile);
    if (commands.empty()) return;
    if (!DeleteFileW(consoleFile.c_str())) {
        log::Line("dev console: could not delete CameraUnlockConsole.txt, so it is not run");
        return;
    }
    for (const std::string& line : DevLines(commands)) {
        if (line.rfind("weaponextra ", 0) == 0) {
            g_weaponExtraYaw = std::atof(line.c_str() + 12);
            log::Line("dev console: the found weapon is turned %.3f more in yaw", g_weaponExtraYaw);
            continue;
        }
        if (line.rfind("weaponprobe ", 0) == 0) {
            g_weaponProbe = std::atoi(line.c_str() + 12);
            log::Line("dev console: the next %d frames of the found weapon are traced", g_weaponProbe);
            continue;
        }
        if (line.rfind("show ", 0) == 0 || line.rfind("showname ", 0) == 0 || line.rfind("find ", 0) == 0 ||
            line.rfind("bones ", 0) == 0 || line.rfind("funcs ", 0) == 0 || line.rfind("callbool ", 0) == 0 ||
            line.rfind("callname ", 0) == 0 || line.rfind("script ", 0) == 0 ||
            line.rfind("hidebone ", 0) == 0 || line.rfind("unhidebone ", 0) == 0 ||
            line.rfind("propowner ", 0) == 0 || line.rfind("setprop ", 0) == 0 || line.rfind("names ", 0) == 0 ||
            line.rfind("members ", 0) == 0 || line.rfind("showdeep ", 0) == 0) {
            try {
                DevCommand(line, r);
            } catch (const std::exception& e) {
                log::Line("dev console: %s: %s", line.c_str(), e.what());
            }
            continue;
        }
        if (!g_haveProcessEvent) {
            log::Line("dev console: this build's ProcessEvent was not found, so '%s' is not run", line.c_str());
            continue;
        }
        std::string no;
        const std::uintptr_t function = g.refl->FindCallable(g.refl->Class(r.controller), "ConsoleCommand", no);
        const auto command = function ? g.refl->FindProperty(function, "Command") : std::nullopt;
        if (!command) {
            log::Line("dev console: %s has no ConsoleCommand(Command) to call (%s), so '%s' is not run",
                      g.refl->ClassName(r.controller).c_str(), function ? "no Command parameter" : no.c_str(), line.c_str());
            continue;
        }
        // The engine frees neither this string nor the one ConsoleCommand
        // answers: a few bytes a command leak, in dev builds only.
        auto* wide = new std::wstring(line.begin(), line.end());
        struct {
            wchar_t* data;
            std::int32_t num, max;
        } arg{wide->data(), static_cast<std::int32_t>(wide->size() + 1), static_cast<std::int32_t>(wide->size() + 1)};
        std::vector<std::uint8_t> params(static_cast<std::size_t>(g.refl->PropertiesSize(function)) + 16, 0);
        std::memcpy(params.data() + command->offset, &arg, sizeof(arg));
        CallProcessEvent(r.controller, function, params.data());
        log::Line("dev console: ran %s", line.c_str());
    }
}
#endif

void ReportOnce(bool& reported, const char* what) {
    if (reported) return;
    reported = true;
    log::Line("crosshair: %s", what);
}

// Where on the -1..1 view a mark with no honest place on it is put: off the screen.
constexpr double kOffScreen = 4;

// Where on the drawn view a crosshair the game keeps at (x, y) of a HUD laid
// over `picture` as `hud` says goes, in the HUD's units: on the point its
// shot reaches, or with nothing in reach its direction. False when the aim
// cannot be traced this frame.
bool Place(const Frame& f, const profile::Reticle& ret, const ::cameraunlock::rendering::DrawnPicture& picture,
           const ::cameraunlock::rendering::HudSpace& hud, double& x, double& y) {
    const Vec3 dir = ue3reticle::ShotThrough(x, y, f.clean, picture, hud, g_tanH, g_tanV);
    std::optional<double> distance;
    const bool leaned = f.drawnEye.x != f.cleanEye.x || f.drawnEye.y != f.cleanEye.y || f.drawnEye.z != f.cleanEye.z;
    if (leaned) {
        g_reticle->trace->Set(f.roots.pawn ? f.roots.pawn : f.roots.controller);
        const auto cast = g_reticle->trace->Line(
            {static_cast<float>(f.cleanEye.x), static_cast<float>(f.cleanEye.y), static_cast<float>(f.cleanEye.z)},
            {static_cast<float>(dir.x), static_cast<float>(dir.y), static_cast<float>(dir.z)},
            static_cast<float>(ret.distanceCm));
        if (!cast.queried) return false;
        if (cast.hit) distance = cast.along;
    }
    // Beside or behind the drawn view there is no honest place on screen, so off it.
    const ue3reticle::Ndc at = ue3reticle::ShotOnPicture(f.cleanEye, dir, distance, f.drawnEye, f.drawn, g_tanH, g_tanV)
                                   .value_or(ue3reticle::Ndc{kOffScreen, -kOffScreen});
    ue3reticle::HudOfNdc(at, picture, hud, x, y);
    return true;
}

// The same for a crosshair on a w by h HUD canvas, which lies over the picture.
bool PlaceOnCanvas(const Frame& f, const profile::Reticle& ret, double w, double h, double& x, double& y) {
    return Place(f, ret, ue3reticle::CanvasPicture(w, h), ue3reticle::CanvasSpace(w, h), x, y);
}

// The picture of the frame last drawn within its back buffer, or none while
// it has not been read, when the pose is held (AfterDraw).
const ::cameraunlock::rendering::DrawnPicture* PictureRead() {
    return g_picture ? &*g_picture : nullptr;
}

// The X and Y of the Vector2D at `path`, or of the float pair it names by its
// X (the HUD's CenterX, with CenterY declared right after it), or null with `why`.
float* PositionAt(const Frame& f, const ue::Path& path, std::string& why) {
    const ue::Path on = ue3::Holder(path);
    std::uintptr_t holder = RootOf(on, f.roots);
    if (!on.segments.empty()) {
        const auto v = g.paths->Read(on, holder, why);
        if (!v) return nullptr;
        holder = v->kind == ue::Value::Kind::Object ? v->object : 0;
    }
    if (!holder) {
        why = on.text + " is null";
        return nullptr;
    }
    const std::string& name = path.segments.back().names[0];
    const auto p = g.refl->FindProperty(g.refl->Class(holder), name);
    if (p && p->type == "FloatProperty") {
        if (name.size() < 2 || (name.back() != 'X' && name.back() != 'x')) {
            why = name + " is a float, and only a float named for its X (CenterX) is taken, with its Y";
            return nullptr;
        }
        const std::string yName = name.substr(0, name.size() - 1) + (name.back() == 'X' ? "Y" : "y");
        const auto y = g.refl->FindProperty(g.refl->Class(holder), yName);
        if (!y || y->type != "FloatProperty" || y->offset != p->offset + 4) {
            why = name + " has no float " + yName + " right after it";
            return nullptr;
        }
        return reinterpret_cast<float*>(holder + static_cast<std::uintptr_t>(p->offset));
    }
    if (!p || p->type != "StructProperty") {
        why = g.refl->ClassName(holder) + " has no struct property " + name;
        return nullptr;
    }
    const auto x = g.refl->FindProperty(g.refl->Extra(*p), "X");
    const auto y = g.refl->FindProperty(g.refl->Extra(*p), "Y");
    if (!x || !y || x->type != "FloatProperty" || y->type != "FloatProperty" || y->offset != x->offset + 4) {
        why = name + " is not a Vector2D (float X, then float Y)";
        return nullptr;
    }
    return reinterpret_cast<float*>(holder + static_cast<std::uintptr_t>(p->offset + x->offset));
}

// The screen the crosshair's positions are in, or null with `why`.
std::optional<std::array<double, 2>> ScreenOf(const profile::Reticle& ret, const Roots& roots, std::string& why) {
    if (ret.screenPaths.empty()) return ret.screen;
    std::array<double, 2> size{};
    for (std::size_t i = 0; i < 2; ++i) {
        const ue::Path& path = ret.screenPaths[i];
        const auto v = g.paths->Read(path, RootOf(path, roots), why);
        if (!v) return std::nullopt;
        size[i] = v->kind == ue::Value::Kind::Real ? v->real : static_cast<double>(v->i);
        if (v->kind == ue::Value::Kind::Object || v->kind == ue::Value::Kind::Bool || !(size[i] > 0) || !std::isfinite(size[i])) {
            why = path.text + " reads " + v->ToString() + ", not a size above 0";
            return std::nullopt;
        }
    }
    return size;
}

// The crosshair positions moved for one draw. They go back when it ends,
// however it ends, unless the game wrote its own over them meanwhile.
class MovedCrosshairs {
public:
    MovedCrosshairs() { g_reticle->inDraw = true; }
    ~MovedCrosshairs() {
        // Last first, so two entries on the same floats leave the game's own;
        // X and Y each, so a game that wrote one leaves ours in neither.
        for (auto m = moved_.rbegin(); m != moved_.rend(); ++m)
            for (int i = 0; i < 2; ++i)
                if (m->at[i] == m->ours[i]) m->at[i] = m->game[i];
        g_reticle->inDraw = false;
    }
    MovedCrosshairs(const MovedCrosshairs&) = delete;
    MovedCrosshairs& operator=(const MovedCrosshairs&) = delete;

    // Puts every position onto the drawn view of `f`. Game thread.
    void Move(const Frame& f);

private:
    struct Moved {
        float* at;  // X, then Y
        float game[2], ours[2];
    };
    std::vector<Moved> moved_;
};

void MovedCrosshairs::Move(const Frame& f) {
    const profile::Reticle& ret = *g.profile.reticle;
    if (!(g_tanH > 0)) {
        ReportOnce(g_reticle->fieldReported,
                   "no frame's projection has been read yet, so the crosshair stays where the game draws it");
        return;
    }
    // Held off (a gate, the pause): the game's own place is exact, and a
    // round trip through the projection would write it back a float apart.
    if (f.drawn.pitch == f.clean.pitch && f.drawn.yaw == f.clean.yaw && f.drawn.roll == f.clean.roll &&
        f.drawnEye.x == f.cleanEye.x && f.drawnEye.y == f.cleanEye.y && f.drawnEye.z == f.cleanEye.z)
        return;
    std::string unread;
    const auto screen = ScreenOf(ret, f.roots, unread);
    if (!screen) {
        if (g_reticle->screenFailed != unread) log::Line("crosshair: the screen size does not read, so it stays put: %s", unread.c_str());
        g_reticle->screenFailed = unread;
        return;
    }
    if (!g_reticle->screenFailed.empty()) log::Line("crosshair: the screen size reads again");
    g_reticle->screenFailed.clear();
    const double w = (*screen)[0], h = (*screen)[1];
    // A position is the crosshair's place on a w by h screen; a halved pair
    // is a size the game halves to find it, so it is its own screen and is set
    // to twice the place.
    const auto place = [&](const ue::Path& path, std::string& failed, bool halved) {
        std::string why;
        float* const at = PositionAt(f, path, why);
        if (!at) {
            // Normal outside play (no crosshair object yet), so said once a reason.
            if (failed != why) log::Line("crosshair: %s does not move: %s", path.text.c_str(), why.c_str());
            failed = why;
            return;
        }
        const double sw = halved ? at[0] : w, sh = halved ? at[1] : h;
        if (halved && !(sw > 0 && sh > 0 && std::isfinite(sw) && std::isfinite(sh))) {
            why = path.text + " reads " + std::to_string(at[0]) + " by " + std::to_string(at[1]) + ", not a size above 0";
            if (failed != why) log::Line("crosshair: %s does not move: %s", path.text.c_str(), why.c_str());
            failed = why;
            return;
        }
        if (!failed.empty()) log::Line("crosshair: %s reads again", path.text.c_str());
        failed.clear();
        double x = halved ? sw / 2 : at[0], y = halved ? sh / 2 : at[1];
        if (!PlaceOnCanvas(f, ret, sw, sh, x, y)) {
            ReportOnce(g_reticle->traceReported,
                       "the aim line could not be traced while the view leans (no world, no actor to leave out, or a "
                       "hit off the line), so the crosshair is hidden on those frames");
            // A halved size is the canvas everything else on it is laid out by,
            // so it goes only just far enough to put the crosshair past the edge.
            x = halved ? sw * 1.05 + 16 : (kOffScreen + 1) * sw / 2;
            y = halved ? sh / 2 : (kOffScreen + 1) * sh / 2;
        }
        if (halved) {
            // Never laid out past just off the edge (see above), and never on a
            // size of 0 or less, so an aim off the left or top edge pins there.
            x = std::clamp(x, 1.0, sw * 1.05 + 16);
            y = std::clamp(y, 1.0, sh * 1.05 + 16);
        }
        const double k = halved ? 2 : 1;
        const Moved m{at, {at[0], at[1]}, {static_cast<float>(k * x), static_cast<float>(k * y)}};
        moved_.push_back(m);
        at[0] = m.ours[0];
        at[1] = m.ours[1];
        if (!g_reticle->movedReported && (m.ours[0] != m.game[0] || m.ours[1] != m.game[1])) {
            g_reticle->movedReported = true;
            log::Line("crosshair: %s first moved from %.1f/%.1f to %.1f/%.1f (%s %.0fx%.0f), tangents %.4f %.4f",
                      path.text.c_str(), m.game[0], m.game[1], m.ours[0], m.ours[1],
                      halved ? "halved, the crosshair's place on" : "of", sw, sh, g_tanH, g_tanV);
        }
    };
    for (std::size_t i = 0; i < ret.positions.size(); ++i) place(ret.positions[i], g_reticle->failed[i], false);
    for (std::size_t i = 0; i < ret.halves.size(); ++i) place(ret.halves[i], g_reticle->halvesFailed[i], true);
}

// [reticle] eased: the crosshair the game's native HUD code draws at a
// position it eases toward a target of its own, after the view is drawn and
// outside any event (Dishonored). Game thread.
struct EasedCrosshair {
    std::uintptr_t controller = 0;  // whose frame the CalcSceneView now returning drew; 0 when none
    std::string failed;             // the last reason a value did not read, said once a reason
    bool ownTarget = false;         // the game's target was off the middle last frame
    bool movedLogged = false;
    std::uint64_t sampleMs = 0;
};
std::optional<EasedCrosshair> g_eased;

// Two numbers read through `paths`, or why not.
std::string ReadPair(const std::vector<ue::Path>& paths, const Roots& roots, double (&out)[2]) {
    std::string why;
    for (int i = 0; i < 2 && why.empty(); ++i) {
        const auto v = g.paths->Read(paths[i], RootOf(paths[i], roots), why);
        if (!v) break;
        if (v->kind == ue::Value::Kind::Object || v->kind == ue::Value::Kind::Bool)
            why = paths[i].text + " reads " + v->ToString() + ", not a number";
        out[i] = v->kind == ue::Value::Kind::Real ? v->real : static_cast<double>(v->i);
    }
    return why;
}

// Right after the view is drawn and before the game draws its crosshair from
// `eased`: while the game's target, as its last update left it, is the middle
// of the screen, `eased` goes where the clean aim lands in the drawn view. Not
// put back, unlike a draw event's positions: the game's next tick eases it
// from there toward the middle, and the next frame drawn sets it again, so held
// off (a gate, the pause) it is the game's own once more. A game whose aim
// reads `eased` would aim with the head, so this mode is only for one where
// nothing but the HUD's update and tick does (Dishonored: 0xB9FF30 reads it,
// the tick 0xBB2280 writes it; its aim was not traced to rule out a reader).
void PlaceEased(EasedCrosshair& e) {
    const std::uintptr_t controller = std::exchange(e.controller, 0);
    const auto f = std::find_if(g_frames.begin(), g_frames.end(), [&](const Frame& fr) { return fr.controller == controller; });
    if (!controller || f == g_frames.end()) return;
    if (!(g_tanH > 0)) {
        ReportOnce(g_reticle->fieldReported, "no frame's projection has been read yet, so the crosshair stays where the game draws it");
        return;
    }
    if (f->drawn.pitch == f->clean.pitch && f->drawn.yaw == f->clean.yaw && f->drawn.roll == f->clean.roll &&
        f->drawnEye.x == f->cleanEye.x && f->drawnEye.y == f->cleanEye.y && f->drawnEye.z == f->cleanEye.z)
        return;
    const profile::Reticle& ret = *g.profile.reticle;
    double size[2] = {ret.screen[0], ret.screen[1]}, inset[2] = {0, 0};
    std::string why;
    if (!ret.screenPaths.empty()) why = ReadPair(ret.screenPaths, f->roots, size);
    if (why.empty() && !(size[0] > 0 && size[1] > 0 && std::isfinite(size[0]) && std::isfinite(size[1])))
        why = "the screen reads " + std::to_string(size[0]) + " by " + std::to_string(size[1]) + ", not a size above 0";
    if (why.empty() && !ret.screenInset.empty()) why = ReadPair(ret.screenInset, f->roots, inset);
    float* const at = why.empty() ? PositionAt(*f, *ret.eased, why) : nullptr;
    const float* const toward = at ? PositionAt(*f, *ret.easedToward, why) : nullptr;
    if (!toward) {
        // Normal outside play (no HUD yet), so said once a reason.
        if (e.failed != why) log::Line("crosshair: the eased crosshair does not move: %s", why.c_str());
        e.failed = why;
        return;
    }
    if (!e.failed.empty()) log::Line("crosshair: the eased crosshair reads again");
    e.failed.clear();
    double x = size[0] / 2, y = size[1] / 2;
    const bool own = std::fabs(toward[0] - (x - inset[0])) > 0.5 || std::fabs(toward[1] - (y - inset[1])) > 0.5;
    if (own != e.ownTarget)
        log::Line(own ? "crosshair: the game aims its crosshair at %.1f/%.1f, a point of its own off the middle, so it is "
                        "left where the game puts it"
                      : "crosshair: the game aims its crosshair at the middle again (%.1f/%.1f), so it is put on the aim",
                  toward[0], toward[1]);
    e.ownTarget = own;
    if (own) return;
    if (!PlaceOnCanvas(*f, ret, size[0], size[1], x, y)) {
        ReportOnce(g_reticle->traceReported,
                   "the aim line could not be traced while the view leans (no world, no actor to leave out, or a "
                   "hit off the line), so the crosshair is hidden on those frames");
        x = (kOffScreen + 1) * size[0] / 2;
        y = (kOffScreen + 1) * size[1] / 2;
    }
    const float game[2] = {at[0], at[1]};
    at[0] = static_cast<float>(x - inset[0]);
    at[1] = static_cast<float>(y - inset[1]);
    const std::uint64_t now = GetTickCount64();
    if (!e.movedLogged || (kRepeatSamples && now - e.sampleMs >= 2000)) {
        log::Line("crosshair: %s %s %.1f/%.1f, eased by the game to %.1f/%.1f; %.0fx%.0f screen inset %.1f/%.1f; view "
                  "yaw %+.2f pitch %+.2f roll %+.2f off the aim, eye %.1f %.1f %.1f off; tangents %.4f %.4f",
                  ret.eased->text.c_str(), e.movedLogged ? "at" : "first moved to", at[0], at[1], game[0], game[1],
                  size[0], size[1], inset[0], inset[1], f->drawn.yaw - f->clean.yaw, f->drawn.pitch - f->clean.pitch,
                  f->drawn.roll - f->clean.roll, f->drawnEye.x - f->cleanEye.x, f->drawnEye.y - f->cleanEye.y,
                  f->drawnEye.z - f->cleanEye.z, g_tanH, g_tanV);
        e.movedLogged = true;
        e.sampleMs = now;
    }
}

// The local player's frame whose crosshair `function` on `object` draws, or null.
Frame* DrawnBy(std::uintptr_t object, std::uintptr_t function) {
    if (!g_reticle || !object || !function || g_reticle->inDraw) return nullptr;
    for (Frame& f : g_frames)
        if (f.drawObject == object &&
            g.refl->Mem().Or0<std::int32_t>(function + static_cast<std::uintptr_t>(g.refl->Offsets().name)) ==
                g_reticle->drawName)
            return &f;
    return nullptr;
}

// For the length of the draw event the crosshair sits on the drawn view;
// before and after it the game's own values are back, so its aim and its next
// tick never read a moved one. A draw with no frame drawn since its last, or
// in another world, leaves them alone.
template <class Original>
void DuringDraw(Frame& f, const Original& original) {
    if (!f.fresh || f.world != g.refl->Mem().Ptr(g_reticle->gWorld)) return original();
    f.fresh = false;
    MovedCrosshairs moved;
    moved.Move(f);
    original();
}

// The camera's cached view in first person. Script asks the camera for the
// view point (PlayerController.GetPlayerViewPoint, Camera.GetCameraViewPoint)
// without passing the native GiveEye answers, and reads CameraCache.POV:
// Spec Ops' weapons start their shot there, so in first person the shot left
// from the third-person camera over the shoulder while the view was at the
// head. From a frame drawn from the eye until the camera's next UpdateCamera,
// the cache holds the eye facing the clean first-person view; UpdateCamera
// gets the game's own values back before it runs, so the camera's own code
// never reads the eye, and a draw that reads the cache back is handed the
// game's values too.
struct EyeCache {
    std::uintptr_t camera = 0;        // the camera manager written, 0 when none is
    std::int32_t cameraIndex = -1;    // its object index, to tell it is still that object
    std::uintptr_t cls = 0;           // the class the offsets below are for
    std::uintptr_t updateCamera = 0;  // its UpdateCamera event
    std::int32_t location = -1, rotation = -1;  // CameraCache.POV.Location and .Rotation
    float savedLocation[3]{}, writtenLocation[3]{};
    std::int32_t savedRotation[3]{}, writtenRotation[3]{};
    bool heard = false;  // an UpdateCamera has come through ProcessEvent
    bool off = false;    // the camera fills its cache some other way: never written again
    std::optional<std::string> why;  // why the cache cannot be written (empty: it is), said once
};
EyeCache g_eyeCache;

// The camera manager class's cache offsets and UpdateCamera; empty or why not.
std::string EyeCacheLayout(std::uintptr_t camera) {
    EyeCache& c = g_eyeCache;
    const std::uintptr_t cls = g.refl->Class(camera);
    if (cls == c.cls) return {};
    c.cls = 0;
    const auto cache = g.refl->FindProperty(cls, "CameraCache");
    if (!cache || cache->type != "StructProperty") return g.refl->ClassName(camera) + " has no CameraCache struct";
    const auto pov = g.refl->FindProperty(g.refl->Extra(*cache), "POV");
    if (!pov || pov->type != "StructProperty") return "its CameraCache has no POV struct";
    const auto location = g.refl->FindProperty(g.refl->Extra(*pov), "Location");
    const auto rotation = g.refl->FindProperty(g.refl->Extra(*pov), "Rotation");
    if (!location || location->type != "StructProperty" || g.refl->Name(g.refl->Extra(*location)) != "Vector" ||
        !rotation || rotation->type != "StructProperty" || g.refl->Name(g.refl->Extra(*rotation)) != "Rotator")
        return "its CameraCache.POV has no Location vector and Rotation rotator";
    std::string no;
    const std::uintptr_t update = g.refl->FindCallable(cls, "UpdateCamera", no);
    if (!update) return g.refl->ClassName(camera) + " has no UpdateCamera event to put the cache back before: " + no;
    c.cls = cls;
    c.updateCamera = update;
    c.location = cache->offset + pov->offset + location->offset;
    c.rotation = cache->offset + pov->offset + rotation->offset;
    return {};
}

float* EyeCacheLocation(std::uintptr_t camera) {
    return reinterpret_cast<float*>(camera + static_cast<std::uintptr_t>(g_eyeCache.location));
}
std::int32_t* EyeCacheRotation(std::uintptr_t camera) {
    return reinterpret_cast<std::int32_t*>(camera + static_cast<std::uintptr_t>(g_eyeCache.rotation));
}

// Whether a view point is the one last written into the cache.
bool IsWrittenEye(const float* location, const std::int32_t* rotation) {
    const EyeCache& c = g_eyeCache;
    return std::memcmp(location, c.writtenLocation, sizeof c.writtenLocation) == 0 &&
           std::memcmp(rotation, c.writtenRotation, sizeof c.writtenRotation) == 0;
}

// Whether the camera written is still the live object it was (a load frees it).
bool EyeCacheCameraLive() {
    const EyeCache& c = g_eyeCache;
    return c.camera && g.refl->Mem().Or0<std::int32_t>(c.camera + g.refl->Offsets().objectIndex) == c.cameraIndex &&
           g.refl->Object(c.cameraIndex) == c.camera;
}

// The game's own cached view back where the cache still holds the eye; a
// value the game has written since is kept.
void PutEyeCacheBack() {
    EyeCache& c = g_eyeCache;
    if (c.camera && EyeCacheCameraLive() && IsWrittenEye(EyeCacheLocation(c.camera), EyeCacheRotation(c.camera))) {
        std::memcpy(EyeCacheLocation(c.camera), c.savedLocation, sizeof c.savedLocation);
        std::memcpy(EyeCacheRotation(c.camera), c.savedRotation, sizeof c.savedRotation);
    }
    c.camera = 0;
}

// ProcessEvent, before the camera's UpdateCamera event runs.
void BeforeUpdateCamera(std::uintptr_t object) {
    EyeCache& c = g_eyeCache;
    if (!c.camera || object != c.camera) return;
    c.heard = true;
    PutEyeCacheBack();
}

#if defined(_WIN64)
// A draw that is a native the game's own C++ calls (Borderlands' HUD calls
// WillowWeapon's DrawWeaponCrosshair from native code, never through
// ProcessEvent): the C++ method its exec calls through the object's vtable is
// detoured, and a call on the draw object while its frame's view is fresh is
// moved as a draw event would be. Every call is moved, not only the first: a
// weapon may draw its crosshair and its accuracy marks apart.
constexpr std::uint64_t kNativeDrawFreshMs = 250;
// UFunctions sharing one exec past this many are script functions, whose exec
// is the interpreter's own.
constexpr int kMaxNativeSharers = 4;
using DrawMethodFn = std::uintptr_t(__fastcall*)(std::uintptr_t object, void* a2, void* a3, void* a4);
constexpr std::size_t kDrawMethodSlots = 4;
std::array<DrawMethodFn, kDrawMethodSlots> g_drawMethodOriginal{};
std::array<std::uintptr_t, kDrawMethodSlots> g_drawMethodCode{};
// Classes already looked at for a draw method, and whether each exec looked
// at is a native's (few UFunctions share it).
std::set<std::uintptr_t> g_drawMethodClasses;
std::map<std::uintptr_t, bool> g_execIsNative;

template <class Original>
std::uintptr_t DuringDrawMethod(std::uintptr_t object, const Original& original) {
    if (!g_reticle || g_reticle->inDraw || !object || GetCurrentThreadId() != g_viewThread) return original();
    for (Frame& f : g_frames) {
        if (f.drawObject != object || f.world != g.refl->Mem().Ptr(g_reticle->gWorld) ||
            GetTickCount64() - f.drawnMs > kNativeDrawFreshMs)
            continue;
        MovedCrosshairs moved;
        moved.Move(f);
        return original();
    }
    return original();
}

template <std::size_t N>
std::uintptr_t __fastcall DrawMethodDetour(std::uintptr_t object, void* a2, void* a3, void* a4) {
    return DuringDrawMethod(object, [&] { return g_drawMethodOriginal[N](object, a2, a3, a4); });
}
const std::array<void*, kDrawMethodSlots> kDrawMethodDetours{
    reinterpret_cast<void*>(&DrawMethodDetour<0>), reinterpret_cast<void*>(&DrawMethodDetour<1>),
    reinterpret_cast<void*>(&DrawMethodDetour<2>), reinterpret_cast<void*>(&DrawMethodDetour<3>)};
#endif

// [first_person] face_view_before's function while face_view writes, else 0.
std::atomic<std::uintptr_t> g_faceViewEvent{0};
void WriteFaceView(std::uintptr_t pawn);

void TakeViewPoint(std::uintptr_t controller, float* outLocation, std::int32_t* outRotation,
                   std::uintptr_t returnAddress);

#if defined(_WIN64)
// The UFunction CalcSceneView raises as the GetPlayerViewPoint event, from its
// first call.
std::atomic<std::uintptr_t> g_viewPointFunction{0};

void __fastcall ProcessEventDetour(std::uintptr_t object, std::uintptr_t function, void* params, void* result) {
    const auto returnAddress = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
#ifdef UHT_DEV_INPUT
    DevTrace(object, function, params);
#endif
    if (function == g_eyeCache.updateCamera) BeforeUpdateCamera(object);
    if (object && object == g_drawnHud.load(std::memory_order_relaxed) && function &&
        g.refl->Mem().Or0<std::int32_t>(function + static_cast<std::uintptr_t>(g.refl->Offsets().name)) ==
            g_postRenderName.load(std::memory_order_relaxed)) {
        if (g_weapon) g_weapon->PutBack();
        if (g_stereo) g_stereo->HudDraws();
    }
    if (function && function == g_faceViewEvent.load(std::memory_order_relaxed)) WriteFaceView(object);
    Frame* const f = DrawnBy(object, function);
    if (!f) g_processEventOriginal(object, function, params, result);
    else DuringDraw(*f, [&] { g_processEventOriginal(object, function, params, result); });
    // The GetPlayerViewPoint event, known by the function CalcSceneView raises:
    // its parameters are the FVector and the FRotator the caller reads back as
    // the view point, whoever raised it.
    if (g.viewPointEvent) {
        if (returnAddress == g.viewPointReturn) g_viewPointFunction.store(function, std::memory_order_relaxed);
        if (function && function == g_viewPointFunction.load(std::memory_order_relaxed))
            TakeViewPoint(object, static_cast<float*>(params),
                          reinterpret_cast<std::int32_t*>(static_cast<std::uint8_t*>(params) + 3 * sizeof(float)),
                          returnAddress);
    }
}
#else
void __fastcall ProcessEventDetour(std::uintptr_t object, void* edx, std::uintptr_t function, void* params,
                                   void* result) {
#ifdef UHT_DEV_INPUT
    DevTrace(object, function, params);
#endif
    if (function == g_eyeCache.updateCamera) BeforeUpdateCamera(object);
    if (object && object == g_drawnHud.load(std::memory_order_relaxed) && function &&
        g.refl->Mem().Or0<std::int32_t>(function + static_cast<std::uintptr_t>(g.refl->Offsets().name)) ==
            g_postRenderName.load(std::memory_order_relaxed)) {
        if (g_weapon) g_weapon->PutBack();
        if (g_stereo) g_stereo->HudDraws();
    }
    if (function && function == g_faceViewEvent.load(std::memory_order_relaxed)) WriteFaceView(object);
    Frame* const f = DrawnBy(object, function);
    if (!f) return g_processEventOriginal(object, edx, function, params, result);
    DuringDraw(*f, [&] { g_processEventOriginal(object, edx, function, params, result); });
}
void __fastcall ProcessEvent5Detour(std::uintptr_t object, void* edx, std::uintptr_t function, void* params,
                                    void* result, void* extra1, void* extra2) {
#ifdef UHT_DEV_INPUT
    DevTrace(object, function, params);
#endif
    if (function == g_eyeCache.updateCamera) BeforeUpdateCamera(object);
    if (object && object == g_drawnHud.load(std::memory_order_relaxed) && function &&
        g.refl->Mem().Or0<std::int32_t>(function + static_cast<std::uintptr_t>(g.refl->Offsets().name)) ==
            g_postRenderName.load(std::memory_order_relaxed)) {
        if (g_weapon) g_weapon->PutBack();
        if (g_stereo) g_stereo->HudDraws();
    }
    if (function && function == g_faceViewEvent.load(std::memory_order_relaxed)) WriteFaceView(object);
    Frame* const f = DrawnBy(object, function);
    if (!f) return g_processEvent5Original(object, edx, function, params, result, extra1, extra2);
    DuringDraw(*f, [&] { g_processEvent5Original(object, edx, function, params, result, extra1, extra2); });
}
#endif

void EnsureProcessEventDetour(std::uintptr_t object, const char* why);

#if defined(_WIN64)
// The first time an object of a class is drawn on: when its draw function is
// a native, the C++ method behind it is detoured (once per method). Game thread.
void NoteDrawMethod(std::uintptr_t object) {
    const std::uintptr_t cls = g.refl->Class(object);
    if (!cls || !g_drawMethodClasses.insert(cls).second) return;
    const std::string& event = g.profile.reticle->draw->segments.back().names[0];
    const std::string where = g.refl->ClassName(object) + "." + event;
    std::string why;
    const std::uintptr_t fn = g.refl->FindCallable(cls, event, why);
    const std::uintptr_t exec = fn ? g.refl->CodeOf(fn, why) : 0;
    if (!exec) {
        log::Line("crosshair: %s has no code to look at (%s)", where.c_str(), why.c_str());
        return;
    }
    auto native = g_execIsNative.find(exec);
    if (native == g_execIsNative.end()) {
        const std::uintptr_t functionClass = g.refl->Class(fn);
        int sharers = 0;
        for (std::int32_t i = 0; i < g.refl->ObjectCount() && sharers <= kMaxNativeSharers; ++i) {
            const std::uintptr_t o = g.refl->Object(i);
            if (!o || g.refl->Class(o) != functionClass) continue;
            std::string no;
            if (g.refl->CodeOf(o, no) == exec) ++sharers;
        }
        native = g_execIsNative.emplace(exec, sharers <= kMaxNativeSharers).first;
    }
    if (!native->second) return;  // a script function, which ProcessEvent carries
    // The detour hands on the object and three registers: a method taking one
    // pointer (the Canvas) and returning nothing, so no float argument, stack
    // argument or float result is lost on the way.
    const std::int32_t params = g.refl->PropertiesSize(fn);
    if (params != static_cast<std::int32_t>(sizeof(void*))) {
        log::Line("crosshair: %s is a native with %d bytes of parameters, not the one pointer a detour of its C++ "
                  "method hands on, so a draw from native code stays where the game puts it",
                  where.c_str(), params);
        return;
    }
    ue3::ExecVirtualResult found = ue3::FindExecVirtual(g.refl->Mem(), *g.code, exec);
    if (found.slot && found.argument != ue3::ExecVirtualResult::Argument::Pointer) {
        found.slot.reset();
        found.why = "it hands its method a float, not the Canvas";
    }
    if (!found.slot) {
        log::Line("crosshair: %s is a native, and its exec at RVA 0x%llx calls no one C++ method through the object (%s), "
                  "so a draw from native code stays where the game puts it",
                  where.c_str(), static_cast<unsigned long long>(exec - g.base), found.why.c_str());
        return;
    }
    const std::uintptr_t vtable = g.refl->Mem().Ptr(object);
    const std::uintptr_t method = vtable ? g.refl->Mem().Ptr(vtable + *found.slot) : 0;
    if (!g.module->InCode(method)) {
        log::Line("crosshair: %s's vtable holds no code at +0x%x", where.c_str(), *found.slot);
        return;
    }
    if (*found.slot == g_processEventSlot || method == g.refl->Mem().Ptr(vtable + g_processEventSlot)) {
        log::Line("crosshair: %s's exec calls ProcessEvent, which is detoured already", where.c_str());
        return;
    }
    for (std::size_t n = 0; n < kDrawMethodSlots; ++n) {
        if (g_drawMethodCode[n] == method) return;
        if (g_drawMethodCode[n]) continue;
        try {
            cameraunlock::hooks::InstallHookOrThrow(method, kDrawMethodDetours[n], reinterpret_cast<void**>(&g_drawMethodOriginal[n]), "a draw method");
        } catch (const std::exception& e) {
            log::Line("crosshair: %s's C++ method could not be detoured (%s), so a draw from native code stays where "
                      "the game puts it",
                      where.c_str(), e.what());
            return;
        }
        g_drawMethodCode[n] = method;
        log::Line("crosshair: %s is a native; the C++ method its exec calls through vtable +0x%x (RVA 0x%llx) is "
                  "detoured, so the game's native calls of it draw on the drawn view too",
                  where.c_str(), *found.slot, static_cast<unsigned long long>(method - g.base));
        return;
    }
    log::Line("crosshair: %s is a native, and every slot for draw methods is taken", where.c_str());
}
#endif

// The object `f`'s draw event runs on, and ProcessEvent detoured through its
// vtable the first time one is found. Game thread, inside the engine's frame,
// so a failure turns the crosshair off and says why rather than throwing
// through the engine.
void FindDrawObject(Frame& f) {
    const ue::Path& on = g_reticle->drawOn;
    std::string why;
    std::uintptr_t object = RootOf(on, f.roots);
    if (!on.segments.empty()) {
        const auto v = g.paths->Read(on, object, why);
        object = v && v->kind == ue::Value::Kind::Object ? v->object : 0;
        if (v && !object) why = on.text + " is null";
    } else if (!object) {
        why = on.text + " is null";
    }
    f.drawObject = object;
    if (why != g_reticle->drawFailed)
        log::Line("crosshair: the draw event's object %s", why.empty() ? "reads again" : ("does not read: " + why).c_str());
    g_reticle->drawFailed = why;
    if (!object) return;
    {
        const std::string what = g.profile.reticle->draw->text;
        try {
            EnsureProcessEventDetour(object, what.c_str());
        } catch (const std::exception& e) {
            hold::Missing("crosshair", "ProcessEvent could not be detoured through " + g.refl->Name(object) + " (" + e.what() + ")");
            g_reticle.reset();
            return;
        }
    }
#if defined(_WIN64)
    NoteDrawMethod(object);
#endif
}

// ProcessEvent detoured through `object`'s vtable, once; throws when it cannot be.
void EnsureProcessEventDetour(std::uintptr_t object, const char* why) {
    if (!object || !g_haveProcessEvent) throw std::runtime_error("no object or no ProcessEvent slot to detour through");
    const std::uintptr_t target = g.refl->Mem().Ptr(g.refl->Mem().Ptr(object) + g_processEventSlot);
    if (!target) throw std::runtime_error("no function in its vtable's ProcessEvent slot");
    if (g_processEventTarget) {
        if (target == g_processEventTarget) return;
        char text[160];
        std::snprintf(text, sizeof text, "its ProcessEvent is RVA 0x%llx, and the one detoured is RVA 0x%llx",
                      static_cast<unsigned long long>(target - g.base),
                      static_cast<unsigned long long>(g_processEventTarget - g.base));
        throw std::runtime_error(text);
    }
#if defined(_WIN64)
    cameraunlock::hooks::InstallHookOrThrow(target, reinterpret_cast<void*>(&ProcessEventDetour), reinterpret_cast<void**>(&g_processEventOriginal),
                                            "ProcessEvent");
#else
    switch (ProcessEventPops(target)) {
    case 12:
        cameraunlock::hooks::InstallHookOrThrow(target, reinterpret_cast<void*>(&ProcessEventDetour), reinterpret_cast<void**>(&g_processEventOriginal),
                                                "ProcessEvent");
        break;
    case 20:
        cameraunlock::hooks::InstallHookOrThrow(target, reinterpret_cast<void*>(&ProcessEvent5Detour),
                                                reinterpret_cast<void**>(&g_processEvent5Original), "ProcessEvent");
        break;
    default: throw std::runtime_error("its ProcessEvent takes neither 3 nor 5 arguments");
    }
#endif
    g_processEventTarget = target;
    log::Line("view: ProcessEvent at RVA 0x%llx detoured, read from %s's vtable, for %s",
              static_cast<unsigned long long>(target - g.base), g.refl->Name(object).c_str(), why);
}

// Hands [reticle] gfx_movie the controller whose frame was just drawn; false
// when the profile moves no Scaleform clip.
bool NoteGfxClip(std::uintptr_t controller);

// Records the frame `controller` was just drawn with, for its crosshair.
void NoteFrame(const Roots& roots, const Vec3& cleanEye, const Rot& clean, const float* drawnEye,
               const std::int32_t* drawn) {
    const std::uintptr_t world = g.refl->Mem().Ptr(g_reticle->gWorld);
    std::erase_if(g_frames, [&](const Frame& f) { return f.world != world; });
    auto it = std::find_if(g_frames.begin(), g_frames.end(), [&](const Frame& f) { return f.controller == roots.controller; });
    if (it == g_frames.end()) it = g_frames.insert(g_frames.end(), Frame{});
    Frame& f = *it;
    f.controller = roots.controller;
    f.world = world;
    f.roots = roots;
    f.cleanEye = cleanEye;
    f.clean = clean;
    f.drawnEye = {drawnEye[0], drawnEye[1], drawnEye[2]};
    f.drawn = {drawn[0] / kUnitsPerDegree, drawn[1] / kUnitsPerDegree, drawn[2] / kUnitsPerDegree};
    f.fresh = true;
    f.drawnMs = GetTickCount64();
    g_viewThread = GetCurrentThreadId();
    if (g_eased) {
        // Placed when its CalcSceneView returns: there is no draw event.
        g_eased->controller = roots.controller;
        return;
    }
    if (NoteGfxClip(roots.controller)) return;
    // Placed when the native runs: there is no draw event.
    if (g_reticle->native) return;
#if !defined(_WIN64)
    if (g_reticle->invoke) {
        // Until a movie is open there is nothing to read the Invoke from:
        // asked again a second later.
        InvokeReticle& ir = *g_invokeReticle;
        const std::uint64_t now = GetTickCount64();
        if (g_gfxInvokeOriginal || now - ir.lastTryMs < 1000) return;
        ir.lastTryMs = now;
        bool lasting = false;
        const std::string why = EnsureGfxInvokeDetour(lasting);
        if (why.empty() || why == ir.tryFailed) return;
        ir.tryFailed = why;
        log::Line("crosshair: the movie's Invoke is not detoured%s: %s", lasting ? "" : " yet", why.c_str());
        if (lasting) {
            hold::Missing("crosshair", "the movie's Invoke could not be detoured (" + why + ")");
            g_invokeReticle.reset();
            g_reticle.reset();
        }
        return;
    }
#endif
    FindDrawObject(f);
}

#if !defined(_WIN64)
#ifdef UHT_DEV_INPUT
std::string DevGfxArgs(const std::uint8_t* args, unsigned count) {
    const cameraunlock::memory::Memory& m = g.refl->Mem();
    std::string out;
    for (unsigned i = 0; i < count && i < 12; ++i) {
        std::uint8_t v[ue3::kMaxGfxValueBytes] = {};
        if (!m.Read(reinterpret_cast<std::uintptr_t>(args) + i * g_gfxValue->size, v, static_cast<std::size_t>(g_gfxValue->size)))
            return out + " [unreadable]";
        std::uint32_t ptr = 0;
        double number = 0;
        const std::uint32_t kind = GfxKind(v, 0);
        std::memcpy(&number, GfxNumber(v, 0), 8);
        std::memcpy(&ptr, GfxNumber(v, 0), 4);
        char buf[160];
        if (kind == g_gfxValue->numberKind) {
            std::snprintf(buf, sizeof buf, " [%u %.3f]", i, number);
            out += buf;
            continue;
        }
        // Scaleform's other kinds, for the trace only: 2 a bool, 4 a string, 5 a wide string.
        switch (kind) {
            case 2: std::snprintf(buf, sizeof buf, " [%u bool %u]", i, *GfxNumber(v, 0)); break;
            case 4: {
                char text[64] = {};
                if (!m.Read(ptr, text, sizeof text - 1)) text[0] = '?';
                text[sizeof text - 1] = 0;
                std::snprintf(buf, sizeof buf, " [%u '%s']", i, text);
                break;
            }
            case 5: {
                wchar_t text[48] = {};
                if (!m.Read(ptr, text, sizeof text - 2)) text[0] = L'?';
                text[47] = 0;
                std::snprintf(buf, sizeof buf, " [%u L'%ls']", i, text);
                break;
            }
            default: std::snprintf(buf, sizeof buf, " [%u type %u]", i, kind); break;
        }
        out += buf;
    }
    return out;
}

// The dev trace and argument replacements of one call; true when `copy`
// holds replaced arguments.
bool DevGfx(const std::string& text, const std::uint8_t* args, unsigned count, std::uint8_t* copy) {
    AcquireSRWLockExclusive(&g_gfxTraceLock);
    bool hit = false, all = false;
    for (const std::string& t : g_gfxTrace) {
        all = all || t == "*";
        hit = hit || (t != "*" && text.find(t) != std::string::npos);
    }
    const std::uint64_t n = (hit || all) ? ++g_gfxTraceCounts[text] : 0;
    std::vector<GfxSet> sets;
    for (const GfxSet& set : g_gfxSets)
        if (text.find(set.method) != std::string::npos && set.arg < count) sets.push_back(set);
    ReleaseSRWLockExclusive(&g_gfxTraceLock);
    if ((hit && (n <= 60 || n % 600 == 0)) || (all && n == 1))
        log::Line("gfx: #%llu %s (%u)%s", static_cast<unsigned long long>(n), text.c_str(), count,
                  args ? DevGfxArgs(args, count).c_str() : "");
    if (sets.empty() || !args || count > kMaxGfxArgs) return false;
    std::memcpy(copy, args, count * static_cast<unsigned>(g_gfxValue->size));
    for (const GfxSet& set : sets)
        if (GfxKind(copy, set.arg) == g_gfxValue->numberKind) std::memcpy(GfxNumber(copy, set.arg), &set.value, 8);
    return true;
}
#endif

// [reticle] invoke on one call: its place, read from `copy`, put where the
// shot through it lands on the drawn view. False to leave the call as it is.
bool PlaceInvoked(std::uint8_t* copy, unsigned count) {
    InvokeReticle& ir = *g_invokeReticle;
    if (ir.x >= count || ir.y >= count || g_frames.empty() || !(g_tanH > 0)) return false;
    // The frames are the game thread's; a call from elsewhere is left as it is.
    if (GetCurrentThreadId() != g_viewThread) return false;
    if (GfxKind(copy, ir.x) != g_gfxValue->numberKind || GfxKind(copy, ir.y) != g_gfxValue->numberKind) {
        if (!ir.kindReported) {
            ir.kindReported = true;
            log::Line("crosshair: %s's arguments %u and %u are of kinds %u and %u, not the number kind %u read off "
                      "Scaleform's code, so the crosshair is left where the game puts it",
                      ir.method.c_str(), ir.x, ir.y, GfxKind(copy, ir.x), GfxKind(copy, ir.y), g_gfxValue->numberKind);
        }
        return false;
    }
    const Frame& f = g_frames.front();
    // A frame of a world since left, or not drawn for a while (a load), says
    // nothing of where this one's aim lands.
    if (f.world != g.refl->Mem().Ptr(g_reticle->gWorld) || GetTickCount64() - f.drawnMs > 500) return false;
    // Held off (a gate, the pause): the game's place is exact as it is.
    if (f.drawn.pitch == f.clean.pitch && f.drawn.yaw == f.clean.yaw && f.drawn.roll == f.clean.roll &&
        f.drawnEye.x == f.cleanEye.x && f.drawnEye.y == f.cleanEye.y && f.drawnEye.z == f.cleanEye.z)
        return false;
    double gameX = 0, gameY = 0;
    std::memcpy(&gameX, GfxNumber(copy, ir.x), 8);
    std::memcpy(&gameY, GfxNumber(copy, ir.y), 8);
    // At the centre the cursor stands for the aim and is moved. Off it, the
    // game has projected it onto something through the drawn view itself:
    // in Arkham City, head turned 25 degrees right, the game's -0.200 0.435
    // sits on the explosive gel in the drawn picture, and moved it went to
    // -0.353 0.662, off the bottom of the screen.
    // The centre is tested with a margin, as a projected place that close
    // to it is a hair off whichever way it goes.
    if (std::abs(gameX) > 1e-4 || std::abs(gameY) > 1e-4) {
        if (!ir.offCentreReported) {
            ir.offCentreReported = true;
            log::Line("crosshair: %s is off centre at %.4f %.4f, on a place the game projected through the drawn "
                      "view, so it is left there",
                      ir.method.c_str(), gameX, gameY);
        }
        return false;
    }
    // Fractions of the whole screen from its centre, y down, which a 3D
    // picture held to its own aspect fills only between bars.
    const ::cameraunlock::rendering::DrawnPicture* const picture = PictureRead();
    if (!picture) return false;
    double x = gameX, y = gameY;
    if (!Place(f, *g.profile.reticle, *picture, ue3reticle::ScreenFractions(), x, y)) {
        if (!ir.traceReported) {
            ir.traceReported = true;
            log::Line("crosshair: the aim line could not be traced while the view leans (no world, no actor to leave "
                      "out, or a hit off the line), so the crosshair is hidden on those frames");
        }
        x = y = kOffScreen;
    }
    const double placedX = x, placedY = y;
    std::memcpy(GfxNumber(copy, ir.x), &placedX, 8);
    std::memcpy(GfxNumber(copy, ir.y), &placedY, 8);
    const std::uint64_t now = GetTickCount64();
    if (!ir.movedReported || (kRepeatSamples && now - ir.lastSampleMs >= 2000)) {
        ir.movedReported = true;
        ir.lastSampleMs = now;
        log::Line("crosshair: %s placed at %.4f %.4f from %.4f %.4f; view yaw %+.2f pitch %+.2f off the aim, eye "
                  "%.1f %.1f %.1f off",
                  ir.method.c_str(), placedX, placedY, gameX, gameY, f.drawn.yaw - f.clean.yaw,
                  f.drawn.pitch - f.clean.pitch, f.drawnEye.x - f.cleanEye.x, f.drawnEye.y - f.cleanEye.y,
                  f.drawnEye.z - f.cleanEye.z);
    }
    return true;
}

std::uintptr_t __fastcall GfxInvokeDetour(std::uintptr_t movie, void* edx, const char* method, void* result,
                                          const std::uint8_t* args, unsigned count) {
    if (!method || !args || count > kMaxGfxArgs) return g_gfxInvokeOriginal(movie, edx, method, result, args, count);
    // Read a piece at a time to its end, so a short name at the end of
    // readable memory still reads.
    char name[160] = {};
    std::size_t length = 0;
    while (length < sizeof name - 1) {
        const std::size_t piece = std::min<std::size_t>(16, sizeof name - 1 - length);
        if (!g.refl->Mem().Read(reinterpret_cast<std::uintptr_t>(method) + length, name + length, piece)) break;
        const void* end = std::memchr(name + length, 0, piece);
        length += piece;
        if (end) break;
    }
    name[sizeof name - 1] = 0;
    if (!name[0]) return g_gfxInvokeOriginal(movie, edx, method, result, args, count);
    const std::string text(name);
    std::uint8_t copy[kMaxGfxArgs * ue3::kMaxGfxValueBytes];
    bool changed = false;
#ifdef UHT_DEV_INPUT
    changed = DevGfx(text, args, count, copy);
#endif
    if (g_invokeReticle && text.size() >= g_invokeReticle->method.size() &&
        text.compare(text.size() - g_invokeReticle->method.size(), std::string::npos, g_invokeReticle->method) == 0) {
        if (!changed) std::memcpy(copy, args, count * static_cast<unsigned>(g_gfxValue->size));
        changed = PlaceInvoked(copy, count) || changed;
    }
    return g_gfxInvokeOriginal(movie, edx, method, result, changed ? copy : args, count);
}

}  // namespace

void UseGfxValue(ue3::GfxValueResult found) {
    g_gfxValue = found.found;
    g_gfxValueWhy = found.why;
}

namespace {

std::string EnsureGfxInvokeDetour(bool& lasting) {
    lasting = false;
    if (g_gfxInvokeOriginal) return {};
    const cameraunlock::memory::Memory& m = g.refl->Mem();
    if (!g_gfxValue) {
        lasting = true;
        return "the game's Scaleform value layout is not known: " + g_gfxValueWhy;
    }
    // Asked again each second until a movie opens: each class is asked once.
    static std::unordered_map<std::uintptr_t, bool> players;
    for (std::int32_t i = 0; i < g.refl->ObjectCount(); ++i) {
        const std::uintptr_t o = g.refl->Object(i);
        if (!o) continue;
        const std::uintptr_t cls = g.refl->Class(o);
        auto known = players.find(cls);
        if (known == players.end()) known = players.emplace(cls, g.refl->IsA(o, "GFxMoviePlayer")).first;
        if (!known->second || g.refl->Name(o).rfind("Default__", 0) == 0) continue;
        lasting = true;
        std::string why;
        const std::uintptr_t fn = g.refl->FindCallable(g.refl->Class(o), "ActionScriptVoid", why);
        const std::uintptr_t code = fn ? g.refl->CodeOf(fn, why) : 0;
        if (!code) return why;
        const ue3::GfxInvokeResult found = ue3::FindGfxInvoke(m, *g.module, code);
        if (!found.found) return found.why;
        lasting = false;
        const std::uintptr_t holder = m.Ptr(o + static_cast<std::uintptr_t>(found.found->movieAt));
        const std::uintptr_t view = holder ? m.Ptr(holder + static_cast<std::uintptr_t>(found.found->viewAt)) : 0;
        if (!view) continue;
        const std::uintptr_t invoke = m.Ptr(m.Ptr(view) + static_cast<std::uintptr_t>(found.found->invokeSlot));
        if (!g.module->InCode(invoke)) {
            lasting = true;
            return "the movie's Invoke slot holds no code";
        }
        try {
            cameraunlock::hooks::InstallHookOrThrow(invoke, reinterpret_cast<void*>(&GfxInvokeDetour), reinterpret_cast<void**>(&g_gfxInvokeOriginal),
                                                    "GFxMovieView::Invoke");
        } catch (const std::exception& e) {
            lasting = true;
            return e.what();
        }
        log::Line("gfx: Invoke at RVA 0x%llx detoured, read from %s's movie (player +0x%x, +0x%x, vtable +0x%x, helper "
                  "RVA 0x%llx)",
                  static_cast<unsigned long long>(invoke - g.base), g.refl->Name(o).c_str(), found.found->movieAt,
                  found.found->viewAt, found.found->invokeSlot,
                  static_cast<unsigned long long>(found.found->helper - g.base));
        return {};
    }
    lasting = false;
    return "no GFxMoviePlayer has a movie open yet";
}
#endif

#if defined(_WIN64)
// [reticle] native: the game's native function that hands its crosshair's
// place on (Mass Effect 1's reticule handler update, which passes
// m_Reticule.m_vPosition to its Flash), detoured, with the object it runs on
// in rcx. The place, and the native_markers points it hands on with it, are
// put on the drawn view for the length of the call.
using NativeReticleFn = std::uintptr_t(__fastcall*)(std::uintptr_t self, void* a2, void* a3, void* a4);
NativeReticleFn g_nativeReticleOriginal = nullptr;
// Where one point lies in the object: X's byte offset, Y the float after it;
// or, with elementSize, the offset of an array of structs and X's offset in
// each element.
struct NativePoint {
    std::int32_t at = -1, elementSize = 0, inElement = 0;
};
struct NativeLayout {
    NativePoint position;
    std::vector<NativePoint> markers;  // the native_markers that read
};
struct NativeReticle {
    std::map<std::uintptr_t, NativeLayout> layouts;  // by class
    bool markersMovedLogged = false, countReported = false, arrayChangedReported = false, overwrittenReported = false;
};
std::optional<NativeReticle> g_nativeReticle;
// More points than this in one array are no markers on screen.
constexpr std::int32_t kMaxNativeMarkers = 64;

// Where the Vector or Vector2D at `names`, a chain of struct properties
// through at most one array of structs (with `arrays`), lies in an object of
// `cls`; at -1 with `why`.
NativePoint NativePointOf(std::uintptr_t cls, const std::vector<std::string>& names, bool arrays, std::string& why) {
    NativePoint out;
    std::uintptr_t in = cls;
    std::int32_t offset = 0;
    std::string walked = g.refl->Name(cls);
    for (const std::string& name : names) {
        const auto p = g.refl->FindProperty(in, name);
        if (p && p->arrayDim != 1) {
            why = walked + "." + name + " is a fixed array of " + std::to_string(p->arrayDim);
            return {};
        }
        if (p && p->type == "ArrayProperty" && arrays && !out.elementSize) {
            const std::uintptr_t inner = g.refl->Extra(*p);
            ue3::Property innerProp;
            innerProp.at = inner;
            const std::int32_t size = inner ? g.refl->Size(inner + g.refl->Offsets().elementSize) : 0;
            if (!inner || g.refl->ClassName(inner) != "StructProperty" || size <= 0) {
                why = walked + "." + name + " is no array of structs";
                return {};
            }
            out.at = offset + p->offset;
            out.elementSize = size;
            offset = 0;
            in = g.refl->Extra(innerProp);
        } else if (p && p->type == "StructProperty") {
            offset += p->offset;
            in = g.refl->Extra(*p);
        } else if (p && p->type == "ArrayProperty" && arrays) {
            why = walked + "." + name + " is a second array in the chain, and one is the most read";
            return {};
        } else {
            why = walked + " has no struct property " + name + (arrays ? " or array of structs" : "");
            return {};
        }
        walked += "." + name;
    }
    const auto x = g.refl->FindProperty(in, "X");
    const auto y = g.refl->FindProperty(in, "Y");
    if (!x || !y || x->type != "FloatProperty" || y->type != "FloatProperty" || y->offset != x->offset + 4) {
        why = walked + " is not a Vector or Vector2D (float X, then float Y)";
        return {};
    }
    if (out.elementSize) {
        if (offset + x->offset + 8 > out.elementSize) {
            why = walked + " runs past its array's element";
            return {};
        }
        out.inElement = offset + x->offset;
    } else {
        out.at = offset + x->offset;
    }
    return out;
}

// The layout of the native's object of `cls`, found once a class. A marker
// that does not read is left out; the crosshair's place not reading leaves
// position.at at -1.
const NativeLayout& NativeLayoutOf(std::uintptr_t self, std::uintptr_t cls) {
    if (const auto known = g_nativeReticle->layouts.find(cls); known != g_nativeReticle->layouts.end()) return known->second;
    const profile::Reticle& ret = *g.profile.reticle;
    NativeLayout l;
    std::string why;
    l.position = NativePointOf(cls, ret.nativePosition, false, why);
    if (l.position.at < 0)
        log::Line("crosshair: the native runs on a %s, whose crosshair place does not read, so it and the markers stay "
                  "put: %s",
                  g.refl->ClassName(self).c_str(), why.c_str());
    for (std::size_t i = 0; l.position.at >= 0 && i < ret.nativeMarkers.size(); ++i) {
        why.clear();
        const NativePoint p = NativePointOf(cls, ret.nativeMarkers[i], true, why);
        if (p.at < 0)
            log::Line("markers: a %s's marker place %zu does not read, so it stays put: %s",
                      g.refl->ClassName(self).c_str(), i + 1, why.c_str());
        else
            l.markers.push_back(p);
    }
    if (l.position.at >= 0 && !ret.nativeMarkers.empty())
        log::Line("markers: %zu of the %zu native_markers of a %s are put on the drawn view with the crosshair",
                  l.markers.size(), ret.nativeMarkers.size(), g.refl->ClassName(self).c_str());
    return g_nativeReticle->layouts.emplace(cls, std::move(l)).first->second;
}

std::uintptr_t __fastcall NativeReticleDetour(std::uintptr_t self, void* a2, void* a3, void* a4) {
    const auto original = [&] { return g_nativeReticleOriginal(self, a2, a3, a4); };
    // The frames are the game thread's; a call from elsewhere is left as it is.
    if (!self || g_frames.empty() || !(g_tanH > 0) || GetCurrentThreadId() != g_viewThread) return original();
    const Frame& f = g_frames.front();
    // A frame of a world since left, or not drawn for a while (a load), says
    // nothing of where this one's aim lands.
    if (f.world != g.refl->Mem().Ptr(g_reticle->gWorld) || GetTickCount64() - f.drawnMs > 500) return original();
    // Held off (a gate, the pause): the game's places are exact as they are.
    if (f.drawn.pitch == f.clean.pitch && f.drawn.yaw == f.clean.yaw && f.drawn.roll == f.clean.roll &&
        f.drawnEye.x == f.cleanEye.x && f.drawnEye.y == f.cleanEye.y && f.drawnEye.z == f.cleanEye.z)
        return original();
    const NativeLayout& l = NativeLayoutOf(self, g.refl->Class(self));
    if (l.position.at < 0) return original();
    const profile::Reticle& ret = *g.profile.reticle;
    const ue3reticle::StageFrame stage = ue3reticle::FittedStage(ret.screen[0], ret.screen[1], g_tanH, g_tanV);
    // The game fits its movie whole into the view's shape when it projects
    // onto it (FittedStage), so the crosshair is placed the same way: a stage
    // shown whole on a picture of the view's tangents.
    const auto [viewShape, movie] = ue3reticle::FittedStageSpace(ret.screen[0], ret.screen[1], g_tanH, g_tanV);
    struct Moved {
        float* at;
        float game[2], ours[2];
    };
    std::vector<Moved> moved;
    {
        float* const at = reinterpret_cast<float*>(self + static_cast<std::uintptr_t>(l.position.at));
        const float game[2] = {at[0], at[1]};
        double x = game[0], y = game[1];
        if (!Place(f, ret, viewShape, movie, x, y)) {
            ReportOnce(g_reticle->traceReported,
                       "the aim line could not be traced while the view leans (no world, no actor to leave out, or a "
                       "hit off the line), so the crosshair is hidden on those frames");
            ue3reticle::StageOfNdc(stage, {kOffScreen, -kOffScreen}, x, y);
        }
        moved.push_back({at, {game[0], game[1]}, {static_cast<float>(x), static_cast<float>(y)}});
    }
    // Each array's storage and count as handed to the native, so the places
    // in it are put back only if the native left the array where it was.
    struct Array {
        std::uintptr_t at, data;
        std::int32_t count;
        std::size_t first, end;  // its points in `moved`
    };
    std::vector<Array> arrays;
    const cameraunlock::memory::Memory& mem = g.refl->Mem();
    for (const NativePoint& p : l.markers) {
        if (!p.elementSize) {
            float* const at = reinterpret_cast<float*>(self + static_cast<std::uintptr_t>(p.at));
            moved.push_back({at, {at[0], at[1]}, {}});
            continue;
        }
        const std::uintptr_t array = self + static_cast<std::uintptr_t>(p.at);
        const std::uintptr_t data = mem.Ptr(array);
        const std::int32_t count = mem.Or0<std::int32_t>(array + sizeof(std::uintptr_t));
        if (count < 0 || count > kMaxNativeMarkers || (count > 0 && !data)) {
            if (!g_nativeReticle->countReported) {
                g_nativeReticle->countReported = true;
                log::Line("markers: an array of marker places holds %d at 0x%llx, which is no list of markers, so they "
                          "stay put on those frames",
                          count, static_cast<unsigned long long>(data));
            }
            continue;
        }
        arrays.push_back({array, data, count, moved.size(), moved.size() + static_cast<std::size_t>(count)});
        for (std::int32_t i = 0; i < count; ++i) {
            float* const at = reinterpret_cast<float*>(data + static_cast<std::uintptr_t>(i) *
                                                                  static_cast<std::uintptr_t>(p.elementSize) +
                                                       static_cast<std::uintptr_t>(p.inElement));
            moved.push_back({at, {at[0], at[1]}, {}});
        }
    }
    std::size_t markersMoved = 0, firstMoved = 0;
    for (std::size_t i = 1; i < moved.size(); ++i) {
        Moved& m = moved[i];
        // Taken as far off: the game hands on no depth, and for a turn alone
        // that is exact.
        const ue3reticle::Ndc to =
            ue3reticle::Reproject(f.cleanEye, f.clean, f.drawnEye, f.drawn,
                                  ue3reticle::NdcOfStage(stage, m.game[0], m.game[1]), std::nullopt, g_tanH, g_tanV)
                .value_or(ue3reticle::Ndc{kOffScreen, -kOffScreen});
        double x = 0, y = 0;
        ue3reticle::StageOfNdc(stage, to, x, y);
        m.ours[0] = static_cast<float>(x);
        m.ours[1] = static_cast<float>(y);
        if (m.ours[0] != m.game[0] || m.ours[1] != m.game[1]) {
            if (!markersMoved) firstMoved = i;
            ++markersMoved;
        }
    }
    for (const Moved& m : moved) {
        m.at[0] = m.ours[0];
        m.at[1] = m.ours[1];
    }
    const Moved& crosshair = moved.front();
    if (!g_reticle->movedReported && (crosshair.ours[0] != crosshair.game[0] || crosshair.ours[1] != crosshair.game[1])) {
        g_reticle->movedReported = true;
        log::Line("crosshair: %s of a %s first moved from %.1f/%.1f to %.1f/%.1f (a %.0fx%.0f stage, the view %.0f by "
                  "%.0f of it), tangents %.4f %.4f",
                  ret.native.c_str(), g.refl->ClassName(self).c_str(), crosshair.game[0], crosshair.game[1],
                  crosshair.ours[0], crosshair.ours[1], ret.screen[0], ret.screen[1], 2 * stage.half[0], 2 * stage.half[1],
                  g_tanH, g_tanV);
    }
    if (!g_nativeReticle->markersMovedLogged && markersMoved) {
        g_nativeReticle->markersMovedLogged = true;
        const Moved& m = moved[firstMoved];
        log::Line("markers: %zu of %zu marker places were moved before the native's call, the first from %.1f/%.1f to "
                  "%.1f/%.1f",
                  markersMoved, moved.size() - 1, m.game[0], m.game[1], m.ours[0], m.ours[1]);
    }
    const std::uintptr_t result = original();
    // Points in an array the native moved or resized are no longer there to
    // put back.
    std::vector<bool> gone(moved.size(), false);
    for (const Array& a : arrays) {
        if (mem.Ptr(a.at) == a.data && mem.Or0<std::int32_t>(a.at + sizeof(std::uintptr_t)) == a.count) continue;
        std::fill(gone.begin() + static_cast<std::ptrdiff_t>(a.first), gone.begin() + static_cast<std::ptrdiff_t>(a.end),
                  true);
        if (!g_nativeReticle->arrayChangedReported) {
            g_nativeReticle->arrayChangedReported = true;
            log::Line("markers: the native changed an array of marker places it was handed, so its places are not put "
                      "back after the call");
        }
    }
    // Put back unless the native wrote its own over it meanwhile.
    for (std::size_t i = 0; i < moved.size(); ++i) {
        if (gone[i]) continue;
        for (int k = 0; k < 2; ++k) {
            if (moved[i].at[k] == moved[i].ours[k]) moved[i].at[k] = moved[i].game[k];
            else if (!g_nativeReticle->overwrittenReported) {
                g_nativeReticle->overwrittenReported = true;
                log::Line("%s: the native wrote its own place over ours during the call (place %zu of %zu, 0 "
                          "the crosshair), so the game may have drawn its own",
                          i ? "markers" : "crosshair", i, moved.size());
            }
        }
    }
    return result;
}

#endif

// `further`: the parameters after the frame.
void NoteCaller(std::uintptr_t returnAddress, bool drawing, int further) {
    if (drawing && g_stereo) g_stereo->DrawnFrom(returnAddress, further);
    AcquireSRWLockShared(&g_callersLock);
    const bool seen = g_callersSeen.count(returnAddress) != 0;
    ReleaseSRWLockShared(&g_callersLock);
    if (seen) return;
    AcquireSRWLockExclusive(&g_callersLock);
    const bool added = g_callersSeen.insert(returnAddress).second;
    ReleaseSRWLockExclusive(&g_callersLock);
    if (added)
        log::Line("view: CalcSceneView called from RVA 0x%llx %s", static_cast<unsigned long long>(returnAddress - g.base),
                  drawing ? "for the frame's draw, tracked" : "not for the frame's draw (Project, DeProject or streaming), left clean");
}

// Whether a CalcSceneView is running. Game thread.
bool g_inCalcSceneView = false;
struct InCalcSceneView {
    bool previous = g_inCalcSceneView;
    InCalcSceneView() { g_inCalcSceneView = true; }
    ~InCalcSceneView() { g_inCalcSceneView = previous; }
    InCalcSceneView(const InCalcSceneView&) = delete;
    InCalcSceneView& operator=(const InCalcSceneView&) = delete;
};

// [view] fov_aspect: where the local player keeps its constraint and its
// controller, and the camera the FOV its GetFOVAngle answers with.
struct WideView {
    std::uintptr_t playerClass = 0, cameraClass = 0;
    std::int32_t constraint = 0, actor = 0;
    std::uint8_t maintainX = 0;
    std::int32_t fov = 0, defaultFov = 0, lockedFov = 0, locked = 0;
    std::uint32_t lockedMask = 0;
    ue3wide::Added added;
    bool off = false, drawnLogged = false;
};
WideView g_wide;

// Empty with the fields of `player`, a LocalPlayer, found; otherwise why not.
std::string WidePlayerLayout(std::uintptr_t player) {
    WideView& w = g_wide;
    const std::uintptr_t cls = g.refl->Class(player);
    if (cls == w.playerClass) return {};
    const auto constraint = g.refl->FindProperty(cls, "AspectRatioAxisConstraint");
    if (!constraint || constraint->type != "ByteProperty") return "the local player has no AspectRatioAxisConstraint byte";
    const auto actor = g.refl->FindProperty(cls, "Actor");
    if (!actor || actor->type != "ObjectProperty") return "the local player has no Actor";
    std::string why;
    const auto x = g.refl->EnumValue(*constraint, "AspectRatio_MaintainXFOV", why);
    if (!x) return why;
    w.constraint = constraint->offset;
    w.actor = actor->offset;
    w.maintainX = *x;
    w.playerClass = cls;
    return {};
}

// Empty with the FOV fields of `camera` found; otherwise why not. The engine's
// ACamera::GetFOVAngle answers LockedFOV while bLockedFOV is set and
// CameraCache.POV.FOV otherwise (Colonial Marines' is RVA 0x2d0020).
std::string WideCameraLayout(std::uintptr_t camera) {
    WideView& w = g_wide;
    const std::uintptr_t cls = g.refl->Class(camera);
    if (cls == w.cameraClass) return {};
    const std::string name = g.refl->ClassName(camera);
    const auto cache = g.refl->FindProperty(cls, "CameraCache");
    if (!cache || cache->type != "StructProperty") return name + " has no CameraCache struct";
    const auto pov = g.refl->FindProperty(g.refl->Extra(*cache), "POV");
    if (!pov || pov->type != "StructProperty") return name + "'s CameraCache has no POV struct";
    const auto fov = g.refl->FindProperty(g.refl->Extra(*pov), "FOV");
    const auto defaultFov = g.refl->FindProperty(cls, "DefaultFOV");
    const auto lockedFov = g.refl->FindProperty(cls, "LockedFOV");
    const auto locked = g.refl->FindProperty(cls, "bLockedFOV");
    if (!fov || fov->type != "FloatProperty") return name + "'s CameraCache.POV has no FOV";
    if (!defaultFov || defaultFov->type != "FloatProperty") return name + " has no DefaultFOV";
    if (!lockedFov || lockedFov->type != "FloatProperty" || !locked || locked->type != "BoolProperty")
        return name + " has no LockedFOV and bLockedFOV";
    const auto mask = g.refl->BoolMask(*locked);
    if (!mask) return name + ".bLockedFOV has no single bit";
    w.fov = cache->offset + pov->offset + fov->offset;
    w.defaultFov = defaultFov->offset;
    w.lockedFov = lockedFov->offset;
    w.locked = locked->offset;
    w.lockedMask = *mask;
    w.cameraClass = cls;
    return {};
}

// The view keeps the game's own shape from here on.
void WideViewOff(const std::string& why) {
    g_wide.off = true;
    log::Line("view: a picture wider than the profile's fov_aspect stays cropped top and bottom, as the game draws it: %s",
              why.c_str());
}

// The scope one CalcSceneView of `player` runs in: every caller's, so Project,
// DeProject and streaming work from the view on screen. The picture's shape is
// the last drawn frame's, so the first frame after a change of resolution has
// the width of the one before. `nested`: script run inside a CalcSceneView can
// enter it again (Project from GetPlayerViewPoint), with the fields held already.
ue3wide::Scope WideScope(std::uintptr_t player, bool nested) {
    WideView& w = g_wide;
    if (!(g.profile.viewFovAspect > 0) || nested || w.off || !player || !g_picture) return {};
    const double picture = g_picture->picture.width / g_picture->picture.height;
    if (!ue3wide::Crops(picture, g.profile.viewFovAspect)) return {};
    if (const std::string why = WidePlayerLayout(player); !why.empty()) {
        WideViewOff(why);
        return {};
    }
    const auto& mem = g.refl->Mem();
    const auto constraint = mem.Or0<std::uint8_t>(player + static_cast<std::uintptr_t>(w.constraint));
    if (constraint != w.maintainX) return {};
    const std::uintptr_t controller = mem.Ptr(player + static_cast<std::uintptr_t>(w.actor));
    const auto cameraAt = controller ? g.refl->FindProperty(g.refl->Class(controller), "PlayerCamera") : std::nullopt;
    const std::uintptr_t camera = cameraAt ? mem.Ptr(controller + static_cast<std::uintptr_t>(cameraAt->offset)) : 0;
    if (!camera) return {};
    if (const std::string why = WideCameraLayout(camera); !why.empty()) {
        WideViewOff(why);
        return {};
    }
    const bool locked = (mem.Or0<std::uint32_t>(camera + static_cast<std::uintptr_t>(w.locked)) & w.lockedMask) != 0;
    auto* fov = reinterpret_cast<float*>(camera + static_cast<std::uintptr_t>(locked ? w.lockedFov : w.fov));
    if (!(*fov + w.added.Deg() > 1.0 && *fov + w.added.Deg() < 170.0)) return {};
    return ue3wide::Scope(fov, reinterpret_cast<float*>(camera + static_cast<std::uintptr_t>(w.defaultFov)), picture,
                          g.profile.viewFovAspect, w.added.Deg());
}

// The frame just drawn, checked against the width asked for.
void CheckWideView(const ue3wide::Asked& asked) {
    if (!g_wide.added.Drew(asked, g_tanH)) {
        char why[160];
        std::snprintf(why, sizeof why, "asked for %.1f degrees wide and drawn %.1f", asked.widthDeg,
                      std::atan(g_tanH) / ue3wide::kHalfRad);
        WideViewOff(why);
        return;
    }
    if (!g_wide.added.Right() || g_wide.drawnLogged) return;
    g_wide.drawnLogged = true;
    log::Line("view: drawn %.1f by %.1f degrees where the game's %.1f across would crop the top and bottom, so the "
              "picture has the height it has at %.2f:1 and shows more at the sides",
              std::atan(g_tanH) / ue3wide::kHalfRad, std::atan(g_tanV) / ue3wide::kHalfRad, asked.gameDeg,
              g.profile.viewFovAspect);
}

// The projection of the frame CalcSceneView built, from the FSceneView it
// returns; found once by its shape and read again every drawn frame. Whether
// this frame's was read.
bool ReadProjection(std::uintptr_t view) {
    alignas(16) std::uint8_t bytes[kSceneViewSearch];
    if (!view || !ue3reticle::ReadStart(g.refl->Mem(), view, bytes)) return false;
    const auto at = [&](std::size_t offset) { return reinterpret_cast<const float*>(bytes + offset); };
    if (!g_projectionAt) {
        for (std::size_t offset = 0; offset + 16 * sizeof(float) <= sizeof(bytes) && !g_projectionAt; offset += 4)
            if (ue3reticle::LooksLikeProjection(at(offset))) g_projectionAt = offset;
        if (!g_projectionAt) {
            // The first frames of a level are drawn before the view family is whole.
            if (++g_projectionMisses == 120)
                log::Line("view: no projection matrix in the first 0x%zx bytes of the FSceneView after %d drawn frames, "
                          "so zoom is not compensated and the crosshair stays where the game draws it",
                          kSceneViewSearch, g_projectionMisses);
            return false;
        }
        const float* m = at(*g_projectionAt);
        log::Line("view: the FSceneView keeps its projection at +0x%zx, drawn at %.1f by %.1f degrees",
                  *g_projectionAt, 2.0 * std::atan(1.0 / m[0]) * 57.29577951308232,
                  2.0 * std::atan(1.0 / m[5]) * 57.29577951308232);
    }
    const float* m = at(*g_projectionAt);
    if (!ue3reticle::LooksLikeProjection(m)) {
        if (!g_projectionLost) {
            g_projectionLost = true;
            log::Line("view: a frame's FSceneView holds no projection at +0x%zx, so zoom and the crosshair keep the "
                      "last frame's field of view while that lasts", *g_projectionAt);
        }
        return false;
    }
    g_tanH = 1.0 / m[0];
    g_tanV = 1.0 / m[5];
    // The crosshair is player one's, placed on player one's picture.
    if (g_viewPlayer != 0) return true;
    // Looked for again whenever the place found last does not hold one.
    if (!g_viewRectAt || !ue3reticle::LooksLikeViewRect(at(*g_viewRectAt), g_tanH, g_tanV)) {
        if (g_viewRectAt && !g_viewRectLost) {
            g_viewRectLost = true;
            log::Line("view: a frame's FSceneView holds no rectangle of its projection's shape at +0x%zx, so it is "
                      "looked for again, and a crosshair on a HUD that spans the whole screen stays where the game puts it "
                      "until one reads (said the first time only)",
                      *g_viewRectAt);
        }
        g_picture.reset();
        g_viewRectAt = ue3reticle::FindViewRect(bytes, sizeof(bytes), g_tanH, g_tanV);
        if (!g_viewRectAt) {
            if (++g_viewRectMisses == 120)
                log::Line("view: no view rectangle of the projection's shape in the first 0x%zx bytes of the FSceneView "
                          "after %d drawn frames, so a crosshair on a HUD that spans the whole screen stays where the game "
                          "puts it until one reads",
                          kSceneViewSearch, g_viewRectMisses);
            return true;
        }
        if (g_viewRectAt != g_viewRectLogged) {
            g_viewRectLogged = g_viewRectAt;
            const float* r = at(*g_viewRectAt);
            log::Line("view: the FSceneView keeps its rectangle at +0x%zx: %.0fx%.0f at %.0f/%.0f", *g_viewRectAt, r[2],
                      r[3], r[0], r[1]);
        }
    }
    const float* r = at(*g_viewRectAt);
    const auto picture = ue3reticle::PictureOf(r);
    if (!g_picture || picture.backBufferWidth != g_picture->backBufferWidth ||
        picture.backBufferHeight != g_picture->backBufferHeight || picture.picture.width != g_picture->picture.width ||
        picture.picture.height != g_picture->picture.height)
        log::Line("view: the picture is drawn %.0fx%.0f at %.0f/%.0f of a %.0fx%.0f screen", picture.picture.width,
                  picture.picture.height, picture.picture.x, picture.picture.y, picture.backBufferWidth,
                  picture.backBufferHeight);
    g_picture = picture;
    return true;
}

// Where the clean aim lands in the frame just drawn, for a crosshair: the
// point down it where the lean's line check meets the level, or with no line
// check its direction. Off the corner of the screen ({4, 4}, `behind`) when
// it is behind the view or beside it. Empty when the crosshair goes back where
// the game draws it: no pose this frame, or the line check did not answer,
// which holds the pose briefly (aim_hold.h HoldBriefly).
std::optional<ue3reticle::Ndc> AimOnDrawn(double distanceCm, std::optional<double>& distance, bool& behind) {
    behind = false;
    distance.reset();
    pose::HeadPose pose;
    if (!g_drawn.valid || !ApplierOf(0).Last(pose) || !(g_tanH > 0)) return std::nullopt;
    if (g_lean) {
        const Vec3 dir = ue3reticle::RotatorBasis(g_drawn.clean).forward;
        const auto cast = g_lean->Line({static_cast<float>(g_drawn.cleanEye.x), static_cast<float>(g_drawn.cleanEye.y),
                                        static_cast<float>(g_drawn.cleanEye.z)},
                                       {static_cast<float>(dir.x), static_cast<float>(dir.y), static_cast<float>(dir.z)},
                                       static_cast<float>(distanceCm));
        if (!cast.queried) {
            hold::HoldBriefly("aim-trace", "the line check down the aim did not answer");
            return std::nullopt;
        }
        if (cast.hit) distance = cast.along;
    }
    const std::optional<ue3reticle::Ndc> aim = ue3reticle::ProjectAim(g_drawn.cleanEye, g_drawn.clean, g_drawn.eye,
                                                                      g_drawn.view, distance, g_tanH, g_tanV);
    if (aim) return aim;
    behind = true;
    return ue3reticle::Ndc{4, 4};
}

#if !defined(_WIN64)
bool DisplayObject(const Crosshairs& c, std::uintptr_t object) {
    return (g.refl->Mem().Or0<std::uint32_t>(object + static_cast<std::uintptr_t>(c.fn.valueOffset) + 4) & 0x8F) == 8;
}

// A slice of GObjects a frame for objects of the [reticle] classes, and the
// ones found earlier dropped once their slot holds something else.
void Sweep(Crosshairs& c) {
    const std::int32_t count = g.refl->ObjectCount();
    if (c.sweepNext >= count) {
        c.sweepNext = 0;
        c.classMatches.clear();
    }
    const std::int32_t end = std::min(count, c.sweepNext + kSweepPerFrame);
    for (std::int32_t i = c.sweepNext; i < end; ++i) {
        const std::uintptr_t o = g.refl->Object(i);
        if (!o) continue;
        const std::uintptr_t cls = g.refl->Class(o);
        auto known = c.classMatches.find(cls);
        if (known == c.classMatches.end()) known = c.classMatches.emplace(cls, ClassMatches(o, c.classes)).first;
        if (!known->second || g.refl->Name(o).rfind("Default__", 0) == 0) continue;
        bool listed = false;
        for (const Crosshair& w : c.live) listed = listed || w.object == o;
        if (listed) continue;
        // Scaleform state is reached only through a movie that is open: the
        // crosshair's GFxMoviePlayer outer, by its pMovie.
        Crosshair w{o, i};
        for (std::uintptr_t out = g.refl->Outer(o); out && !w.player; out = g.refl->Outer(out)) {
            if (!g.refl->IsA(out, "GFxMoviePlayer")) continue;
            const auto movie = g.refl->FindProperty(g.refl->Class(out), "pMovie");
            if (!movie) break;
            w.player = out;
            w.movieAt = movie->offset;
        }
        if (!w.player) {
            if (c.unplayable.insert(o).second)
                log::Line("crosshair: %s is held by no GFxMoviePlayer with a pMovie, so it is never moved",
                          g.refl->Name(o).c_str());
            continue;
        }
        c.live.push_back(w);
    }
    c.sweepNext = end;
    std::erase_if(c.live, [](const Crosshair& w) {
        return g.refl->Object(w.index) != w.object || g.refl->Outer(w.object) == 0;
    });
    if (c.live.size() != c.reported) {
        c.reported = c.live.size();
        log::Line("crosshair: %zu live objects of the [reticle] classes", c.live.size());
    }
}

// The move, in the pixels SetPosition takes, that puts the display character
// of `object` `ndc` away from where it is drawn now.
std::optional<ue3reticle::Ndc> MoveFor(const Crosshairs& c, std::uintptr_t object, const ue3reticle::Ndc& ndc) {
    const cameraunlock::memory::Memory& m = g.refl->Mem();
    const std::uintptr_t value = object + static_cast<std::uintptr_t>(c.fn.valueOffset);
    const std::uintptr_t face = m.Ptr(value), handle = m.Ptr(value + 8);
    if (!face || !handle) return std::nullopt;
    const std::uintptr_t character = reinterpret_cast<ResolveFn>(c.fn.resolveCharacter)(handle, nullptr, m.Ptr(face));
    if (!character) return std::nullopt;
    const std::uintptr_t parent = m.Ptr(character + static_cast<std::uintptr_t>(c.fn.parentOffset));
    const float* view = reinterpret_cast<MatrixFn>(c.fn.viewMatrix)(character, nullptr, 1);
    const float* projection = reinterpret_cast<MatrixFn>(c.fn.projectionMatrix)(character, nullptr, 1);
    if (!parent || !view || !projection) return std::nullopt;
    float world[16], parentWorld[16];
    reinterpret_cast<WorldMatrixFn>(c.fn.worldMatrix)(character, nullptr, world);
    reinterpret_cast<WorldMatrixFn>(c.fn.worldMatrix)(parent, nullptr, parentWorld);
    return ue3reticle::HudMove(world, parentWorld, view, projection, ndc.x, ndc.y);
}

// Every crosshair onto `ndc`, or back where the game put it. The move is
// solved from the clean position, so the crosshair is put there first.
void Place(Crosshairs& c, const std::optional<ue3reticle::Ndc>& ndc) {
    const auto get = reinterpret_cast<GetPositionFn>(c.fn.getPosition);
    const auto set = reinterpret_cast<SetPositionFn>(c.fn.setPosition);
    int moved = 0;
    for (Crosshair& w : c.live) {
        float x = 0, y = 0;
        if (!g.refl->Mem().Ptr(w.player + static_cast<std::uintptr_t>(w.movieAt)) || !DisplayObject(c, w.object) ||
            !get(w.object, nullptr, &x, &y)) {
            w.placed = false;
            continue;
        }
        if (!w.placed || x != w.lastX || y != w.lastY) {
            if (w.placed && !w.gameMoveLogged) {
                w.gameMoveLogged = true;
                log::Line("crosshair: the game put %s at %.2f %.2f, which the head's move is now made from (said once)",
                          g.refl->Name(w.object).c_str(), x, y);
            }
            w.cleanX = x;
            w.cleanY = y;
        }
        float toX = w.cleanX, toY = w.cleanY;
        if (ndc) {
            if (x != w.cleanX || y != w.cleanY) set(w.object, nullptr, w.cleanX, w.cleanY);
            x = w.cleanX;
            y = w.cleanY;
            if (const std::optional<ue3reticle::Ndc> move = MoveFor(c, w.object, *ndc)) {
                toX = w.cleanX + static_cast<float>(move->x);
                toY = w.cleanY + static_cast<float>(move->y);
                ++moved;
            }
        }
        if (toX != x || toY != y) set(w.object, nullptr, toX, toY);
        if (toX != x || toY != y || w.placed) get(w.object, nullptr, &w.lastX, &w.lastY);
        w.placed = w.placed || toX != x || toY != y;
    }
    // The HUD keeps a spare crosshair with no display character, so one that
    // cannot be moved is not a fault; none moved for a second is.
    if (!ndc || moved) {
        c.unmovedFrames = 0;
    } else if (!c.live.empty() && ++c.unmovedFrames == 60 && !c.unmovedLogged) {
        c.unmovedLogged = true;
        log::Line("crosshair: none of the %zu crosshairs has had a display character, parent and 3D matrices to be "
                  "moved through for 60 frames, so the crosshair stays where the game draws it",
                  c.live.size());
    }
}

void PlaceCrosshairs(Crosshairs& c) {
    Sweep(c);
    std::optional<double> distance;
    bool behind = false;
    const std::optional<ue3reticle::Ndc> aim = AimOnDrawn(c.distance, distance, behind);
    // The movie's projection spans the whole back buffer, bars and all.
    const ::cameraunlock::rendering::DrawnPicture* const picture = aim ? PictureRead() : nullptr;
    Place(c, picture ? std::optional<ue3reticle::Ndc>(ue3reticle::BackBufferNdc(*aim, *picture)) : std::nullopt);
    if (!aim) return;
    const std::uint64_t now = GetTickCount64();
    if ((c.lastSampleMs == 0 || kRepeatSamples) && now - c.lastSampleMs >= 2000 && !c.live.empty()) {
        c.lastSampleMs = now;
        const Crosshair& w = c.live.front();
        const std::string meets = distance ? std::to_string(static_cast<int>(*distance)) + " units out" : "nothing in reach";
        log::Line("crosshair: view yaw %+.2f pitch %+.2f roll %+.2f off the aim, eye %.1f %.1f %.1f off; the aim meets "
                  "%s; ndc %s%.4f %.4f; tan %.4f %.4f; %s at %.2f %.2f from %.2f %.2f",
                  g_drawn.view.yaw - g_drawn.clean.yaw, g_drawn.view.pitch - g_drawn.clean.pitch,
                  g_drawn.view.roll - g_drawn.clean.roll, g_drawn.eye.x - g_drawn.cleanEye.x,
                  g_drawn.eye.y - g_drawn.cleanEye.y, g_drawn.eye.z - g_drawn.cleanEye.z, meets.c_str(),
                  behind ? "(behind) " : "", aim->x, aim->y, g_tanH, g_tanV,
                  g.refl->Name(w.object).c_str(), w.lastX, w.lastY, w.cleanX, w.cleanY);
    }
}
#endif

// [reticle] widget with script = true: the game's crosshair, a GFxObject (or
// Colonial Marines' GFxValue), moved through its script SetPosition and read back through GetPosition,
// both called through ProcessEvent, for a build whose native Scaleform
// functions are not found by their code shape (Aliens: Colonial Marines). The
// move is flat: the screen offset to the aim, in the stage's own units (its
// visibleRect spans the viewport), divided by the scales of the object's
// ancestors (_xscale and _yscale through GetObject("_parent")), is the offset
// in the units SetPosition takes. An ActionScript 3 movie has no _parent: its
// ancestors are walked through "parent" and scaled by scaleX and scaleY, and
// its stage is the movie player's GetVisibleFrameRect (Thief). The scales and
// the stage are read again every two seconds, as the HUD rescales with the
// window.
struct ScriptCrosshair {
    std::uintptr_t object = 0;
    std::int32_t index = -1;
    std::uintptr_t player = 0;  // its GFxMoviePlayer, and where that keeps its movie
    std::int32_t movieAt = 0;
    bool placed = false, gameMoveLogged = false;
    float cleanX = 0, cleanY = 0, lastX = 0, lastY = 0;
    double scaleX = 0, scaleY = 0, stageW = 0, stageH = 0, stageLeft = 0, stageTop = 0;
    std::uint64_t measuredMs = 0;
    bool measureLogged = false;
};
struct ScriptCall {
    std::uintptr_t fn = 0;
    std::int32_t size = 0;
    std::vector<ue3::Property> params;  // in the order named
    std::uint32_t mask = 0;             // a bool parameter's mask (GetPosition's ReturnValue)
};
// [reticle] with and markers: clips of the crosshair's movie moved through
// the movie's SetVariableNumber(Path, F) on "<clip>._x" and "._y", from where
// the game last put them, read back through its GetVariableNumber(Path).
struct StageClip {
    double base[2] = {0, 0}, last[2] = {0, 0};
    bool known = false;
};
// [reticle] with: each clip moved by the crosshair's offset, in stage units.
struct WithClips {
    std::vector<std::wstring> paths;
    std::vector<StageClip> clips;
    std::uintptr_t movie = 0;
    std::vector<bool> missing;  // said once a clip, while it does not read
};
// [reticle] markers: the game's markers on things in the world, each moved by
// where its point lands in the drawn view less where it landed in the clean.
struct MarkerClips {
    std::map<std::wstring, StageClip> clips;  // by clip path
    std::uintptr_t movie = 0;
    std::string failed;  // the last reason none were moved, said once a reason
    std::size_t reported = static_cast<std::size_t>(-1);
    std::uint64_t sampleMs = 0;
};
struct ScriptCrosshairs {
    std::vector<std::string> classes;
    double distance = 0;
    std::vector<ScriptCrosshair> live;
    std::int32_t sweepNext = 0;
    std::size_t reported = static_cast<std::size_t>(-1);
    std::map<std::uintptr_t, bool> classMatches;  // cleared each pass, as classes unload with levels
    std::set<std::uintptr_t> unplayable;
    std::uint64_t lastSampleMs = 0;
    bool unresolvedLogged = false, lensLogged = false;
    std::optional<ue3reticle::Lens> lens;
    bool fitted = false;  // [reticle] fitted
    // [reticle] object: the path to the one crosshair, read in place of the
    // class sweep from the roots of the view point taken for the frame now
    // drawn; `fresh` until that read, so roots of a frame gone are never read.
    std::optional<ue::Path> path;
    Roots roots;
    bool fresh = false;
    std::string pathWhy;  // why the path last did not read, said once a reason
    // The widget's SetPosition(X, Y), GetPosition(X, Y) -> bool, GetObject(Member)
    // -> object and GetFloat or GetNumber(Member) -> float; the movie player's
    // GetVariableNumber(Path) -> float, and GetVisibleFrameRect(x0, y0, x1, y1)
    // where it has one.
    std::optional<ScriptCall> set, get, object, number, variable, frame;
    // The movie player's SetVariableNumber(Path, F), for [reticle] with and
    // markers only.
    std::optional<ScriptCall> setVariable;
    WithClips with;
    MarkerClips markers;
    // The movie player they were last moved in, kept to put them back when no
    // crosshair reads.
    ScriptCrosshair clipsIn;
};
std::optional<ScriptCrosshairs> g_scriptCrosshairs;
constexpr std::size_t kScriptParams = 256;
// Objects of GObjects looked at per drawn frame while finding crosshairs.
constexpr std::int32_t kScriptSweepPerFrame = 8192;

// A script function of `cls` and its parameters by name, or empty with `why`.
std::optional<ScriptCall> ResolveScript(std::uintptr_t cls, const std::string& name,
                                        std::initializer_list<const char*> params, std::string& why) {
    ScriptCall call;
    call.fn = g.refl->FindCallable(cls, name, why);
    if (!call.fn) {
        why = name + ": " + why;
        return std::nullopt;
    }
    call.size = g.refl->PropertiesSize(call.fn);
    if (call.size <= 0 || call.size > static_cast<std::int32_t>(kScriptParams)) {
        why = name + "'s parameter block is " + std::to_string(call.size) + " bytes";
        return std::nullopt;
    }
    for (const char* p : params) {
        const auto found = g.refl->FindProperty(call.fn, p);
        if (!found || found->offset < 0 || found->offset + std::max<std::int32_t>(found->elementSize, 4) > call.size) {
            why = name + " has no parameter " + p + " inside its block";
            return std::nullopt;
        }
        if (found->type == "BoolProperty") call.mask = g.refl->BoolMask(*found).value_or(0);
        call.params.push_back(*found);
    }
    return call;
}

// An FString as a script parameter carries it, over text that outlives the
// call (ProcessEvent leaves parameters to their caller).
struct ScriptString {
    const wchar_t* data;
    std::int32_t num, max;
};
ScriptString StringParam(const wchar_t* text) {
    const auto n = static_cast<std::int32_t>(std::wcslen(text) + 1);
    return {text, n, n};
}

// A function taking one string and handing back a float (GetFloat,
// GetVariableNumber); empty when the number is not finite.
std::optional<float> CallFloat(const ScriptCall& c, std::uintptr_t object, const wchar_t* text) {
    std::array<std::uint8_t, kScriptParams> params{};
    const ScriptString str = StringParam(text);
    std::memcpy(params.data() + c.params[0].offset, &str, sizeof str);
    CallProcessEvent(object, c.fn, params.data());
    float v = 0;
    std::memcpy(&v, params.data() + c.params[1].offset, 4);
    if (!std::isfinite(v)) return std::nullopt;
    return v;
}

// GetObject(member): a new GFxObject for the member, or 0.
std::uintptr_t CallObject(const ScriptCall& c, std::uintptr_t object, const wchar_t* member) {
    std::array<std::uint8_t, kScriptParams> params{};
    const ScriptString str = StringParam(member);
    std::memcpy(params.data() + c.params[0].offset, &str, sizeof str);
    CallProcessEvent(object, c.fn, params.data());
    std::uintptr_t v = 0;
    std::memcpy(&v, params.data() + c.params[1].offset, sizeof v);
    return v;
}

bool GetScriptPosition(const ScriptCrosshairs& c, std::uintptr_t object, float& x, float& y) {
    std::array<std::uint8_t, kScriptParams> params{};
    CallProcessEvent(object, c.get->fn, params.data());
    std::uint32_t ok = 0;
    std::memcpy(&x, params.data() + c.get->params[0].offset, 4);
    std::memcpy(&y, params.data() + c.get->params[1].offset, 4);
    std::memcpy(&ok, params.data() + c.get->params[2].offset, 4);
    return (ok & c.get->mask) != 0 && std::isfinite(x) && std::isfinite(y);
}

// GetVisibleFrameRect(x0, y0, x1, y1): the movie's visible rectangle, in
// stage units; false when it does not read as a rectangle.
// Thief's HUD movie, given a 1280 by 360 viewport through SetViewport, drew
// its stage squeezed into it and still read 0 0 1280 720,
// so the rectangle is the stage's, not the viewport's pixels.
bool CallFrameRect(const ScriptCall& c, std::uintptr_t player, double& left, double& top, double& width,
                   double& height) {
    std::array<std::uint8_t, kScriptParams> params{};
    CallProcessEvent(player, c.fn, params.data());
    float v[4];
    for (std::size_t i = 0; i < 4; ++i) std::memcpy(&v[i], params.data() + c.params[i].offset, 4);
    left = v[0];
    top = v[1];
    width = static_cast<double>(v[2]) - v[0];
    height = static_cast<double>(v[3]) - v[1];
    return std::isfinite(width) && std::isfinite(height) && width > 0 && height > 0;
}

void SetScriptPosition(const ScriptCrosshairs& c, std::uintptr_t object, float x, float y) {
    std::array<std::uint8_t, kScriptParams> params{};
    std::memcpy(params.data() + c.set->params[0].offset, &x, 4);
    std::memcpy(params.data() + c.set->params[1].offset, &y, 4);
    CallProcessEvent(object, c.set->fn, params.data());
}

void SetMovieNumber(const ScriptCall& set, std::uintptr_t movie, const std::wstring& path, double value) {
    std::array<std::uint8_t, kScriptParams> params{};
    const ScriptString str = StringParam(path.c_str());
    const auto f = static_cast<float>(value);
    std::memcpy(params.data() + set.params[0].offset, &str, sizeof str);
    std::memcpy(params.data() + set.params[1].offset, &f, 4);
    CallProcessEvent(movie, set.fn, params.data());
}

// The clip at `path` put `shift` stage units off where the game last put it.
// False when it does not read back: Scaleform answers 0 0 for a path with no
// clip behind it (one not attached yet).
bool ShiftClip(StageClip& s, const ScriptCall& get, const ScriptCall& set, std::uintptr_t movie, const std::wstring& path,
               const double (&shift)[2]) {
    const std::wstring px = path + L"._x", py = path + L"._y";
    const auto x = CallFloat(get, movie, px.c_str()), y = CallFloat(get, movie, py.c_str());
    if (!x || !y || (*x == 0 && *y == 0)) {
        s.known = false;
        return false;
    }
    // A place other than the one last set is the game's own.
    if (!s.known || *x != s.last[0] || *y != s.last[1]) {
        s.base[0] = *x;
        s.base[1] = *y;
        s.known = true;
    }
    s.last[0] = *x;
    s.last[1] = *y;
    const double to[2] = {s.base[0] + shift[0], s.base[1] + shift[1]};
    // Under a quarter of a stage unit is well under a pixel.
    if (std::fabs(to[0] - *x) < 0.25 && std::fabs(to[1] - *y) < 0.25) return true;
    SetMovieNumber(set, movie, px, to[0]);
    SetMovieNumber(set, movie, py, to[1]);
    // Scaleform keeps a place in twips, so the place to compare against next
    // frame is the one it answers, not the one asked for.
    const auto rx = CallFloat(get, movie, px.c_str()), ry = CallFloat(get, movie, py.c_str());
    if (!rx || !ry) {
        // Forgotten, so put back first: a moved place read next as the base
        // would be moved again.
        SetMovieNumber(set, movie, px, s.base[0]);
        SetMovieNumber(set, movie, py, s.base[1]);
        s.known = false;
        return false;
    }
    s.last[0] = *rx;
    s.last[1] = *ry;
    return true;
}

// The clip at `path` put back where the game last put it, and forgotten.
void ReturnClip(StageClip& s, const ScriptCall& set, std::uintptr_t movie, const std::wstring& path) {
    if (s.known && (s.last[0] != s.base[0] || s.last[1] != s.base[1])) {
        SetMovieNumber(set, movie, path + L"._x", s.base[0]);
        SetMovieNumber(set, movie, path + L"._y", s.base[1]);
    }
    s = {};
}

WithClips MakeWithClips(const std::vector<std::string>& with) {
    WithClips w;
    for (const std::string& clip : with) w.paths.emplace_back(clip.begin(), clip.end());
    w.clips.resize(w.paths.size());
    w.missing.assign(w.paths.size(), false);
    return w;
}

// Every clip put back in `movie`, when that is the movie they were moved in.
void ReturnWithClips(WithClips& w, const ScriptCall& set, std::uintptr_t movie) {
    if (movie != w.movie) return;
    for (std::size_t i = 0; i < w.paths.size(); ++i) ReturnClip(w.clips[i], set, movie, w.paths[i]);
}

void ShiftWithClips(WithClips& w, const ScriptCall& get, const ScriptCall& set, std::uintptr_t movie,
                    const double (&shift)[2]) {
    if (movie != w.movie) {
        w.movie = movie;
        for (StageClip& s : w.clips) s = {};
    }
    // With no shift the clips go back and are not read until there is one.
    if (shift[0] == 0 && shift[1] == 0) {
        ReturnWithClips(w, set, movie);
        return;
    }
    for (std::size_t i = 0; i < w.paths.size(); ++i) {
        const bool read = ShiftClip(w.clips[i], get, set, movie, w.paths[i], shift);
        if (read == !w.missing[i]) continue;
        w.missing[i] = !read;
        if (read) log::Line("crosshair: %ls is moved with the crosshair", w.paths[i].c_str());
        else log::Line("crosshair: %ls does not read in the crosshair's movie, so it is not moved with it", w.paths[i].c_str());
    }
}

// The text of the FString at `at`, or empty when it holds none.
std::optional<std::wstring> ReadFString(std::uintptr_t at) {
    struct {
        std::uintptr_t data;
        std::int32_t num, max;
    } str{};
    // The count takes in the terminator, so 1 is the empty string.
    if (!g.refl->Mem().Get(at, str) || !str.data || str.num <= 1 || str.num > 512) return std::nullopt;
    std::wstring text(static_cast<std::size_t>(str.num - 1), L'\0');
    if (!g.refl->Mem().Read(str.data, text.data(), text.size() * sizeof(wchar_t)) || text.find(L'\0') != std::wstring::npos)
        return std::nullopt;
    return text;
}

// One of the markers: its clip's path, where the game put its point on the
// stage, and the place of the actor it marks if it marks one.
struct Marker {
    std::wstring clip;
    double at[2] = {0, 0};
    std::optional<Vec3> anchor;
};

// The markers the array at `ret.markers` holds, read from `root`, or empty
// with `why`. A marker whose clip has no path yet is left out.
std::vector<Marker> ReadMarkers(const profile::Reticle& ret, std::uintptr_t root, std::string& why) {
    const ue::Path on = ue3::Holder(*ret.markers);
    std::uintptr_t holder = root;
    if (!on.segments.empty()) {
        const auto v = g.paths->Read(on, root, why);
        if (!v) return {};
        holder = v->kind == ue::Value::Kind::Object ? v->object : 0;
    }
    if (!holder) {
        why = (on.segments.empty() ? on.root : on.text) + " is null";
        return {};
    }
    const std::string& name = ret.markers->segments.back().names[0];
    const auto array = g.refl->FindProperty(g.refl->Class(holder), name);
    const std::uintptr_t inner = array && array->type == "ArrayProperty" ? g.refl->Extra(*array) : 0;
    if (!inner || g.refl->ClassName(inner) != "ObjectProperty") {
        why = g.refl->ClassName(holder) + " has no array of objects " + name;
        return {};
    }
    const cameraunlock::memory::Memory& mem = g.refl->Mem();
    const std::uintptr_t at = holder + static_cast<std::uintptr_t>(array->offset);
    const std::uintptr_t data = mem.Ptr(at);
    const std::int32_t count = mem.Or0<std::int32_t>(at + sizeof(std::uintptr_t));
    // The reticle handler keeps one a marked thing in view; more than a few
    // dozen is no array of markers.
    constexpr std::int32_t kMaxMarkers = 64;
    if (count < 0 || count > kMaxMarkers || (count > 0 && !data)) {
        why = ret.markers->text + " holds " + std::to_string(count) + " elements";
        return {};
    }
    std::vector<Marker> out;
    for (std::int32_t i = 0; i < count; ++i) {
        const std::uintptr_t o = mem.Ptr(data + static_cast<std::uintptr_t>(i) * sizeof(std::uintptr_t));
        if (!o) continue;
        const std::uintptr_t cls = g.refl->Class(o);
        const auto clip = g.refl->FindProperty(cls, ret.markerFields[0]);
        const auto place = g.refl->FindProperty(cls, ret.markerFields[1]);
        const auto target = g.refl->FindProperty(cls, ret.markerFields[2]);
        if (!clip || clip->type != "StrProperty" || !place || place->type != "StructProperty" || place->elementSize != 8 ||
            !target || target->type != "ObjectProperty") {
            why = g.refl->ClassName(o) + " has no string " + ret.markerFields[0] + ", Vector2D " + ret.markerFields[1] +
                  " and object " + ret.markerFields[2];
            return {};
        }
        Marker m;
        const auto path = ReadFString(o + static_cast<std::uintptr_t>(clip->offset));
        float xy[2];
        if (!path || !mem.Get(o + static_cast<std::uintptr_t>(place->offset), xy) || !std::isfinite(xy[0]) ||
            !std::isfinite(xy[1]))
            continue;
        m.clip = *path;
        m.at[0] = xy[0];
        m.at[1] = xy[1];
        const std::uintptr_t actor = mem.Ptr(o + static_cast<std::uintptr_t>(target->offset));
        // An actor destroyed while the marker still points at it is no longer
        // at its own index in the object table.
        if (actor && g.refl->Object(mem.Or0<std::int32_t>(actor + g.refl->Offsets().objectIndex)) == actor) {
            const auto location = g.refl->FindProperty(g.refl->Class(actor), "Location");
            float v[3];
            if (location && location->type == "StructProperty" && location->elementSize == 12 &&
                mem.Get(actor + static_cast<std::uintptr_t>(location->offset), v) && std::isfinite(v[0]) &&
                std::isfinite(v[1]) && std::isfinite(v[2]))
                m.anchor = Vec3{v[0], v[1], v[2]};
        }
        out.push_back(std::move(m));
    }
    return out;
}

// Every marker's clip put back in `movie`, when that is the movie they were
// moved in, and forgotten.
void ReturnMarkers(MarkerClips& mc, const ScriptCall& set, std::uintptr_t movie) {
    if (movie == mc.movie)
        for (auto& [path, s] : mc.clips) ReturnClip(s, set, movie, path);
    mc.clips.clear();
}

// Each marker's clip moved onto the drawn view, on a stage laid over the
// screen as `frame` says; `root` is what ret.markers is read from.
void PlaceMarkers(MarkerClips& mc, const profile::Reticle& ret, std::uintptr_t root, const ScriptCall& get,
                  const ScriptCall& set, std::uintptr_t movie, const ue3reticle::StageFrame& frame, const Vec3& cleanEye,
                  const Rot& clean, const Vec3& drawnEye, const Rot& drawn) {
    if (movie != mc.movie) {
        mc.movie = movie;
        mc.clips.clear();
    }
    // With no head pose every clip goes back and none is read.
    if (clean.pitch == drawn.pitch && clean.yaw == drawn.yaw && clean.roll == drawn.roll && cleanEye.x == drawnEye.x &&
        cleanEye.y == drawnEye.y && cleanEye.z == drawnEye.z) {
        ReturnMarkers(mc, set, movie);
        return;
    }
    std::string why;
    const std::vector<Marker> markers = ReadMarkers(ret, root, why);
    if (!why.empty()) {
        // Normal outside play (no HUD yet), so said once a reason.
        if (mc.failed != why) log::Line("markers: the game's markers are not moved: %s", why.c_str());
        mc.failed = why;
        ReturnMarkers(mc, set, movie);
        return;
    }
    if (!mc.failed.empty()) log::Line("markers: the game's markers read again");
    mc.failed.clear();
    // Said when markers come and go, not at each count in a fight.
    if (mc.reported == static_cast<std::size_t>(-1) || (markers.empty() != (mc.reported == 0))) {
        mc.reported = markers.size();
        log::Line("markers: %zu markers in %s", markers.size(), ret.markers->text.c_str());
    }
    std::map<std::wstring, StageClip> kept;
    const std::uint64_t now = GetTickCount64();
    bool sampled = false;
    for (const Marker& m : markers) {
        // Two markers naming one clip would each move it from where the other
        // put it, so the first has it.
        if (kept.contains(m.clip)) continue;
        // Beside or behind the drawn view there is no honest place on screen,
        // so off it.
        const ue3reticle::Ndc to =
            ue3reticle::Reproject(cleanEye, clean, drawnEye, drawn, ue3reticle::NdcOfStage(frame, m.at[0], m.at[1]),
                                  m.anchor, g_tanH, g_tanV)
                .value_or(ue3reticle::Ndc{kOffScreen, -kOffScreen});
        double x = 0, y = 0;
        ue3reticle::StageOfNdc(frame, to, x, y);
        const double shift[2] = {x - m.at[0], y - m.at[1]};
        StageClip s{};
        if (const auto found = mc.clips.find(m.clip); found != mc.clips.end()) {
            s = found->second;
            mc.clips.erase(found);
        }
        if (!ShiftClip(s, get, set, movie, m.clip, shift)) continue;
        if (!sampled && (mc.sampleMs == 0 || kRepeatSamples) && now - mc.sampleMs >= 2000) {
            sampled = true;
            mc.sampleMs = now;
            log::Line("markers: %ls at %.1f/%.1f, put %.1f/%.1f off the game's %.1f/%.1f (its point %.1f/%.1f)%s",
                      m.clip.c_str(), s.last[0], s.last[1], shift[0], shift[1], s.base[0], s.base[1], m.at[0], m.at[1],
                      m.anchor ? "" : " (it marks no actor, so it is taken as far off)");
        }
        kept.emplace(m.clip, s);
    }
    // A clip no marker names this frame goes back where the game put it.
    ReturnMarkers(mc, set, movie);
    mc.clips = std::move(kept);
}

void LogWithAndMarkers(const profile::Reticle& ret) {
    std::string with;
    for (const std::string& clip : ret.with) with += (with.empty() ? "" : ", ") + clip;
    if (!with.empty()) log::Line("crosshair: %s moved by the crosshair's offset from where the game puts them", with.c_str());
    if (ret.markers)
        log::Line("markers: the clips of the markers in %s (%s, at %s, marking %s) moved from the clean view onto the "
                  "drawn one each drawn frame",
                  ret.markers->text.c_str(), ret.markerFields[0].c_str(), ret.markerFields[1].c_str(),
                  ret.markerFields[2].c_str());
}

// The script functions, from the first crosshair's class and its player's.
bool ResolveScriptCalls(ScriptCrosshairs& c, const ScriptCrosshair& w) {
    if (c.set) return true;
    if (c.unresolvedLogged) return false;
    std::string why;
    const std::uintptr_t cls = g.refl->Class(w.object), playerCls = g.refl->Class(w.player);
    auto set = ResolveScript(cls, "SetPosition", {"X", "Y"}, why);
    auto get = set ? ResolveScript(cls, "GetPosition", {"X", "Y", "ReturnValue"}, why) : std::nullopt;
    auto object = get ? ResolveScript(cls, "GetObject", {"Member", "ReturnValue"}, why) : std::nullopt;
    // UE3's GFxObject reads a number with GetFloat; Colonial Marines' GFxValue with GetNumber.
    std::string numberName = "GetFloat";
    std::string unused;
    if (object && !g.refl->FindCallable(cls, numberName, unused)) numberName = "GetNumber";
    auto number = object ? ResolveScript(cls, numberName, {"Member", "ReturnValue"}, why) : std::nullopt;
    auto variable = number ? ResolveScript(playerCls, "GetVariableNumber", {"Path", "ReturnValue"}, why) : std::nullopt;
    if (get && !get->mask) why = "GetPosition's ReturnValue is not a one-bit bool";
    // Only an ActionScript 3 movie needs it, so its absence is not a failure.
    std::string frameWhy;
    auto frame = ResolveScript(playerCls, "GetVisibleFrameRect", {"x0", "y0", "x1", "y1"}, frameWhy);
    if (frame)
        for (std::size_t i = 0; i < frame->params.size(); ++i)
            if (frame->params[i].type != "FloatProperty") {
                frameWhy = "GetVisibleFrameRect's parameter " + std::to_string(i) + " is a " + frame->params[i].type +
                           ", not a float";
                frame.reset();
                break;
            }
    if (!variable || !get->mask) {
        c.unresolvedLogged = true;
        log::Line("crosshair: %s's script cannot move it (%s), so the crosshair stays where the game draws it",
                  g.refl->Name(w.object).c_str(), why.c_str());
        return false;
    }
    if (!c.with.paths.empty() || g.profile.reticle->markers) {
        std::string setWhy;
        auto setVariable = ResolveScript(playerCls, "SetVariableNumber", {"Path", "F"}, setWhy);
        if (setVariable && (setVariable->params[0].type != "StrProperty" || setVariable->params[1].type != "FloatProperty"))
            setWhy = g.refl->ClassName(w.player) + "'s SetVariableNumber does not take a string and a float";
        if (setWhy.empty()) c.setVariable = std::move(setVariable);
        else
            log::Line("crosshair: %s has no SetVariableNumber to move clips with (%s), so [reticle] with and markers "
                      "stay where the game draws them",
                      g.refl->ClassName(w.player).c_str(), setWhy.c_str());
    }
    c.set = std::move(set);
    c.get = std::move(get);
    c.object = std::move(object);
    c.number = std::move(number);
    c.variable = std::move(variable);
    c.frame = std::move(frame);
    log::Line("crosshair: moved through %s's script SetPosition and GetPosition, its ancestors' scales through "
              "GetObject and %s, the stage through %s's GetVariableNumber%s%s",
              g.refl->ClassName(w.object).c_str(), numberName.c_str(), g.refl->ClassName(w.player).c_str(),
              c.frame ? " or GetVisibleFrameRect" : "; it has no GetVisibleFrameRect for an ActionScript 3 movie: ",
              c.frame ? "" : frameWhy.c_str());
    return true;
}

// The crosshair's ancestors' scales and the stage, read again every two seconds.
bool MeasureScript(ScriptCrosshairs& c, ScriptCrosshair& w, std::uint64_t now) {
    if (w.measuredMs && now - w.measuredMs < 2000) return w.scaleX > 0;
    w.measuredMs = now;
    double sx = 1, sy = 1;
    int depth = 0;
    bool unread = false;
    std::string chain;
    // ActionScript 2 keeps a clip's parent in _parent and its scale in
    // _xscale, in percent; ActionScript 3 in parent and scaleX, a fraction,
    // and answers nothing for _parent.
    std::uintptr_t first = CallObject(*c.object, w.object, L"_parent");
    const bool as3 = !first;
    if (as3) first = CallObject(*c.object, w.object, L"parent");
    const wchar_t* const up = as3 ? L"parent" : L"_parent";
    const wchar_t* const across = as3 ? L"scaleX" : L"_xscale";
    const wchar_t* const down = as3 ? L"scaleY" : L"_yscale";
    const double whole = as3 ? 1.0 : 100.0;
    for (std::uintptr_t o = first; o && depth < 32; o = CallObject(*c.object, o, up)) {
        const std::optional<float> x = CallFloat(*c.number, o, across), y = CallFloat(*c.number, o, down);
        if (!x || !y) {
            unread = true;
            break;
        }
        // Past the root, GetObject("_parent") still hands back an object,
        // one with no display properties: both scales read 0. (A display
        // object really scaled to nothing hides the crosshair anyway.)
        if (*x == 0 && *y == 0) break;
        char one[48];
        std::snprintf(one, sizeof one, "%s%.2f/%.2f", chain.empty() ? "" : " ", *x, *y);
        chain += one;
        sx *= *x / whole;
        sy *= *y / whole;
        ++depth;
    }
    double width = -1, height = -1, left = 0, top = 0;
    if (!as3) {
        width = CallFloat(*c.variable, w.player, L"Stage.visibleRect.width").value_or(-1.0f);
        height = CallFloat(*c.variable, w.player, L"Stage.visibleRect.height").value_or(-1.0f);
        // Where the visible part starts on the stage: a noBorder stage of
        // another shape than the screen shows only part of itself, and Mass
        // Effect 3 places its markers over that part (the movie's visible
        // frame rectangle, read in its marker projection, MassEffect3.exe RVA
        // 0xbcdd70).
        if (g.profile.reticle->markers) {
            const auto x = CallFloat(*c.variable, w.player, L"Stage.visibleRect.x");
            const auto y = CallFloat(*c.variable, w.player, L"Stage.visibleRect.y");
            if (x && y) {
                left = *x;
                top = *y;
            } else {
                width = height = -1;
            }
        }
    } else if (c.frame && !CallFrameRect(*c.frame, w.player, left, top, width, height)) {
        width = height = -1;
    }
    const bool ok = !unread && depth > 0 && depth < 32 && sx > 1e-3 && sy > 1e-3 && width > 0 && height > 0 &&
                    std::isfinite(width) && std::isfinite(height);
    const double newW = ok ? width : 0, newH = ok ? height : 0, newL = ok ? left : 0, newT = ok ? top : 0;
    const bool changed = (ok ? sx : 0) != w.scaleX || (ok ? sy : 0) != w.scaleY || newW != w.stageW || newH != w.stageH ||
                         newL != w.stageLeft || newT != w.stageTop;
    w.stageLeft = newL;
    w.stageTop = newT;
    w.scaleX = ok ? sx : 0;
    w.scaleY = ok ? sy : 0;
    w.stageW = newW;
    w.stageH = newH;
    if (changed || !w.measureLogged) {
        w.measureLogged = true;
        const char* script = as3 ? "ActionScript 3" : "ActionScript 2";
        if (ok)
            log::Line("crosshair: %s sits under %d ancestors scaling it %.4f by %.4f (%s), on a %.0f by %.0f stage "
                      "from %.0f %.0f (%s)",
                      g.refl->Name(w.object).c_str(), depth, sx, sy, chain.c_str(), w.stageW, w.stageH, w.stageLeft,
                      w.stageTop, script);
        else
            log::Line("crosshair: %s's ancestors (%d read%s, scale %.4f by %.4f: %s) or its stage (%.0f by %.0f%s) did "
                      "not read back (%s), so it stays where the game draws it until they do",
                      g.refl->Name(w.object).c_str(), depth, unread ? ", then one unreadable" : "", sx, sy, chain.c_str(),
                      width, height, as3 && !c.frame ? ", and the movie player has no GetVisibleFrameRect" : "", script);
    }
    return ok;
}

// Scaleform state is reached only through a movie that is open: the
// crosshair's GFxMoviePlayer outer, by its pMovie. The movie player is the
// first outer holding a pMovie, whatever its class is called (Colonial
// Marines' is TGGFxShell's PecanGFxShell). False when no outer holds one.
bool FindMoviePlayer(ScriptCrosshair& w) {
    for (std::uintptr_t out = g.refl->Outer(w.object); out && !w.player; out = g.refl->Outer(out)) {
        const auto movie = g.refl->FindProperty(g.refl->Class(out), "pMovie");
        if (!movie) continue;
        w.player = out;
        w.movieAt = movie->offset;
    }
    return w.player != 0;
}

// [reticle] object: the one crosshair the path reads, from the roots of the
// view point taken for this frame; none while it reads null (no HUD yet, a
// load). A crosshair the path stops reading is put back where the game left
// it while it is still an object, as the game does not place it again itself
// (Thief), and a frame drawn without a view point of its own
// keeps the crosshair it has.
void ReadScriptObject(ScriptCrosshairs& c) {
    const auto alive = [](const ScriptCrosshair& w) {
        return g.refl->Object(w.index) == w.object && g.refl->Outer(w.object) != 0;
    };
    if (!c.fresh) {
        std::erase_if(c.live, [&](const ScriptCrosshair& w) { return !alive(w); });
        return;
    }
    c.fresh = false;
    std::string why;
    std::uintptr_t o = 0;
    if (const auto v = g.paths->Read(*c.path, RootOf(*c.path, c.roots), why)) {
        o = v->kind == ue::Value::Kind::Object ? v->object : 0;
        if (!o) why = c.path->text + (v->kind == ue::Value::Kind::Object ? " is null" : " is not an object");
    }
    if (o && !g.refl->IsA(o, "GFxObject")) {
        why = c.path->text + " is a " + g.refl->ClassName(o) + ", not a GFxObject";
        o = 0;
    }
    ScriptCrosshair w{o, o ? g.refl->Mem().Or0<std::int32_t>(o + g.refl->Offsets().objectIndex) : -1};
    if (o && !alive(w)) {
        why = g.refl->Name(o) + " is not at its own index in the object table";
        o = w.object = 0;
    }
    const bool same = !c.live.empty() && c.live.front().object == o && c.live.front().index == w.index;
    if (!same && !c.live.empty()) {
        const ScriptCrosshair& old = c.live.front();
        if (old.placed && alive(old) && g.refl->Mem().Ptr(old.player + static_cast<std::uintptr_t>(old.movieAt))) {
            SetScriptPosition(c, old.object, old.cleanX, old.cleanY);
            log::Line("crosshair: %s is put back at %.2f %.2f, where the game left it", g.refl->Name(old.object).c_str(),
                      old.cleanX, old.cleanY);
        }
        c.live.clear();
    }
    if (o && !same) {
        if (FindMoviePlayer(w)) {
            c.live.assign(1, w);
            log::Line("crosshair: %s reads %s, in the movie player %s", c.path->text.c_str(), g.refl->Name(o).c_str(),
                      g.refl->Name(w.player).c_str());
        } else {
            why = g.refl->Name(o) + " is held by no movie player (an outer with a pMovie)";
        }
    }
    if (why != c.pathWhy && !why.empty()) log::Line("crosshair: the crosshair is not moved while %s", why.c_str());
    c.pathWhy = why;
}

void SweepScript(ScriptCrosshairs& c) {
    const std::int32_t count = g.refl->ObjectCount();
    if (c.sweepNext >= count) {
        c.sweepNext = 0;
        c.classMatches.clear();
    }
    const std::int32_t end = std::min(count, c.sweepNext + kScriptSweepPerFrame);
    for (std::int32_t i = c.sweepNext; i < end; ++i) {
        const std::uintptr_t o = g.refl->Object(i);
        if (!o) continue;
        const std::uintptr_t cls = g.refl->Class(o);
        auto known = c.classMatches.find(cls);
        if (known == c.classMatches.end()) known = c.classMatches.emplace(cls, ClassMatches(o, c.classes)).first;
        if (!known->second || g.refl->Name(o).rfind("Default__", 0) == 0) continue;
        bool listed = false;
        for (const ScriptCrosshair& w : c.live) listed = listed || w.object == o;
        if (listed) continue;
        ScriptCrosshair w{o, i};
        if (!FindMoviePlayer(w)) {
            if (c.unplayable.insert(o).second)
                log::Line("crosshair: %s is held by no movie player (an outer with a pMovie), so it is never moved",
                          g.refl->Name(o).c_str());
            continue;
        }
        c.live.push_back(w);
    }
    c.sweepNext = end;
    std::erase_if(c.live, [](const ScriptCrosshair& w) {
        return g.refl->Object(w.index) != w.object || g.refl->Outer(w.object) == 0;
    });
    if (c.live.size() != c.reported) {
        c.reported = c.live.size();
        log::Line("crosshair: %zu live objects of the [reticle] classes", c.live.size());
    }
}

void PlaceScriptCrosshairs(ScriptCrosshairs& c) {
    if (c.path) ReadScriptObject(c);
    else SweepScript(c);
    std::optional<double> distance;
    bool behind = false;
    const std::optional<ue3reticle::Ndc> aim = AimOnDrawn(c.distance, distance, behind);
    // The movie covers the whole back buffer, bars and all.
    const ::cameraunlock::rendering::DrawnPicture* const picture = aim ? PictureRead() : nullptr;
    const std::uint64_t now = GetTickCount64();
    // The movie the crosshair was placed in this frame, the stage it measured,
    // and the crosshair's offset on it in stage units, for [reticle] with and
    // markers.
    const ScriptCrosshair* placedIn = nullptr;
    double stageShift[2] = {0, 0};
    for (ScriptCrosshair& w : c.live) {
        float x = 0, y = 0;
        if (!g.refl->Mem().Ptr(w.player + static_cast<std::uintptr_t>(w.movieAt)) || !ResolveScriptCalls(c, w) ||
            !GetScriptPosition(c, w.object, x, y)) {
            w.placed = false;
            continue;
        }
        if (!placedIn) placedIn = &w;
        // Where the game left it: a place other than the one last set is the
        // game's own, and the move is made from it.
        if (!w.placed || x != w.lastX || y != w.lastY) {
            if (w.placed && !w.gameMoveLogged) {
                w.gameMoveLogged = true;
                log::Line("crosshair: the game put %s at %.2f %.2f, which the head's move is now made from (said once)",
                          g.refl->Name(w.object).c_str(), x, y);
            }
            w.cleanX = x;
            w.cleanY = y;
        }
        float toX = w.cleanX, toY = w.cleanY;
        if (aim && picture && MeasureScript(c, w, now)) {
            // The off-screen mark for an aim behind the view stays off screen
            // without the lens: no stage point need show there.
            const std::optional<ue3reticle::Ndc> stage =
                ue3reticle::StageShift(*aim, *picture, w.stageW, w.stageH, behind ? std::nullopt : c.lens,
                                       c.fitted ? std::optional(g_tanH / g_tanV) : std::nullopt);
            if (stage) {
                toX = w.cleanX + static_cast<float>(stage->x / w.scaleX);
                toY = w.cleanY + static_cast<float>(stage->y / w.scaleY);
                if (placedIn == &w) {
                    stageShift[0] = stage->x;
                    stageShift[1] = stage->y;
                }
            } else if (!c.lensLogged) {
                c.lensLogged = true;
                log::Line("crosshair: the lens has no stage point for %.4f %.4f, so the crosshair is put back where the "
                          "game draws it while that lasts (said once)", aim->x, -aim->y);
            }
        }
        if (toX != x || toY != y) {
            SetScriptPosition(c, w.object, toX, toY);
            if (!GetScriptPosition(c, w.object, w.lastX, w.lastY)) {
                w.placed = false;
                continue;
            }
        } else {
            w.lastX = x;
            w.lastY = y;
        }
        w.placed = w.lastX != w.cleanX || w.lastY != w.cleanY;
    }
    if (c.setVariable && c.clipsIn.player && (!placedIn || placedIn->player != c.clipsIn.player)) {
        // No crosshair read this frame, or one read in another movie: the
        // clips go back in the movie they were moved in while it is still open.
        const ScriptCrosshair& was = c.clipsIn;
        if (g.refl->Object(g.refl->Mem().Or0<std::int32_t>(was.player + g.refl->Offsets().objectIndex)) == was.player &&
            g.refl->Mem().Ptr(was.player + static_cast<std::uintptr_t>(was.movieAt))) {
            ReturnWithClips(c.with, *c.setVariable, was.player);
            ReturnMarkers(c.markers, *c.setVariable, was.player);
        }
        c.with.movie = c.markers.movie = 0;
        c.clipsIn = {};
    }
    if (placedIn && c.setVariable) {
        const ScriptCrosshair& w = *placedIn;
        c.clipsIn = w;
        ShiftWithClips(c.with, *c.variable, *c.setVariable, w.player, stageShift);
        if (g.profile.reticle->markers) {
            // Without the aim on the drawn view (no pose, or the lean's line
            // check unanswered) the markers go back where the game puts them.
            const bool drawn = aim && picture && w.scaleX > 0;
            const ue3reticle::StageFrame stage{{w.stageLeft + w.stageW / 2, w.stageTop + w.stageH / 2},
                                               {w.stageW / 2, w.stageH / 2}};
            const ue3reticle::StageFrame frame = picture ? ue3reticle::PictureOnStage(stage, *picture) : stage;
            PlaceMarkers(c.markers, *g.profile.reticle, w.player, *c.variable, *c.setVariable, w.player, frame,
                         g_drawn.cleanEye, g_drawn.clean, drawn ? g_drawn.eye : g_drawn.cleanEye,
                         drawn ? g_drawn.view : g_drawn.clean);
        }
    }
    if (aim && (c.lastSampleMs == 0 || kRepeatSamples) && now - c.lastSampleMs >= 2000 && !c.live.empty()) {
        c.lastSampleMs = now;
        const ScriptCrosshair& w = c.live.front();
        const std::string meets = distance ? std::to_string(static_cast<int>(*distance)) + " units out" : "nothing in reach";
        log::Line("crosshair: view yaw %+.2f pitch %+.2f roll %+.2f off the aim, eye %.1f %.1f %.1f off; the aim meets "
                  "%s; ndc %s%.4f %.4f; tan %.4f %.4f; %s at %.2f %.2f from %.2f %.2f",
                  g_drawn.view.yaw - g_drawn.clean.yaw, g_drawn.view.pitch - g_drawn.clean.pitch,
                  g_drawn.view.roll - g_drawn.clean.roll, g_drawn.eye.x - g_drawn.cleanEye.x,
                  g_drawn.eye.y - g_drawn.cleanEye.y, g_drawn.eye.z - g_drawn.cleanEye.z, meets.c_str(),
                  behind ? "(behind) " : "", aim->x, aim->y, g_tanH, g_tanV, g.refl->Name(w.object).c_str(), w.lastX,
                  w.lastY, w.cleanX, w.cleanY);
    }
}

// [reticle] gfx_movie: a Scaleform clip moved through its movie's script by
// its ActionScript path, once each view is drawn and outside any event (Mass
// Effect 2's reticle, mass-effect-legendary-edition-headtracking
// src/reticle.cpp:56-228). It is moved from where it rests, read back once a
// clip, by the aim's offset from the middle of the game window in pixels
// times the stage's units per pixel the game keeps. Game thread.
struct GfxClipCrosshair {
    std::uintptr_t controller = 0;  // whose frame the CalcSceneView now returning drew; 0 when none
    std::uintptr_t movie = 0;       // the movie the clip below rests in; 0 until one is read
    std::wstring clip;
    double base[2] = {0, 0}, last[2] = {0, 0};
    std::uintptr_t callsClass = 0;  // the movie class `set` and `get` were found on
    std::optional<ScriptCall> set, get;
    std::uintptr_t unresolvedClass = 0;  // a movie class found without them, not searched again
    std::string unresolvedWhy;
    HWND window = nullptr;
    std::uint64_t windowSoughtMs = 0;
    std::string failed;  // the last reason it did not move, said once a reason
    bool movedLogged = false;
    std::uint64_t sampleMs = 0;
    WithClips with;
    MarkerClips markers;
};
std::optional<GfxClipCrosshair> g_gfxClip;

bool NoteGfxClip(std::uintptr_t controller) {
    if (!g_gfxClip) return false;
    g_gfxClip->controller = controller;
    return true;
}

// The ActionScript path the string property at `path` holds, element
// `gfxClipIndex` of it where the profile names one, or empty with `why`.
std::wstring GfxClipPath(const profile::Reticle& ret, const Roots& roots, std::string& why) {
    const ue::Path on = ue3::Holder(*ret.gfxClip);
    std::uintptr_t holder = RootOf(on, roots);
    if (!on.segments.empty()) {
        const auto v = g.paths->Read(on, holder, why);
        if (!v) return {};
        holder = v->kind == ue::Value::Kind::Object ? v->object : 0;
    }
    if (!holder) {
        why = on.text + " is null";
        return {};
    }
    const std::string& name = ret.gfxClip->segments.back().names[0];
    const auto p = g.refl->FindProperty(g.refl->Class(holder), name);
    if (!p || p->type != "StrProperty" || p->elementSize != static_cast<std::int32_t>(sizeof(ScriptString))) {
        why = g.refl->ClassName(holder) + " has no string property " + name;
        return {};
    }
    std::int64_t index = 0;
    if (ret.gfxClipIndex) {
        const auto v = g.paths->Read(*ret.gfxClipIndex, RootOf(*ret.gfxClipIndex, roots), why);
        if (!v) return {};
        if (v->kind != ue::Value::Kind::Int) {
            why = ret.gfxClipIndex->text + " reads " + v->ToString() + ", not a whole number";
            return {};
        }
        index = v->i;
    }
    if (index < 0 || index >= p->arrayDim) {
        why = ret.gfxClip->text + " has " + std::to_string(p->arrayDim) + " strings, and the clip is number " +
              std::to_string(index);
        return {};
    }
    struct {
        std::uintptr_t data;
        std::int32_t num, max;
    } str{};
    const std::uintptr_t at = holder + static_cast<std::uintptr_t>(p->offset + index * p->elementSize);
    if (!g.refl->Mem().Get(at, str)) {
        why = ret.gfxClip->text + " does not read";
        return {};
    }
    // The count takes in the terminator, so 1 is the empty string.
    if (!str.data || str.num <= 1 || str.num > 512) {
        why = ret.gfxClip->text + "[" + std::to_string(index) + "] holds no path";
        return {};
    }
    std::wstring text(static_cast<std::size_t>(str.num - 1), L'\0');
    if (!g.refl->Mem().Read(str.data, text.data(), text.size() * sizeof(wchar_t)) ||
        text.find(L'\0') != std::wstring::npos) {
        why = ret.gfxClip->text + "[" + std::to_string(index) + "] does not read as text";
        return {};
    }
    return text;
}

// The movie's SetVariableNumber(Path, F) and GetVariableNumber(Path), found
// again when the movie's class changes; empty with `why`.
bool ResolveGfxClipCalls(GfxClipCrosshair& e, std::uintptr_t movie, std::string& why) {
    const std::uintptr_t cls = g.refl->Class(movie);
    if (e.set && e.callsClass == cls) return true;
    if (cls == e.unresolvedClass) {
        why = e.unresolvedWhy;
        return false;
    }
    e.set.reset();
    e.get.reset();
    auto set = ResolveScript(cls, "SetVariableNumber", {"Path", "F"}, why);
    auto get = set ? ResolveScript(cls, "GetVariableNumber", {"Path", "ReturnValue"}, why) : std::nullopt;
    if (get && (set->params[0].type != "StrProperty" || get->params[0].type != "StrProperty" ||
                set->params[1].type != "FloatProperty" || get->params[1].type != "FloatProperty"))
        why = g.refl->ClassName(movie) + "'s SetVariableNumber and GetVariableNumber do not take a string and a float";
    if (!why.empty()) {
        e.unresolvedClass = cls;
        e.unresolvedWhy = why;
        return false;
    }
    e.set = std::move(set);
    e.get = std::move(get);
    e.callsClass = cls;
    log::Line("crosshair: moved through %s's script SetVariableNumber, its resting place read through "
              "GetVariableNumber", g.refl->ClassName(movie).c_str());
    return true;
}

void MoveGfxClip(GfxClipCrosshair& e, double x, double y) {
    SetMovieNumber(*e.set, e.movie, e.clip + L"._x", x);
    SetMovieNumber(*e.set, e.movie, e.clip + L"._y", y);
    e.last[0] = x;
    e.last[1] = y;
}

// Right after the view is drawn: the clip goes where the clean aim lands in
// the drawn view, and back where it rests once the two views are one (the
// pose held off, or no tracker).
void PlaceGfxClip(GfxClipCrosshair& e) {
    const std::uintptr_t controller = std::exchange(e.controller, 0);
    const auto f = std::find_if(g_frames.begin(), g_frames.end(), [&](const Frame& fr) { return fr.controller == controller; });
    if (!controller || f == g_frames.end()) return;
    if (!(g_tanH > 0)) {
        ReportOnce(g_reticle->fieldReported, "no frame's projection has been read yet, so the crosshair stays where the game draws it");
        return;
    }
    const profile::Reticle& ret = *g.profile.reticle;
    std::string why;
    std::uintptr_t movie = 0;
    if (const auto v = g.paths->Read(*ret.gfxMovie, RootOf(*ret.gfxMovie, f->roots), why)) {
        movie = v->kind == ue::Value::Kind::Object ? v->object : 0;
        if (!movie) why = ret.gfxMovie->text + " is null";
    }
    const std::wstring clip = why.empty() ? GfxClipPath(ret, f->roots, why) : std::wstring{};
    double scale[2] = {0, 0};
    if (why.empty()) why = ReadPair(ret.gfxScale, f->roots, scale);
    if (why.empty() && !(scale[0] > 0 && scale[1] > 0))
        why = "the stage's units per pixel read " + std::to_string(scale[0]) + " by " + std::to_string(scale[1]);
    RECT client{};
    if (why.empty()) {
        // Looked for at most once a second: the search walks every window.
        if ((!e.window || !IsWindow(e.window)) && GetTickCount64() - e.windowSoughtMs >= 1000) {
            e.windowSoughtMs = GetTickCount64();
            e.window = cameraunlock::os::FindGameWindow();
        }
        if (!e.window || !GetClientRect(e.window, &client) || client.right <= 0 || client.bottom <= 0)
            why = "the game window's size does not read";
    }
    if (why.empty() && (movie != e.movie || clip != e.clip)) {
        // A clip given up in a movie still open goes back where it rested;
        // a movie closed is not called again.
        if (movie == e.movie && e.movie) {
            if (e.last[0] != e.base[0] || e.last[1] != e.base[1]) MoveGfxClip(e, e.base[0], e.base[1]);
            ReturnWithClips(e.with, *e.set, movie);
            ReturnMarkers(e.markers, *e.set, movie);
        }
        e.movie = 0;
        if (ResolveGfxClipCalls(e, movie, why)) {
            const auto x = CallFloat(*e.get, movie, (clip + L"._x").c_str());
            const auto y = CallFloat(*e.get, movie, (clip + L"._y").c_str());
            // Scaleform answers 0 for a path with no clip behind it yet (a
            // movie still loading), which is no place the crosshair rests.
            if (x && y && (*x != 0 || *y != 0)) {
                e.movie = movie;
                e.clip = clip;
                e.base[0] = e.last[0] = *x;
                e.base[1] = e.last[1] = *y;
                log::Line("crosshair: the clip %ls rests at %.1f/%.1f", clip.c_str(), *x, *y);
            } else {
                why = "the clip's place does not read back yet";
            }
        }
    }
    if (!why.empty()) {
        // Normal outside play (no HUD yet), so said once a reason.
        if (e.failed != why) log::Line("crosshair: the Scaleform crosshair does not move: %s", why.c_str());
        e.failed = why;
        // What was moved with it goes back while its movie is open.
        if (movie && movie == e.movie) {
            ReturnWithClips(e.with, *e.set, movie);
            ReturnMarkers(e.markers, *e.set, movie);
        }
        return;
    }
    if (!e.failed.empty()) log::Line("crosshair: the Scaleform crosshair reads again");
    e.failed.clear();
    const double w = client.right, h = client.bottom;
    double x = w / 2, y = h / 2;
    const bool one = f->drawn.pitch == f->clean.pitch && f->drawn.yaw == f->clean.yaw && f->drawn.roll == f->clean.roll &&
                     f->drawnEye.x == f->cleanEye.x && f->drawnEye.y == f->cleanEye.y && f->drawnEye.z == f->cleanEye.z;
    // The window's pixels span the whole back buffer, bars and all.
    // Unread, the pose is held (AfterDraw), and the clip goes back home with it.
    const ::cameraunlock::rendering::DrawnPicture* const picture = one ? nullptr : PictureRead();
    if (!one && picture && !Place(*f, ret, *picture, ue3reticle::CanvasSpace(w, h), x, y)) {
        ReportOnce(g_reticle->traceReported,
                   "the aim line could not be traced while the view leans (no world, no actor to leave out, or a "
                   "hit off the line), so the crosshair is hidden on those frames");
        x = (kOffScreen + 1) * w / 2;
        y = (kOffScreen + 1) * h / 2;
    }
    double to[2];
    ue3reticle::StageOf(e.base, x, y, w, h, scale, to);
    const double shift[2] = {to[0] - e.base[0], to[1] - e.base[1]};
    ShiftWithClips(e.with, *e.get, *e.set, e.movie, shift);
    if (ret.markers) {
        // The crosshair rests at the window's middle, and the window is the
        // whole back buffer, of which the markers' points lie on the picture.
        const ue3reticle::StageFrame window{{e.base[0], e.base[1]}, {w / 2 * scale[0], h / 2 * scale[1]}};
        const ::cameraunlock::rendering::DrawnPicture* const drawn = picture ? picture : PictureRead();
        const ue3reticle::StageFrame frame = drawn ? ue3reticle::PictureOnStage(window, *drawn) : window;
        PlaceMarkers(e.markers, ret, RootOf(*ret.markers, f->roots), *e.get, *e.set, e.movie, frame, f->cleanEye,
                     f->clean, f->drawnEye, f->drawn);
    }
    // Under a quarter of a stage unit is well under a pixel, and every move
    // is two script calls on the game thread.
    if (std::fabs(to[0] - e.last[0]) < 0.25 && std::fabs(to[1] - e.last[1]) < 0.25) return;
    MoveGfxClip(e, to[0], to[1]);
    const std::uint64_t now = GetTickCount64();
    if (!e.movedLogged || (kRepeatSamples && now - e.sampleMs >= 2000)) {
        log::Line("crosshair: %ls %s %.1f/%.1f from %.1f/%.1f; %.0fx%.0f window at %.4f/%.4f stage units a pixel; "
                  "view yaw %+.2f pitch %+.2f roll %+.2f off the aim, eye %.1f %.1f %.1f off; tangents %.4f %.4f",
                  e.clip.c_str(), e.movedLogged ? "at" : "first moved to", to[0], to[1], e.base[0], e.base[1], w, h,
                  scale[0], scale[1], f->drawn.yaw - f->clean.yaw, f->drawn.pitch - f->clean.pitch,
                  f->drawn.roll - f->clean.roll, f->drawnEye.x - f->cleanEye.x, f->drawnEye.y - f->cleanEye.y,
                  f->drawnEye.z - f->cleanEye.z, g_tanH, g_tanV);
        e.movedLogged = true;
        e.sampleMs = now;
    }
}

// What the frame drawn into `view` was drawn from, for the canvas's DeProject.
void NoteSceneView(std::uintptr_t view) {
    if (!view) return;
    SceneViewFrame* slot = nullptr;
    for (SceneViewFrame& f : g_sceneViews)
        if (f.view == view) slot = &f;
    if (!slot) {
        slot = &g_sceneViews[g_sceneViewNext];
        g_sceneViewNext = (g_sceneViewNext + 1) % kSceneViewFrames;
    }
    *slot = {view, GetTickCount64(), g_drawn.valid && !g_drawn.inside, g_drawn.cleanEye, g_drawn.eye, g_drawn.clean, g_drawn.view, g_tanH, g_tanV};
}

// Canvas.DeProject: the ray the drawn view gives for a point of the screen,
// carried onto the clean view, so script that aims or picks along it does so
// from the game's own camera. Every other caller keeps the engine's answer.
void CarryDeproject(std::uintptr_t view, float* origin, float* direction) {
    const SceneViewFrame* frame = nullptr;
    const std::uint64_t now = GetTickCount64();
    for (const SceneViewFrame& f : g_sceneViews)
        if (f.view == view && now - f.ms <= kSceneViewFreshMs) frame = &f;
    if (!frame) {
        if (!g_deprojectUnknownLogged) {
            g_deprojectUnknownLogged = true;
            log::Line("aim: Canvas.DeProject ran on a view no frame was drawn from in the last %llu ms, so its ray "
                      "is left as the engine gives it (logged the first time only)",
                      static_cast<unsigned long long>(kSceneViewFreshMs));
        }
        return;
    }
    if (!frame->posed) return;
    const ue3reticle::Ray drawnRay{{origin[0], origin[1], origin[2]}, {direction[0], direction[1], direction[2]}};
    const ue3reticle::Ray clean = ue3reticle::CleanRay(frame->eye, frame->drawn, frame->cleanEye, frame->clean, drawnRay);
    if (!std::isfinite(clean.origin.x) || !std::isfinite(clean.origin.y) || !std::isfinite(clean.origin.z) ||
        !std::isfinite(clean.direction.x) || !std::isfinite(clean.direction.y) || !std::isfinite(clean.direction.z)) {
        if (!g_deprojectBadLogged) {
            g_deprojectBadLogged = true;
            log::Line("aim: Canvas.DeProject's ray did not carry onto the clean view (not a number), so it is left as "
                      "the engine gives it (logged the first time only)");
        }
        return;
    }
    if (!g_deprojectCarriedLogged && (frame->drawn.yaw != frame->clean.yaw || frame->drawn.pitch != frame->clean.pitch)) {
        g_deprojectCarriedLogged = true;
        log::Line("aim: Canvas.DeProject's ray carried from the drawn view (yaw %+.2f, pitch %+.2f off the aim) onto "
                  "the clean view: direction %.3f %.3f %.3f became %.3f %.3f %.3f",
                  frame->drawn.yaw - frame->clean.yaw, frame->drawn.pitch - frame->clean.pitch, drawnRay.direction.x,
                  drawnRay.direction.y, drawnRay.direction.z, clean.direction.x, clean.direction.y, clean.direction.z);
    }
    origin[0] = static_cast<float>(clean.origin.x);
    origin[1] = static_cast<float>(clean.origin.y);
    origin[2] = static_cast<float>(clean.origin.z);
    direction[0] = static_cast<float>(clean.direction.x);
    direction[1] = static_cast<float>(clean.direction.y);
    direction[2] = static_cast<float>(clean.direction.z);
}

#if defined(_WIN64)
std::uintptr_t __fastcall DeprojectDetour(std::uintptr_t view, const float* screen, float* origin, float* direction) {
    const std::uintptr_t r = g_deprojectOriginal(view, screen, origin, direction);
#else
std::uintptr_t __fastcall DeprojectDetour(std::uintptr_t view, void* edx, const float* screen, float* origin,
                                          float* direction) {
    const std::uintptr_t r = g_deprojectOriginal(view, edx, screen, origin, direction);
#endif
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == g_deprojectReturn && origin && direction)
        CarryDeproject(view, origin, direction);
    return r;
}

// UCanvas::execDrawMaterialTile(FFrame&, RESULT_DECL).
#if defined(_WIN64)
using DrawTileFn = std::uintptr_t(__fastcall*)(std::uintptr_t canvas, std::uintptr_t frame, void* result);
#else
using DrawTileFn = std::uintptr_t(__fastcall*)(std::uintptr_t canvas, void* edx, std::uintptr_t frame, void* result);
#endif
DrawTileFn g_drawTileOriginal = nullptr;
std::optional<CanvasCrosshair> g_canvas;
bool g_tileMovedLogged = false, g_tileStaleLogged = false, g_tileMatched = false, g_tileUnmatchedLogged = false;
std::uint64_t g_tileFirstMs = 0;
std::uint64_t g_tileSampleMs = 0;

// How far to move a crosshair tile `canvas` is about to draw for the script
// function `frame` runs, in canvas pixels; nothing when it is not one to move.
std::optional<std::pair<float, float>> TileMove(std::uintptr_t canvas, std::uintptr_t frame) {
    const CanvasCrosshair& c = *g_canvas;
    const cameraunlock::memory::Memory& mem = g.refl->Mem();
    constexpr std::int32_t kPtr = static_cast<std::int32_t>(sizeof(std::uintptr_t));
    // FFrame: ... Node, Object, Code: the function running and its object.
    if (mem.Ptr(frame + static_cast<std::uintptr_t>(c.drawTile.frameCode - 2 * kPtr)) != c.function) {
        // Tiles drawn for a while and none by the function: a misread FFrame
        // offset or a game that draws its crosshair elsewhere. Said, not hidden.
        const std::uint64_t ms = GetTickCount64();
        if (!g_tileFirstMs) g_tileFirstMs = ms;
        if (!g_tileMatched && !g_tileUnmatchedLogged && ms - g_tileFirstMs > 20000) {
            g_tileUnmatchedLogged = true;
            log::Line("crosshair: tiles have been drawn for 20 s and none by %s (the FFrame's Node, +0x%x, never was "
                      "it), so the crosshair is not moved",
                      c.functionName.c_str(), static_cast<unsigned>(c.drawTile.frameCode - 2 * kPtr));
        }
        return std::nullopt;
    }
    g_tileMatched = true;
    const std::uintptr_t object = mem.Ptr(frame + static_cast<std::uintptr_t>(c.drawTile.frameCode - kPtr));
    const auto f = [&](std::int32_t at) { return mem.Or0<float>(canvas + static_cast<std::uintptr_t>(at)); };
    const float curX = f(c.curX), curY = f(c.curY), clipX = f(c.clipX), clipY = f(c.clipY);
    // A square tile centred on the canvas: where the game draws the crosshair
    // when it does not project the point itself.
    const float halfX = clipX / 2 - curX, halfY = clipY / 2 - curY;
    if (!(halfX > 0) || std::fabs(halfX - halfY) > 1.0f) return std::nullopt;
    const std::uintptr_t view = mem.Ptr(canvas + static_cast<std::uintptr_t>(c.sceneView));
    const SceneViewFrame* drawn = nullptr;
    const std::uint64_t now = GetTickCount64();
    for (const SceneViewFrame& s : g_sceneViews)
        if (s.view == view && now - s.ms <= kSceneViewFreshMs) drawn = &s;
    if (!drawn) {
        if (!g_tileStaleLogged) {
            g_tileStaleLogged = true;
            log::Line("crosshair: the canvas draws through a view no frame was drawn from in the last %llu ms, so the "
                      "crosshair stays where the game draws it then (logged the first time only)",
                      static_cast<unsigned long long>(kSceneViewFreshMs));
        }
        return std::nullopt;
    }
    if (!drawn->posed || !(drawn->tanH > 0) || !(drawn->tanV > 0)) return std::nullopt;
    float point[3]{};
    if (!object || !mem.Read(object + static_cast<std::uintptr_t>(c.point), point, sizeof(point))) return std::nullopt;
    // The game draws the tile centred because it aims down the middle of the
    // clean view; the point is only how far out that aim reaches (it is not
    // always on the centre ray: at times it lies well off it with the aim
    // unchanged). So the mark is the clean centre aim at the point's depth,
    // where the shot lands, put through the drawn view: nothing moves unposed.
    const Vec3 at{point[0] - drawn->cleanEye.x, point[1] - drawn->cleanEye.y, point[2] - drawn->cleanEye.z};
    const double depth = ue3reticle::Dot(at, ue3reticle::RotatorBasis(drawn->clean).forward);
    const std::optional<ue3reticle::Ndc> ndc =
        ue3reticle::ProjectAim(drawn->cleanEye, drawn->clean, drawn->eye, drawn->drawn,
                               depth > 0 ? std::optional<double>(depth) : std::nullopt, drawn->tanH, drawn->tanV);
    // Behind the view or beside it: off the canvas.
    const float dx = ndc ? static_cast<float>(ndc->x * clipX / 2) : 4 * clipX;
    const float dy = ndc ? static_cast<float>(-ndc->y * clipY / 2) : 4 * clipY;
    if (!g_tileMovedLogged || (kRepeatSamples && now - g_tileSampleMs >= 2000)) {
        log::Line("crosshair: %s tile moved %+.1f %+.1f px on a %.0fx%.0f canvas; view yaw %+.2f pitch %+.2f off the "
                  "aim, eye %.1f %.1f %.1f off, the point %.0f units out, %.0f down the aim",
                  c.functionName.c_str(), dx, dy, clipX, clipY, drawn->drawn.yaw - drawn->clean.yaw,
                  drawn->drawn.pitch - drawn->clean.pitch, drawn->eye.x - drawn->cleanEye.x,
                  drawn->eye.y - drawn->cleanEye.y, drawn->eye.z - drawn->cleanEye.z, std::sqrt(ue3reticle::Dot(at, at)), depth);
        g_tileMovedLogged = true;
        g_tileSampleMs = now;
    }
    return std::make_pair(dx, dy);
}

#if defined(_WIN64)
std::uintptr_t __fastcall DrawTileDetour(std::uintptr_t canvas, std::uintptr_t frame, void* result) {
    const auto original = [&] { return g_drawTileOriginal(canvas, frame, result); };
#else
std::uintptr_t __fastcall DrawTileDetour(std::uintptr_t canvas, void* edx, std::uintptr_t frame, void* result) {
    const auto original = [&] { return g_drawTileOriginal(canvas, edx, frame, result); };
#endif
    const std::optional<std::pair<float, float>> move = TileMove(canvas, frame);
    if (!move) return original();
    float* curX = reinterpret_cast<float*>(canvas + static_cast<std::uintptr_t>(g_canvas->curX));
    float* curY = reinterpret_cast<float*>(canvas + static_cast<std::uintptr_t>(g_canvas->curY));
    *curX += move->first;
    *curY += move->second;
    const std::uintptr_t r = original();
    *curX -= move->first;
    *curY -= move->second;
    return r;
}

// One view of the frame on screen or, in 3D, two. `calc` is the engine's own way to work one out.
template <class Calc>
void* CalcDrawn(std::uintptr_t player, void* family, void* viewport, void* location, void* rotation, const Calc& calc) {
    if (!g_stereo) return calc(location, rotation);
    return g_stereo->Draw(player, reinterpret_cast<std::uintptr_t>(family), reinterpret_cast<std::uintptr_t>(viewport), static_cast<float*>(location),
                          static_cast<std::int32_t*>(rotation), calc);
}

void AfterDraw(std::uintptr_t view, const std::optional<ue3wide::Asked>& wide) {
    if (ReadProjection(view) && wide) CheckWideView(*wide);
    NoteSceneView(view);
    if (g_viewPlayer == 0) {
        // These crosshairs lie on a HUD over the whole screen, so they are
        // placed through the picture's rectangle; the canvas ones are not.
        bool wholeScreen = g_scriptCrosshairs.has_value() || g_gfxClip.has_value();
#if !defined(_WIN64)
        wholeScreen = wholeScreen || g_crosshairs.has_value() || g_invokeReticle.has_value();
#endif
        ue3holds::PictureHold(wholeScreen, g_picture.has_value());
#if defined(_WIN64)
        ue3holds::StageOnViewHold(g_nativeReticle.has_value(), PictureRead());
#endif
#if !defined(_WIN64)
        if (g_crosshairs) PlaceCrosshairs(*g_crosshairs);
#endif
        if (g_scriptCrosshairs) PlaceScriptCrosshairs(*g_scriptCrosshairs);
        if (g_eased) PlaceEased(*g_eased);
        if (g_gfxClip) PlaceGfxClip(*g_gfxClip);
    }
    g_drawn.valid = false;
    g_viewPlayer = 0;
}

#if defined(_WIN64)
void* __fastcall CalcSceneViewDetour(std::uintptr_t player, void* family, void* outLocation, void* outRotation,
                                     void* viewport, void* drawer, void* extra1, void* extra2) {
    const bool drawing = drawer != nullptr;
    NoteCaller(reinterpret_cast<std::uintptr_t>(_ReturnAddress()), drawing, 4);
    void* view;
    std::optional<ue3wide::Asked> wide;
    {
        const ue3wide::Scope held = WideScope(player, g_inCalcSceneView);
        const InCalcSceneView in;
        wide = held.View();
        const ue3::DrawScope scope(drawing);
        const auto calc = [&](void* location, void* rotation) { return g_calcSceneViewOriginal(player, family, location, rotation, viewport, drawer, extra1, extra2); };
        view = drawing ? CalcDrawn(player, family, viewport, outLocation, outRotation, calc) : calc(outLocation, outRotation);
    }
    if (drawing) AfterDraw(reinterpret_cast<std::uintptr_t>(view), wide);
    return view;
}
#else
void* __fastcall CalcSceneViewDetour(std::uintptr_t player, void* edx, void* family, void* outLocation,
                                     void* outRotation, void* viewport, void* drawer) {
    const bool drawing = drawer != nullptr;
    NoteCaller(reinterpret_cast<std::uintptr_t>(_ReturnAddress()), drawing, 4);
    void* view;
    std::optional<ue3wide::Asked> wide;
    {
        const ue3wide::Scope held = WideScope(player, g_inCalcSceneView);
        const InCalcSceneView in;
        wide = held.View();
        const ue3::DrawScope scope(drawing);
        const auto calc = [&](void* location, void* rotation) { return g_calcSceneViewOriginal(player, edx, family, location, rotation, viewport, drawer); };
        view = drawing ? CalcDrawn(player, family, viewport, outLocation, outRotation, calc) : calc(outLocation, outRotation);
    }
    if (drawing) AfterDraw(reinterpret_cast<std::uintptr_t>(view), wide);
    return view;
}

void* __fastcall CalcSceneViewStereoDetour(std::uintptr_t player, void* edx, void* family, void* outLocation,
                                           void* outRotation, void* viewport, void* drawer, std::int32_t stereoPass) {
    const bool drawing = drawer != nullptr;
    NoteCaller(reinterpret_cast<std::uintptr_t>(_ReturnAddress()), drawing, 5);
    void* view;
    std::optional<ue3wide::Asked> wide;
    {
        const ue3wide::Scope held = WideScope(player, g_inCalcSceneView);
        const InCalcSceneView in;
        wide = held.View();
        const ue3::DrawScope scope(drawing);
        const auto calc = [&](void* location, void* rotation) {
            return g_calcSceneViewStereoOriginal(player, edx, family, location, rotation, viewport, drawer, stereoPass);
        };
        view = drawing ? CalcDrawn(player, family, viewport, outLocation, outRotation, calc) : calc(outLocation, outRotation);
    }
    if (drawing) AfterDraw(reinterpret_cast<std::uintptr_t>(view), wide);
    return view;
}

void* __fastcall CalcSceneViewNoDrawerDetour(std::uintptr_t player, void* edx, void* family, void* outLocation,
                                             void* outRotation, void* viewport) {
    const auto returnAddress = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const bool drawing = returnAddress == g_drawReturn;
    NoteCaller(returnAddress, drawing, 3);
    void* view;
    std::optional<ue3wide::Asked> wide;
    {
        const ue3wide::Scope held = WideScope(player, g_inCalcSceneView);
        const InCalcSceneView in;
        wide = held.View();
        const ue3::DrawScope scope(drawing);
        const auto calc = [&](void* location, void* rotation) { return g_calcSceneViewNoDrawerOriginal(player, edx, family, location, rotation, viewport); };
        view = drawing ? CalcDrawn(player, family, viewport, outLocation, outRotation, calc) : calc(outLocation, outRotation);
    }
    if (drawing) AfterDraw(reinterpret_cast<std::uintptr_t>(view), wide);
    return view;
}
#endif

double NowMs() {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

// An actor's Rotation without its roll: for the controller the way the game aims,
// which the eye faces.
std::optional<Rot> Facing(std::uintptr_t actor) {
    const auto p = g.refl->FindProperty(g.refl->Class(actor), "Rotation");
    if (!p || p->type != "StructProperty" || g.refl->Name(g.refl->Extra(*p)) != "Rotator") return std::nullopt;
    std::int32_t units[3]{};
    if (!g.refl->Mem().Read(actor + static_cast<std::uintptr_t>(p->offset), units, sizeof(units))) return std::nullopt;
    const auto deg = [](std::int32_t u) { return std::remainder((u & 0xffff) / kUnitsPerDegree, 360.0); };
    return Rot{deg(units[0]), deg(units[1]), 0.0};
}

// The [first_person] eye for `roots`' pawn: empty with `mesh`, `eye` and
// `facing` set, otherwise why not.
std::string EyeOf(const Roots& roots, std::uintptr_t& mesh, Vec3& eye, Rot& facing) {
    const ue::Path& body = g.profile.firstPerson->body;
    if (!roots.pawn) return "no pawn";
    std::string why;
    const auto v = g.paths->Read(body, RootOf(body, roots), why);
    if (!v) return body.text + " does not read: " + why;
    if (v->kind != ue::Value::Kind::Object || !v->object || !g.refl->IsA(v->object, "SkeletalMeshComponent"))
        return body.text + " is no skeletal mesh";
    mesh = v->object;
    const std::optional<Rot> f = Facing(roots.controller);
    if (!f) return "the controller has no Rotation to face";
    ::cameraunlock::unreal::FVector at{};
    if (std::string placed = g_eye->Place(mesh, f->yaw, at); !placed.empty()) return placed;
    eye = {at.X, at.Y, at.Z};
    facing = *f;
    return {};
}

// The view point any other caller is given while the frame is drawn from the
// eye: the eye itself, clean, so aim, use and Project work from it.
void GiveEye(std::uintptr_t controller, float* outLocation, std::int32_t* outRotation) {
    if (!g_eye || !g_firstPersonOn.load() || !g_firstPersonSettled.load(std::memory_order_relaxed) ||
        controller != g_firstPersonController)
        return;
    std::uintptr_t mesh = 0;
    Vec3 eye;
    Rot facing;
    if (!EyeOf(RootsOf(controller), mesh, eye, facing).empty()) return;
    outLocation[0] = static_cast<float>(eye.x);
    outLocation[1] = static_cast<float>(eye.y);
    outLocation[2] = static_cast<float>(eye.z);
    outRotation[0] = ToUnits(facing.pitch);
    outRotation[1] = ToUnits(facing.yaw);
    outRotation[2] = ToUnits(facing.roll);
}

// A frame drawn from the eye: the camera's cache holds `eye` facing `facing`
// until its next UpdateCamera.
void WriteEyeCache(const Roots& roots, const Vec3& eye, const Rot& facing) {
    EyeCache& c = g_eyeCache;
    if (c.camera) {
        const bool live = EyeCacheCameraLive();
        const bool holdsEye = live && IsWrittenEye(EyeCacheLocation(c.camera), EyeCacheRotation(c.camera));
        // The cache changed with no UpdateCamera seen through ProcessEvent:
        // the camera fills it some other way, and would read the eye as its
        // own last view, so it is never written again.
        if (live && c.camera == roots.camera && !holdsEye && !c.heard) c.off = true;
        // Another camera manager (a load, a respawn), or the game filled the
        // cache itself: the old one is put back where it still holds the eye.
        if (!live || c.camera != roots.camera || !holdsEye) PutEyeCacheBack();
    }
    std::string why;
    if (c.off) why = "the camera fills its CameraCache without an UpdateCamera event through ProcessEvent";
    else if (!roots.camera) why = "the controller has no PlayerCamera";
    else why = EyeCacheLayout(roots.camera);
    if (why.empty()) {
        try {
            EnsureProcessEventDetour(roots.camera, "first person's aim from the eye");
        } catch (const std::exception& e) {
            why = std::string("ProcessEvent could not be detoured: ") + e.what();
        }
    }
    if (!c.why || why != *c.why) {
        c.why = why;
        if (!why.empty())
            log::Line("first person: the shot leaves from the game's camera, not the eye: %s", why.c_str());
        else
            log::Line("first person: the camera's cached view is the eye from each frame drawn from it until its next "
                      "UpdateCamera, so script aim starts at the eye");
    }
    if (!why.empty()) return;
    float* location = EyeCacheLocation(roots.camera);
    std::int32_t* rotation = EyeCacheRotation(roots.camera);
    if (!c.camera) {
        std::memcpy(c.savedLocation, location, sizeof c.savedLocation);
        std::memcpy(c.savedRotation, rotation, sizeof c.savedRotation);
        c.camera = roots.camera;
        c.cameraIndex = g.refl->Mem().Or0<std::int32_t>(roots.camera + g.refl->Offsets().objectIndex);
    }
    c.writtenLocation[0] = static_cast<float>(eye.x);
    c.writtenLocation[1] = static_cast<float>(eye.y);
    c.writtenLocation[2] = static_cast<float>(eye.z);
    c.writtenRotation[0] = ToUnits(facing.pitch);
    c.writtenRotation[1] = ToUnits(facing.yaw);
    c.writtenRotation[2] = ToUnits(facing.roll);
    std::memcpy(location, c.writtenLocation, sizeof c.writtenLocation);
    std::memcpy(rotation, c.writtenRotation, sizeof c.writtenRotation);
}

// The draw's view point read back from a cache that still holds the eye (no
// UpdateCamera since, as in a paused world): the game's own instead, so the
// swoop out and third person start from its camera, never the eye.
void GameViewFromEyeCache(const Roots& roots, float* outLocation, std::int32_t* outRotation) {
    const EyeCache& c = g_eyeCache;
    if (!c.camera || c.camera != roots.camera || !IsWrittenEye(outLocation, outRotation)) return;
    std::memcpy(outLocation, c.savedLocation, sizeof c.savedLocation);
    std::memcpy(outRotation, c.savedRotation, sizeof c.savedRotation);
}

// First person is one local player's: the first whose frame is drawn, kept
// while that controller is the live object it was (a load replaces it). In
// split screen the other players keep the game's camera, as the one tracker
// and one flight here cannot be shared between views.
std::uintptr_t g_firstPersonOwner = 0;
std::int32_t g_firstPersonOwnerIndex = -1;

bool OwnsFirstPerson(std::uintptr_t controller) {
    const std::int32_t at = g.refl->Offsets().objectIndex;
    const bool live = g_firstPersonOwner &&
                      g.refl->Mem().Or0<std::int32_t>(g_firstPersonOwner + at) == g_firstPersonOwnerIndex &&
                      g.refl->Object(g_firstPersonOwnerIndex) == g_firstPersonOwner;
    if (!live && controller) {
        g_firstPersonOwner = controller;
        g_firstPersonOwnerIndex = g.refl->Mem().Or0<std::int32_t>(controller + at);
        log::Line("first person: %s's view; any other local player's stays the game's",
                  g.refl->Name(controller).c_str());
    }
    return controller == g_firstPersonOwner;
}

// The [first_person] hide_components of `roots`, kept out of the player's
// view while `hide`; each reason one does not read or hide is said once.
std::string g_hideComponentsFailed;
void HideComponents(const Roots& roots, bool hide) {
    std::vector<std::uintptr_t> objects;
    std::string failed;
    if (hide) {
        for (const ue::Path& path : g.profile.firstPerson->hideComponents) {
            std::string why;
            const auto v = g.paths->Read(path, RootOf(path, roots), why);
            // A null component is a piece the character is not wearing now
            // (Mass Effect's helmet, visor or hair), with nothing to hide.
            if (v && v->kind == ue::Value::Kind::Object && !v->object) continue;
            if (!v || v->kind != ue::Value::Kind::Object) {
                failed = path.text + (v ? " is not an object" : " does not read: " + why);
            } else if (!g.refl->IsA(v->object, "PrimitiveComponent")) {
                failed = path.text + " is a " + g.refl->ClassName(v->object) + ", not a primitive component";
            } else {
                objects.push_back(v->object);
            }
        }
    }
    if (std::string why = g_eye->HideComponents(objects); failed.empty()) failed = why;
    if (failed != g_hideComponentsFailed) {
        if (!failed.empty()) log::Line("first person: a component stays in view: %s", failed.c_str());
        else log::Line("first person: every hide_components component hides again");
        g_hideComponentsFailed = failed;
    }
}

// [first_person] face_view: while the view is at the eye, the profile's
// fields of the pawn are written before every call of its face_view_before
// event (game thread, through ProcessEvent), with aim_x and aim_y the clean
// aim's yaw as a unit direction. When it ends, each field still holding what
// was last written gets back what it held when it began; a field the game has
// set since keeps the game's value.
struct FaceView {
    SRWLOCK lock = SRWLOCK_INIT;
    std::uintptr_t pawn = 0;  // while on
    std::int32_t pawnIndex = -1;
    double aimYaw = 0;  // degrees
    std::vector<double> kept;
    std::vector<std::optional<double>> wrote;  // as read back after the last write
    bool written = false;  // every field written at least once
    std::string failed;  // a write that failed; nothing more is written then
};
FaceView g_faceView;
std::optional<std::string> g_faceViewWhy;
bool g_faceViewLoggedWritten = false;
// A failed write holds face_view off until the view leaves the eye or the pawn changes.
std::string g_faceViewLatched;
std::uintptr_t g_faceViewLatchedPawn = 0;

double Number(const ue::Value& v) { return v.kind == ue::Value::Kind::Real ? v.real : static_cast<double>(v.i); }

bool SamePawn(std::uintptr_t pawn, std::int32_t index) {
    const auto at = static_cast<std::uintptr_t>(g.refl->Offsets().objectIndex);
    return g.refl->Mem().Or0<std::int32_t>(pawn + at) == index && g.refl->Object(index) == pawn;
}

void WriteFaceView(std::uintptr_t pawn) {
    const profile::FirstPerson& fp = *g.profile.firstPerson;
    AcquireSRWLockExclusive(&g_faceView.lock);
    if (pawn == g_faceView.pawn && g_faceView.failed.empty() && SamePawn(pawn, g_faceView.pawnIndex)) {
        const double rad = g_faceView.aimYaw * first_person::kDegToRad;
        for (std::size_t i = 0; i < fp.faceView.size(); ++i) {
            using V = profile::FirstPerson::FaceViewWrite::Value;
            const profile::FirstPerson::FaceViewWrite& w = fp.faceView[i];
            const double value = w.value == V::AimX ? std::cos(rad) : w.value == V::AimY ? std::sin(rad) : w.number;
            std::string why;
            const auto back = g.paths->Write(w.path, pawn, value, why);
            if (!back) {
                g_faceView.failed = why;
                break;
            }
            g_faceView.wrote[i] = Number(*back);
        }
        if (g_faceView.failed.empty()) g_faceView.written = true;
    }
    ReleaseSRWLockExclusive(&g_faceView.lock);
}

void StopFaceView() {
    g_faceViewEvent.store(0);
    const profile::FirstPerson& fp = *g.profile.firstPerson;
    AcquireSRWLockExclusive(&g_faceView.lock);
    const std::uintptr_t pawn = g_faceView.pawn;
    if (!SamePawn(pawn, g_faceView.pawnIndex)) {
        log::Line("first person: face_view's pawn is gone, nothing was put back");
    } else {
        std::size_t back = 0, theGames = 0;
        for (std::size_t i = 0; i < fp.faceView.size(); ++i) {
            if (!g_faceView.wrote[i]) continue;
            std::string why;
            const auto now = g.paths->Read(fp.faceView[i].path, pawn, why);
            if (!now) {
                log::Line("first person: %s does not read to be put back: %s", fp.faceView[i].path.text.c_str(), why.c_str());
            } else if (Number(*now) != *g_faceView.wrote[i]) {
                ++theGames;
            } else if (!g.paths->Write(fp.faceView[i].path, pawn, g_faceView.kept[i], why)) {
                log::Line("first person: %s was not put back: %s", fp.faceView[i].path.text.c_str(), why.c_str());
            } else {
                ++back;
            }
        }
        log::Line("first person: face_view put back %zu fields; the game had set %zu since", back, theGames);
    }
    g_faceView.pawn = 0;
    g_faceView.pawnIndex = -1;
    g_faceView.kept.clear();
    g_faceView.wrote.clear();
    g_faceView.written = false;
    g_faceView.failed.clear();
    ReleaseSRWLockExclusive(&g_faceView.lock);
}

void FaceViewWhile(const Roots& roots, bool atEye) {
    const profile::FirstPerson& fp = *g.profile.firstPerson;
    AcquireSRWLockShared(&g_faceView.lock);
    const std::uintptr_t onPawn = g_faceView.pawn;
    const std::int32_t onIndex = g_faceView.pawnIndex;
    const std::string failed = g_faceView.failed;
    const bool written = g_faceView.written;
    ReleaseSRWLockShared(&g_faceView.lock);
    if (!atEye || roots.pawn != g_faceViewLatchedPawn) g_faceViewLatched.clear();
    if (!failed.empty()) {
        g_faceViewLatched = "a write failed: " + failed;
        g_faceViewLatchedPawn = onPawn;
    }
    std::string why;
    if (!atEye) why = "the view is not at the eye";
    else if (!g_faceViewLatched.empty()) why = g_faceViewLatched;
    else if (onPawn && (onPawn != roots.pawn || !SamePawn(onPawn, onIndex))) why = "the pawn changed";
    for (std::size_t i = 0; why.empty() && i < fp.faceViewUnless.size(); ++i) {
        const ue::Path& path = fp.faceViewUnless[i];
        std::string unread;
        const auto v = g.paths->Read(path, RootOf(path, roots), unread);
        if (!v) why = path.text + " does not read: " + unread;
        else if (v->Truthy()) why = path.text + " is set";
    }
    const std::optional<Rot> aim = Facing(roots.controller);
    if (why.empty() && !aim) why = "the controller has no Rotation to face";
    if (!why.empty()) {
        if (onPawn) StopFaceView();
    } else if (!onPawn) {
        const std::uintptr_t event = g.refl->FindFunction(g.refl->Class(roots.pawn), fp.faceViewBefore);
        std::vector<double> kept;
        if (!event) why = g.refl->ClassName(roots.pawn) + " has no " + fp.faceViewBefore;
        // Each field is written back its own value here, so one the writes
        // cannot take refuses now, before anything is changed.
        for (std::size_t i = 0; why.empty() && i < fp.faceView.size(); ++i) {
            const ue::Path& path = fp.faceView[i].path;
            std::string unread;
            const auto v = g.paths->Read(path, roots.pawn, unread);
            if (!v) why = path.text + " does not read: " + unread;
            else if (v->kind == ue::Value::Kind::Object) why = path.text + " is an object, not a value";
            else if (!g.paths->Write(path, roots.pawn, Number(*v), unread)) why = path.text + " cannot be written: " + unread;
            else kept.push_back(Number(*v));
        }
        if (why.empty()) {
            try {
                EnsureProcessEventDetour(roots.controller, "first person's face_view");
            } catch (const std::exception& e) {
                why = std::string("ProcessEvent could not be detoured: ") + e.what();
            }
        }
        if (!why.empty()) {
            g_faceViewLatched = why;
            g_faceViewLatchedPawn = roots.pawn;
        } else {
            AcquireSRWLockExclusive(&g_faceView.lock);
            g_faceView.pawn = roots.pawn;
            g_faceView.pawnIndex =
                g.refl->Mem().Or0<std::int32_t>(roots.pawn + static_cast<std::uintptr_t>(g.refl->Offsets().objectIndex));
            g_faceView.aimYaw = aim->yaw;
            g_faceView.kept = std::move(kept);
            g_faceView.wrote.assign(fp.faceView.size(), std::nullopt);
            ReleaseSRWLockExclusive(&g_faceView.lock);
            g_faceViewEvent.store(event);
            g_faceViewLoggedWritten = false;
            log::Line("first person: face_view starts: %zu fields of the pawn to be written before each %s",
                      fp.faceView.size(), fp.faceViewBefore.c_str());
        }
    } else {
        AcquireSRWLockExclusive(&g_faceView.lock);
        g_faceView.aimYaw = aim->yaw;
        ReleaseSRWLockExclusive(&g_faceView.lock);
        if (written && !g_faceViewLoggedWritten) {
            log::Line("first person: the body faces the view, its %zu fields written before %s", fp.faceView.size(),
                      fp.faceViewBefore.c_str());
            g_faceViewLoggedWritten = true;
        }
    }
    if (why == g_faceViewWhy) return;
    if (!why.empty() && (atEye || (g_faceViewWhy && g_faceViewWhy->empty())))
        log::Line("first person: the body is left to the game: %s", why.c_str());
    g_faceViewWhy = why;
}

// A drawn frame's first-person view: from the eye while it is on and the gates
// let the pose through, else the game's camera, with the camera flying between
// the two when the player switches it. True once the camera is at the eye.
bool PlaceFirstPerson(const Roots& roots, Vec3& location, Rot& rotation) {
    if (!OwnsFirstPerson(roots.controller)) return false;
    std::uintptr_t mesh = 0;
    Vec3 eye;
    Rot facing;
    std::string why;
    if (!g_firstPersonOn.load()) {
        why = "switched off";
    } else if (std::string held = ::uht::profile::AskForFirstPerson([&] { return HeldBy(roots); }).held; !held.empty()) {
        why = held;
    } else {
        why = EyeOf(roots, mesh, eye, facing);
    }
    const bool drawn = why.empty();
    const bool wasOff = g_firstPersonWhy == "switched off";
    const bool wasDrawn = g_firstPersonWhy && g_firstPersonWhy->empty();
    Flight& f = g_flight;
    const double now = NowMs();
    const double step = std::min((now - f.ms) / 1000.0, first_person::kFlightMostAFrame) / first_person::kFlightSeconds;
    f.ms = now;
    // The FOV is the game's at both ends: the UE3 path sets none.
    const double fov = g_tanH > 0 ? 2.0 * std::atan(g_tanH) / first_person::kDegToRad : 90.0;
    // UE3 keeps a look down as a large unsigned pitch (320 for -40); the flight
    // blends pitch and roll as numbers, so both are taken to -180..180 first.
    const first_person::Flown game{{location.x, location.y, location.z},
                                   {std::remainder(rotation.pitch, 360.0), rotation.yaw, std::remainder(rotation.roll, 360.0)},
                                   fov};
    if (drawn) {
        f.eye = {{eye.x, eye.y, eye.z}, {facing.pitch, facing.yaw, facing.roll}, fov};
        if (wasOff) {
            f.way = Flight::Way::In;
            log::Line("first person: the camera flies in to the eye");
        }
        if (f.way == Flight::Way::In) {
            f.at = std::min(f.at + step, 1.0);
            if (f.at >= 1.0) f.way = Flight::Way::None;
        } else {
            f = {Flight::Way::None, 1.0, now, f.eye};
        }
    } else {
        if (why == "switched off" && (wasDrawn || f.way == Flight::Way::In)) {
            f.way = Flight::Way::Out;
            log::Line("first person: the camera flies out to the game's");
        }
        if (f.way == Flight::Way::Out) {
            f.at = std::max(f.at - step, 0.0);
            if (f.at <= 0.0) f.way = Flight::Way::None;
        } else {
            f = {Flight::Way::None, 0.0, now, f.eye};
        }
    }
    const bool flying = f.way != Flight::Way::None;
    if (!g.profile.firstPerson->faceView.empty()) FaceViewWhile(roots, drawn && !flying);
    // The head shows until the camera is at the eye.
    g_eye->Hide(mesh, drawn && !flying);
    HideComponents(roots, drawn && !flying);
    if (flying) {
        const first_person::Flown flown = first_person::Fly(game, f.eye, f.at);
        location = {flown.location.X, flown.location.Y, flown.location.Z};
        rotation = {flown.rotation.Pitch, flown.rotation.Yaw, flown.rotation.Roll};
    } else if (drawn) {
        location = eye;
        rotation = facing;
    }
    const bool settled = drawn && !flying;
    g_firstPersonController = roots.controller;
    g_firstPersonSettled.store(settled, std::memory_order_relaxed);
    if (g_firstPersonWhy != why) {
        g_firstPersonWhy = why;
        if (drawn)
            log::Line("first person: the view is drawn from the eye (%.0f %.0f %.0f), facing pitch %.1f yaw %.1f",
                      eye.x, eye.y, eye.z, facing.pitch, facing.yaw);
        else
            log::Line("first person: the view is the game's: %s", why.c_str());
    }
    return settled;
}

void Carry(const Roots& r, const Vec3& cleanEye, const Rot& clean, const Vec3& eye, const Rot& view, bool inside = false);
void StandInside(std::uintptr_t controller, float* outLocation, std::int32_t* outRotation);
void HoldOwnFovs(const Roots& r, bool inside);
const std::string& FindHudDraw(const Roots& r);
bool HearsHud(const Roots& r);

#if defined(_WIN64)
// [hud_projection]: the camera's world-to-clip matrix, rebuilt with the head's
// pose right after the camera's own C++ Update has built it from the clean
// view, so the HUD's native code places markers and prompts on the drawn view
// until the next Update. A write from the view point detour is overwritten by
// the next Update before the HUD reads it (thief-headtracking's notes
// "World-anchored HUD"). Game thread.
struct HudProjectionState {
    std::uintptr_t camera = 0;  // the camera the view point last read, and its object index
    std::int32_t cameraIndex = -1;
    std::uintptr_t cameraClass = 0;  // whose matrix offsets and Update are known
    std::uintptr_t refusedClass = 0;  // the last class found without them, not looked at again
    std::string refusedWhy;
    std::int32_t vpAt = -1, projectionAt = -1;
    std::uintptr_t method = 0;  // the C++ Update detoured
    ue3hud::HeadDelta delta;
    bool posed = false;  // a pose noted at a draw and not yet written: each is written once
    std::string why, writeWhy;  // said once a reason
    bool writtenLogged = false;
    std::uint64_t sampleMs = 0;
};
std::optional<HudProjectionState> g_hudProjection;
using CameraUpdateFn = void(__fastcall*)(std::uintptr_t camera, float deltaTime);
CameraUpdateFn g_cameraUpdateOriginal = nullptr;

void SayHud(std::string& last, const std::string& now) {
    if (now == last) return;
    last = now;
    if (!now.empty()) log::Line("hud projection: the HUD's markers stay on the clean view while %s", now.c_str());
}

void WriteHudProjection(std::uintptr_t camera) {
    HudProjectionState& h = *g_hudProjection;
    if (!h.posed || camera != h.camera || g.refl->Object(h.cameraIndex) != camera) return;
    h.posed = false;
    float* const vp = reinterpret_cast<float*>(camera + static_cast<std::uintptr_t>(h.vpAt));
    const float* const projection = reinterpret_cast<const float*>(camera + static_cast<std::uintptr_t>(h.projectionAt));
    std::string why;
    const auto drawn = ue3hud::DrawnViewProjection(vp, projection, h.delta, why);
    if (!drawn) {
        SayHud(h.writeWhy, why);
        return;
    }
    for (int i = 0; i < 16; ++i) vp[i] = static_cast<float>((*drawn)[i]);
    const std::uint64_t now = GetTickCount64();
    if (!h.writtenLogged || (kRepeatSamples && now - h.sampleMs >= 2000)) {
        h.sampleMs = now;
        log::Line("hud projection: %s rebuilt with the head's pose after Update (drawn right axis along the clean "
                  "right, up, forward %.4f %.4f %.4f; eye moved %.1f %.1f %.1f)%s",
                  g.profile.hudProjection->viewProjection.c_str(), h.delta.turn[0][0], h.delta.turn[0][1],
                  h.delta.turn[0][2], h.delta.move[0], h.delta.move[1], h.delta.move[2],
                  h.writtenLogged || !kRepeatSamples ? "" : ", said every 2 s while the head is on");
        h.writtenLogged = true;
    }
}

void __fastcall CameraUpdateDetour(std::uintptr_t camera, float deltaTime) {
    g_cameraUpdateOriginal(camera, deltaTime);
    WriteHudProjection(camera);
}

// The matrix offsets of a camera's class and the C++ method behind its
// Update, detoured once; empty, or why not.
std::string LearnHudCamera(HudProjectionState& h, std::uintptr_t camera) {
    const profile::HudProjection& hp = *g.profile.hudProjection;
    const std::uintptr_t cls = g.refl->Class(camera);
    const std::string className = g.refl->ClassName(camera);
    std::int32_t vpAt = -1, projectionAt = -1;
    for (const auto& [name, at] : {std::pair{&hp.viewProjection, &vpAt}, std::pair{&hp.projection, &projectionAt}}) {
        const auto p = g.refl->FindProperty(cls, *name);
        if (!p || p->type != "StructProperty" || g.refl->Name(g.refl->Extra(*p)) != "Matrix" ||
            p->elementSize != static_cast<std::int32_t>(16 * sizeof(float)))
            return className + " has no Matrix property " + *name;
        *at = p->offset;
    }
    std::string why;
    const std::uintptr_t fn = g.refl->FindCallable(cls, hp.update, why);
    const std::uintptr_t exec = fn ? g.refl->CodeOf(fn, why) : 0;
    if (!exec) return className + "." + hp.update + " has no code (" + why + ")";
    const ue3::ExecVirtualResult found = ue3::FindExecVirtual(g.refl->Mem(), *g.code, exec);
    if (!found.slot) return className + "." + hp.update + "'s exec calls no one C++ method (" + found.why + ")";
    if (found.argument != ue3::ExecVirtualResult::Argument::Float)
        return className + "." + hp.update + "'s exec hands its method a pointer, not the float time step";
    const std::uintptr_t vtable = g.refl->Mem().Ptr(camera);
    const std::uintptr_t method = vtable ? g.refl->Mem().Ptr(vtable + *found.slot) : 0;
    if (!g.module->InCode(method)) return className + "'s vtable holds no code at +" + std::to_string(*found.slot);
    if (h.method && method != h.method)
        return className + "'s Update is another method than the one already detoured";
    if (!h.method) {
        try {
            cameraunlock::hooks::InstallHookOrThrow(method, reinterpret_cast<void*>(&CameraUpdateDetour), reinterpret_cast<void**>(&g_cameraUpdateOriginal),
                                                    "the camera's Update");
        } catch (const std::exception& e) {
            return className + "." + hp.update + "'s C++ method could not be detoured (" + e.what() + ")";
        }
        h.method = method;
        log::Line("hud projection: %s.%s is the C++ method at vtable +0x%x (RVA 0x%llx), detoured; %s and %s are at "
                  "+0x%x and +0x%x",
                  className.c_str(), hp.update.c_str(), *found.slot, static_cast<unsigned long long>(method - g.base),
                  hp.viewProjection.c_str(), hp.projection.c_str(), vpAt, projectionAt);
    }
    h.cameraClass = cls;
    h.vpAt = vpAt;
    h.projectionAt = projectionAt;
    return {};
}

// From the view point: which camera the HUD reads, and the head's pose against
// the clean view, for the next Update to apply.
void NoteHudProjection(const Roots& roots, const Vec3& cleanEye, const Rot& clean, const Vec3& eye, const Rot& view) {
    HudProjectionState& h = *g_hudProjection;
    const ue::Path& path = g.profile.hudProjection->camera;
    std::string why;
    std::uintptr_t camera = 0;
    if (const auto v = g.paths->Read(path, RootOf(path, roots), why)) {
        camera = v->kind == ue::Value::Kind::Object ? v->object : 0;
        if (!camera) why = path.text + " is no object";
    }
    const std::uintptr_t cls = camera ? g.refl->Class(camera) : 0;
    if (camera && cls == h.refusedClass) {
        why = h.refusedWhy;
        camera = 0;
    } else if (camera && cls != h.cameraClass) {
        why = LearnHudCamera(h, camera);
        if (!why.empty()) {
            h.refusedClass = cls;
            h.refusedWhy = why;
            camera = 0;
        }
    }
    h.camera = camera;
    h.cameraIndex = camera ? g.refl->Mem().Or0<std::int32_t>(camera + g.refl->Offsets().objectIndex) : -1;
    h.posed = camera && (eye.x != cleanEye.x || eye.y != cleanEye.y || eye.z != cleanEye.z || view.pitch != clean.pitch ||
                         view.yaw != clean.yaw || view.roll != clean.roll);
    if (h.posed) h.delta = ue3hud::DeltaOf(cleanEye, clean, eye, view);
    SayHud(h.why, why);
}
#endif

#if defined(_WIN64)
void __fastcall ViewPointDetour(std::uintptr_t controller, float* outLocation, std::int32_t* outRotation) {
    const auto returnAddress = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    g_viewPointOriginal(controller, outLocation, outRotation);
    TakeViewPoint(controller, outLocation, outRotation, returnAddress);
}
#else
void __fastcall ViewPointDetour(std::uintptr_t controller, void* edx, float* outLocation, std::int32_t* outRotation) {
    const auto returnAddress = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    g_viewPointOriginal(controller, edx, outLocation, outRotation);
    TakeViewPoint(controller, outLocation, outRotation, returnAddress);
}
#endif

headset::FlatFor g_flatFor;
bool InPlay(const std::string& held) { return held.empty() && !view::StoppedForAntiCheat(); }

struct StandingHold {
    cameraunlock::camera::LeanClamp clamp;
    Vec3 from;
    double atMs = 0;
};
StandingHold g_standingLean, g_standingRest;

// How far the head may be from the clean eye, out of the walls. An eye is off to the side of the head's middle, so
// it is held that much further off them.
cu::FVector StandingLean(const Roots& roots, const Vec3& from, const cu::FVector& lean, StandingHold& hold = g_standingLean, double skinCm = 0) {
    // As PoseApplier's: a camera cut or a gap brings no walls along.
    constexpr double kCutCm = 100, kCutMs = 250, kMostMs = 100;
    const double now = NowMs(), gap = now - std::exchange(hold.atMs, now);
    const Vec3 had = std::exchange(hold.from, from);
    if (gap > kCutMs || std::hypot(from.x - had.x, from.y - had.y, from.z - had.z) > kCutCm) hold.clamp.Reset();
    const auto source = roots.pawn ? roots.pawn : roots.controller;
    if (g_vrAimTrace) g_vrAimTrace->Set(source);
    if (!g_lean) return lean;
    g_lean->Set(source, static_cast<float>(headset::kEyeAsideCm * g.profile.vr.scale));
    if (!view::CollisionEnabled()) return lean;
    hold.clamp.SetSettings({static_cast<float>(skinCm), view::CollisionReleaseSmoothing()});
    const cameraunlock::math::Vec3 allowed =
        hold.clamp.Apply({static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)},
                         {static_cast<float>(lean.X), static_cast<float>(lean.Y), static_cast<float>(lean.Z)},
                         static_cast<float>(std::min(gap, kMostMs) / 1000), &ue3lean::Trace::Query, &*g_lean);
    return {allowed.x, allowed.y, allowed.z};
}

// Where a player who stands inside the game is in the frame that is being drawn, and the clean view the game has it from.
struct Standing {
    std::array<headset::Place, 2> eyes;
    cu::FQuat4d base;
    cu::FVector head;
    std::array<float, 3> at{};
    std::array<std::int32_t, 3> turned{};
    // What the player looks through, and the way what is seen in it is looked at.
    std::optional<ue3::Stereo::Game::Glass> glass;
    std::array<std::int32_t, 3> through{};
};
std::optional<Standing> g_standing;
std::optional<cu::FQuat4d> g_vrBody;
vr::AimDepth g_vrDepth;
vr::Zoom g_vrZoom;
vr::GlassDepth g_vrGlassDepth;
double g_gameFovDeg = 0;  // the game's own camera's, which an eye is not drawn at
// How many times what the player looks at through glass is magnified, or 1. Asked in flat play too: a headset put on with a
// zoom held would otherwise never have seen the view it zooms from.
double TimesThroughGlass(const Roots& roots) {
    const bool aiming = g.profile.ads && AnyTruthy(g.profile.ads->aiming, roots);
    return g_vrZoom.Update(g_gameFovDeg, AllTruthy(g.profile.vr.glass, roots), aiming, NowMs(), 0, g.profile.vr.glassLeast, g.profile.vr.glassFrom);
}
bool ReadGameFov(std::uintptr_t controller);
void LookThroughGlass(const Roots& roots, const Vec3& clean, const cu::FRotator& faces, double cmPerMetre);

// The view asked for by the CalcSceneView of a frame that is drawn for the eyes of a player inside the game: each eye's
// own, then what is seen through glass, if anything is, then the clean one, which the game aims and picks by. Everything
// that goes with the frame is done at the first.
void StandInside(std::uintptr_t controller, float* outLocation, std::int32_t* outRotation) {
    const auto place = [&](const headset::Place& p) {
        const cu::FRotator r = cu::QuatToRotator(p.turn);
        outLocation[0] = static_cast<float>(p.at.X), outLocation[1] = static_cast<float>(p.at.Y), outLocation[2] = static_cast<float>(p.at.Z);
        outRotation[0] = ToUnits(r.Pitch), outRotation[1] = ToUnits(r.Yaw), outRotation[2] = ToUnits(r.Roll);
    };
    if (g_stereo->Inside() == ue3::Stereo::View::Right) return place(g_standing->eyes[1]);
    if (g_stereo->Inside() == ue3::Stereo::View::Hud) {
        std::ranges::copy(g_standing->at, outLocation);
        std::ranges::copy(g_standing->turned, outRotation);
        return;
    }
    if (g_stereo->Inside() == ue3::Stereo::View::Glass) {
        std::ranges::copy(g_standing->at, outLocation);
        std::ranges::copy(g_standing->through, outRotation);
        return;
    }
    g_undrawnCalls.store(0, std::memory_order_relaxed);
    g_viewPlayer = 0;
    const Roots roots = RootsOf(controller);
    GameViewFromEyeCache(roots, outLocation, outRotation);
    Vec3 clean{outLocation[0], outLocation[1], outLocation[2]};
    Rot facing{outRotation[0] / kUnitsPerDegree, outRotation[1] / kUnitsPerDegree, outRotation[2] / kUnitsPerDegree};
#ifdef UHT_DEV_INPUT
    DevWatch(roots);
#endif
    const bool atEye = g_eye && PlaceFirstPerson(roots, clean, facing);
    // Where it has just stopped, the headset keeps the last picture until the next frame, which is flat.
    g_stereo->InPlay(InPlay(HeldBy(roots)) && HearsHud(roots));

    const vr::View& view = g_stereo->HeadsetView();
    const double cmPerMetre = 100 * g.profile.vr.scale;
    const cu::FRotator faces{facing.pitch, facing.yaw, facing.roll};
    Standing& now = g_standing.emplace();
    now.base = headset::Base(faces, vr::AimLimitsOf(view), g_vrBody);
    if (g.profile.reticle) g_vrBody = now.base;
    now.at = {static_cast<float>(clean.x), static_cast<float>(clean.y), static_cast<float>(clean.z)};
    now.turned = {ToUnits(facing.pitch), ToUnits(facing.yaw), ToUnits(facing.roll)};
    const cu::FVector eye{clean.x, clean.y, clean.z};
    const headset::Place head = headset::Head(
        view, now.base, eye,
        headset::FromClean(
            eye, headset::Rise(view, now.base, cmPerMetre), headset::Lean(view, now.base, cmPerMetre),
            [&](const cu::FVector& from, const cu::FVector& rest) {
                return StandingLean(roots, {from.X, from.Y, from.Z}, rest, g_standingRest, headset::kRiseSkinCm * g.profile.vr.scale);
            },
            [&](const cu::FVector& from, const cu::FVector& lean) { return StandingLean(roots, {from.X, from.Y, from.Z}, lean); }));
    now.head = head.at;
    now.eyes = {headset::EyeOf(view, 0, head, cmPerMetre), headset::EyeOf(view, 1, head, cmPerMetre)};
    const cu::FRotator turned = cu::QuatToRotator(head.turn);
    g_flatFor.Tell(false, 0);
    ApplierOf(0).Stand(headset::HeadOff(turned, faces), headset::kInside);

    // The mark in the world stands in for the crosshair, which the panel with the HUD would show in its middle. Seen from a
    // view that looks the other way it has no place on the screen.
    const Rot away{facing.pitch, facing.yaw + 180, facing.roll};
    g_drawn = {true, clean, clean, facing, away, true};
    const std::array<std::int32_t, 3> awayUnits{ToUnits(away.pitch), ToUnits(away.yaw), ToUnits(away.roll)};
    if (g_reticle) NoteFrame(roots, clean, facing, now.at.data(), awayUnits.data());
    if (g_scriptCrosshairs) {
        g_scriptCrosshairs->roots = roots;
        g_scriptCrosshairs->fresh = true;
    }
    if (atEye && g_eyeCacheWanted) WriteEyeCache(roots, clean, facing);
    HoldOwnFovs(roots, true);
    if (!g.profile.vr.glass.empty() && g_stereo->ShowsGlass()) LookThroughGlass(roots, clean, faces, cmPerMetre);
    if (g_lights || g_headTurner || g_boneTurner) Carry(roots, clean, facing, {head.at.X, head.at.Y, head.at.Z}, {turned.Pitch, turned.Yaw, turned.Roll}, true);
    place(now.eyes[0]);
}

// The view point GetPlayerViewPoint just gave the caller returning to
// `returnAddress`: the frame's draw gets the pose, every other caller the
// clean view (or the eye, in first person).
void TakeViewPoint(std::uintptr_t controller, float* outLocation, std::int32_t* outRotation,
                   std::uintptr_t returnAddress) {
    if (returnAddress != g.viewPointReturn) {
        if (g_eyeCache.camera) GameViewFromEyeCache(RootsOf(controller), outLocation, outRotation);
        GiveEye(controller, outLocation, outRotation);
        return;
    }
    if (!ue3::DrawScope::Drawing()) {
        if (g_eyeCache.camera) GameViewFromEyeCache(RootsOf(controller), outLocation, outRotation);
        GiveEye(controller, outLocation, outRotation);
        if (g_undrawnCalls.fetch_add(1) + 1 == kCallsBeforeNoDrawReport)
            log::Line("view: CalcSceneView has asked for the view point %d times and never for the frame's draw, so "
                      "the view stays clean",
                      kCallsBeforeNoDrawReport);
        return;
    }
    if (g_stereo && g_stereo->InRightEye()) {
        g_stereo->ToRightEye(outLocation, outRotation);
        return;
    }
    if (g_stereo && g_stereo->Inside() != ue3::Stereo::View::None) {
        StandInside(controller, outLocation, outRotation);
        return;
    }
    g_vrBody.reset();
    g_vrDepth = {};
    // Every way out of here has the left eye where the view is then.
    const struct LeftEye {
        const float* location;
        const std::int32_t* rotation;
        ~LeftEye() {
            if (g_stereo) g_stereo->AtLeftEye(location, rotation);
        }
    } leftEye{outLocation, outRotation};
    g_undrawnCalls.store(0, std::memory_order_relaxed);
    const int player = PlayerOf(controller);
    g_viewPlayer = player;
    if (player < 0) return;
    const Roots roots = RootsOf(controller);
    GameViewFromEyeCache(roots, outLocation, outRotation);
    Vec3 location{outLocation[0], outLocation[1], outLocation[2]};
    Rot rotation{outRotation[0] / kUnitsPerDegree, outRotation[1] / kUnitsPerDegree,
                          outRotation[2] / kUnitsPerDegree};
#ifdef UHT_DEV_INPUT
    DevWatch(roots);
#endif
    const auto aiming = [&] { return AnyTruthy(g.profile.ads->aiming, roots); };
    view::LeanQuery lean;
    if (g_lean) {
        g_lean->Set(roots.pawn ? roots.pawn : controller);
        lean = {&ue3lean::Trace::Query, &*g_lean};
    }
    // First person replaces the game's camera before anything else reads it.
    const bool atEye = g_eye && player == 0 && PlaceFirstPerson(roots, location, rotation);
    const Vec3 cleanEye = location;
    const Rot clean = rotation;
    // The FOV of the last frame drawn: this frame's projection is built after
    // its view point is decided.
    const double fov = g_tanV > 0 ? 2.0 * std::atan(g_tanV) * 180.0 / 3.14159265358979323846 : 0.0;
    std::optional<std::string> held;
    if (player == 0 && !g_ownFovs.empty()) HoldOwnFovs(roots, false);
    if (player == 0 && !g.profile.vr.glass.empty()) {
        held = HeldBy(roots);
        if (held->empty() && ReadGameFov(controller)) TimesThroughGlass(roots);
    }
    // With VR up the frame is flat, and shown in the headset, which has the head already.
    if (player == 0 && g_stereo && g_stereo->HeadsetUp()) {
        held = HeldBy(roots);
        const bool plays = InPlay(*held);
        g_stereo->InPlay(plays && HearsHud(roots));
        const bool lasts = g_flatFor.Tell(plays, GetTickCount64());
        if (plays) held = lasts ? headset::kInsideFlat : headset::kInside;
    }
    ApplierOf(player).Compute(controller, location, rotation, fov, [&] { return held ? *held : HeldBy(roots); }, lean,
                              g.profile.ads ? std::function<bool()>(aiming) : std::function<bool()>());
    outLocation[0] = static_cast<float>(location.x);
    outLocation[1] = static_cast<float>(location.y);
    outLocation[2] = static_cast<float>(location.z);
    outRotation[0] = ToUnits(rotation.pitch);
    outRotation[1] = ToUnits(rotation.yaw);
    outRotation[2] = ToUnits(rotation.roll);
    g_drawn = {true, cleanEye, location, clean, rotation};
    if (player != 0) return;
    // The shot leaves from the clean view: in first person that is the eye,
    // which GiveEye hands every other native GetPlayerViewPoint caller and the
    // camera's cache every script one (Spec Ops' rifle), once first person has
    // settled. NoteFrame first: it detours ProcessEvent through the
    // crosshair's draw object where the profile has one.
    if (g_reticle) NoteFrame(roots, cleanEye, clean, outLocation, outRotation);
    if (g_scriptCrosshairs) {
        g_scriptCrosshairs->roots = roots;
        g_scriptCrosshairs->fresh = true;
    }
#if defined(_WIN64)
    if (g_hudProjection) NoteHudProjection(roots, cleanEye, clean, location, rotation);
#endif
    if (atEye && g_eyeCacheWanted) WriteEyeCache(roots, cleanEye, clean);
    if (g_lights || g_headTurner || g_boneTurner || g_weapon) Carry(roots, cleanEye, clean, location, rotation);
}

// The line is about `feature`, or "feature: subject" when there is a subject.
void SayOnce(std::string& last, const std::string& now, const char* feature, const std::string& subject = {}) {
    if (now == last) return;
    last = now;
    const char* sep = subject.empty() ? "" : ": ";
    if (!now.empty()) log::Line("%s%s%s: %s", feature, sep, subject.c_str(), now.c_str());
    else log::Line("%s%s%s: carried again", feature, sep, subject.c_str());
}

// The controller's HUD's PostRender, which comes once the frame's scene has
// gone to the renderer, made an event that is heard, with ProcessEvent
// detoured for it; empty when it is, else why not.
const std::string& FindHudDraw(const Roots& r) {
    std::string& why = g_hudDrawWhy;
    why.clear();
    g_noHudYet = false;
    const auto field = r.controller ? g.refl->FindProperty(g.refl->Class(r.controller), "myHUD") : std::nullopt;
    const std::uintptr_t hud =
        field && field->type == "ObjectProperty" ? g.refl->Mem().Ptr(r.controller + static_cast<std::uintptr_t>(field->offset)) : 0;
    if (!r.controller) {
        why = "there is no controller";
        g_noHudYet = true;
    } else if (!field || field->type != "ObjectProperty") {
        why = g.refl->ClassName(r.controller) + " has no myHUD object property";
    } else if (!hud) {
        why = "the controller's myHUD is null";
        g_noHudYet = true;
    } else {
        const std::uintptr_t cls = g.refl->Class(hud);
        auto it = g_hudPostRender.find(cls);
        if (it == g_hudPostRender.end()) {
            std::string no;
            std::uintptr_t fn = g.refl->FindCallable(cls, "PostRender", no);
            if (!fn) {
                no = g.refl->ClassName(hud) + " has no PostRender: " + no;
            } else {
                try {
                    EnsureProcessEventDetour(hud, "the HUD's draw");
                } catch (const std::exception& e) {
                    no = std::string("ProcessEvent could not be detoured through ") + g.refl->ClassName(hud) + " (" + e.what() + ")";
                    fn = 0;
                }
            }
            it = g_hudPostRender.emplace(cls, std::make_pair(fn, no)).first;
        }
        why = it->second.second;
        if (it->second.first) {
            g_postRenderName.store(g.refl->Mem().Or0<std::int32_t>(it->second.first + static_cast<std::uintptr_t>(g.refl->Offsets().name)),
                                   std::memory_order_relaxed);
            g_drawnHud.store(hud, std::memory_order_relaxed);
        }
    }
    if (!why.empty()) g_drawnHud.store(0, std::memory_order_relaxed);
    return why;
}

// Whether that event will come for a frame that is drawn for a player inside the game. One can lack a HUD for a while, as
// between two levels.
bool HearsHud(const Roots& r) {
    const std::string& why = FindHudDraw(r);
    if (!why.empty() && !g_noHudYet) g_stereo->CannotBeInside("the game's HUD is not heard being drawn (" + why + ")");
    return why.empty();
}

// Whether the weapon can be put back at that event; empty when it can, else
// why not. A part left turned past the draw is read by the game: a camera
// placed from the arms (Blue Estate) turns with them, and the aim with it.
const std::string& FindWeaponPutBack(const Roots& r) {
    std::string why = FindHudDraw(r);
    if (!why.empty()) why += ", so no turned part can be put back once the frame is drawn and none is turned";
    if (why != g_weaponPutBackWhy)
        log::Line("weapon: %s", why.empty() ? "turned parts go back to the game's own place at the HUD's PostRender, once the "
                                              "frame's scene has gone to the renderer"
                                            : why.c_str());
    g_weaponPutBackWhy = why;
    return *g_weaponPutBackWhy;
}

// With no [weapon]: every mesh of the pawn and its weapon that the game draws
// at a FOV of its own (UDK's FOV on a skeletal mesh component, which its
// scene proxy draws through a projection of that horizontal FOV) is turned
// about the eye so the clean aim lands where the world's projection puts it,
// by the ratio of that FOV's tangent to the world's as drawn this frame. A
// mesh hung from another such mesh (Blue Estate's Desert Eagle on the arms'
// BneRightHandWeapon) is carried by its turn, and turned by what is left of
// its own when it is drawn at another FOV. The first mesh turned with nothing
// above it gives `weaponTurn` for a light hung from it.
void TurnFoundWeapon(const Roots& r, const Vec3& cleanEye, const Rot& clean, const Vec3& eye, const Rot& view, bool on,
                     std::optional<::cameraunlock::unreal::FQuat4d>& weaponTurn, std::vector<std::uintptr_t>& weaponParts) {
    namespace cu = ::cameraunlock::unreal;
    std::vector<std::uintptr_t> actors;
    if (r.pawn) {
        actors.push_back(r.pawn);
        const auto held = g.refl->FindProperty(g.refl->Class(r.pawn), "Weapon");
        if (held && held->type == "ObjectProperty")
            if (const std::uintptr_t w = g.refl->Mem().Ptr(r.pawn + static_cast<std::uintptr_t>(held->offset)))
                actors.push_back(w);
    }
    const std::vector<ue3carry::FovPart> all = ue3carry::FovPartsOf(*g.refl, actors);
    const std::vector<ue3carry::FovPart> parts = ue3carry::CarriersFirst(all);
    std::string why;
    ue3holds::GunMiss miss = ue3holds::GunMiss::None;
    if (!r.pawn) {
        why = "no pawn";
        miss = ue3holds::GunMiss::NoPawn;
    } else if (parts.empty()) {
        why = "no mesh of the pawn or its weapon is drawn at a FOV of its own (a FOV above 0)";
        miss = ue3holds::GunMiss::NoParts;
    } else if (!(g_tanH > 0)) {
        why = "no frame has been drawn to read the world's projection from";
        miss = ue3holds::GunMiss::NoProjection;
    } else if (const std::string& no = FindWeaponPutBack(r); !no.empty()) {
        why = no;
        miss = ue3holds::GunMiss::Refused;
    }
#ifdef UHT_DEV_INPUT
    if (g_weaponProbe > 0) {
        --g_weaponProbe;
        g_weapon->trace = [](const std::string& t) { log::Line("probe: %s", t.c_str()); };
        log::Line("probe: frame on=%d tanH=%.6f tanV=%.6f clean=(p%.3f y%.3f r%.3f) view=(p%.3f y%.3f r%.3f) cleanEye=(%.3f %.3f %.3f) eye=(%.3f %.3f %.3f)",
                  on, g_tanH, g_tanV, clean.pitch, clean.yaw, clean.roll, view.pitch, view.yaw, view.roll, cleanEye.x,
                  cleanEye.y, cleanEye.z, eye.x, eye.y, eye.z);
        for (const ue3carry::FovPart& p : all) {
            const auto field = [&](std::uintptr_t o, const char* name) -> std::string {
                const auto f = g.refl->FindProperty(g.refl->Class(o), name);
                if (!f) return "-";
                const std::uintptr_t a = o + static_cast<std::uintptr_t>(f->offset);
                if (f->type == "FloatProperty") return std::to_string(g.refl->Mem().Or0<float>(a));
                if (f->type == "BoolProperty") {
                    const auto mask = g.refl->BoolMask(*f);
                    return mask ? ((g.refl->Mem().Or0<std::uint32_t>(a) & *mask) ? "1" : "0") : "?";
                }
                if (f->type == "ByteProperty") return std::to_string(g.refl->Mem().Or0<std::uint8_t>(a));
                if (f->type == "ObjectProperty") {
                    const std::uintptr_t v = g.refl->Mem().Ptr(a);
                    return v ? g.refl->Name(v) : "null";
                }
                if (f->type == "StructProperty") {
                    const float* v = reinterpret_cast<const float*>(a);
                    char b[96];
                    std::snprintf(b, sizeof b, "(%.3f %.3f %.3f)", v[0], v[1], v[2]);
                    return b;
                }
                return f->type;
            };
            std::string hung = "-", hangWhy;
            if (p.attachedTo)
                if (const auto h = ue3carry::HangerOf(*g.refl, p.component, hangWhy)) hung = h->bone;
            static const float kNoMatrix[16] = {};
            const auto l2w = g.refl->FindProperty(g.refl->Class(p.component), "LocalToWorld");
            const float* m = l2w ? reinterpret_cast<const float*>(p.component + static_cast<std::uintptr_t>(l2w->offset)) : kNoMatrix;
            log::Line("probe: part %s (%s) outer %s owner %s fov %.6f attachedTo %s bone %s mesh %s hidden %s ownerNoSee %s onlyOwnerSee %s "
                      "depth %s absT %s absR %s scale %s scale3d %s T %s R %s parentAnim %s L2W x(%.3f %.3f %.3f) y(%.3f %.3f %.3f) "
                      "z(%.3f %.3f %.3f) o(%.3f %.3f %.3f)",
                      g.refl->Name(p.component).c_str(), g.refl->ClassName(p.component).c_str(),
                      g.refl->Name(g.refl->Outer(p.component)).c_str(), field(p.component, "Owner").c_str(), p.fov,
                      p.attachedTo ? g.refl->Name(p.attachedTo).c_str() : "-", hung.c_str(),
                      field(p.component, "SkeletalMesh").c_str(), field(p.component, "HiddenGame").c_str(),
                      field(p.component, "bOwnerNoSee").c_str(), field(p.component, "bOnlyOwnerSee").c_str(),
                      field(p.component, "DepthPriorityGroup").c_str(), field(p.component, "AbsoluteTranslation").c_str(),
                      field(p.component, "AbsoluteRotation").c_str(), field(p.component, "Scale").c_str(),
                      field(p.component, "Scale3D").c_str(), field(p.component, "Translation").c_str(),
                      field(p.component, "Rotation").c_str(), field(p.component, "ParentAnimComponent").c_str(), m[0], m[1],
                      m[2], m[4], m[5], m[6], m[8], m[9], m[10], m[12], m[13], m[14]);
        }
    } else {
        g_weapon->trace = nullptr;
    }
#endif
    // Each part's whole turn, and what reached it: a part placed this frame,
    // or carried to its own by its carrier.
    std::map<std::uintptr_t, ue3carry::EyeTurn> placed;
    std::vector<std::uintptr_t> now, carriedOnly;
    std::string failed;
    for (const ue3carry::FovPart& p : parts) {
        if (!why.empty() || !on) break;
        if (!(p.fov > 1 && p.fov < 170)) {
            failed = g.refl->Name(p.component) + "'s FOV reads " + std::to_string(p.fov) + ", not a FOV in degrees";
            continue;
        }
        const double ratio = viewmodel::WeaponFovRatio(p.fov, g_tanH, 0, false);
        const cu::FQuat4d drawnQ = cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll);
        auto turn = viewmodel::WeaponTurn(drawnQ, cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll), ratio);
#ifdef UHT_DEV_INPUT
        if (g_weaponExtraYaw != 0) turn = cu::QuatMul(cu::QuatFromEulerDeg(0, g_weaponExtraYaw, 0), turn.value_or(cu::FQuat4d{0, 0, 0, 1}));
#endif
        if (!turn) continue;
        const ue3carry::EyeTurn whole{*turn, viewmodel::WeaponLeanShift(drawnQ, *turn, {cleanEye.x, cleanEye.y, cleanEye.z},
                                                                        {eye.x, eye.y, eye.z}, ratio)};
        const ue3carry::FovPart* by = ue3carry::FovCarrier(all, p);
        const auto carried = by ? placed.find(by->component) : placed.end();
        const ue3carry::EyeTurn left = carried != placed.end() ? ue3carry::Remaining(whole, carried->second) : whole;
        if (carried != placed.end() && ue3carry::Still(left)) {
            placed[p.component] = whole;
            carriedOnly.push_back(p.component);
            continue;
        }
        // Placed before what hangs from it is looked at: what it is carried
        // by is known only once its carrier is applied.
        const std::string& applied =
            g_weapon->Apply(p.component, left.turn, {eye.x, eye.y, eye.z}, left.shift);
        if (!applied.empty()) {
            failed = applied;
            continue;
        }
        placed[p.component] = whole;
        now.push_back(p.component);
        weaponParts.push_back(p.component);
        if (!weaponTurn && !by) weaponTurn = whole.turn;
    }
    // A part turned last frame and not now (a weapon put away, a mesh now
    // carried) gets the game's own place back while it is still the live
    // object it was.
    for (const std::uintptr_t was : g_weaponFoundParts)
        if (std::find(now.begin(), now.end(), was) == now.end() &&
            g.refl->Object(g.refl->Mem().Or0<std::int32_t>(was + g.refl->Offsets().objectIndex)) == was)
            g_weapon->Apply(was, std::nullopt, {eye.x, eye.y, eye.z}, {0, 0, 0});
    g_weaponFoundParts = now;
    // A declared gun with any part refused is off the aim, and held.
    if (why.empty() && (now.empty() || g_gunDeclared)) why = failed;
    if (miss == ue3holds::GunMiss::None && !failed.empty()) miss = ue3holds::GunMiss::Refused;
    const std::uintptr_t pawnClass = r.pawn ? g.refl->Class(r.pawn) : 0;
    g_gunHolds->Frame(miss, pawnClass, on, failed.empty() ? why : failed);
    // Unposed, nothing is turned and a refusal is the one kept from a posed
    // frame, so only a part not found says anything new.
    if (!on && (miss == ue3holds::GunMiss::None || miss == ue3holds::GunMiss::Refused)) return;
    // Said when it turns on or off, or the kind of miss changes; a refusal's
    // reason can carry a distance that differs at each retry.
    if (g_weaponFoundWhy && g_weaponFoundWhy->empty() == why.empty() && g_weaponFoundMiss == miss) return;
    g_weaponFoundWhy = why;
    g_weaponFoundMiss = miss;
    if (why.empty()) {
        std::string names;
        for (const ue3carry::FovPart& p : parts)
            if (std::find(now.begin(), now.end(), p.component) != now.end())
                names += (names.empty() ? "" : ", ") + g.refl->Name(p.component) + " at " + std::to_string(p.fov);
        std::string carried;
        for (const ue3carry::FovPart& p : parts)
            if (const ue3carry::FovPart* by = ue3carry::FovCarrier(all, p);
                by && std::find(carriedOnly.begin(), carriedOnly.end(), p.component) != carriedOnly.end())
                carried += "; " + g.refl->Name(p.component) + " at " + std::to_string(p.fov) + " is carried by " +
                           g.refl->Name(by->component) + "'s turn at " + std::to_string(by->fov);
        log::Line("weapon: %s turned about the eye for the draw, each by its FOV against the world's%s", names.c_str(),
                  carried.c_str());
        feature::On("weapon-view");
    } else {
        feature::Off("weapon-view", why + ", so the held weapon is drawn where the game puts it");
    }
}

// [[follow]] lights and the [head] carried with this frame's pose, or put back
// where the game left them when no pose is on.
// For a player `inside` the game the held weapon is a thing in the world like any
// other, and a light goes no further than the head.
void Carry(const Roots& r, const Vec3& cleanEye, const Rot& clean, const Vec3& eye, const Rot& view, bool inside) {
    namespace cu = ::cameraunlock::unreal;
    pose::HeadPose pose;
    const bool on = ApplierOf(0).Last(pose);
    // [weapon] first: a light hung from one of its parts takes its turn off.
    std::optional<cu::FQuat4d> weaponTurn;
    std::vector<std::uintptr_t> weaponParts;
    if (g_weapon && g.profile.weapon && !inside) {
        const profile::Weapon& w = *g.profile.weapon;
        std::string fovWhy;
        std::optional<double> ratio;
        const auto number = [](const std::optional<ue::Value>& v) {
            return !v ? 0.0 : v->kind == ue::Value::Kind::Real ? v->real
                            : v->kind == ue::Value::Kind::Int  ? static_cast<double>(v->i) : 0.0;
        };
        const auto fov = g.paths->Read(*w.fov, RootOf(*w.fov, r), fovWhy);
        std::optional<ue::Value> scale;
        if (fov && w.fovScale) scale = g.paths->Read(*w.fovScale, RootOf(*w.fovScale, r), fovWhy);
        const double fovDeg = number(fov) * (w.fovScale ? number(scale) : 1.0);
        if (!fov) {
            if (fovWhy.empty()) fovWhy = w.fov->text + " does not read";
        } else if (w.fovScale && !(number(scale) > 0)) {
            if (fovWhy.empty()) fovWhy = w.fovScale->text + (scale ? " reads " + scale->ToString() + ", not a scale" : " does not read");
        } else if (!(fovDeg > 1 && fovDeg < 170)) {
            fovWhy = w.fov->text + " reads " + fov->ToString() + (scale ? " and its scale " + scale->ToString() : "") + ", not a FOV in degrees";
        } else if (!(g_tanH > 0 && g_tanV > 0)) {
            fovWhy = "no frame has been drawn to read the world's projection from";
        } else {
            // The base is the FOV zoom compensation measures against, vertical, as the frames are drawn.
            const double baseV = ApplierOf(0).ZoomBase();
            const double baseTanH = baseV > 0 ? std::tan(baseV * 0.5 * 3.14159265358979323846 / 180.0) * g_tanH / g_tanV : 0.0;
            ratio = ue3carry::WeaponRatio(w, fovDeg, g_tanH, g_tanV, baseTanH);
            // Each FOV the weapon settles at (the hip, the sights, the next gun), once.
            if (on && fovDeg == g_weaponFovLast && g_weaponFovsLogged.insert(static_cast<int>(std::lround(fovDeg * 10))).second)
                log::Line("weapon: held at FOV %.1f, drawn %.4f by %.4f in half-angle tangents against the world's %.4f by %.4f",
                          fovDeg, *ratio * g_tanH, *ratio * g_tanV, g_tanH, g_tanV);
        }
        g_weaponFovLast = fovDeg;
        SayOnce(g_weaponFovWhy, fovWhy, "weapon", w.fov->text);
        cu::FVector weaponShift{0, 0, 0};
        if (on && ratio) {
            const cu::FQuat4d drawnQ = cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll);
            weaponTurn = viewmodel::WeaponTurn(drawnQ, cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll), *ratio);
            if (weaponTurn)
                weaponShift = viewmodel::WeaponLeanShift(drawnQ, *weaponTurn, {cleanEye.x, cleanEye.y, cleanEye.z},
                                                {eye.x, eye.y, eye.z}, *ratio);
        }
        g_weaponWhy.resize(w.parts.size());
        for (std::size_t i = 0; i < w.parts.size(); ++i) {
            std::string why;
            const auto v = g.paths->Read(w.parts[i], RootOf(w.parts[i], r), why);
            if (!v || v->kind != ue::Value::Kind::Object || !v->object) {
                if (why.empty()) why = w.parts[i].text + " is no object";
                SayOnce(g_weaponWhy[i], why, "weapon", w.parts[i].text);
                continue;
            }
            const std::string& applied = g_weapon->Apply(v->object, weaponTurn, {eye.x, eye.y, eye.z}, weaponShift);
            if (applied.empty()) weaponParts.push_back(v->object);
            SayOnce(g_weaponWhy[i], applied, "weapon", w.parts[i].text);
        }
    }
    if (g_weaponFound && !inside) TurnFoundWeapon(r, cleanEye, clean, eye, view, on, weaponTurn, weaponParts);
    if (g_lights) {
        // A light by the LightMultiplier; something worn on the face ([[follow]] light = false) by the view's turn.
        std::optional<cu::FQuat4d> turn, worn;
        if (on) {
            const cu::FQuat4d drawn = cu::QuatMul(cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll),
                                                  cu::QuatInv(cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll)));
            turn = cu::QuatScaleTurn(drawn, inside ? 1.0 : uht::view::LightMultiplier());
            worn = cu::QuatScaleTurn(drawn, 1.0);
        }
        const std::size_t n = g.profile.follows.size();
        g_lightWhy.resize(n);
        std::vector<std::string> why(n);
        // Each light's reason: its entry in `why`, or one the carrier keeps.
        std::vector<const std::string*> said(n);
        std::vector<std::uintptr_t> light(n, 0);
        for (std::size_t i = 0; i < n; ++i) {
            said[i] = &why[i];
            const ue::Path& path = g.profile.follows[i].component;
            const auto v = g.paths->Read(path, RootOf(path, r), why[i]);
            if (!v || v->kind != ue::Value::Kind::Object || !v->object) {
                if (why[i].empty()) why[i] = path.text + " is no object";
            } else {
                light[i] = v->object;
                // A light by the LightMultiplier; something worn on the face by the view's turn.
                std::optional<cu::FQuat4d> mine = g.profile.follows[i].light ? turn : worn;
                if (inside && g.profile.follows[i].aimsInGlass && g_standing->glass) mine.reset();
                if (g_lights->PlacedFromOwner(v->object)) {
                    said[i] = &g_lights->Apply(v->object, mine, {cleanEye.x, cleanEye.y, cleanEye.z}, {eye.x, eye.y, eye.z});
                } else if (const auto hanger = ue3carry::HangerOf(*g.refl, v->object, why[i])) {
                    // Turned with the head about the joint of the bone it
                    // hangs from, placed by the mesh from the next tick.
                    auto turner = g_hungLights.find(hanger->bone);
                    if (turner == g_hungLights.end())
                        turner = g_hungLights.try_emplace(hanger->bone, *g.refl, g_carryInvoke, hanger->bone, 1.0).first;
                    // A weapon part turned for the draw carries the light with
                    // it: that turn comes off the light's own.
                    std::optional<cu::FQuat4d> own = mine;
                    if (own && weaponTurn &&
                        std::find(weaponParts.begin(), weaponParts.end(), hanger->mesh) != weaponParts.end())
                        // The bone is read after the part turned (T * bone), and the
                        // light's turn W lands as W * T: W = turn * inverse(T).
                        own = cu::QuatNormalized(cu::QuatMul(*own, cu::QuatInv(*weaponTurn)));
                    said[i] = &turner->second.Apply(hanger->mesh, own, v->object);
                } else {
                    why[i] = g.refl->ClassName(v->object) + " is neither placed from its owner nor hung from a bone: " + why[i];
                }
            }
        }
        const auto failed = g_lights->Place();
        for (std::size_t i = 0; i < n; ++i) {
            if (const auto f = failed.find(light[i]); light[i] && f != failed.end()) said[i] = &f->second;
            SayOnce(g_lightWhy[i], *said[i], "follow", g.profile.follows[i].component.text);
        }
    }
    if (g_headTurner || g_boneTurner) {
        const double multiplier = g_headTurner ? g_headTurner->Multiplier() : g_boneTurner->Multiplier();
        const ue::Path& path = g.profile.head->mesh;
        std::string why;
        const std::string* said = &why;
        const auto v = g.paths->Read(path, RootOf(path, r), why);
        if (!v || v->kind != ue::Value::Kind::Object || !v->object) {
            if (why.empty()) why = path.text + " is no object";
        } else {
            std::optional<cu::FQuat4d> turn;
            std::string facingWhy;
            if (on) {
                // Laid on the way the pawn faces.
                const auto facing = r.pawn ? g.refl->FindProperty(g.refl->Class(r.pawn), "Rotation") : std::nullopt;
                const auto facingYaw = facing && facing->type == "StructProperty" &&
                                               g.refl->Name(g.refl->Extra(*facing)) == "Rotator"
                                           ? g.refl->FindProperty(g.refl->Extra(*facing), "Yaw")
                                           : std::nullopt;
                std::int32_t yaw = 0;
                if (!r.pawn)
                    facingWhy = "no pawn to face the head by";
                else if (!facingYaw || facingYaw->type != "IntProperty" ||
                         !g.refl->Mem().Get(r.pawn + facing->offset + facingYaw->offset, yaw))
                    facingWhy = g.refl->Name(r.pawn) + " has no Rotation with an int Yaw to face the head by";
                else
                    turn = head_bones::WorldTurn(yaw / kUnitsPerDegree, pose.yaw, pose.pitch, pose.roll, multiplier);
            }
            // With no facing the game's own place is put back, and the reason said.
            const std::string& applied = g_headTurner ? g_headTurner->Apply(v->object, turn) : g_boneTurner->Apply(v->object, turn);
            if (applied.empty()) {
                why = std::move(facingWhy);
            } else {
                said = &applied;
            }
        }
        SayOnce(g_headWhy, *said, "head");
    }
}

// The way the shot leaves the clean eye, and how far off what it meets is, where that is near.
struct Aimed {
    Vec3 dir;
    std::optional<double> along;
};
constexpr double kNearCm = 10000;

// Game thread, in the frame's CalcSceneView, with a view of it worked out that is as wide as the clean one. Nothing where
// the game has no crosshair, or none yet.
std::optional<Aimed> AimedNow(double reachCm, ue3lean::Trace* trace) {
    if (!g.profile.reticle || !g_drawn.valid) return std::nullopt;
    const profile::Reticle& ret = *g.profile.reticle;
    Vec3 dir = ue3reticle::RotatorBasis(g_drawn.clean).forward;
    if (g_reticle && !g_frames.empty()) {
        const Frame& f = *std::ranges::max_element(g_frames, {}, &Frame::drawnMs);
        if (g_reticle->trace) {
            trace = &*g_reticle->trace;
            trace->Set(f.roots.pawn ? f.roots.pawn : f.roots.controller);
        }
        if (!ret.positions.empty()) {
            std::string why;
            const auto screen = ScreenOf(ret, f.roots, why);
            const float* const at = screen ? PositionAt(f, ret.positions.front(), why) : nullptr;
            if (!at) return std::nullopt;
            dir = ue3reticle::ShotThrough(at[0], at[1], g_drawn.clean, ue3reticle::CanvasPicture((*screen)[0], (*screen)[1]),
                                          ue3reticle::CanvasSpace((*screen)[0], (*screen)[1]), g_tanH, g_tanV);
        }
    }
    if (!trace) return Aimed{dir, std::nullopt};
    const auto met = trace->Line({static_cast<float>(g_drawn.cleanEye.x), static_cast<float>(g_drawn.cleanEye.y), static_cast<float>(g_drawn.cleanEye.z)},
                                 {static_cast<float>(dir.x), static_cast<float>(dir.y), static_cast<float>(dir.z)}, static_cast<float>(reachCm));
    return Aimed{dir, met.queried && met.hit ? std::optional<double>(met.along) : std::nullopt};
}

// How deep 3D puts the crosshair: on what the shot meets, seen in the drawn view.
std::optional<ue3::Stereo::AimedAt> StereoAim() {
    const std::optional<Aimed> aim = AimedNow(kNearCm, g_lean ? &*g_lean : nullptr);
    if (!aim || !aim->along) return std::nullopt;
    const auto seen = ue3reticle::SeenOnPicture(g_drawn.cleanEye, aim->dir, *aim->along, g_drawn.eye, g_drawn.view, g_tanH, g_tanV);
    if (!seen || !(seen->ahead > 1)) return std::nullopt;
    return ue3::Stereo::AimedAt{static_cast<float>(seen->x), static_cast<float>(seen->y), seen->ahead};
}

// Has every mesh of the pawn and its weapon that the game draws at a FOV of its own drawn at the world's, by the
// component's own SetFOV(0), for a player inside the game: a lens has the one FOV. Out of it each gets the game's back.
void HoldOwnFovs(const Roots& r, bool inside) {
    const auto set = [&](std::uintptr_t component, float fov, std::string& why) {
        const std::uintptr_t fn = g.refl->FindCallable(g.refl->Class(component), "SetFOV", why);
        if (!fn) return false;
        std::vector<std::uint8_t> params(static_cast<std::size_t>(g.refl->PropertiesSize(fn)) + 16, 0);
        std::memcpy(params.data(), &fov, sizeof fov);
        CallProcessEvent(component, fn, params.data());
        return true;
    };
    std::string why;
    if (inside) {
        std::vector<std::uintptr_t> actors;
        if (r.pawn) actors.push_back(r.pawn);
        if (const std::uintptr_t weapon = r.pawn ? ObjectAt(r.pawn, "Weapon") : 0) actors.push_back(weapon);
        for (const ue3carry::FovPart& p : ue3carry::FovPartsOf(*g.refl, actors)) {
            if (!(p.fov > 0)) continue;
            const std::string name = g.refl->Name(p.component);
            if (!set(p.component, 0, why)) {
                why = name + " is drawn at a FOV of its own, " + std::to_string(p.fov) + ", and has no SetFOV (" + why + ")";
                continue;
            }
            const ue3carry::OwnFov own{p.component, g.refl->Mem().Or0<std::int32_t>(p.component + static_cast<std::uintptr_t>(g.refl->Offsets().objectIndex)),
                             static_cast<float>(p.fov)};
            if (ue3carry::TakeOwnFov(g_ownFovs, own))
                log::Line("vr: %s is drawn at the world's FOV and not at its own %.1f while the player is inside the game", name.c_str(), p.fov);
        }
    } else {
        for (const ue3carry::OwnFov& own : g_ownFovs) {
            if (g.refl->Object(own.index) != own.component) continue;
            const auto now = g.refl->FindProperty(g.refl->Class(own.component), "FOV");
            if (now && g.refl->Mem().Or0<float>(own.component + static_cast<std::uintptr_t>(now->offset)) == 0) set(own.component, own.game, why);
        }
        g_ownFovs.clear();
    }
    if (why != g_ownFovWhy && !why.empty()) log::Line("vr: %s", why.c_str());
    g_ownFovWhy = why;
}

// Each picture of another shape has its own: a game may take its FOV for the height.
ue3inside::Lens g_lens, g_glassLens;

// What a view that CalcSceneView has worked out is seen through, and where it lies in what it is drawn into.
std::optional<ue3::Stereo::Seen> SeenBy(void* view) {
    alignas(16) std::uint8_t bytes[kSceneViewSearch];
    if (!g_projectionAt || !ue3reticle::ReadStart(g.refl->Mem(), reinterpret_cast<std::uintptr_t>(view), bytes)) return std::nullopt;
    const auto* const m = reinterpret_cast<const float*>(bytes + *g_projectionAt);
    if (!ue3reticle::LooksLikeProjection(m)) return std::nullopt;
    const double tanH = 1.0 / m[0], tanV = 1.0 / m[5];
    std::optional<std::size_t> at = g_viewRectAt;
    if (!at || !ue3reticle::LooksLikeViewRect(reinterpret_cast<const float*>(bytes + *at), tanH, tanV))
        at = ue3reticle::FindViewRect(bytes, sizeof bytes, tanH, tanV);
    if (!at) return std::nullopt;
    const auto* const r = reinterpret_cast<const float*>(bytes + *at);
    return ue3::Stereo::Seen{tanH, tanV, r[0], r[1], r[2], r[3], reinterpret_cast<float*>(static_cast<std::uint8_t*>(view) + *at)};
}

// The fields of `controller`'s camera that its player's CalcSceneView takes the FOV and the picture's shape from.
struct EyeCamera {
    float *fov = nullptr, *defaultFov = nullptr;
    std::uint32_t* constrained = nullptr;
    std::uint32_t constrainedBit = 0;
};
std::optional<EyeCamera> EyeCameraOf(std::uintptr_t controller, std::string& why) {
    const auto& mem = g.refl->Mem();
    if (!controller) {
        why = "the local player has no controller";
        return std::nullopt;
    }
    EyeCamera out;
    const std::uintptr_t camera = ObjectAt(controller, "PlayerCamera");
    if (!camera) {
        const auto own = g.refl->FindProperty(g.refl->Class(controller), "FOVAngle");
        if (!own || own->type != "FloatProperty") {
            why = "the player has neither a camera nor a FOVAngle";
            return std::nullopt;
        }
        out.fov = reinterpret_cast<float*>(controller + static_cast<std::uintptr_t>(own->offset));
        return out;
    }
    why = WideCameraLayout(camera);
    if (!why.empty()) return std::nullopt;
    const WideView& w = g_wide;
    const bool locked = (mem.Or0<std::uint32_t>(camera + static_cast<std::uintptr_t>(w.locked)) & w.lockedMask) != 0;
    out.fov = reinterpret_cast<float*>(camera + static_cast<std::uintptr_t>(locked ? w.lockedFov : w.fov));
    out.defaultFov = reinterpret_cast<float*>(camera + static_cast<std::uintptr_t>(w.defaultFov));
    if (const auto shape = g.refl->FindProperty(g.refl->Class(camera), "bConstrainAspectRatio"); shape && shape->type == "BoolProperty")
        if (const auto bit = g.refl->BoolMask(*shape)) {
            out.constrained = reinterpret_cast<std::uint32_t*>(camera + static_cast<std::uintptr_t>(shape->offset));
            out.constrainedBit = *bit;
        }
    return out;
}

bool ReadGameFov(std::uintptr_t controller) {
    std::string why;
    const std::optional<EyeCamera> camera = EyeCameraOf(controller, why);
    if (camera) g_gameFovDeg = *camera->fov;
    return camera.has_value();
}

void* EyeView(std::uintptr_t player, const ue3::Stereo::Calc& calc, float* location, std::int32_t* rotation, double tanH) {
    std::string why;
    const std::optional<EyeCamera> camera = EyeCameraOf(ObjectAt(player, "Actor"), why);
    if (!camera) {
        g_stereo->CannotBeInside(why);
        return nullptr;
    }
    const bool glass = g_stereo->Inside() == ue3::Stereo::View::Glass;
    ue3inside::Lens& lens = glass ? g_glassLens : g_lens;
    void* view;
    {
        const float deg = static_cast<float>(lens.DegFor(tanH)), game = *camera->fov;
        g_gameFovDeg = game;
        const ue3wide::Held<float> fov(camera->fov, deg);
        std::optional<ue3wide::Held<float>> detail;
        // By the two together the engine picks how finely things are drawn.
        if (camera->defaultFov && game > 1) detail.emplace(camera->defaultFov, *camera->defaultFov * deg / game);
        std::optional<ue3wide::HeldOff> shape;
        if (camera->constrained) shape.emplace(camera->constrained, camera->constrainedBit);
        view = calc(location, rotation);
    }
    if (const auto seen = view ? SeenBy(view) : std::nullopt; seen && !lens.Drew(tanH, seen->tanH)) {
        char text[160];
        std::snprintf(text, sizeof text, "the game draws %.1f degrees wide where its camera is asked for %.1f", std::atan(seen->tanH) / ue3wide::kHalfRad,
                      std::atan(tanH) / ue3wide::kHalfRad);
        if (glass) g_stereo->NoGlass(text);
        else g_stereo->CannotBeInside(text);
    }
    return view;
}

// What the player looks through in the frame that is being drawn: a glass over what the game is aimed at, with the clean
// camera's own view in it. The head never steers that.
void LookThroughGlass(const Roots& roots, const Vec3& clean, const cu::FRotator& faces, double cmPerMetre) {
    const double times = TimesThroughGlass(roots);
    if (!g_stereo->KeepsGlass(times > 1)) return;
    const double reach = vr::kFarAimMetres * cmPerMetre;
    auto* const trace = g_vrAimTrace ? &*g_vrAimTrace : g_lean ? &*g_lean : nullptr;
    const Aimed aim = AimedNow(reach, trace).value_or(Aimed{ue3reticle::RotatorBasis(g_drawn.clean).forward, std::nullopt});
    const double depth = g_vrGlassDepth.Update(static_cast<float>(aim.along.value_or(reach) / cmPerMetre), NowMs()) * cmPerMetre;
    const cu::FRotator along = headset::Along({aim.dir.x, aim.dir.y, aim.dir.z}, faces);
    Standing& now = *g_standing;
    ue3::Stereo::Game::Glass through{vr::GlassLens(times),
                                     headset::GlassAt(now.eyes, now.head, {clean.x + aim.dir.x * depth, clean.y + aim.dir.y * depth, clean.z + aim.dir.z * depth},
                                                      cu::QuatFromEulerDeg(along.Pitch, along.Yaw, along.Roll), cmPerMetre)};
    if (!through.glass[0].shown) return;
    for (vr::Glass& glass : through.glass) glass.cross = g.profile.vr.glassCross;
    now.through = {ToUnits(along.Pitch), ToUnits(along.Yaw), ToUnits(along.Roll)};
    now.glass = through;
    static bool said = false;
    if (!std::exchange(said, true)) log::Line("vr: the game's zoom is seen in a round glass before the aim, %.2f times as large at first", times);
}

// Has what the HUD's draw puts on things in the world where the player sees them through the HUD's panel, and answers
// where each eye sees what the game is aimed at. What the game picks through the view stays by the clean one.
std::array<vr::Mark, 2> FinishInside(void* hud) {
    if (!g_standing || !ReadProjection(reinterpret_cast<std::uintptr_t>(hud))) return {};
    const Standing& s = *g_standing;
    const auto* const deep = reinterpret_cast<const float*>(reinterpret_cast<std::uintptr_t>(hud) + *g_projectionAt);
    if (const auto* picture = PictureRead()) {
        const double aspect = picture->backBufferWidth / picture->backBufferHeight;
        const headset::HudSight sight = headset::SightOfHud(g_stereo->HeadsetView(), g_stereo->HudView().panel, s.base, s.head, aspect);
        const cu::FRotator through = cu::QuatToRotator(sight.from.turn);
        const ue3inside::Matrix own = ue3inside::WorldToPicture(
            {s.at[0], s.at[1], s.at[2]}, ue3reticle::RotatorBasis({s.turned[0] / kUnitsPerDegree, s.turned[1] / kUnitsPerDegree, s.turned[2] / kUnitsPerDegree}),
            {deep[0], deep[5], deep[8], deep[9]}, deep);
        const ue3inside::Matrix panel = ue3inside::WorldToPicture(
            {sight.from.at.X, sight.from.at.Y, sight.from.at.Z}, ue3reticle::RotatorBasis({through.Pitch, through.Yaw, through.Roll}),
            ue3inside::LensOf(sight, aspect, {picture->picture.width / picture->backBufferWidth, picture->picture.height / picture->backBufferHeight}), deep);
        std::array<std::uint8_t, kSceneViewSearch> bytes;
        const std::size_t held = ue3reticle::ReadStart(g.refl->Mem(), reinterpret_cast<std::uintptr_t>(hud), bytes);
        const int found = ue3inside::Replace({static_cast<std::uint8_t*>(hud), held}, own, panel, {s.at[0], s.at[1], s.at[2]});
        static std::array<bool, 2> said{};
        if (!std::exchange(said[found > 0], true)) {
            if (found) log::Line("vr: the marks the HUD puts on the world go by the panel's view (%d matrices of the view)", found);
            else log::Line("vr: a frame's view does not hold its world-to-picture matrix, and the marks the HUD puts on the world stay by the clean view for it");
        }
    }
    if (s.glass) return {};
    const double cmPerMetre = 100 * g.profile.vr.scale;
    const double reach = vr::kFarAimMetres * cmPerMetre;
    auto* trace = g_vrAimTrace ? &*g_vrAimTrace : g_lean ? &*g_lean : nullptr;
    const std::optional<Aimed> aim = AimedNow(reach, trace);
    if (!aim) {
        g_vrDepth = {};
        return {};
    }
    const Vec3& from = g_drawn.cleanEye;
    return headset::AimMarks(s.eyes, {from.x, from.y, from.z}, {aim->dir.x, aim->dir.y, aim->dir.z}, cmPerMetre,
                             aim->along.value_or(reach), g_vrDepth, NowMs(), g.profile.vr.AimRing());
}

// 3D is an extra on top of tracking, like collision. Once there is an engine, which may be after Install.
void StartStereo() {
    std::string why = g.profile.stereo.off;
    if (why.empty() && !g_haveProcessEvent) why = "this build's ProcessEvent was not found";
    if (why.empty()) {
        try {
            const auto scale = [](void* view) -> std::optional<double> {
                if (!ReadProjection(reinterpret_cast<std::uintptr_t>(view)) || !(g_tanH > 0)) return std::nullopt;
                return 1 / g_tanH;
            };
            std::function<std::optional<ue3::Stereo::Game::Glass>()> glass;
            if (!g.profile.vr.glass.empty()) glass = [] { return g_standing ? g_standing->glass : std::nullopt; };
            g_stereo = new ue3::Stereo(*g.refl, *g.module, g_engine, g.profile.stereo.screenM * 100, g.profile.stereo.eyeByEye, &CallProcessEvent, scale, &StereoAim,
                                       ue3::Stereo::Game{&EyeView, &SeenBy, &FinishInside, glass});
            if (!g.profile.vr.off.empty()) g_stereo->CannotBeInside(g.profile.vr.off);
            if (!g.profile.modules.empty()) {
                const std::vector<std::uintptr_t> kept = ue3::FindSpeedBlur(g.refl->Mem(), *g.module);
                if (kept.size() == 1) g_stereo->KeepSpeedBlur(reinterpret_cast<ue3::SpeedBlur*>(kept[0]));
                else log::Line("3d: %zu places could be where the game keeps its speed blur, so the right eye has next to none of it", kept.size());
            }
            feature::On("stereo");
            return;
        } catch (const std::exception& e) {
            why = e.what();
        }
    }
    feature::Off("stereo", why);
}

}  // namespace

void Install(const ue3::Discovery& discovery, const cameraunlock::memory::LoadedModule& code, view::Trackers& trackers, const Config& config,
             const ue3::Reflection& refl, std::optional<std::uint32_t> processEventSlot,
             std::optional<ue3::LineCheck> lineCheck, const std::string& noLineCheck, std::optional<ue3::GfxFunctions> gfx,
             std::optional<CanvasCrosshair> canvas, profile::Profile profile) {
    g_trackers = &trackers;
    view::SetTrackingEnabled(config.enable_on_startup);
    view::SetWorldSpaceYaw(config.world_space_yaw);
    g.viewPointReturn = discovery.viewPointReturn;
    g.viewPointEvent = discovery.viewPointEvent;
    g.base = code.Map().base;
    g.module = &code.Map();
    g.code = &code;
    g.refl = &refl;
    const std::uint32_t slot = processEventSlot.value_or(0);
    g.paths = std::make_unique<ue3::PathReader>(refl, [](std::uintptr_t object, std::uintptr_t fn, std::uint8_t* params) {
        CallProcessEvent(object, fn, params);
    });
    if (!profile.eyeParameters.empty() || !profile.eyeAnchors.empty() || !profile.hideWhileTurned.empty())
        throw std::runtime_error("[[eye_parameter]], [[eye_anchor]] and [[hide_while_turned]] are UE4 and UE5 only; this is a UE3 game");
    if (profile.reticle && !profile.reticle->covers.empty()) throw std::runtime_error("[reticle] covers is UE4 and UE5 only; this is a UE3 game");
    g.profile = std::move(profile);
    ApplierOf(0);
    g_engine = ue3::FindEngine(refl);
    if (g_engine)
        log::Line("view: local players are told apart by %s's GamePlayers", refl.Name(g_engine).c_str());
    else
        log::Line("view: no Engine object is loaded, so every view takes player one's tracker");
    log::Line("profile: %s%s%s; engine gate paused (WorldInfo.Pauser) %s; %zu game gates", g.profile.source.c_str(),
              g.profile.name.empty() ? "" : ", ", g.profile.name.c_str(), g.profile.pausedGate ? "on" : "off",
              g.profile.gates.size());
    for (const profile::Gate& gate : g.profile.gates) {
        std::string unless;
        for (const ue::Path& path : gate.unless) unless += (unless.empty() ? ", unless " : " and ") + path.text;
        for (const ue::Path& path : gate.unlessAny) unless += (unless.empty() ? ", unless " : " or ") + path.text;
        log::Line("profile: gate %s holds the pose off as '%s'%s", gate.path.text.c_str(), gate.reason.c_str(), unless.c_str());
    }
    const ue3::Untraced untraced = lineCheck ? ue3::Untraced{} : ue3::WithoutLineCheck(g.profile, noLineCheck);
    const bool collision = lineCheck && g.profile.collision.enabled;
    if (collision && lineCheck->params) {
        // TRACE_World means nothing to this line check, so the profile says
        // what to trace against.
        const profile::Collision& c = g.profile.collision;
        if (!c.traceFlags || !c.traceFilter)
            throw std::runtime_error("profile " + g.profile.source +
                                     ": this build's line check takes a Params block, so [collision] needs trace_flags "
                                     "and trace_filter");
        g_lean.emplace(*lineCheck, *c.traceFlags, *c.traceFilter, static_cast<float>(c.radiusCm));
        log::Line("lean: kept %.0f cm off walls by the engine's line check, flags 0x%x, filter 0x%x", c.radiusCm,
                  *c.traceFlags, *c.traceFilter);
        feature::On("lean-collision");
    } else if (collision) {
        if (g.profile.collision.traceFilter)
            throw std::runtime_error("profile " + g.profile.source +
                                     ": [collision] trace_filter is for a line check that takes a Params block, and "
                                     "this build's does not");
        const std::uint32_t flags = g.profile.collision.traceFlags.value_or(ue3::kTraceWorld);
        g_lean.emplace(*lineCheck, flags, 0, static_cast<float>(g.profile.collision.radiusCm));
        log::Line("lean: kept %.0f cm off walls by the engine's line check, flags 0x%x", g.profile.collision.radiusCm, flags);
        feature::On("lean-collision");
    } else if (!untraced.collision.empty()) {
        feature::Off("lean-collision", untraced.collision);
    } else {
        log::Line("lean: the profile turns lean collision off");
        feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
    }
    if (!g.profile.position.horizon) log::Line("position: the lean follows the full view, not the horizon");
    if (g.profile.ads) {
        std::string any;
        for (const ue::Path& path : g.profile.ads->aiming) any += (any.empty() ? "" : " or ") + path.text;
        log::Line("ads: sights are up while %s; what that does is the player's aim mode", any.c_str());
        if (g.profile.adsForwardStopM > 0)
            log::Line("ads: a lean in stops %.2f m forward with the sights up", g.profile.adsForwardStopM);
        feature::On("ads");
    } else {
        feature::Off("ads", profile::OffReason(g.profile, "ads", "no profile says when the sights are up"));
    }
    g_processEventSlot = slot;
    g_haveProcessEvent = processEventSlot.has_value();
    if (g.profile.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
#if defined(_WIN64)
    (void)gfx;
#endif
    cameraunlock::hooks::InitializeHooksOrThrow();
    if (g_engine) StartStereo();
    const bool traced = g.profile.reticle && ue3::TracesAim(*g.profile.reticle);
    // A HUD widget can have no aim trace of its own. Use the game's actor trace
    // where available so a target in front of a wall sets the depth.
    if (!traced && g.profile.reticle && lineCheck && !lineCheck->params && lineCheck->traceActors)
        g_vrAimTrace.emplace(*lineCheck, lineCheck->traceActors, 0, 0.0f);
    if (!untraced.crosshair.empty()) {
        hold::Missing("crosshair", untraced.crosshair);
    } else if (traced && !g.profile.reticle->traceFlags && !lineCheck->traceActors) {
        hold::Missing("crosshair", "the flags a trace that takes actors in is built with were not found: " + lineCheck->actorsWhy);
    } else if (traced) {
        const profile::Reticle& ret = *g.profile.reticle;
        g_reticle.emplace();
        g_reticle->gWorld = lineCheck->gWorld;
        g_reticle->invoke = !ret.invoke.empty();
        g_reticle->native = !ret.native.empty();
        if (ret.draw) {
            g_reticle->drawOn = ue3::Holder(*ret.draw);
            const std::string& event = ret.draw->segments.back().names[0];
            g_reticle->drawName = refl.FindName(event);
            if (g_reticle->drawName < 0)
                throw std::runtime_error("profile " + g.profile.source + ": [reticle] draw names " + event +
                                         ", which is no name in this build");
        }
        g_reticle->failed.resize(ret.positions.size());
        g_reticle->halvesFailed.resize(ret.halves.size());
        std::uint32_t flags = ret.traceFlags.value_or(lineCheck->traceActors);
        std::uint32_t filter = 0;
        if (lineCheck->params) {
            if (!ret.traceFlags || !g.profile.collision.traceFilter)
                throw std::runtime_error("profile " + g.profile.source +
                                         ": this build's line check takes a Params block, so [reticle] needs trace_flags "
                                         "and [collision] trace_filter");
            filter = *g.profile.collision.traceFilter;
        }
        g_reticle->trace.emplace(*lineCheck, flags, filter, 0.0f);
#if !defined(_WIN64)
        if (g_reticle->invoke) {
            g_invokeReticle.emplace();
            g_invokeReticle->method = ret.invoke;
            g_invokeReticle->x = ret.invokeXy[0];
            g_invokeReticle->y = ret.invokeXy[1];
            log::Line("crosshair: the place in arguments %u and %u of every %s call into the game's Flash put on the "
                      "drawn view; the aim traced %.0f m with flags 0x%x while the view leans",
                      ret.invokeXy[0], ret.invokeXy[1], ret.invoke.c_str(), ret.distanceCm / 100, flags);
            feature::On("crosshair");
        }
#else
        if (g_reticle->native) {
            const ue3::TextUserResult found = ue3::FindTextUser(refl.Mem(), *g.module, *g.code, ret.native);
            const auto joined = [](const std::vector<std::string>& names) {
                std::string text;
                for (const std::string& name : names) text += (text.empty() ? "" : ".") + name;
                return text;
            };
            std::string position = joined(ret.nativePosition);
            for (const std::vector<std::string>& marker : ret.nativeMarkers) position += ", " + joined(marker);
            if (!found.fn) {
                // g_reticle stays, so nothing below reports the crosshair again;
                // with no detour nothing reads it.
                hold::Missing("crosshair", "the native naming " + ret.native + " was not found: " + found.why);
            } else {
                g_nativeReticle.emplace();
                cameraunlock::hooks::InstallHookOrThrow(found.fn, reinterpret_cast<void*>(&NativeReticleDetour),
                                                        reinterpret_cast<void**>(&g_nativeReticleOriginal), "the crosshair's native");
                log::Line("crosshair: the native at RVA 0x%llx, the one naming %s, has %s of the object it runs on put "
                          "on the drawn view (a %.0fx%.0f stage shown whole on the view) for the length of each call; the aim traced %.0f "
                          "m with flags 0x%x while the view leans",
                          static_cast<unsigned long long>(found.fn - g.base), ret.native.c_str(), position.c_str(),
                          ret.screen[0], ret.screen[1], ret.distanceCm / 100, flags);
                feature::On("crosshair");
            }
        }
#endif
    }
    if (g_reticle && (g_reticle->invoke || g_reticle->native)) {
        // Logged and turned on above.
    } else if (g_reticle && g.profile.reticle->eased) {
        const profile::Reticle& ret = *g.profile.reticle;
        g_eased.emplace();
        char screen[64];
        std::snprintf(screen, sizeof screen, "%.0fx%.0f", ret.screen[0], ret.screen[1]);
        const std::string on = ret.screenPaths.empty() ? std::string(screen)
                                                        : ret.screenPaths[0].text + " by " + ret.screenPaths[1].text;
        const std::string inset =
            ret.screenInset.empty() ? std::string("none") : ret.screenInset[0].text + " by " + ret.screenInset[1].text;
        log::Line("crosshair: %s (on a %s screen, inset %s) put where the aim lands in the drawn view once each view is "
                  "drawn, while %s is the middle; the aim traced %.0f m with flags 0x%x while the view leans",
                  ret.eased->text.c_str(), on.c_str(), inset.c_str(), ret.easedToward->text.c_str(),
                  ret.distanceCm / 100, ret.traceFlags.value_or(lineCheck->traceActors));
        feature::On("crosshair");
    } else if (g_reticle && g.profile.reticle->gfxMovie) {
        const profile::Reticle& ret = *g.profile.reticle;
        if (!g_haveProcessEvent)
            throw std::runtime_error("profile " + g.profile.source +
                                     ": [reticle] gfx_movie moves the clip through ProcessEvent, which was not found");
        g_gfxClip.emplace();
        log::Line("crosshair: the Scaleform clip %s%s%s names, in %s, put where the aim lands in the drawn view once "
                  "each view is drawn, at %s by %s stage units a window pixel; the aim traced %.0f m with flags 0x%x "
                  "while the view leans",
                  ret.gfxClip->text.c_str(), ret.gfxClipIndex ? " by " : "",
                  ret.gfxClipIndex ? ret.gfxClipIndex->text.c_str() : "", ret.gfxMovie->text.c_str(),
                  ret.gfxScale[0].text.c_str(), ret.gfxScale[1].text.c_str(), ret.distanceCm / 100,
                  ret.traceFlags.value_or(lineCheck->traceActors));
        g_gfxClip->with = MakeWithClips(ret.with);
        LogWithAndMarkers(ret);
        feature::On("crosshair");
    } else if (g.profile.reticle && g.profile.reticle->canvas) {
        if (!canvas)
            throw std::runtime_error("profile " + g.profile.source +
                                     ": [reticle] canvas needs the canvas's DeProject and DrawMaterialTile, which were "
                                     "not found");
        g_canvas = *canvas;
        log::Line("crosshair: the tiles %s draws centred on the canvas are moved to where %s, on the clean aim since "
                  "Canvas.DeProject is carried, lands in the drawn view",
                  canvas->functionName.c_str(), g.profile.reticle->point.c_str());
        feature::On("crosshair");
    } else if (g_reticle) {
        const profile::Reticle& ret = *g.profile.reticle;
        std::uint32_t flags = ret.traceFlags.value_or(lineCheck->traceActors);
        std::string positions;
        for (const ue::Path& path : ret.positions) positions += (positions.empty() ? "" : ", ") + path.text;
        for (const ue::Path& path : ret.halves)
            positions += (positions.empty() ? "" : ", ") + path.text + " (halved, its own screen)";
        char screen[64];
        std::snprintf(screen, sizeof screen, "%.0fx%.0f", ret.screen[0], ret.screen[1]);
        const std::string on = ret.screenPaths.empty() ? std::string(screen)
                                                        : ret.screenPaths[0].text + " by " + ret.screenPaths[1].text;
        log::Line("crosshair: %s (on a %s screen) put on the drawn view for the length of %s; the aim traced "
                  "%.0f m with flags 0x%x while the view leans",
                  positions.c_str(), on.c_str(), ret.draw->text.c_str(), ret.distanceCm / 100, flags);
        feature::On("crosshair");
    }
    else if (g.profile.reticle && g.profile.reticle->script) {
        if (!g_haveProcessEvent)
            throw std::runtime_error("[reticle] script moves the crosshair through ProcessEvent, which was not found");
        g_scriptCrosshairs.emplace();
        g_scriptCrosshairs->classes = g.profile.reticle->widgets;
        g_scriptCrosshairs->path = g.profile.reticle->object;
        g_scriptCrosshairs->distance = g.profile.reticle->distanceCm;
        g_scriptCrosshairs->lens = g.profile.reticle->lens;
        g_scriptCrosshairs->fitted = g.profile.reticle->fitted;
        std::string classes = g.profile.reticle->object ? "the GFxObject " + g.profile.reticle->object->text : "";
        for (const std::string& c : g_scriptCrosshairs->classes) classes += (classes.empty() ? "" : ", ") + c;
        if (const auto& l = g.profile.reticle->lens)
            log::Line("crosshair: the HUD reaches the screen through the profile's lens, x %.4f %+.4f u^2 %+.4f v^2, "
                      "y %.4f %+.4f u^2 %+.4f v^2", (*l)[0][0], (*l)[0][1], (*l)[0][2], (*l)[1][0], (*l)[1][1],
                      (*l)[1][2]);
        if (g_scriptCrosshairs->fitted)
            log::Line("crosshair: the HUD's stage is shown whole in a box of its own shape centred on the screen");
        log::Line("crosshair: %s moved onto the clean aim through its script SetPosition, %s", classes.c_str(),
                  g_lean ? "at the point down it where the lean's line check meets the level"
                         : "along its direction, since there is no line check: a lean leaves it off by the lean over "
                           "the distance to what is aimed at");
        g_scriptCrosshairs->with = MakeWithClips(g.profile.reticle->with);
        LogWithAndMarkers(*g.profile.reticle);
        feature::On("crosshair");
    }
#if !defined(_WIN64)
    else if (gfx && g.profile.reticle && !traced) {
        g_crosshairs.emplace();
        g_crosshairs->fn = *gfx;
        g_crosshairs->classes = g.profile.reticle->widgets;
        g_crosshairs->distance = g.profile.reticle->distanceCm;
        std::string classes;
        for (const std::string& c : g_crosshairs->classes) classes += (classes.empty() ? "" : ", ") + c;
        log::Line("crosshair: %s moved onto the clean aim through Scaleform, %s", classes.c_str(),
                  g_lean ? "at the point down it where the lean's line check meets the level, which sees no actors"
                         : "along its direction, since there is no line check: a lean leaves it off by the lean over "
                           "the distance to what is aimed at");
        feature::On("crosshair");
    }
    else if (!traced && g.profile.reticle && !g.profile.reticle->widgets.empty()) {
        // backend.cpp has said that its Scaleform functions are missing.
    }
#endif
    else if (!traced) {
        feature::Off("crosshair", profile::OffReason(g.profile, "crosshair", "no profile names the game's crosshair, so HeadStart leaves it where the game draws it"));
    }
#if defined(_WIN64)
    if (g.profile.hudProjection) {
        g_hudProjection.emplace();
        log::Line("hud projection: %s.%s is rebuilt with the head's pose after each %s, so the HUD's world-pinned "
                  "markers and prompts sit on their places in the drawn view",
                  g.profile.hudProjection->camera.text.c_str(), g.profile.hudProjection->viewProjection.c_str(),
                  g.profile.hudProjection->update.c_str());
    }
#endif
    const ue3carry::Invoke invoke = [](std::uintptr_t object, std::uintptr_t fn, std::uint8_t* params) {
        CallProcessEvent(object, fn, params);
    };
    g_carryInvoke = invoke;
    if (!g.profile.follows.empty()) {
        g_lights.emplace(refl, invoke);
        bool light = false;
        for (const profile::Follow& f : g.profile.follows) {
            if (f.light)
                log::Line("follow: %s moves with the head about the eye, by %.2f of its turn", f.component.text.c_str(),
                          config.light.multiplier);
            else
                log::Line("follow: %s is worn on the face and turns exactly with the view", f.component.text.c_str());
            light = light || f.light;
        }
        if (light)
            feature::On("light-follow");
        else
            feature::Off("light-follow", profile::OffReason(g.profile, "light-follow",
                                                            "the profile names only things worn on the face, no light"));
    } else {
        feature::Off("light-follow", profile::OffReason(g.profile, "light-follow", "no profile names a light that turns with the head"));
    }
    g_gunDeclared = g.profile.Shared::weapon.rfind("backend:", 0) == 0;
    if (!g.profile.weapon && !g_haveProcessEvent) {
        if (g_gunDeclared) ue3holds::GunInstallHold(true, false);
        else feature::Off("weapon-view", "no ProcessEvent was found to place the held weapon with, so it is drawn where the game puts it");
    } else if (!g.profile.weapon) {
        g_weapon.emplace(refl, invoke);
        g_weaponFound = true;
        g_gunHolds.emplace(g_gunDeclared);
        log::Line("weapon: the pawn's and its weapon's meshes drawn at a FOV of their own are looked for each frame and "
                  "turned about the eye for the draw");
    }
    if (g.profile.weapon) {
        g_weapon.emplace(refl, invoke);
        std::string parts;
        for (const ue::Path& p : g.profile.weapon->parts) parts += (parts.empty() ? "" : ", ") + p.text;
        log::Line("weapon: %s turned about the eye for the draw so the aim lands where the world puts it, through a "
                  "projection at %s%s%s",
                  parts.c_str(), g.profile.weapon->fov->text.c_str(),
                  g.profile.weapon->fovAspect > 0 ? ", which keeps its height on a wider picture" : "",
                  g.profile.weapon->narrowsWithZoom ? ", narrowed with the view's zoom" : "");
    }
    if (g.profile.head && g.profile.head->skelControl) {
        g_boneTurner.emplace(refl, invoke, g.profile.head->bone, g.profile.head->multiplier);
        log::Line("head: %s of %s turns with the head through the skel control its anim tree has on it, posed again "
                  "for this frame",
                  g.profile.head->bone.c_str(), g.profile.head->mesh.text.c_str());
        feature::On("head");
    } else if (g.profile.head) {
        g_headTurner.emplace(refl, invoke, g.profile.head->bone, g.profile.head->multiplier);
        log::Line("head: what hangs from %s of %s turns with the head, about the bone's joint, from the next tick",
                  g.profile.head->bone.c_str(), g.profile.head->mesh.text.c_str());
        feature::On("head");
    } else {
        feature::Off("head", profile::OffReason(g.profile, "head", "no profile names the character's head"));
    }
    if (g.profile.firstPerson) {
        const profile::FirstPerson& fp = *g.profile.firstPerson;
        if (fp.fov > 0)
            throw std::runtime_error("profile " + g.profile.source +
                                     ": [first_person] fov is not taken on UE3, where the eye keeps the game's FOV");
        g_eye.emplace(refl, invoke, fp.bone, fp.eyeOffsetM);
        g_firstPersonOn.store(fp.startOn);
        std::string hidden = fp.bone;
        for (const ue::Path& c : fp.hideComponents) hidden += ", " + c.text;
        log::Line("first person: the view is drawn from %s of %s, %.2f m right, %.2f up, %.2f forward, at the game's FOV "
                  "and near clip, hiding %s%s; %s at start, FirstPersonKey switches it",
                  fp.bone.c_str(), fp.body.text.c_str(), fp.eyeOffsetM[0], fp.eyeOffsetM[1], fp.eyeOffsetM[2],
                  hidden.c_str(), fp.faceView.empty() ? "" : ", the body facing the view", fp.startOn ? "on" : "off");
        feature::On("first-person");
    } else {
        feature::Off("first-person", profile::OffReason(g.profile, "first-person", "no profile puts the view at the character's eyes"));
    }

    // CalcSceneView first, so no view point call is ever taken before the
    // frame's draw can be told from the others.
#if defined(_WIN64)
    cameraunlock::hooks::InstallHookOrThrow(discovery.calcSceneView, reinterpret_cast<void*>(&CalcSceneViewDetour),
                                            reinterpret_cast<void**>(&g_calcSceneViewOriginal), "CalcSceneView");
#else
    if (discovery.drawReturn) {
        g_drawReturn = discovery.drawReturn;
        log::Line("view: CalcSceneView takes no view element drawer here, so the frame's draw is the call returning to "
                  "RVA 0x%llx", static_cast<unsigned long long>(discovery.drawReturn - g.base));
        cameraunlock::hooks::InstallHookOrThrow(discovery.calcSceneView, reinterpret_cast<void*>(&CalcSceneViewNoDrawerDetour),
                                                reinterpret_cast<void**>(&g_calcSceneViewNoDrawerOriginal), "CalcSceneView");
    } else if (discovery.stereoPass) {
        log::Line("view: CalcSceneView takes a stereo pass after the view element drawer here");
        cameraunlock::hooks::InstallHookOrThrow(discovery.calcSceneView, reinterpret_cast<void*>(&CalcSceneViewStereoDetour),
                                                reinterpret_cast<void**>(&g_calcSceneViewStereoOriginal), "CalcSceneView");
    } else {
        cameraunlock::hooks::InstallHookOrThrow(discovery.calcSceneView, reinterpret_cast<void*>(&CalcSceneViewDetour),
                                                reinterpret_cast<void**>(&g_calcSceneViewOriginal), "CalcSceneView");
    }
#endif
#if defined(_WIN64)
    if (discovery.viewPointEvent) {
        // Named before the detour goes in: from then on a draw event asks whether ProcessEvent is detoured.
        g_processEventTarget = discovery.getPlayerViewPoint;
        cameraunlock::hooks::InstallHookOrThrow(discovery.getPlayerViewPoint, reinterpret_cast<void*>(&ProcessEventDetour),
                                                reinterpret_cast<void**>(&g_processEventOriginal), "ProcessEvent");
    } else
#endif
        cameraunlock::hooks::InstallHookOrThrow(discovery.getPlayerViewPoint, reinterpret_cast<void*>(&ViewPointDetour),
                                                reinterpret_cast<void**>(&g_viewPointOriginal), "GetPlayerViewPoint");
    if (g_canvas) {
        g_deprojectReturn = g_canvas->deproject.returnTo;
        cameraunlock::hooks::InstallHookOrThrow(g_canvas->deproject.fn, reinterpret_cast<void*>(&DeprojectDetour),
                                                reinterpret_cast<void**>(&g_deprojectOriginal), "FSceneView::DeprojectFVector2D");
        log::Line("aim: Canvas.DeProject hands script the clean view: FSceneView::DeprojectFVector2D at RVA 0x%llx is "
                  "detoured, and its call from UCanvas::execDeProject (returning to RVA 0x%llx) is carried",
                  static_cast<unsigned long long>(g_canvas->deproject.fn - g.base),
                  static_cast<unsigned long long>(g_canvas->deproject.returnTo - g.base));
        cameraunlock::hooks::InstallHookOrThrow(g_canvas->drawTile.fn, reinterpret_cast<void*>(&DrawTileDetour),
                                                reinterpret_cast<void**>(&g_drawTileOriginal), "UCanvas::execDrawMaterialTile");
        log::Line("crosshair: UCanvas::execDrawMaterialTile at RVA 0x%llx detoured; FFrame Code +0x%x",
                  static_cast<unsigned long long>(g_canvas->drawTile.fn - g.base),
                  static_cast<unsigned>(g_canvas->drawTile.frameCode));
    }
    log::Line("view: detoured CalcSceneView at RVA 0x%llx and %s at RVA 0x%llx; the pose goes into "
              "the call that returns to RVA 0x%llx while CalcSceneView is drawing the frame",
              static_cast<unsigned long long>(discovery.calcSceneView - g.base),
              discovery.viewPointEvent ? "ProcessEvent (the GetPlayerViewPoint event's parameters)" : "GetPlayerViewPoint",
              static_cast<unsigned long long>(discovery.getPlayerViewPoint - g.base),
              static_cast<unsigned long long>(discovery.viewPointReturn - g.base));
}

void ToggleFirstPerson() {
    if (!g_eye) {
        log::Line("hotkey: first person is not running in this game");
        return;
    }
    const bool on = !g_firstPersonOn.load();
    g_firstPersonOn.store(on);
    log::Line("hotkey: first person %s", on ? "on" : "off");
}

#ifdef UHT_DEV_INPUT
void DevWatchFrom(const std::wstring& dir) { g_devDir = dir; }
#endif

}  // namespace uht::ue3view
