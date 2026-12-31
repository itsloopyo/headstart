// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <iterator>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cameraunlock/camera/viewmodel_fov.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/math/angle_utils.h>

#include "abzu_steering.h"
#include "ascent_steering.h"
#include "gta_trilogy_steering.h"
#include "weird_west_steering.h"
#include "aim_hold.h"
#include "aim_point.h"
#include "camera_view.h"
#include "feature_log.h"
#include "eye_follow.h"
#include "follow.h"
#include "hands.h"
#include "held.h"
#include "foreground_hook.h"
#include "head_bones.h"
#include "hide_while_turned.h"
#include "left_out.h"
#include "skeleton.h"
#include "head_online.h"
#include "panel_view.h"
#include "pose.h"
#include "game_fov.h"
#include "pose_applier.h"
#include "ue_frame.h"
#include "ue_marker.h"
#include "lean_trace.h"
#include "wall_hold.h"
#include "gfx_movie.h"
#include "given_view.h"
#include "vr/headset.h"
#include "headset_math.h"
#include "hud_texture.h"
#include "im2d_quads.h"
#include "ue_dev_console.h"
#include "ue_engine.h"
#include "screen_cover.h"
#include "screen_position.h"
#include "profile.h"
#include "stereo_view.h"
#include "ue_path.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/umg_crosshair.h>
#include "view_first_person.h"
#include "view_fov.h"
#include "view_gates.h"
#include "runtime_hooks.h"
#include "view_point_watch.h"
#include "process_event_hook.h"
#include "view_scene.h"
#include "weapon_pose.h"
#include "weapon_view_fov.h"

namespace uht::view {

namespace viewmodel = ::cameraunlock::camera::viewmodel;

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

constexpr auto kDefaultsWait = std::chrono::minutes(3);
constexpr auto kDefaultsLookEvery = std::chrono::seconds(1);

// A backend loaded while the game is still starting can finish discovery
// before the engine has made the class defaults a mover calls through. Wait for
// them; past the wait the mover's own check says which one is missing.
void WaitForDefaults(const ue::Discovery& discovery, const std::vector<std::string>& paths) {
    const auto missing = [&] {
        const auto found = discovery.objects.FindPaths(paths);
        return std::find(found.begin(), found.end(), std::uintptr_t{0}) != found.end();
    };
    if (!missing()) return;
    std::string names;
    for (const auto& p : paths) names += (names.empty() ? "" : ", ") + p;
    log::Line("startup: waiting for the engine to create %s", names.c_str());
    const auto started = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - started < kDefaultsWait) {
        std::this_thread::sleep_for(kDefaultsLookEvery);
        if (!missing()) {
            log::Line("startup: they exist after %lld ms",
                      static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - started).count()));
            return;
        }
    }
}

using ViewPointFn = void(__fastcall*)(std::uintptr_t controller, void* outLocation, void* outRotation);

// Every distinct implementation a build's controllers use gets its own detour,
// because an override that calls its parent directly would otherwise re-enter
// the wrong trampoline.
constexpr std::size_t kMaxTargets = 8;
std::array<ViewPointFn, kMaxTargets> g_original{};

// What Install found of the build and was given, read by every render call.
struct State {
    const ue::Discovery* d = nullptr;
    const cameraunlock::memory::LoadedModule* code = nullptr;
    Trackers* trackers = nullptr;
    std::unique_ptr<cu::Reflection> refl;
    cu::ScriptFunction getFrameCount;
    std::uintptr_t kismetSystem = 0;
    std::size_t frameCountSize = 0;
    cu::ScriptFunction getRealTimeSeconds;  // where the build has no GetFrameCount
    std::uintptr_t gameplayStatics = 0;     // the same
    std::ptrdiff_t rotationAfterLocation = 0;
    std::ptrdiff_t fovAfterLocation = 0;
    profile::Profile profile;
    cu::ScriptFunction actorRotation;
    // LocalPlayer.AspectRatioAxisConstraint, which says what MinimalViewInfo.FOV measures
    // (MeasuredFov); -1 where it is not reflected, and GameFov is then not drawn.
    std::int32_t aspectConstraint = -1;
    // The game's values of AspectRatio_MaintainYFOV, MaintainXFOV, MajorAxisFOV and
    // BestAxisFOV, in the order of kMaintainYFov, kMaintainXFov, kMajorAxisFov and
    // kBestAxisFov. Only The Ascent's engine is known to have the last; -1 without it.
    std::array<std::int64_t, 4> aspectAxes{-1, -1, -1, -1};
    // MinimalViewInfo.AspectRatio from Location; 0 where it is not reflected.
    std::ptrdiff_t aspectRatioAfterLocation = 0;
    // MinimalViewInfo.bConstrainAspectRatio's byte from Location and its bit; no bit where it
    // is not reflected.
    std::ptrdiff_t constrainAfterLocation = 0;
    std::uint8_t constrainBit = 0;
    // MaintainYFOV takes the FOV as horizontal at the view info's AspectRatio (MeasuredFov),
    // unless the game turns kMaintainYFovSwitch on.
    bool fovAtViewAspect = false;
};
State g;
std::optional<Scene> g_scene;
std::optional<aim_point::Traced> g_aimPoint;
std::optional<Gates> g_gates;
std::array<std::optional<PoseApplier>, Trackers::kMaxPlayers> g_appliers;
// GameFov per player, and the FOV the game thread last drew each player's view at for the
// frame's repeat calls and other threads (0 for the game's own, as read).
std::array<std::optional<view::FovOverride>, Trackers::kMaxPlayers> g_fov;
std::array<std::atomic<float>, Trackers::kMaxPlayers> g_drawnFov{};
std::optional<cu::UmgCrosshairMover> g_reticle;
// The same for as long as the player stands inside the game: it holds what is the crosshair alone off the screen.
std::optional<cu::UmgCrosshairMover> g_reticleAway;
std::optional<reticle::ScreenCover> g_cover;
std::optional<reticle::ScreenPosition> g_screen;
std::optional<reticle::HudTexture> g_hudTexture;
std::optional<reticle::Im2dQuads> g_im2d;
std::optional<reticle::MovieMover> g_movie;
std::optional<aim::Marker> g_marker;
std::optional<lean::Trace> g_lean;
std::optional<follow::Carrier> g_follow;
// Never deleted: at the end of the process it would wait for the GPU while Windows holds the loader lock.
eyes::Stereo* g_stereo = nullptr;
headset::Headset* g_headset = nullptr;
std::optional<hands::Grower> g_hands;  // [vr] hands, made when VR is first up
std::optional<weapon::Poser> g_weapon;
std::optional<weapon::ViewFov> g_weaponViewFov;
// [weapon] fov_collection: read, never written.
std::optional<weapon::ViewFov> g_weaponCollection;
std::optional<eye::Followers> g_eyeFollowers;
// Game thread: why each [[eye_parameter]] material last did not read, and whether the lean
// is held off for what follows the eye, so each is said as it changes.
std::vector<std::string> g_eyeUnread;
bool g_eyeLeanHeld = false;
// The pass that poses the character's bones after its animation, for the head
// turn and a module's own posing; made by the first that needs it.
std::optional<skeleton::Animator> g_animator;
std::optional<held::Turner> g_held;  // [held]
std::optional<head::Turner> g_head;
std::optional<follow::Reseater> g_headPieces;  // only for a profile with [head] pieces
std::optional<head_online::Carrier> g_online;
// [head] view_carries, as its Pitch, Yaw and Roll paths, and what was taken off
// each player's view on the game thread's last render call, for the repeat
// calls of that frame and for workers.
std::array<ue::Path, 3> g_carriesAxes;
bool g_carries = false;
SRWLOCK g_carriedLock = SRWLOCK_INIT;
std::array<cu::FRotator, Trackers::kMaxPlayers> g_carried{};
std::optional<FirstPersonCamera> g_firstPerson;
std::optional<first_person::BodyTurner> g_bodyTurner;
// [first_person] aim_by_camera_view: the getter, the camera managers' vtables looked at for it,
// each player's manager on the last drawn frame, and the view each was last given. Game thread.
std::optional<camera_view::Getter> g_cameraView;
std::vector<std::uintptr_t> g_cameraVtables;
// Whether each return address into a caller of the getter is of one that gets the eye.
std::unordered_map<std::uintptr_t, bool> g_cameraCallers;
std::array<std::uintptr_t, Trackers::kMaxPlayers> g_cameraManagers{};
std::array<std::vector<std::uint8_t>, Trackers::kMaxPlayers> g_eyeViews;
// [reticle] height: why the crosshair was last left to the game, so it is said once.
std::string g_heightWhy;
// [[hide_while_turned]], one a section.
std::vector<hide_while_turned::Hider> g_hideWhileTurned;

// [stereo] without.
std::optional<eyes::LeftOut> g_leftOut;
// MinimalViewInfo.ForegroundFOV is reflected and the weapon's projection is turned (foreground_hook.h).
bool g_foreground = false;
std::atomic<HWND> g_gameWindow{nullptr};

// The frame each player last had a render call in.
std::array<std::int64_t, Trackers::kMaxPlayers> g_frames{};
std::array<headset::WorldClock, Trackers::kMaxPlayers> g_worldClock{};

SRWLOCK g_callerLock = SRWLOCK_INIT;
std::unordered_map<std::uintptr_t, bool> g_callerIsRender;

// UE5 keeps its vectors and rotators in doubles, UE4 in floats.
bool DoubleReals() { return g.d->layout.realSize == 8; }

// The shared animation pass, made on first use; each user's bone is one it
// may check a mesh's bone arrays on, so a mesh that has any of them is posed.
skeleton::Animator& AnimatorWith(const ue::Discovery& discovery, const std::string& bone) {
    if (g_animator) g_animator->AddProbe(bone);
    else g_animator.emplace(discovery, *g.refl, bone);
    return *g_animator;
}

bool IsRenderCaller(std::uintptr_t returnAddress) {
    AcquireSRWLockShared(&g_callerLock);
    const auto it = g_callerIsRender.find(returnAddress);
    const bool known = it != g_callerIsRender.end();
    const bool render = known && it->second;
    ReleaseSRWLockShared(&g_callerLock);
    if (known) return render;

    const std::uintptr_t root = g.code->RootOf(returnAddress);
    const bool isRender = root && g.d->renderFunctions.count(root);
    AcquireSRWLockExclusive(&g_callerLock);
    g_callerIsRender.emplace(returnAddress, isRender);
    ReleaseSRWLockExclusive(&g_callerLock);
    const std::uintptr_t base = g.code->Map().base;
    log::Line("view: GetPlayerViewPoint called from RVA 0x%llx in the function at RVA 0x%llx: %s",
              static_cast<unsigned long long>(returnAddress - base),
              static_cast<unsigned long long>(root ? root - base : 0),
              isRender ? "a LocalPlayer function, the render view" : "gameplay, no head pose");
    return isRender;
}

// A FOV outside these is not one: the out parameters are then not a view info's.
constexpr float kLeastViewInfoFov = 5.0f;
constexpr float kMostViewInfoFov = 170.0f;

bool LooksLikeViewInfo(void* outLocation, void* outRotation) {
    const auto loc = reinterpret_cast<std::uintptr_t>(outLocation);
    if (reinterpret_cast<std::uintptr_t>(outRotation) - loc != static_cast<std::uintptr_t>(g.rotationAfterLocation))
        return false;
    const float fov = ReadAt<float>(loc + g.fovAfterLocation);
    return std::isfinite(fov) && fov > kLeastViewInfoFov && fov < kMostViewInfoFov;
}

// Repeat render calls within one frame are told apart from the next frame by
// GFrameCounter where the build reflects KismetSystemLibrary::GetFrameCount.
// Older builds (4.12 has none) take a call with the same clean view inside
// this window of the last computed one as a repeat.
constexpr double kSameFrameMs = 1.0;

// With VR up such a build's frames are counted by the world's clock, which goes on while the game is paused. It moves as
// the world ticks, before a frame's first view is asked for, and stands still until its interface has been laid out. It
// still stands while the next frame's clicks and keys are handed to the interface, so what a game's own code asks for from
// there is taken for a mark, unless it is one of the engine's functions that pick (PanelView::Picks).
bool CountsFrames() { return g.kismetSystem || g.gameplayStatics; }

bool ClockStands(int player, std::uintptr_t controller) {
    cu::ScriptFunction::Frame f(g.getRealTimeSeconds);
    f.Set("WorldContextObject", controller);
    f.Call(g.gameplayStatics);
    return g_worldClock[static_cast<std::size_t>(player)].Stands(f.Get<float>("ReturnValue"), g_frames[static_cast<std::size_t>(player)]);
}

// An applier is made, and its port opened, the first time it is asked for: player one's by
// Install, before any detour is in, and another player's on the game thread, on that
// player's first frame.
PoseApplier& ApplierOf(int player) {
    auto& a = g_appliers[static_cast<std::size_t>(player)];
    if (!a) {
        a.emplace(g.trackers->Of(player));
        a->SetZoomCompensation(g.profile.zoom.enabled);
        a->SetHorizonLean(g.profile.position.horizon);
        if (g.profile.adsForwardStopM > 0) a->SetForwardStop(static_cast<float>(g.profile.adsForwardStopM));
        g_fov[static_cast<std::size_t>(player)].emplace(
            player == 0 ? std::string("the view") : "player " + std::to_string(player + 1) + "'s view", g.profile.keepGameFov);
    }
    return *a;
}

// Set while the crosshair is placed: the engine's projection it calls asks for
// the view point again, and that ask is this frame's, however long the trace
// before it took (a build with no GetFrameCount knows a repeat only by time).
thread_local bool t_placingCrosshair = false;

struct PlacingCrosshair {
    PlacingCrosshair() { t_placingCrosshair = true; }
    ~PlacingCrosshair() { t_placingCrosshair = false; }
    PlacingCrosshair(const PlacingCrosshair&) = delete;
    PlacingCrosshair& operator=(const PlacingCrosshair&) = delete;
};

bool SameFrame(int player, std::uintptr_t controller, const PoseApplier& applier) {
    if (t_placingCrosshair || (g_stereo && g_stereo->RightEye())) return true;
    if (!g.kismetSystem) return g.gameplayStatics && g_headset->Up() ? ClockStands(player, controller) : applier.MsSinceComputed() < kSameFrameMs;
    cu::ScriptFunction::Frame f(g.getFrameCount);
    f.Call(g.kismetSystem);
    std::int64_t& last = g_frames[static_cast<std::size_t>(player)];
    const std::int64_t previous = last;
    last = g.frameCountSize == 8 ? f.Get<std::int64_t>("ReturnValue") : f.Get<std::int32_t>("ReturnValue");
    return last == previous;
}

// False when the pose turns only the character's head ([head] camera = false)
// and the view is the game's camera, not the character's eyes.
bool ViewTakesPose(bool firstPerson) { return firstPerson || !g.profile.head || g.profile.head->camera; }

cu::FVector Forward(const cu::FRotator& facing) {
    return cu::QuatRotateVec(cu::QuatFromEulerDeg(facing.Pitch, facing.Yaw, facing.Roll), {1, 0, 0});
}

// What the profile's [collision] line_function is called on this frame; 0
// without one, or when its path reads none. Before the player is in a world
// the path reads none in the GTA Trilogy (the game mode owns no interface
// yet), so a miss is logged only once the player is there.
std::uintptr_t LineOn(const Roots& roots) {
    if (!g.profile.collision.line) return 0;
    static bool missLogged = false;
    std::string why;
    const auto v = g_scene->Read(g.profile.collision.line->on, roots, why);
    const char* path = g.profile.collision.line->on.text.c_str();
    if (v && v->kind == ue::Value::Kind::Object && v->object) return v->object;
    if (roots.pawn && !missLogged) {
        const char* what = !why.empty() ? why.c_str() : v && v->kind == ue::Value::Kind::Object ? "null" : "not an object";
        log::Line("lean: %s reads no object with the player in the world (%s), so leans are not kept out of walls "
                  "while it does not", path, what);
        missLogged = true;
    }
    return 0;
}

// Where the lean's world query says the line first meets the world; nothing
// when it meets nothing, or the build has no query.
std::optional<cu::FVector> LeanLine(const cu::FVector& from, const cu::FVector& to) {
    return g_lean ? g_lean->Line(from, to) : std::optional<cu::FVector>{};
}

// Player one's clean and drawn views of the last frame that took the head pose. Game thread.
struct StereoViews {
    cu::FVector clean;
    cu::FRotator facing;
    cu::FVector drawn;
    cu::FRotator turned;
};
std::optional<StereoViews> g_stereoViews;

// Where the eyes of a player who stands inside the game are, in the frame that is being drawn. Game thread.
std::optional<std::array<headset::Place, 2>> g_standing;

// Game thread. What the eyes saw in the last frame that was drawn for them, with the clean eye it was for; and the clean
// eye now, and the view that was handed out for it, in a call that is not for an eye.
struct SeenFrom {
    std::array<headset::Place, 2> eyes;
    vr::View view;
    headset::Place clean;
};
std::optional<SeenFrom> g_seenFrom;
struct AskedFrom {
    headset::Place clean;
    cu::FVector at;
    cu::FRotator facing;
};
std::optional<AskedFrom> g_askedFrom;

// Game thread.
std::optional<headset::HudSights> g_hudSight;
std::optional<cu::FQuat4d> g_vrBody;
vr::AimLimits g_aimLimits;
vr::AimDepth g_vrDepth;
vr::Zoom g_vrZoom;
vr::GlassDepth g_glassDepth;
std::optional<panel::PanelView> g_panelView;

bool HasModule(const char* name);

// The game has a crosshair of its own that says where it is aimed.
bool HasCrosshair() { return g.profile.reticle || g.profile.crosshair.rfind("backend:", 0) == 0; }

// A player who stands inside the game is shown its aim.
bool MarksAimInside() { return HasCrosshair() || g.profile.vr.aimMark; }

constexpr double kStereoAimCm = 10000;
cu::FVector FarAlong(const cu::FVector& from, const cu::FRotator& facing) {
    const cu::FVector f = Forward(facing);
    return {from.X + f.X * kStereoAimCm, from.Y + f.Y * kStereoAimCm, from.Z + f.Z * kStereoAimCm};
}

// How deep 3D puts the crosshair: on what the clean aim meets, seen in the drawn view. Nothing where
// the frame has no crosshair, or its shot meets nothing within kStereoAimCm.
std::optional<eyes::AimedAt> StereoAim(double scaleX, double scaleY) {
    if (!g_stereoViews || !(HasCrosshair() || (g_marker && ApplierOf(0).MarkerOpacity() > 0))) return std::nullopt;
    const StereoViews& v = *g_stereoViews;
    const std::optional<cu::FVector> hit = LeanLine(v.clean, FarAlong(v.clean, v.facing));
    if (!hit) return std::nullopt;
    const cu::FVector at = cu::QuatRotateVec(cu::QuatInv(cu::QuatFromEulerDeg(v.turned.Pitch, v.turned.Yaw, v.turned.Roll)),
                                             {hit->X - v.drawn.X, hit->Y - v.drawn.Y, hit->Z - v.drawn.Z});
    if (!(at.X > 1)) return std::nullopt;
    return eyes::AimedAt{static_cast<float>(0.5 + 0.5 * scaleX * at.Y / at.X), static_cast<float>(0.5 - 0.5 * scaleY * at.Z / at.X), at.X};
}

// What the player sees, for the view the game has just worked out for itself.
std::optional<eyes::Seen> StereoSeen() {
    const std::optional<AskedFrom> asked = std::exchange(g_askedFrom, std::nullopt);
    if (!asked || !g_seenFrom) return std::nullopt;
    const auto now = [&](std::size_t i) { return headset::Carried(g_seenFrom->eyes[i], g_seenFrom->clean, asked->clean); };
    return eyes::Seen{asked->at, Forward(asked->facing), headset::SeenBy(g_seenFrom->view, {now(0), now(1)})};
}

// The game window's client area; nothing before the window is known, or
// while it has no area (minimised).
std::optional<SIZE> GameWindowSize() {
    RECT rc{};
    const HWND window = g_gameWindow.load();
    if (!window || !GetClientRect(window, &rc) || rc.right <= 0 || rc.bottom <= 0) return std::nullopt;
    return SIZE{rc.right, rc.bottom};
}

// The character's head turns by the pose the view was given, laid on the way
// the character faces, and with [head] lean_from the body leans by `lean`,
// the lean drawn at a first-person eye.
void TurnHead(const PoseApplier& applier, const Roots& roots, const cu::FVector& lean) {
    pose::HeadPose pose;
    if (!applier.Last(pose)) return;
    const std::uintptr_t mesh = g_scene->ObjectOf(g.profile.head->mesh, roots, kSkinnedMeshComponent);
    if (!mesh) return;
    cu::ScriptFunction::Frame facing(g.actorRotation);
    facing.Call(roots.pawn);
    const double yaw = DoubleReals() ? facing.Get<cu::FRotator>("ReturnValue").Yaw
                                     : facing.Get<std::array<float, 3>>("ReturnValue")[1];
    g_head->Want(mesh, head_bones::WorldTurn(yaw, pose.yaw, pose.pitch, pose.roll, g.profile.head->multiplier), lean);
}

// The turn the game's own camera added to the view this frame ([head]
// view_carries); none where the path does not read, which is logged once.
cu::FRotator CarriedTurn(const Roots& roots) {
    static std::string logged;
    cu::FRotator out{0, 0, 0};
    double* axes[3] = {&out.Pitch, &out.Yaw, &out.Roll};
    for (std::size_t i = 0; i < 3; ++i) {
        std::string why;
        const auto v = g_scene->Read(g_carriesAxes[i], roots, why);
        if (v && v->kind == ue::Value::Kind::Real) {
            *axes[i] = v->real;
            continue;
        }
        const std::string line = g_carriesAxes[i].text + (why.empty() ? " is not a number" : ": " + why);
        if (line != logged) log::Line("view: the game's own turn is not taken off the view: %s", line.c_str());
        logged = line;
        return {0, 0, 0};
    }
    if (!logged.empty()) log::Line("view: the game's own turn, %s, is taken off the view again", g.profile.head->viewCarries->text.c_str());
    logged.clear();
    return out;
}

void TakeOff(cu::FRotator& rotation, const cu::FRotator& carried) {
    rotation.Pitch -= carried.Pitch;
    rotation.Yaw -= carried.Yaw;
    rotation.Roll -= carried.Roll;
}

cu::FRotator LastCarried(int player) {
    AcquireSRWLockShared(&g_carriedLock);
    const cu::FRotator c = g_carried[static_cast<std::size_t>(player)];
    ReleaseSRWLockShared(&g_carriedLock);
    return c;
}

void KeepCarried(int player, const cu::FRotator& carried) {
    AcquireSRWLockExclusive(&g_carriedLock);
    g_carried[static_cast<std::size_t>(player)] = carried;
    ReleaseSRWLockExclusive(&g_carriedLock);
}

// ViewShapeLine, once for each player each time the window, its constraint or the view's
// own aspect ratio changes: a picture the player calls stretched is read off it.
void LogViewShape(int player, std::uint8_t constraint, bool constrained, float viewAspect, const SIZE& window) {
    static std::array<std::atomic<std::uint64_t>, Trackers::kMaxPlayers> said{};
    const bool ratio = std::isfinite(viewAspect) && viewAspect > 0 && viewAspect < 1000;
    const std::uint64_t aspect = !constrained ? 0 : ratio ? static_cast<std::uint64_t>(std::lround(viewAspect * 1000)) : 0x7fffff;
    const std::uint64_t shape = (static_cast<std::uint64_t>(window.cx & 0xffff) << 48) |
                                (static_cast<std::uint64_t>(window.cy & 0xffff) << 32) |
                                (static_cast<std::uint64_t>(constraint) << 24) | (constrained ? 1ull << 23 : 0) | aspect;
    if (said[static_cast<std::size_t>(player)].exchange(shape) == shape) return;
    long screenWidth = 0, screenHeight = 0;
    MONITORINFO monitor{sizeof monitor};
    if (const HWND w = g_gameWindow.load(); w && GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &monitor)) {
        screenWidth = monitor.rcMonitor.right - monitor.rcMonitor.left;
        screenHeight = monitor.rcMonitor.bottom - monitor.rcMonitor.top;
    }
    log::Line("view: player %d: %s", player + 1,
              ViewShapeLine(constraint, constrained, viewAspect, window.cx, window.cy, screenWidth, screenHeight).c_str());
}

// Game thread. Whether the game turns kMaintainYFovSwitch on; taken as off, the engine's default, with a
// line saying so, where it cannot be asked.
bool MaintainYFovSwitchOn() {
    try {
        const cu::ScriptFunction get(*g.refl, g.d->processEvent, "/Script/Engine.KismetSystemLibrary:GetConsoleVariableIntValue");
        const std::uintptr_t library = g.d->objects.FindPath("/Script/Engine.Default__KismetSystemLibrary");
        if (!library) throw std::runtime_error("KismetSystemLibrary is not loaded");
        const std::string_view text = kMaintainYFovSwitch;
        const std::wstring wide(text.begin(), text.end());
        const auto length = static_cast<std::int32_t>(wide.size() + 1);
        struct {
            const wchar_t* data;
            std::int32_t num, max;
        } string{wide.c_str(), length, length};
        cu::ScriptFunction::Frame f(get);
        f.SetBytes("VariableName", &string, sizeof string);
        f.Call(library);
        const bool on = f.Get<std::int32_t>("ReturnValue") != 0;
        if (on) log::Line("fov: the game turns %s on, so a MaintainYFOV view's FOV is vertical", kMaintainYFovSwitch);
        return on;
    } catch (const std::exception& e) {
        log::Line("fov: %s is taken as off: %s", kMaintainYFovSwitch, e.what());
        return false;
    }
}

// What MinimalViewInfo.FOV measures for `controller`'s view (MeasuredFov). The viewport is
// the game window's client area, or the player's own part of it where the first-person camera
// knows the split (The Ascent): another game's split screen half is not told apart. Nothing when the
// constraint or the window does not read.
std::optional<FovMeasure> FovMeasureOf(std::uintptr_t controller, int player, std::uintptr_t viewInfo, bool said = true) {
    if (g.aspectConstraint < 0 || g_scene->PlayerField() < 0) return std::nullopt;
    const std::optional<SIZE> window = GameWindowSize();
    if (!window) return std::nullopt;
    const std::uintptr_t local = ReadAt<std::uintptr_t>(controller + g_scene->PlayerField());
    if (!local) return std::nullopt;
    const std::uint8_t raw = ReadAt<std::uint8_t>(local + g.aspectConstraint);
    std::uint8_t constraint = 0xff;
    for (std::uint8_t axis = 0; axis < g.aspectAxes.size(); ++axis)
        if (raw == g.aspectAxes[axis]) constraint = axis;
    const float viewAspect = g.aspectRatioAfterLocation ? ReadAt<float>(viewInfo + g.aspectRatioAfterLocation) : 0.0f;
    const bool constrained = g.constrainBit && (ReadAt<std::uint8_t>(viewInfo + g.constrainAfterLocation) & g.constrainBit) != 0;
    if (said) LogViewShape(player, constraint, constrained, viewAspect, *window);
    bool atViewAspect = false;
    if (g.fovAtViewAspect && !constrained && constraint != kMaintainXFov) {
        static const bool switchOn = MaintainYFovSwitchOn();
        atViewAspect = !switchOn;
    }
    const cu::split::Part part = g_firstPerson ? g_firstPerson->PartOf(player, controller) : cu::split::Part{};
    return MeasuredFov(constraint, constrained, viewAspect, std::lround(window->cx * part.w), std::lround(window->cy * part.h), atViewAspect);
}

// The FOV the game thread drew `player`'s view at this frame onto a repeat call's view info.
void DrawnFovOnto(int player, std::uintptr_t viewInfo) {
    const float drawn = g_drawnFov[static_cast<std::size_t>(player)].load(std::memory_order_relaxed);
    if (drawn > 0) *reinterpret_cast<float*>(viewInfo + g.fovAfterLocation) = drawn;
}

// [weapon]: why the held weapon was last left unturned, so each reason is said once.
std::string g_weaponWhy;
// [weapon]: the pose is held because the weapon's FOV did not read.
bool g_weaponFovHeld = false;
// Whether the held weapon's part has been said in place or not.
bool g_weaponJudged = false;

// A weapon FOV outside these is not one in degrees.
constexpr double kLeastWeaponFov = 1;
constexpr double kMostWeaponFov = 170;
// The weapon's FOV is said again once it has moved this far.
constexpr double kWeaponFovSaidAgainDeg = 0.5;
// cos of half a degree: a turn of a degree or more.
constexpr double kWeaponTurnSaidW = 0.99996;

// [weapon]: the first part as a skeletal mesh; 0 with `why` when its path reads none.
std::uintptr_t WeaponPart(const Roots& roots, std::string& why) {
    const ue::Path& path = g.profile.weapon->parts.front();
    std::string pathWhy;
    const auto v = g_scene->Read(path, roots, pathWhy);
    const bool object = v && v->kind == ue::Value::Kind::Object && v->object;
    if (object && g_scene->ClassMatches(v->object, kSkeletalMeshComponent)) return v->object;
    why = path.text + (object ? " is a " + g.d->objects.ClassName(v->object) + ", not a skeletal mesh"
                              : " does not read" + (pathWhy.empty() ? std::string() : ": " + pathWhy));
    return 0;
}

// [weapon] fov_collection: its fov_parameter. While the collection is not loaded it is looked for
// again after 1 s, then 2, 4 and so on to 32: a look goes through every object the game has.
constexpr ULONGLONG kCollectionFirstWaitMs = 1000, kCollectionMostWaitMs = 32000;
std::optional<double> CollectionFov(const profile::Weapon& w, const Roots& roots, std::string& why, bool& waits) {
    static std::uintptr_t found = 0;
    static std::int32_t index = -1;
    static ULONGLONG nextMs = 0, waitMs = kCollectionFirstWaitMs;
    const cu::Objects& objects = g.refl->Objs();
    if (!found || !cu::Live(objects, found, index)) {
        found = 0;
        const ULONGLONG now = GetTickCount64();
        if (now >= nextMs) {
            found = objects.FindPath(w.fovCollection);
            if (found) index = objects.mem->Or0<std::int32_t>(found + cu::kUObjectIndex);
            nextMs = now + waitMs;
            waitMs = found ? kCollectionFirstWaitMs : (std::min)(waitMs * 2, kCollectionMostWaitMs);
        }
    }
    if (!found) {
        waits = true;
        why = w.fovCollection + " is not loaded";
        return std::nullopt;
    }
    return g_weaponCollection->Read(roots.pawn, found, why);
}

// [weapon]: the held weapon turned about the drawn eye so the clean aim lands
// where the world's projection puts it, and moved so a lean slides it no
// further than the world (weapon_pose.h, viewmodel::WeaponLeanShift). `posed` is whether
// the frame takes the head pose; `tanH` the drawn view's horizontal tan(FOV/2),
// 0 when it is not known. Without a pose or a FOV the weapon is the game's.
void TurnWeapon(const Roots& roots, bool posed, const cu::FVector& cleanEye, const cu::FRotator& clean,
                const cu::FVector& drawnEye, const cu::FRotator& drawn, double tanH) {
    const profile::Weapon& w = *g.profile.weapon;
    std::string why;
    const std::uintptr_t part = WeaponPart(roots, why);
    std::optional<cu::FQuat4d> turn;
    cu::FVector shift{0, 0, 0};
    // Read while posed, and while the pose is held for it, to see it read again.
    if (part && (posed || g_weaponFovHeld)) {
        std::optional<double> fov;
        std::string fovWhy;
        bool waits = false;
        if (w.fov) {
            const auto v = g_scene->Read(*w.fov, roots, fovWhy);
            if (v && v->kind == ue::Value::Kind::Real) fov = v->real;
            else if (v && v->kind == ue::Value::Kind::Int) fov = static_cast<double>(v->i);
            else if (v) fovWhy = w.fov->text + " reads " + v->ToString() + ", not a number";
            else fovWhy = w.fov->text + " does not read" + (fovWhy.empty() ? std::string() : ": " + fovWhy);
        } else {
            fov = w.fovCollection.empty() ? g_weapon->MaterialScalar(part, w.fovParameter, fovWhy) : CollectionFov(w, roots, fovWhy, waits);
            if (!fov) fovWhy = "the weapon's FOV parameter " + w.fovParameter + " does not read: " + fovWhy;
        }
        const auto fovName = [&] {
            if (w.fov) return w.fov->text;
            return (w.fovCollection.empty() ? "the material parameter " : w.fovCollection + "'s ") + w.fovParameter;
        };
        if (fov && !(*fov > kLeastWeaponFov && *fov < kMostWeaponFov)) fovWhy = fovName() + " reads outside 1 to 170, not a FOV in degrees";
        else if (fov && !(tanH > 0))
            fovWhy = "the drawn view's horizontal FOV is not known (LocalPlayer.AspectRatioAxisConstraint or the game window "
                     "does not read)";
        g_weaponFovHeld = !fovWhy.empty();
        g_weaponJudged = true;
        if (fovWhy.empty()) hold::Ready("weapon-view");
        else if (waits) hold::Waiting("weapon-view", fovWhy);
        else hold::Missing("weapon-view", "the held weapon's FOV is not known, so it would turn with the head: " + fovWhy);
        if (fovWhy.empty() && posed) {
            const double ratio = viewmodel::WeaponFovRatio(*fov, tanH, 0, false);
            const cu::FQuat4d drawnQ = cu::QuatFromEulerDeg(drawn.Pitch, drawn.Yaw, drawn.Roll);
            turn = viewmodel::WeaponTurn(drawnQ, cu::QuatFromEulerDeg(clean.Pitch, clean.Yaw, clean.Roll), ratio);
            if (turn) shift = viewmodel::WeaponLeanShift(drawnQ, *turn, cleanEye, drawnEye, ratio);
            static double saidFov = 0;
            // A collection's FOV eases with every raise of the sights, so it is said once, on the
            // first frame the head turns the weapon and not on a menu's.
            const bool say = w.fovCollection.empty() || (saidFov == 0 && turn && std::fabs(turn->W) < kWeaponTurnSaidW);
            if (say && std::fabs(*fov - saidFov) > kWeaponFovSaidAgainDeg) {
                saidFov = *fov;
                log::Line("weapon: drawn through %s %.1f; at the view's %.1f horizontal it is %.3f times as wide, so it is "
                          "to be turned about the drawn eye for the aim to land under the crosshair",
                          fovName().c_str(), *fov, 2.0 * std::atan(tanH) * 180.0 / ::cameraunlock::math::kPi, ratio);
            }
        } else if (posed && why.empty()) {
            why = fovWhy;
        }
    } else if (!part) {
        // No weapon to judge the part by: what was last said of it stands.
        g_weaponFovHeld = false;
        if (!g_weaponJudged) hold::Ready("weapon-view");
        g_weaponJudged = true;
    }
    std::string wantWhy;
    const bool asked = g_weapon->Want(posed ? part : 0, turn, drawnEye, shift, wantWhy);
    if (why.empty()) why = std::move(wantWhy);
    if (posed && (asked || !why.empty()) && why != g_weaponWhy) {
        g_weaponWhy = why;
        log::Line(why.empty() ? "weapon: asked to turn with the head" : "weapon: not turned: %s", why.c_str());
    }
}

// [weapon] view_fov_collection: the drawn view's horizontal tan(FOV/2) while the frame takes
// the head pose, for the frame's repeat calls.
std::optional<double> g_weaponTanH;

// [weapon] view_fov_collection: the weapon's materials are given the drawn view's FOV while the
// frame takes the head pose, and the game's own back when it does not.
void MatchWeaponFov(const Roots& roots, bool posed, double tanH) {
    g_weaponTanH = posed ? std::optional(tanH) : std::nullopt;
    std::string why;
    const auto v = g_scene->Read(g.profile.weaponViewFov->collection, roots, why);
    // No collection is a pawn without the weapon (a vehicle), so it is said and is no fault.
    if (!v || v->kind != ue::Value::Kind::Object || !v->object || !roots.pawn) {
        static std::string said;
        if (!why.empty() && why != said) log::Line("weapon: %s does not read: %s", g.profile.weaponViewFov->collection.text.c_str(), why.c_str());
        if (!why.empty()) said = why;
        return;
    }
    if (!posed || !(tanH > 0)) g_weaponViewFov->PutBack(roots.pawn, v->object);
    if (!posed) return;
    const double degrees = 2.0 * std::atan(tanH) * ::cameraunlock::math::kRadToDeg;
    if (!(tanH > 0)) why = "the drawn view's horizontal FOV is not known";
    else g_weaponViewFov->Write(roots.pawn, v->object, static_cast<float>(degrees), why);
    static bool matched = false;
    if (!why.empty()) hold::Missing("weapon-view", why + ", so the held weapon slides by another amount than the world");
    else if (!matched) hold::Installed("weapon-view");
    matched = why.empty();
}

// [zoom] base: the game's FOV setting this frame; 0 where the profile names
// none or it does not read as an angle.
double ZoomBase(const Roots& roots) {
    if (!g.profile.zoom.base) return 0;
    std::string why;
    const auto v = g_scene->Read(*g.profile.zoom.base, roots, why);
    const double deg = !v ? 0 : Number(*v);
    return deg > 0 && deg < 180 ? deg : 0;
}

// What the game keeps with its eye this frame ([[eye_parameter]], [[eye_anchor]]).
struct EyeKept {
    std::vector<std::pair<std::uintptr_t, const std::string*>> materials;
    std::vector<eye::Followers::Anchor> anchors;
};

EyeKept ReadEyeKept(const Roots& roots) {
    EyeKept kept;
    for (std::size_t i = 0; i < g.profile.eyeParameters.size(); ++i) {
        const profile::EyeParameter& e = g.profile.eyeParameters[i];
        std::string why;
        const auto v = g_scene->Read(e.material, roots, why);
        const bool object = v && v->kind == ue::Value::Kind::Object;
        if (v && !object) why = "it reads a value, not an object";
        // Said when the reason changes, so a path that never reads is in the log.
        if (!object && why != g_eyeUnread[i]) log::Line("eye: %s does not read: %s", e.material.text.c_str(), why.c_str());
        if (object) g_eyeUnread[i].clear();
        else g_eyeUnread[i] = std::move(why);
        kept.materials.emplace_back(object ? v->object : 0, &e.parameter);
    }
    for (const profile::EyeAnchor& e : g.profile.eyeAnchors) {
        std::string why;
        const auto v = g_scene->Read(e.component, roots, why);
        eye::Followers::Anchor a{v && v->kind == ue::Value::Kind::Object ? v->object : 0, false};
        if (!a.component && e.presentWhile) {
            const auto w = g_scene->Read(*e.presentWhile, roots, why);
            a.expected = w && w->Truthy();
        }
        kept.anchors.push_back(a);
    }
    return kept;
}

// A frame where what the game keeps with its eye cannot follow a leaned one is
// drawn with the turn alone.
void HoldLeanUnlessSafe(PoseApplier& applier, const EyeKept& kept) {
    const bool hold = !g_eyeFollowers->Safe(kept.materials, kept.anchors);
    applier.HoldLean(hold);
    if (g_eyeLeanHeld == hold) return;
    g_eyeLeanHeld = hold;
    log::Line(hold ? "eye: the lean is held off: something the game keeps with its eye cannot follow a leaned one yet"
                   : "eye: the lean is back on");
}

struct DrawnGameFov {
    double deg = 0;               // what the frame is drawn at, on the view info's axis
    std::optional<FovMeasure> measure;  // what that FOV measures, where it reads
};

// GameFov: the view info's FOV is what the engine projects the frame and every
// ProjectWorldLocationToScreen of it through, so the crosshair and the marker take it too.
// `fov` is the game's, `zoomBase` its un-zoomed setting, `drawnFov` and `drawnFrom` whose
// view it is, and `notThePlayCamera` whether the frame is kept out of the un-zoomed reference.
DrawnGameFov DrawGameFov(std::uintptr_t controller, int player, std::uintptr_t viewInfo, double fov, double zoomBase,
                         const DrawnFov& drawnFov, const FirstPersonCamera::View& drawnFrom,
                         const std::function<bool()>& notThePlayCamera) {
    DrawnGameFov out{fov, std::nullopt};
    view::FovOverride& o = *g_fov[static_cast<std::size_t>(player)];
    // In first person at the profile's FOV, that FOV is the un-zoomed one GameFov replaces,
    // and in a swoop to it the un-zoomed one goes there with the flight.
    o.SetBase(zoomBase);
    o.SetOwn(drawnFov.whose == DrawnFov::Whose::FirstPerson ? fov : drawnFov.whose == DrawnFov::Whose::Flown ? drawnFrom.ownFov : 0.0,
             drawnFov.whose == DrawnFov::Whose::FirstPerson ? 1.0 : drawnFov.share);
    float drawn = 0;
    if (const std::optional<FovMeasure> measure = FovMeasureOf(controller, player, viewInfo)) {
        out.measure = measure;
        drawn = static_cast<float>(o.Draw(fov, notThePlayCamera(), measure->axis, measure->aspect));
    } else if (view::GameFov() > 0 && g.profile.keepGameFov.empty()) {
        static bool logged = false;
        if (!logged) log::Line("fov: GameFov is not drawn: LocalPlayer.AspectRatioAxisConstraint or the game window does not read");
        logged = true;
    }
    const bool replaces = drawn > 0 && drawn != static_cast<float>(fov);
    if (replaces) {
        *reinterpret_cast<float*>(viewInfo + g.fovAfterLocation) = drawn;
        out.deg = drawn;
    }
    g_drawnFov[static_cast<std::size_t>(player)].store(replaces ? drawn : 0.0f, std::memory_order_relaxed);
    return out;
}

// What each player's [[follow]]s carried on the last frame, so one a path no longer reads is let go.
struct Followed {
    std::uintptr_t component = 0;
    std::int32_t index = -1;  // its object index, so a new component at the same address is told apart
};
std::array<std::vector<Followed>, Trackers::kMaxPlayers> g_followed;

// [[follow]] and 3D take the drawing of a frame from UGameViewportClient::Draw.
// A followed component is turned only while the frame is drawn.
// UGameViewportClient::Draw calls the LocalPlayer's view functions, and through
// them GetPlayerViewPoint, then hands the frame to the renderer, whose
// BeginRenderingViewFamily sends the components' places to the render thread
// before Draw returns. A frame's first view call can come earlier, in the tick
// (a widget projecting a marker), so the carry waits for a call inside Draw,
// and the game's own place goes back once Draw returns: game code that reads
// the component between frames (FNAF Security Breach's flashlight) finds it
// where the game put it. Draw is a virtual of the class's FViewportClient
// base, so it is detoured in that base's vtable.
using eyes::DrawFn;
// The engine's, which stays known once it is: a call may come through the detour after its entries were put back,
// from another program that found it in one of them.
DrawFn g_draw = nullptr;
// The vtable entries that point at the detour, and whether what they held is taken for the frame's draw.
std::vector<std::uintptr_t> g_drawEntries;
bool g_drawOn = false;
bool g_inDraw = false;
// Set from the detour going in, inside an undetoured Draw, until the first Draw
// through it: that frame carries at its first call.
bool g_drawFresh = false;
// A frame whose carry is still due when the next frame's first call comes saw
// no view call inside Draw; this many in a row say the detoured function is
// not the frame's draw, and it is let go.
constexpr int kDrawMissesAllowed = 120;
int g_drawMisses = 0;
eyes::DrawLooks g_drawLooks;
bool g_noDraw = false;  // it cannot be had in this build
std::uintptr_t g_drawSaid = 0;
bool g_followsLateSaid = false, g_drawStuckSaid = false;
eyes::SaidAgain g_drawMissesSaid;
// How many of the game's frames above the outermost LocalPlayer function on the stack Draw may
// be: UE5's CalcSceneView reaches GetProjectionData through
// CalcSceneViewInitOptions, which is not virtual, and a game's own client calls
// the engine's Draw from its override.
constexpr std::size_t kDrawAbove = 3;
constexpr USHORT kStackDepth = 32;
// Draw is the fifth virtual of FViewportClient. Ghostrunner asks for a view outside it, from a function whose address
// lies in memory 0x410 from where that vtable begins, past its end.
constexpr std::size_t kDrawSpan = 0x40;
std::vector<std::uintptr_t> g_viewportClients;
std::uintptr_t g_plainClient = 0;  // the engine's own, whose Draw a game's may override
eyes::DrawChoice g_drawChoice;
bool g_putBackSaid = false;
// Each player whose frame's carry waits for a view call inside Draw.
std::array<bool, Trackers::kMaxPlayers> g_carryDue{};

void PutFollowsBack() {
    for (const std::vector<Followed>& followed : g_followed)
        for (const Followed& f : followed) {
            if (!f.component || !cu::Live(g.d->objects, f.component, f.index)) continue;
            if (g_follow->PutBack(f.component) && !g_putBackSaid) {
                log::Line("follow: %s has the game's own place back once the frame is drawn",
                          g.d->objects.Name(f.component).c_str());
                g_putBackSaid = true;
            }
        }
}

void LetGoOfDraw();

void __fastcall DrawDetour(std::uintptr_t client, void* a, void* b, void* c) {
    g_drawFresh = false;
    g_inDraw = true;
    g_standing.reset();
    g_hudSight.reset();
    if (g_stereo) {
        g_stereo->Draw(g_draw, client, a, b, c);
        if (g_stereo->Inside()) g_drawChoice.DrewBothEyes();
    } else {
        g_draw(client, a, b, c);
    }
    if (!g_standing) {
        g_vrBody.reset();
        g_vrDepth = {};
    }
    g_inDraw = false;
    if (g_hands) g_hands->PutBack();
    if (g_held) g_held->PutBack(g_standing.has_value());
    PutFollowsBack();
    // Not on Wanted(): it may turn as the frame is drawn, and it takes a Draw to give the engine its own back.
    if (!g_follow && !g_stereo->Holds() && !g_stereo->Wanted()) LetGoOfDraw();
}

void PutDrawBack() {
    g_drawEntries = eyes::PutEntriesBack(g_drawEntries, reinterpret_cast<std::uintptr_t>(&DrawDetour), reinterpret_cast<std::uintptr_t>(g_draw),
                                         "GameViewportClient's Draw", [](const std::string& why) {
                                             if (!std::exchange(g_drawStuckSaid, true)) log::Line("draw: %s", why.c_str());
                                         });
    g_drawOn = false;
    g_drawMisses = 0;
    g_carryDue = {};
    // The detour is what gives the arms back to the game.
    if (g_held) g_held->PutBack(false);
}

// Nothing follows the head here, and 3D is off again.
void LetGoOfDraw() {
    PutDrawBack();
    g_drawLooks.LetGo();
}

void FollowWithoutDraw(const std::string& why) {
    if (!g_follow || std::exchange(g_followsLateSaid, true)) return;
    log::Line("follow: %s; a followed component is turned from the frame's first view call and gets the game's own "
              "place back only at the next, so game code that reads it between frames sees it turned",
              why.c_str());
}

void GiveUpOnDraw(const std::string& why) {
    g_noDraw = true;
    if (g_stereo) g_stereo->Refuse(why);
    FollowWithoutDraw(why);
}

// The detoured function draws no views, or draws none for now: a menu may have no scene while its interface asks for
// a view. 3D finds it again once there is one.
void MissedDraw(const std::string& why) {
    PutDrawBack();
    FollowWithoutDraw(why);
    const bool wanted = g_stereo && g_stereo->Wanted();
    g_drawLooks.Missed(wanted);
    if (!wanted || !g_drawMissesSaid.Says(GetTickCount64())) return;
    log::Line("3d: %s and looked for again (%d so far)", why.c_str(), g_drawMissesSaid.Times());
    g_drawSaid = 0;
}

// Draw is the function a few frames above the LocalPlayer's view functions on
// the stack that a live GameViewportClient's second-base vtable holds, or the
// engine's own that a game's there overrides.
void DetourDrawOnStack() {
    if (g_viewportClients.empty()) {
        const std::uintptr_t cls = g.d->objects.FindPath("/Script/Engine.GameViewportClient");
        if (!cls) return GiveUpOnDraw("the build has no /Script/Engine.GameViewportClient class");
        g_viewportClients = ue::LiveInstancesOf(*g.refl, cls);
        g_plainClient = g.d->objects.FindPath("/Script/Engine.Default__GameViewportClient");
        if (g_viewportClients.empty()) return GiveUpOnDraw("no GameViewportClient object is live while a view is drawn");
    }
    void* frames[kStackDepth];
    const USHORT n = RtlCaptureStackBackTrace(0, kStackDepth, frames, nullptr);
    std::vector<std::uintptr_t> roots;
    for (USHORT i = 0; i < n; ++i) roots.push_back(g.code->RootOf(reinterpret_cast<std::uintptr_t>(frames[i])));
    const auto place = [](std::uintptr_t root) {
        const cameraunlock::memory::Memory& mem = *g.d->objects.mem;
        std::optional<ue::BaseVirtual> draw = ue::FindBaseVirtual(mem, *g.code, g.code->Map(), g_viewportClients, root, kDrawSpan);
        // Ethan Carter's own Draw ends in a jump to the engine's, so the stack has the engine's alone.
        if (!draw && g_plainClient)
            if (const auto engines = ue::FindBaseVirtual(mem, *g.code, g.code->Map(), {g_plainClient}, root, kDrawSpan))
                draw = ue::OverrideOf(mem, g.code->Map(), g_viewportClients, *engines);
        return draw;
    };
    if (const auto chosen = g_drawChoice.Nearest(eyes::FunctionsAbove(roots, g.d->renderFunctions, kDrawAbove), place)) {
        const auto& [root, draw] = *chosen;
        g_draw = reinterpret_cast<DrawFn>(draw.target);
        g_drawEntries.assign(draw.entries.begin(), draw.entries.end());
        try {
            for (const std::uintptr_t entry : draw.entries)
                hooks::SwapSlot(reinterpret_cast<void**>(entry), reinterpret_cast<void*>(&DrawDetour), "GameViewportClient's Draw");
        } catch (const std::exception& e) {
            PutDrawBack();
            return GiveUpOnDraw(std::string("Draw's vtable entries could not be written (") + e.what() + ")");
        }
        g_drawOn = g_drawFresh = true;
        if (g_stereo) g_stereo->EnginesDraw(root);
        const std::uintptr_t detoured = g.code->RootOf(draw.target);
        if (std::exchange(g_drawSaid, detoured) != detoured)
            log::Line("draw: GameViewportClient's Draw at RVA 0x%llx (slot 0x%zx of the vtable at +0x%zx) detoured "
                      "through %zu vtable entries%s",
                      static_cast<unsigned long long>(detoured - g.code->Map().base), draw.slot, draw.offset, draw.entries.size(),
                      g_follow ? "; a followed component is turned while the frame is drawn and gets the game's own place back after" : "");
    }
}

// Game thread, in a render call.
void DetourDrawBelow() {
    if (!g_drawEntries.empty()) return;
    const bool wanted = g_stereo && g_stereo->Wanted(), holds = g_stereo && !wanted && g_stereo->Holds();
    if (!g_noDraw) {
        const bool looks = g_drawLooks.Next(wanted, holds);
        if (g_drawLooks.Late()) {
            static const std::string why = "no GameViewportClient Draw was found under the view calls";
            FollowWithoutDraw(why);
            if (wanted) g_stereo->NotNow(why);
        }
        if (!looks) return;
        DetourDrawOnStack();
    }
    // With Draw on the stack the engine is in the middle of a frame, and the detour does this before the next.
    if (holds && g_drawEntries.empty()) g_stereo->LetGo();
}

// Game thread, in the first render call of a frame.
void CountMissedDraw(int player) {
    if (!g_drawOn || g_inDraw || g_drawFresh) return;
    bool& due = g_carryDue[static_cast<std::size_t>(player)];
    g_drawMisses = due ? g_drawMisses + 1 : 0;
    if (g_drawMisses <= kDrawMissesAllowed) {
        due = true;
        return;
    }
    char why[160];
    std::snprintf(why, sizeof why, "the detoured Draw at RVA 0x%llx made no view call in %d frames running, so it is put back",
                  static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(g_draw) - g.code->Map().base), kDrawMissesAllowed);
    MissedDraw(why);
}

// [[follow]]: each component the profile names is carried with the view.
void CarryFollows(int player, const Roots& roots, const cu::FVector& cleanLocation, const cu::FRotator& cleanRotation,
                  const cu::FVector& location, const cu::FRotator& rotation, double fov, double drawnDeg, double lightMultiplier) {
    g_carryDue[static_cast<std::size_t>(player)] = false;
    std::vector<Followed>& followed = g_followed[static_cast<std::size_t>(player)];
    followed.resize(g.profile.follows.size());
    for (std::size_t i = 0; i < g.profile.follows.size(); ++i) {
        const profile::Follow& f = g.profile.follows[i];
        const std::uintptr_t component = g_scene->ObjectOf(f.component, roots, kSceneComponent);
        const std::int32_t index = component ? ReadAt<std::int32_t>(component + cu::kUObjectIndex) : -1;
        Followed& last = followed[i];
        if (last.component && (last.component != component || last.index != index))
            g_follow->LetGo(last.component, cu::Live(g.d->objects, last.component, last.index));
        last = {component, index};
        if (!component) continue;
        g_follow->Apply(component, f.light ? lightMultiplier : 1.0, cleanLocation, cleanRotation, location,
                        rotation, f.framed ? follow::FovStretch(fov, drawnDeg) : 1.0);
    }
}

// [vr] hands, for the frame that is being drawn.
void GrowHands(const Roots& roots, const cu::FVector& eye) {
    static bool cannot = false;
    static std::set<std::string> missed;
    if (g.profile.vr.hands.empty() || cannot) return;
    if (!g_hands) {
        try {
            g_hands.emplace(*g.d, *g.refl);
        } catch (const std::exception& e) {
            cannot = true;
            log::Line("vr: the hands stay as small as the game draws them: %s", e.what());
            return;
        }
    }
    std::vector<std::uintptr_t> components;
    for (const ue::Path& path : g.profile.vr.hands) {
        const std::uintptr_t component = g_scene->ObjectOf(path, roots, kSceneComponent);
        if (component) components.push_back(component);
        else if (roots.pawn && missed.insert(path.text).second) log::Line("vr: [vr] hands: %s reads no component of the scene yet", path.text.c_str());
    }
    g_hands->Grow(components, eye, g.profile.vr.handsScale);
}

// [[hide_while_turned]]: each section's parts, by how far the drawn view is turned to the side.
void HideTurnedParts(int player, const Roots& roots, bool posed, const cu::FRotator& cleanRotation,
                     const cu::FRotator& rotation) {
    const double turnedDeg = TurnedToSideDeg(cleanRotation, rotation);
    for (std::size_t i = 0; i < g_hideWhileTurned.size(); ++i)
        g_hideWhileTurned[i].Frame(player, g_scene->ObjectOf(g_hideWhileTurned[i].Mesh(), roots, kSkinnedMeshComponent),
                                   posed, turnedDeg);
}

// [stereo] without: what is not drawn while 3D or VR is on.
void LeaveOut(std::uintptr_t controller) {
    std::vector<std::uintptr_t> components;
    std::string missing;
    if (g_stereo->Wanted()) {
        const Roots roots = g_scene->RootsOf(controller);
        for (const ue::Path& path : g.profile.stereo.without) {
            std::string why;
            const auto v = g_scene->Read(path, roots, why);
            const bool object = v && v->kind == ue::Value::Kind::Object;
            if (object && v->object && g_scene->ClassMatches(v->object, kSceneComponent)) components.push_back(v->object);
            else missing = path.text + (!v ? ": " + why : object && !v->object ? " is null" : " is no component of the scene");
        }
    }
    g_leftOut->Frame(controller, components, missing);
}

// Those that are drawn and are no widgets, which are player one's alone.
void ClearDrawnCrosshairs() {
    if (g_screen) g_screen->Clear();
    if (g_hudTexture) g_hudTexture->Clear();
    if (g_im2d) g_im2d->Clear();
    if (g_movie) g_movie->Clear();
}

// A view that takes no pose draws the game's own aim: its crosshair too.
void LeaveCrosshairToGame(int player) {
    if (g_reticle) g_reticle->Release(player);
    if (player == 0) ClearDrawnCrosshairs();
}

// With [reticle] height, the rays through the crosshair's place on the screen:
// the shot's, in the clean view at `shotTan`, and that of the point the drawn
// view shows there. The views' own axes otherwise; nothing where it does not read.
struct CrosshairRays {
    cu::FVector shot, drawn;
};
std::optional<CrosshairRays> RaysOf(std::uintptr_t controller, const cu::FRotator& cleanRotation, double shotTan,
                                    const cu::FRotator& rotation, double drawnTan) {
    if (!g.profile.reticle || !g.profile.reticle->height) return CrosshairRays{Forward(cleanRotation), Forward(rotation)};
    std::string why;
    const auto height = g_scene->Read(*g.profile.reticle->height, g_scene->RootsOf(controller), why);
    const std::optional<SIZE> window = GameWindowSize();
    if (height && window) {
        const double w = window->cx, h = window->cy;
        const std::array<double, 2> at{w / 2, Number(*height) * h};
        const reticle::CleanRay shot = reticle::RayThrough({{}, cleanRotation, shotTan}, at, w, h);
        const reticle::CleanRay drawn = reticle::RayThrough({{}, rotation, drawnTan}, at, w, h);
        if (shot.valid && drawn.valid) {
            g_heightWhy.clear();
            return CrosshairRays{shot.dir, drawn.dir};
        }
        why = "what the view's FOV measures does not read";
    } else if (height) {
        why = "the game window is not found";
    }
    if (why != g_heightWhy) log::Line("reticle: the crosshair is the game's: %s: %s", g.profile.reticle->height->text.c_str(), why.c_str());
    g_heightWhy = why;
    return std::nullopt;
}

// `player`'s crosshair widgets, and player one's other crosshairs and aim
// marker, put where the clean view's shot lands in the drawn picture. `shotTan`
// and `drawnTan` are the horizontal FOVs the game aims through and the frame is drawn at.
void PlaceCrosshair(int player, std::uintptr_t controller, const PoseApplier& applier, const cu::FVector& cleanLocation,
                    const cu::FRotator& cleanRotation, const reticle::Clean& gameView, const cu::FVector& location,
                    const cu::FRotator& rotation, double shotTan, double drawnTan) {
    const PlacingCrosshair placing;
    const bool first = player == 0;
    if (g_screen && first) g_screen->Update(controller, cleanLocation, cleanRotation, location, rotation, &LeanLine);
    const float markerOpacity = g_marker && first ? applier.MarkerOpacity() : 0.0f;
    if (g_marker && first && !(markerOpacity > 0.0f)) g_marker->Hide();
    if (!g_reticle && !(first && (g_hudTexture || g_im2d || g_movie || markerOpacity > 0.0f))) return;
    // The shot goes where the clean view's line first meets the world, so
    // the mark goes there too: with the eye leaned, a near wall and the
    // far distance land in different places on screen.
    const double d = g_reticle      ? g.profile.reticle->distanceCm
                     : g_hudTexture ? g_hudTexture->DistanceCm()
                     : g_im2d       ? g_im2d->DistanceCm()
                     : g_movie      ? g_movie->DistanceCm()
                                    : profile::Reticle{}.distanceCm;
    const std::optional<CrosshairRays> rays = RaysOf(controller, cleanRotation, shotTan, rotation, drawnTan);
    if (!rays) {
        LeaveCrosshairToGame(player);
        if (g_marker && first) g_marker->Hide();
        return;
    }
    const cu::FVector& f = rays->shot;
    const cu::FVector end{cleanLocation.X + f.X * d, cleanLocation.Y + f.Y * d, cleanLocation.Z + f.Z * d};
    std::optional<cu::FVector> hit;
    if (g_lean) hit = g_lean->Line(cleanLocation, end);
    const cu::FVector aim = hit ? *hit : end;
    // With no head pose on the view (a gate holds it, tracking is off) the
    // crosshair is the game's again: in a cursor mode the game moves it with
    // the mouse, and holding it at the aim would fight that every frame.
    pose::HeadPose posed;
    if (g_reticle && applier.Last(posed)) {
        const cu::FVector& a = rays->drawn;
        g_reticle->Update(player, controller, aim, {location.X + a.X * d, location.Y + a.Y * d, location.Z + a.Z * d});
    } else if (g_reticle) {
        g_reticle->Release(player);
    }
    if (!first) return;
    if (g_hudTexture) g_hudTexture->Update(aim);
    if (g_im2d) {
        if (applier.Last(posed)) g_im2d->Update(controller, gameView, &LeanLine);
        else g_im2d->Clear();
    }
    if (g_movie) g_movie->Update(controller, aim);
    if (markerOpacity > 0.0f) g_marker->Show(controller, aim, markerOpacity);
}

bool OnGameThread();

// Whether a caller of GetCameraCacheView gets the clean eye: gameplay code that goes through the
// player controller. The render view reaches the getter through the manager's own methods too, and
// given the eye there it would be made from its own last frame, so it would never turn again.
bool CallerAims(std::uintptr_t returnAddress) {
    if (const auto it = g_cameraCallers.find(returnAddress); it != g_cameraCallers.end()) return it->second;
    const std::uintptr_t root = g.code->RootOf(returnAddress);
    const bool aims = root && !g.d->renderFunctions.count(root) &&
                      camera_view::TakesManagerOffController(*g.refl->Objs().mem, root, returnAddress, g_cameraView->controllerManager);
    g_cameraCallers.emplace(returnAddress, aims);
    if (aims) log::Line("first person: GetCameraCacheView gives the function at RVA 0x%llx the clean eye",
                        static_cast<unsigned long long>(root - g.code->Map().base));
    return aims;
}

// APlayerCameraManager::GetCameraCacheView, for [first_person] aim_by_camera_view.
std::uintptr_t __fastcall KeptViewDetour(std::uintptr_t manager) {
    const auto returnAddress = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const std::uintptr_t kept = manager + g_cameraView->view;
    if (!OnGameThread()) return kept;
    const auto at = std::find(g_cameraManagers.begin(), g_cameraManagers.end(), manager);
    if (at == g_cameraManagers.end()) return kept;
    const auto player = static_cast<std::size_t>(at - g_cameraManagers.begin());
    const FirstPersonCamera::View v = g_firstPerson->Last(static_cast<int>(player));
    if (!v.drawn || v.flying || !CallerAims(returnAddress)) return kept;
    const float drawnFov = g_drawnFov[player].load(std::memory_order_relaxed);
    std::vector<std::uint8_t>& view = g_eyeViews[player];
    camera_view::FromEye(reinterpret_cast<const void*>(kept), g_cameraView->viewSize, g.d->viewInfo, DoubleReals(), v.eye, v.facing,
                         drawnFov > 0 ? drawnFov : v.fov, view);
    return reinterpret_cast<std::uintptr_t>(view.data());
}

// Game thread, each new frame: `player`'s camera manager, and the detour in its class's vtable
// the first time one of the class draws a view.
void DetourKeptView(int player, std::uintptr_t manager) {
    g_cameraManagers[static_cast<std::size_t>(player)] = manager;
    if (!manager) return;
    const std::uintptr_t vtable = ReadAt<std::uintptr_t>(manager);
    if (std::find(g_cameraVtables.begin(), g_cameraVtables.end(), vtable) != g_cameraVtables.end()) return;
    g_cameraVtables.push_back(vtable);
    const auto refuse = [](const std::string& why) {
        g_firstPerson->Refuse(why);
        feature::Off("first-person", why);
    };
    const std::uintptr_t entry = vtable + g_cameraView->slot;
    if (ReadAt<std::uintptr_t>(entry) != g_cameraView->function) {
        refuse("this camera manager's class has a GetCameraCacheView of its own, so shots would keep to the game camera's line");
        return;
    }
    try {
        hooks::SwapSlot(reinterpret_cast<void**>(entry), reinterpret_cast<void*>(&KeptViewDetour), "GetCameraCacheView");
    } catch (const std::exception& e) {
        refuse(std::string("shots would keep to the game camera's line: ") + e.what());
        return;
    }
    log::Line("first person: the camera manager's GetCameraCacheView (slot 0x%zx, its view at +0x%llx) is detoured",
              g_cameraView->slot, static_cast<unsigned long long>(g_cameraView->view));
}

// Game thread, once a frame: the character's head, its weapon and whatever else goes with the drawn view.
// `tanH` is the drawn view's, half its width one unit ahead.
void CarryWithView(int player, const Roots& roots, const PoseApplier& applier, bool firstPerson, bool takesPose, const EyeKept& eyeKept,
                   const cu::FVector& cleanLocation, const cu::FRotator& cleanRotation, const cu::FVector& location,
                   const cu::FRotator& rotation, double tanH) {
    // At the eye the view was the clean eye until the pose went on, so what
    // it moved by is the lean, walls and the sights already taken into account.
    if (g_head && roots.pawn)
        TurnHead(applier, roots,
                 firstPerson ? cu::FVector{location.X - cleanLocation.X, location.Y - cleanLocation.Y, location.Z - cleanLocation.Z}
                             : cu::FVector{0, 0, 0});
    if (g_online && roots.pawn) {
        pose::HeadPose pose;
        const cu::FRotator turn = applier.Last(pose) ? head_online::Turn(pose, g.profile.head->multiplier) : cu::FRotator{0, 0, 0};
        g_online->Update(player, g_scene->RootOf(*g.profile.head->online, roots), turn, NowMs());
    }
    if (!g_hideWhileTurned.empty()) {
        pose::HeadPose last;
        HideTurnedParts(player, roots, takesPose && applier.Last(last), cleanRotation, rotation);
    }
    if (g_weaponViewFov && player == 0) {
        pose::HeadPose last;
        MatchWeaponFov(roots, takesPose && applier.Last(last), tanH);
    }
    if (g_weapon && player == 0) TurnWeapon(roots, takesPose, cleanLocation, cleanRotation, location, rotation, tanH);
    if (g_eyeFollowers && player == 0) {
        g_eyeFollowers->Frame(eyeKept.materials, eyeKept.anchors, cleanLocation, takesPose ? location : cleanLocation);
        g_eyeFollowers->Keep(eyeKept.materials, eyeKept.anchors);
    }
}

headset::FlatFor g_flatFor;
bool InPlay(const std::string& held) { return held.empty() && !StoppedForAntiCheat(); }
// [vr] flat_while, in play with VR up.
bool FlatInHeadset(const Roots& roots) {
    if (g.profile.vr.flatWhile.empty()) return false;
    static bool was = false;
    const bool flat = g_scene->AllTruthy(g.profile.vr.flatWhile, roots);
    if (std::exchange(was, flat) != flat) log::Line(flat ? "vr: [vr] flat_while is true: the game is on the headset's flat screen" : "vr: [vr] flat_while is over");
    return flat;
}

lean::WallHold g_standingLean, g_standingRest;

// What an eye at a character's head adds to [collision]'s radius: less than nothing, as its near plane is closer.
double CloserAtHead() {
    const std::optional<SIZE> window = GameWindowSize();
    const double aspect = window && window->cy > 0 ? static_cast<double>(window->cx) / window->cy : 0;
    return lean::EyeRadiusCm(g.profile.firstPerson->nearClipM * 100, view::GameFov(), aspect) - g.profile.collision.radiusCm;
}

// How far the right eye of the 3D on a screen is from the left one, which is where the character's eye is.
double RightEyeCm() { return g_stereo ? g_stereo->Apart() : 0; }

// Both for the view as it is now, 0 where it is the game's own.
double Closer(int player) {
    return g_firstPerson && g.profile.firstPerson->keepOffWalls && g_firstPerson->Last(player).drawn ? CloserAtHead() + RightEyeCm() : 0;
}

// How far the head may be from the clean eye, out of the walls. An eye is off to the side of the head's middle, so
// it is held that much further off them.
cu::FVector StandingLean(const Roots& roots, const cu::FVector& from, const cu::FVector& lean, lean::WallHold& hold = g_standingLean, double skinCm = 0) {
    if (!g_lean) return lean;
    g_lean->Set(roots.pawn, from, LineOn(roots), Closer(0) + headset::kEyeAsideCm * g.profile.vr.scale);
    if (!CollisionEnabled()) return lean;
    return hold.Apply(NowMs(), from, lean, {static_cast<float>(skinCm), CollisionReleaseSmoothing()}, &lean::Trace::Query, &*g_lean);
}

// [first_person] keep_off_walls: the character's eye, off the walls between it and the middle of the body, which the
// game keeps out of them. A lean is swept from there, and one that starts against a wall goes nowhere, so the eye is
// held a little further off. The player's setting for collision is about leans, and leaves this on.
cu::FVector EyeOffWalls(int player, std::uintptr_t controller, const cu::FVector& body, const cu::FVector& eye) {
    constexpr float kClearCm = 1;
    static std::array<lean::WallHold, Trackers::kMaxPlayers> holds;
    const Roots roots = g_scene->RootsOf(controller);
    g_lean->Set(roots.pawn, body, LineOn(roots), CloserAtHead() + RightEyeCm() + (g_stereo && g_stereo->Inside() ? headset::kEyeAsideCm * g.profile.vr.scale : 0));
    const cu::FVector off = holds[static_cast<std::size_t>(player)].Apply(NowMs(), body, {eye.X - body.X, eye.Y - body.Y, eye.Z - body.Z},
                                                                          {kClearCm, CollisionReleaseSmoothing()}, &lean::Trace::Query, &*g_lean);
    return {body.X + off.X, body.Y + off.Y, body.Z + off.Z};
}

// Finds the engine's functions, which takes up to a second, so it waits for a frame with VR up.
void MakeReticleAway() {
    static bool made = false;
    const std::optional<std::vector<std::string>>& only = g.profile.vr.crosshair;
    if (std::exchange(made, true) || (g.profile.reticle ? !g_reticle : !only) || (only && only->empty())) return;
    // The entries of `all` that are the crosshair, or all of them where none is singled out.
    const auto crosshair = [&](const std::vector<std::string>& all) {
        std::vector<std::string> of;
        if (only) std::ranges::copy_if(all, std::back_inserter(of), [&](const std::string& s) { return std::ranges::count(*only, s) > 0; });
        return of.empty() ? all : of;
    };
    cu::CrosshairWidgets widgets;
    if (g.profile.reticle) {
        const profile::Reticle& r = *g.profile.reticle;
        widgets = {r.holder, r.property, crosshair(r.widgets), crosshair(r.names), r.within};
    } else widgets.widgets = *only;
    try {
        g_reticleAway.emplace(*g.refl, g.d->processEvent, widgets);
    } catch (const std::exception& e) {
        g_headset->CannotBe(e.what());
    }
}

// The mark in the world stands in for the crosshair, which the panel with the HUD would show in its middle. The
// mover takes it as far as the aim lies from the view's own axis, and with that axis given as far off to the right
// the crosshair, and all the profile moves with it, goes off the left of the screen by three of its widths or more. A
// crosshair that is no widget is put off the screen by what moves it.
void PutCrosshairAway(std::uintptr_t controller, const cu::FVector& location, const cu::FRotator& rotation) {
    constexpr double kFarDeg = 87;
    const PlacingCrosshair placing;
    if (g_screen) g_screen->PutAway(controller);
    if (g_hudTexture) g_hudTexture->PutAway();
    if (g_im2d) g_im2d->PutAway(controller);
    if (g_movie) g_movie->PutAway(controller);
    if (g_marker) g_marker->Hide();
    if (g_reticle) g_reticle->Release(0);
    if (!g_reticleAway) return;
    g_reticleAway->See(0, controller);
    g_reticleAway->Update(0, controller, FarAlong(location, rotation), FarAlong(location, {0, rotation.Yaw + kFarDeg, 0}));
}

#ifdef UHT_DEV_INPUT
// Who asks for the view, each once, and whether it is told the panel's or the clean one.
void SayAsker(const char* told) {
    static std::set<std::array<std::uintptr_t, 4>> said;
    if (said.size() >= 60) return;
    std::array<void*, 24> frames{};
    const USHORT n = RtlCaptureStackBackTrace(0, static_cast<DWORD>(frames.size()), frames.data(), nullptr);
    std::array<std::uintptr_t, 4> by{};
    std::size_t have = 0;
    for (USHORT i = 0; i < n && have < by.size(); ++i)
        if (const std::uintptr_t root = g.code->RootOf(reinterpret_cast<std::uintptr_t>(frames[i]))) by[have++] = root - g.code->Map().base;
    if (!said.insert(by).second) return;
    log::Line("dev: asked for the view %s, frame %lld after %lld, told %s: RVA 0x%llx < 0x%llx < 0x%llx < 0x%llx",
              g_inDraw ? "in the draw" : g_hudSight && g_hudSight->frame == g_frames[0] ? "after the draw" : "before the draw",
              static_cast<long long>(g_frames[0]), static_cast<long long>(g_hudSight ? g_hudSight->frame : -1), told,
              static_cast<unsigned long long>(by[0]), static_cast<unsigned long long>(by[1]), static_cast<unsigned long long>(by[2]),
              static_cast<unsigned long long>(by[3]));
}
#endif

// For a player who stands inside the game: the view asked for to put a mark on something in the world. The panel it is
// on is a window the player looks through, from wherever the head is. Before the draw, where a profile says that marks
// are laid out there too, that is from where the head was in the frame before, taken along with the clean eye.
void LookThroughPanel(std::uintptr_t controller, cu::FVector& location, cu::FRotator& rotation, std::uintptr_t viewInfo) {
    const bool panels = g_panelView && g_hudSight &&
                        headset::ByPanel(g_hudSight->frame, g_frames[0], g_inDraw, [] { return g_panelView->Picks(); },
                                         [] { return (g.profile.vr.marksBeforeDraw && g_panelView->Puts()) || g_panelView->Lays(g_stereo->LensAsker()); });
#ifdef UHT_DEV_INPUT
    SayAsker(panels ? "the panel's" : "the clean one");
#endif
    if (!panels) return;
    std::uint8_t* const bits = g.constrainBit ? reinterpret_cast<std::uint8_t*>(viewInfo + g.constrainAfterLocation) : nullptr;
    const std::uint8_t letterboxed = bits ? *bits : 0;
    // The panel is the whole window. The measure goes by it as well.
    if (bits) *bits &= static_cast<std::uint8_t>(~g.constrainBit);
    const std::optional<FovMeasure> measure = FovMeasureOf(controller, 0, viewInfo, false);
    if (!measure || !(measure->across > 0)) {
        if (bits) *bits = letterboxed;
        return;
    }
    const headset::HudSight sight = g_hudSight->In(g_frames[0], {location, headset::Base(rotation, g_aimLimits, g_vrBody)}, g_panelView->Late());
    location = sight.from.at;
    rotation = cu::QuatToRotator(sight.from.turn);
    *reinterpret_cast<float*>(viewInfo + g.fovAfterLocation) = static_cast<float>(DegAcross(sight.across, *measure));
    g_panelView->Aside(viewInfo, sight);
}

// Where the shot of a player who stands inside the game lands, from the clean view: the way there and how far it is, in cm.
struct AimedInside {
    cu::FVector dir;
    double along = 0;
};

AimedInside MetInside(const cu::FVector& clean, const cu::FVector& dir, double reach) {
    const auto hit = LeanLine(clean, {clean.X + dir.X * reach, clean.Y + dir.Y * reach, clean.Z + dir.Z * reach});
    return {dir, hit ? std::hypot(hit->X - clean.X, hit->Y - clean.Y, hit->Z - clean.Z) : reach};
}

// Nothing where no mark of ours shows it.
std::optional<AimedInside> AimInside(std::uintptr_t controller, const cu::FVector& clean, const cu::FRotator& facing, double tan, double reach, bool firstPerson,
                                     const reticle::Clean& gameView) {
    const auto landsAt = [&](const cu::FVector& lands) {
        const cu::FVector way{lands.X - clean.X, lands.Y - clean.Y, lands.Z - clean.Z};
        const double along = std::hypot(way.X, way.Y, way.Z);
        return AimedInside{{way.X / along, way.Y / along, way.Z / along}, along};
    };
    if (!firstPerson && HasModule(ascent::kModuleName)) {
        const std::optional<cu::FVector> lands = ascent::ShotFromAbove();
        if (!lands) return std::nullopt;
        return landsAt(*lands);
    }
    if (g_im2d)
        if (const std::optional<cu::FVector> lands = g_im2d->AimPutAway(controller, gameView, reach, &LeanLine)) return landsAt(*lands);
    if (g_aimPoint)
        if (const std::optional<aim_point::Shot> shot = g_aimPoint->Now()) {
            const auto way = aim_point::WayTo(clean, *shot, [&](const cu::FVector& dir) { return MetInside(clean, dir, reach).along; });
            return way ? std::optional(AimedInside{way->dir, way->along}) : std::nullopt;
        }
    const std::optional<CrosshairRays> rays = RaysOf(controller, facing, tan, facing, tan);
    if (!rays) return std::nullopt;
    return MetInside(clean, rays->shot, reach);
}

// How many times what the player looks at through glass is magnified, or 1. Asked in flat play too: a headset put on with a
// scope up would otherwise never have seen the view it zooms from.
double TimesThroughGlass(const Roots& roots, double fov, double zoomBase) {
    const bool aiming = g.profile.ads && g_scene->AnyTruthy(g.profile.ads->aiming, roots);
    return g_vrZoom.Update(fov, g_scene->AllTruthy(g.profile.vr.glass, roots), aiming, NowMs(), zoomBase, g.profile.vr.glassLeast, g.profile.vr.glassFrom);
}

// Whether both eyes see what the player looks at through glass. Game thread, in the left eye's.
bool LooksThroughGlass(const Roots& roots, const vr::View& view, const std::array<headset::Place, 2>& eyes, const headset::Place& head,
                       const cu::FVector& clean, const cu::FRotator& facing, const AimedInside& shot, double fov, double cmPerMetre, std::uintptr_t viewInfo) {
    const bool ready = g_stereo->ReadyScope(roots.pawn, vr::GlassPixels(view));
    const double times = TimesThroughGlass(roots, fov, ZoomBase(roots));
    if (!g_headset->KeepsGlass(times > 1 && ready)) return false;
    const double depth = g_glassDepth.Update(static_cast<float>(shot.along / cmPerMetre), NowMs()) * cmPerMetre;
    const cu::FVector aimed{clean.X + shot.dir.X * depth, clean.Y + shot.dir.Y * depth, clean.Z + shot.dir.Z * depth};
    const cu::FRotator along = headset::Along(shot.dir, facing);
    auto glass = headset::GlassAt(eyes, head.at, aimed, cu::QuatFromEulerDeg(along.Pitch, along.Yaw, along.Roll), cmPerMetre);
    if (!glass[0].shown) return false;
    for (vr::Glass& one : glass) one.cross = g.profile.vr.glassCross;
    g_stereo->Magnify(roots.pawn, clean, along, vr::GlassFovDeg(times), glass, viewInfo);
    return true;
}

// Player one's view in a frame that is drawn for the eyes of a player who stands inside the game. A call for an eye
// gets that eye's place, and any other the clean view, which the game picks and aims by: the head is laid on the way
// it faces, and nothing of the head goes back into it. Only what lays out the HUD's marks gets the panel's.
void ApplyInside(eyes::Eye eye, std::uintptr_t controller, cu::FVector& location, cu::FRotator& rotation, const cu::FRotator& gameRotation,
                 double gameFov, bool firstPerson, std::uintptr_t viewInfo, const cu::FVector& gameLocation, const cu::FRotator& gameViewRotation) {
    if (eye == eyes::Eye::None) {
        const headset::Place clean{location, headset::Base(rotation, g_aimLimits, g_vrBody)};
        LookThroughPanel(controller, location, rotation, viewInfo);
        g_askedFrom = {clean, location, rotation};
        return;
    }
    const vr::View& view = *g_headset->Now();
    if (eye == eyes::Eye::Left && !g_standing) {
        const cu::FVector clean = location;
        const cu::FRotator facing = rotation;
        const Roots roots = g_scene->RootsOf(controller);
        const bool plays = InPlay(g_gates->HeldBy(controller, clean, gameRotation)) && !FlatInHeadset(roots);
        g_stereo->InPlay(plays);
        g_stereo->ScopeOf(roots.pawn);
        // It has just closed. The headset keeps the last picture until the next frame, which is flat.
        if (!plays) g_stereo->NotSeen();
        const double cmPerMetre = 100 * g.profile.vr.scale;
        g_aimLimits = vr::AimLimitsOf(view);
        const cu::FQuat4d base = headset::Base(facing, g_aimLimits, g_vrBody);
        if (MarksAimInside()) g_vrBody = base;
        cu::FVector rise{};
        const cu::FVector off = headset::FromClean(
            clean, headset::Rise(view, base, cmPerMetre), headset::Lean(view, base, cmPerMetre),
            [&](const cu::FVector& from, const cu::FVector& rest) {
                return rise = StandingLean(roots, from, rest, g_standingRest, headset::kRiseSkinCm * g.profile.vr.scale);
            },
            [&](const cu::FVector& from, const cu::FVector& lean) { return StandingLean(roots, from, lean); });
        const headset::Place head = headset::Head(view, base, clean, off);
        const cu::FRotator turned = cu::QuatToRotator(head.turn);
        if (const std::optional<SIZE> window = GameWindowSize(); window && CountsFrames()) {
            const auto sight = [&](const vr::View& of) {
                return headset::SightOfHud(view, of.panel, base, head.at, static_cast<double>(window->cx) / window->cy);
            };
            g_hudSight = {sight(*g_headset->OfHud()), sight(view), {clean, base}, g_frames[0]};
        }
        const std::array<headset::Place, 2>& eyes =
            g_standing.emplace(std::array{headset::EyeOf(view, 0, head, cmPerMetre), headset::EyeOf(view, 1, head, cmPerMetre)});
        g_seenFrom = {eyes, view, {clean, base}};
        PoseApplier& applier = ApplierOf(0);
        g_flatFor.Tell(false, 0);
        applier.Stand(headset::HeadOff(turned, facing), headset::kInside);
        const double fov = ReadAt<float>(viewInfo + g.fovAfterLocation);
        const std::optional<FovMeasure> measure = FovMeasureOf(controller, 0, viewInfo);
        // The light lies where the player looks, and not half as far again.
        CarryFollows(0, roots, clean, facing, head.at, turned, fov, fov, 1.0);
        if (g_firstPerson) {
            const bool across = measure && measure->axis != ::cameraunlock::camera::FovAxis::Vertical;
            g_firstPerson->Settled({0, controller, roots.pawn, firstPerson, clean, facing, head.at, turned, across ? AcrossDeg(fov, measure) : fov,
                                    measure ? std::optional(measure->axis) : std::nullopt, true},
                                   &LeanLine);
        }
        const EyeKept eyeKept = g_eyeFollowers ? ReadEyeKept(roots) : EyeKept{};
        CarryWithView(0, roots, applier, firstPerson, true, eyeKept, clean, facing, head.at, turned, headset::HalfWidth(view.eyes[0].fov));
        PutCrosshairAway(controller, clean, facing);
        const double tan = HorizontalTan(fov, measure);
        const double reach = vr::kFarAimMetres * cmPerMetre;
        const auto aimed = MarksAimInside() ? AimInside(controller, clean, facing, tan, reach, firstPerson, {gameLocation, gameViewRotation, HorizontalTan(gameFov, measure)}) : std::nullopt;
        if (plays && !g.profile.vr.glass.empty() &&
            LooksThroughGlass(roots, view, eyes, head, clean, facing, aimed ? *aimed : MetInside(clean, Forward(facing), reach), gameFov, cmPerMetre, viewInfo)) {
            g_vrDepth = {};
        } else if (aimed) {
            g_stereo->MarkAt(headset::AimMarks(eyes, clean, aimed->dir, cmPerMetre, aimed->along, g_vrDepth, NowMs(), g.profile.vr.AimRing()));
        } else g_vrDepth = {};
        // After all that reads where the game has the gun, as a laser sight's start.
        GrowHands(roots, clean);
        if (g_held)
            g_held->Turn(g_scene->ObjectOf(g.profile.held->object, roots, kSkinnedMeshComponent),
                         g.profile.held->action ? g_scene->ObjectOf(*g.profile.held->action, roots, {"SceneComponent"}) : 0, g_scene->ObjectOf(g.profile.held->body, roots, kSkinnedMeshComponent),
                         clean, facing, cu::QuatToRotator(base).Yaw, rise, NowMs() / 1000);
    }
    const headset::Place& at = (*g_standing)[eye == eyes::Eye::Right];
    location = at.at;
    rotation = cu::QuatToRotator(at.turn);
    // For what goes by the number: the picture itself is as its projection has it.
    *reinterpret_cast<float*>(viewInfo + g.fovAfterLocation) = static_cast<float>(headset::HoldingFovDeg(view));
    if (g.constrainBit) *reinterpret_cast<std::uint8_t*>(viewInfo + g.constrainAfterLocation) &= static_cast<std::uint8_t>(~g.constrainBit);
    g_stereo->ToEye(viewInfo);
}

// Game thread: one render call of `player`'s view. A new frame's pose is
// computed and everything that follows the head is moved with it; a repeat
// call of the frame gets the same view again.
void ApplyPose(eyes::Eye eye, std::uintptr_t controller, int player, cu::FVector& location, cu::FRotator& rotation, std::uintptr_t viewInfo) {
    PoseApplier& applier = ApplierOf(player);
    const bool sameFrame = SameFrame(player, controller, applier);
    // The game's own camera, before first person takes the view: what a
    // RenderWare crosshair off the middle was placed through.
    const cu::FVector gameLocation = location;
    const cu::FRotator gameViewRotation = rotation;
    const double gameFov = ReadAt<float>(viewInfo + g.fovAfterLocation);
    std::optional<std::string> held;
    bool firstPerson = false;
    FirstPersonCamera::View drawnFrom;
    if (g_firstPerson) {
        if (!sameFrame) {
            if (g_cameraView) DetourKeptView(player, g_scene->RootsOf(controller).manager);
            firstPerson = g_firstPerson->Place(controller, player, location, rotation, viewInfo, FovMeasureOf(controller, player, viewInfo), held);
            drawnFrom = g_firstPerson->Last(player);
        } else if (const FirstPersonCamera::View v = g_firstPerson->Last(player); v.drawn || v.flying) {
            g_firstPerson->DrawFrom(v, location, rotation, viewInfo);
            firstPerson = v.settled;
            drawnFrom = v;
        }
    }
    // Where the game sends no post-evaluate calls, the head is posed here. First
    // person has posed its body already, with the eye read off the turned head,
    // and this then finds the mesh posed and leaves it.
    if (g_head && g_animator && !sameFrame) {
        const Roots roots = g_scene->RootsOf(controller);
        if (roots.pawn)
            if (const std::uintptr_t mesh = g_scene->ObjectOf(g.profile.head->mesh, roots, kSkinnedMeshComponent)) {
                g_animator->PoseFromView(mesh);
                for (std::size_t i = 0; g_headPieces && i < g.profile.head->pieces.size(); ++i)
                    if (const std::uintptr_t piece = g_scene->ObjectOf(g.profile.head->pieces[i], roots, {"SceneComponent"}))
                        g_headPieces->Reseat(static_cast<std::size_t>(player) * g.profile.head->pieces.size() + i, piece);
            }
    }
    // The gates compare the view the game made with its cameras. With tracking
    // switched off, the game's own turn (its free look) is its own again.
    const cu::FRotator gameRotation = rotation;
    if (g_carries && TrackingEnabled()) {
        if (!sameFrame) KeepCarried(player, CarriedTurn(g_scene->RootsOf(controller)));
        TakeOff(rotation, LastCarried(player));
    }
    const double fov = ReadAt<float>(viewInfo + g.fovAfterLocation);
    Vec3 eyeAt = ue_frame::In(location);
    Rot view = ue_frame::In(rotation);
    const cu::FRotator cleanRotation = rotation;
    if (player == 0 && g_headset->Up()) MakeReticleAway();
    // On the HUD's panel in a headset there is nothing beside it to hide, and its other marks would go under the black.
    if (player == 0 && !sameFrame && g_cover) g_cover->Frame(!g_headset->Up());
    if (player == 0 && !sameFrame && g_stereo && g_leftOut) LeaveOut(controller);
    if (player == 0 && g_drawOn && g_stereo && g_stereo->Inside()) {
        if (!sameFrame) CountMissedDraw(player);
        ApplyInside(eye, controller, location, rotation, gameRotation, gameFov, firstPerson, viewInfo, gameLocation, gameViewRotation);
        return;
    }
    if (g_reticleAway) {
        g_reticleAway->Release(player);
        // It takes seconds to find the widgets, and does so in Update. None of them is this player's.
        if (player == 0 && !sameFrame && g_headset->Up()) g_reticleAway->Update(cu::UmgCrosshairMover::kMaxPlayers - 1, controller, location, location);
    }
    if (applier.Replay(controller, sameFrame, eyeAt, view)) {
        const cu::FVector clean = location;
        DrawnFovOnto(player, viewInfo);
        if (ViewTakesPose(firstPerson)) {
            location = ue_frame::Out(eyeAt);
            rotation = ue_frame::Out(view);
        } else {
            rotation = gameRotation;
        }
        // The game may put them back on the clean eye between two calls in one
        // frame (voices-of-the-void-headtracking src/view_hook.cpp:247-249).
        if (g_eyeFollowers && player == 0) g_eyeFollowers->Again(clean, location);
        // So may the pawn's tick, after a view call the game made before it.
        if (g_weaponViewFov && player == 0 && g_weaponTanH) MatchWeaponFov(g_scene->RootsOf(controller), true, *g_weaponTanH);
        if (g_inDraw && g_carryDue[static_cast<std::size_t>(player)]) {
            const float drawn = g_drawnFov[static_cast<std::size_t>(player)].load(std::memory_order_relaxed);
            CarryFollows(player, g_scene->RootsOf(controller), clean, cleanRotation, ue_frame::Out(eyeAt),
                         ue_frame::Out(view), fov, drawn > 0 ? drawn : fov, LightMultiplier());
        }
        return;
    }
    const cu::FVector cleanLocation = location;
    const Roots roots = g_scene->RootsOf(controller);
    g_stereoViews.reset();
    LeanQuery lean;
    if (g_lean) {
        g_lean->Set(roots.pawn, location, LineOn(roots), Closer(player));
        lean = {&lean::Trace::Query, &*g_lean};
    }
    const double zoomBase = ZoomBase(roots);
    applier.SetZoomBase(zoomBase);
    // What the game keeps with its eye, read before the pose: a frame where
    // it cannot follow a leaned eye is drawn with the turn alone.
    EyeKept eyeKept;
    if (g_eyeFollowers && player == 0) {
        eyeKept = ReadEyeKept(roots);
        HoldLeanUnlessSafe(applier, eyeKept);
    }
    // An eye at the game's FOV (no [first_person] fov, or no window to size it
    // by) is flown to at the game's too, so both are the game camera's.
    const DrawnFov drawnFov = drawnFrom.flying && drawnFrom.flownToOwnFov ? DrawnFov::Flown(fov, drawnFrom.share)
                              : !drawnFrom.flying && drawnFrom.drawn && drawnFrom.fov > 0 ? DrawnFov::FirstPerson(fov)
                                                                                          : DrawnFov(fov);
    const auto aiming = [&] { return g_scene->AnyTruthy(g.profile.ads->aiming, roots); };
    // Read once a frame, for the pose and for GameFov's reference.
    std::optional<std::string> heldNow = std::move(held);
    const auto heldBy = [&]() -> const std::string& {
        if (!heldNow) heldNow = g_gates->HeldBy(controller, cleanLocation, gameRotation);
        return *heldNow;
    };
    if (player == 0 && g_stereo && g_stereo->Wanted() && !g.profile.stereo.flatWhile.empty()) g_stereo->OnePicture(g_scene->AllTruthy(g.profile.stereo.flatWhile, roots));
    if (player == 0 && g_stereo && g_stereo->AwaitsPlay(controller) && heldBy().empty()) g_stereo->PlayBegan(controller);
    if (player == 0 && !g.profile.vr.glass.empty() && heldBy().empty()) TimesThroughGlass(roots, gameFov, zoomBase);
    bool flatPlay = false;
    // With VR up the frame is flat, and shown in the headset, which has the head already.
    if (player == 0 && g_headset->Up()) {
        const bool plays = InPlay(heldBy());
        flatPlay = plays && FlatInHeadset(roots);
        g_stereo->InPlay(plays && !flatPlay);
        const bool lasts = g_flatFor.Tell(plays, GetTickCount64());
        if (plays) heldNow = lasts ? headset::kInsideFlat : headset::kInside;
    }
    applier.Compute(controller, eyeAt, view, drawnFov, heldBy, lean,
                    g.profile.ads ? std::function<bool()>(aiming) : std::function<bool()>());
    location = ue_frame::Out(eyeAt);
    rotation = ue_frame::Out(view);
    // A swoop's flown FOV is kept out of the un-zoomed reference, as the sights are.
    // A frame a gate holds (a menu, a load, a scripted camera) is kept out of the un-zoomed reference too: its camera is not the play camera.
    const DrawnGameFov drawnGameFov = DrawGameFov(controller, player, viewInfo, fov, zoomBase, drawnFov, drawnFrom, [&] {
        return drawnFrom.flying || (!flatPlay && !heldBy().empty()) || (g.profile.ads && aiming());
    });
    const double drawnDeg = drawnGameFov.deg;
    const bool vertical = drawnGameFov.measure && drawnGameFov.measure->axis == ::cameraunlock::camera::FovAxis::Vertical;
    if (g_firstPerson && !sameFrame)
        g_firstPerson->Settled({player, controller, roots.pawn, firstPerson, cleanLocation, cleanRotation, location, rotation,
                                vertical || !drawnGameFov.measure ? drawnDeg : AcrossDeg(drawnDeg, drawnGameFov.measure),
                                drawnGameFov.measure ? std::optional(drawnGameFov.measure->axis) : std::nullopt},
                               &LeanLine);
    CountMissedDraw(player);
    if (player == 0 && !sameFrame && g_stereo) g_stereo->FollowMenu();
    if (!g_drawOn || g_inDraw || g_drawFresh)
        CarryFollows(player, roots, cleanLocation, cleanRotation, location, rotation, fov, drawnDeg, LightMultiplier());
    const bool takesPose = ViewTakesPose(firstPerson);
    CarryWithView(player, roots, applier, firstPerson, takesPose, eyeKept, cleanLocation, cleanRotation, location, rotation,
                  HorizontalTan(drawnDeg, drawnGameFov.measure));
    if (g_reticle) g_reticle->See(player, controller);
    if (!takesPose) {
        location = cleanLocation;
        rotation = gameRotation;
        LeaveCrosshairToGame(player);
        return;
    }
    if (player == 0) g_stereoViews = StereoViews{cleanLocation, cleanRotation, location, rotation};
    const double gameTan = HorizontalTan(gameFov, drawnGameFov.measure);
    const double drawnTan = HorizontalTan(drawnDeg, drawnGameFov.measure);
    const bool aimsFromEye = g_cameraView && drawnFrom.drawn && !drawnFrom.flying;
    PlaceCrosshair(player, controller, applier, cleanLocation, cleanRotation, {gameLocation, gameViewRotation, gameTan},
                   location, rotation, aimsFromEye ? drawnTan : gameTan, drawnTan);
}

struct WindowSearch {
    DWORD pid = 0;
    HWND best = nullptr;
    LONG area = 0;
};

BOOL CALLBACK PickLargestWindow(HWND window, LPARAM param) {
    auto* s = reinterpret_cast<WindowSearch*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    RECT rc{};
    // Only the engine's own windows: a boot splash (SplashScreenClass in Tiny
    // Tina's Wonderlands, tiny-tinas-wonderlands-headtracking's notes:220-227)
    // can be large and visible and is not the game thread's.
    wchar_t cls[32]{};
    if (pid != s->pid || !IsWindowVisible(window) || !GetClassNameW(window, cls, 32) || std::wcscmp(cls, L"UnrealWindow") != 0 ||
        !GetClientRect(window, &rc))
        return TRUE;
    const LONG area = (rc.right - rc.left) * (rc.bottom - rc.top);
    if (area > s->area) s->best = window, s->area = area;
    return TRUE;
}

// Some games (Deep Rock Galactic) tick components on task-graph workers, and
// some of those ticks ask the local player for its view point, so the render
// caller arrives on workers too, several at once. The session, the gates'
// ProcessEvent calls and the crosshair are game-thread state; Slate's widget
// reference counts are not atomic, and a crosshair moved from a worker killed
// that game within seconds (deep-rock-galactic-headtracking's notes:571-598).
// The game thread is the one that owns the largest UnrealWindow, since Unreal
// makes its windows and pumps their messages there. 0 until the window exists.
std::atomic<DWORD> g_gameThread{0};
// Until the window exists it is looked for no more often than this.
constexpr std::uint64_t kWindowLookEveryMs = 250;

bool OnGameThread() {
    DWORD id = g_gameThread.load(std::memory_order_relaxed);
    if (id == 0) {
        static std::atomic<std::uint64_t> lastLookMs{0};
        if (!LookDue(lastLookMs, GetTickCount64(), kWindowLookEveryMs)) return false;
        WindowSearch s{GetCurrentProcessId()};
        EnumWindows(&PickLargestWindow, reinterpret_cast<LPARAM>(&s));
        if (!s.best) return false;
        DWORD expected = 0;
        g_gameWindow.store(s.best);
        if (g_gameThread.compare_exchange_strong(expected, GetWindowThreadProcessId(s.best, nullptr)))
            log::Line("view: thread %lu owns the game window and runs the frame; other threads get its pose",
                      g_gameThread.load());
        id = g_gameThread.load(std::memory_order_relaxed);
    }
    return GetCurrentThreadId() == id;
}

// A render call on a thread other than the game thread gets the last view and
// pose of a player the game thread has drawn; before that there is none to give it.
void ApplyLast(int player, cu::FVector& location, cu::FRotator& rotation, std::uintptr_t viewInfo) {
    bool firstPerson = false;
    if (g_firstPerson) {
        if (const FirstPersonCamera::View v = g_firstPerson->Last(player); v.drawn || v.flying) {
            g_firstPerson->DrawFrom(v, location, rotation, viewInfo);
            firstPerson = v.settled;
        }
    }
    const auto& applier = g_appliers[static_cast<std::size_t>(player)];
    // With VR up only the eyes themselves have the head, and those are the game thread's.
    if (!applier || (player == 0 && g_headset->Up())) return;
    DrawnFovOnto(player, viewInfo);
    if (!ViewTakesPose(firstPerson)) return;
    if (g_carries && TrackingEnabled()) TakeOff(rotation, LastCarried(player));
    Vec3 eye = ue_frame::In(location);
    Rot view = ue_frame::In(rotation);
    applier->ApplyLast(eye, view);
    location = ue_frame::Out(eye);
    rotation = ue_frame::Out(view);
}

template <class R>
void ApplyTo(std::uintptr_t controller, void* outLocation, void* outRotation, std::uintptr_t returnAddress) {
    R* l = static_cast<R*>(outLocation);
    R* r = static_cast<R*>(outRotation);
    cu::FVector location{l[0], l[1], l[2]};
    cu::FRotator rotation{r[0], r[1], r[2]};
    const int player = g_scene->PlayerOf(controller);
    if (player < 0) {
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true))
            log::Line("view: a view is drawn for a local player that is no tracked player at this machine (%s); it "
                      "keeps the game's own view and no head pose",
                      g_scene->LocalPlayerName(controller).c_str());
        return;
    }
    const auto viewInfo = reinterpret_cast<std::uintptr_t>(outLocation);
    if (OnGameThread()) {
#ifdef UHT_DEV_INPUT
        dev_console::Tick(controller);
#endif
        cu::FRotator clean = rotation;
        // The headset gets the flat picture until the engine's Draw is found.
        if (!g_drawOn && g_stereo && g_headset->Look(g_stereo->VrOn())) g_stereo->Compose();
        const bool stereo = g_stereo && g_stereo->Wanted();
        if (g_follow || stereo || (g_stereo && g_stereo->Holds())) DetourDrawBelow();
        if (stereo && g_inDraw && g_scene->PlayerField() >= 0) g_stereo->See(ReadAt<std::uintptr_t>(controller + g_scene->PlayerField()));
        const eyes::Eye eye = g_stereo ? g_stereo->InsideEye() : eyes::Eye::None;
        {
            const eyes::Stereo::Whole whole(g_stereo);
            ApplyPose(eye, controller, player, location, rotation, viewInfo);
        }
        if (g_stereo && g_stereo->RightEye()) g_stereo->ToRightEye(location, rotation);
        if (g_stereo) g_stereo->LookForKeptLens();
        if (g_carries && TrackingEnabled()) TakeOff(clean, LastCarried(player));
        // Inside, the weapon is drawn through each eye's own edges, as the world is.
        if (g_foreground && eye == eyes::Eye::None) foreground::Drawn(returnAddress, viewInfo, clean, rotation);
    } else {
        ApplyLast(player, location, rotation, viewInfo);
    }
    l[0] = static_cast<R>(location.X), l[1] = static_cast<R>(location.Y), l[2] = static_cast<R>(location.Z);
    r[0] = static_cast<R>(rotation.Pitch), r[1] = static_cast<R>(rotation.Yaw), r[2] = static_cast<R>(rotation.Roll);
    t_givenView = {true, location, rotation};
}

// Gameplay's calls for the view point of a player drawn in first person get the
// clean eye: the audio listener (APlayerController::GetAudioListenerPosition)
// and the rest then hear and look from the head the game steers and aims by.
// Only the render call takes the head pose.
template <class R>
void GiveEye(std::uintptr_t controller, std::uintptr_t returnAddress, void* outLocation, void* outRotation) {
    if (!g_scene->TellsPlayersApart()) return;
    const int player = g_scene->LocalPlayerOf(controller);
    if (player < 0) return;
    const FirstPersonCamera::View v = g_firstPerson->Last(player);
    if (!v.drawn || v.flying) return;
    R* l = static_cast<R*>(outLocation);
    R* r = static_cast<R*>(outRotation);
    l[0] = static_cast<R>(v.eye.X), l[1] = static_cast<R>(v.eye.Y), l[2] = static_cast<R>(v.eye.Z);
    r[0] = static_cast<R>(v.facing.Pitch), r[1] = static_cast<R>(v.facing.Yaw), r[2] = static_cast<R>(v.facing.Roll);
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true))
        log::Line("first person: gameplay's calls for player %d's view point get the clean eye (%.0f %.0f %.0f), facing "
                  "yaw %.1f; first from RVA 0x%llx",
                  player + 1, v.eye.X, v.eye.Y, v.eye.Z, v.facing.Yaw,
                  static_cast<unsigned long long>(returnAddress - g.code->Map().base));
}

template <std::size_t I>
void __fastcall Detour(std::uintptr_t controller, void* outLocation, void* outRotation) {
    const auto returnAddress = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    g_original[I](controller, outLocation, outRotation);
    if (!IsRenderCaller(returnAddress)) {
        if (g_firstPerson && DoubleReals()) GiveEye<double>(controller, returnAddress, outLocation, outRotation);
        else if (g_firstPerson) GiveEye<float>(controller, returnAddress, outLocation, outRotation);
        return;
    }
    if (!LooksLikeViewInfo(outLocation, outRotation)) return;
    if (DoubleReals()) ApplyTo<double>(controller, outLocation, outRotation, returnAddress);
    else ApplyTo<float>(controller, outLocation, outRotation, returnAddress);
}

template <std::size_t... I>
constexpr std::array<void*, kMaxTargets> DetourTable(std::index_sequence<I...>) {
    return {reinterpret_cast<void*>(&Detour<I>)...};
}
const std::array<void*, kMaxTargets> kDetours = DetourTable(std::make_index_sequence<kMaxTargets>{});

// [head] view_carries: the game's own camera turn, as paths to its three axes.
void UseViewCarries(const ue::Path& carries) {
    const char* axes[3] = {"Pitch", "Yaw", "Roll"};
    for (std::size_t i = 0; i < 3; ++i) {
        g_carriesAxes[i] = ue::ParsePath(carries.text + "." + axes[i]);
        RootAtWorld(g_carriesAxes[i]);
    }
    g_carries = true;
    log::Line("view: the game's own camera adds %s to the view; it is taken off before the head pose goes on",
              carries.text.c_str());
}

void LogProfile() {
    log::Line("profile: %s%s%s; engine gates cursor %s, paused %s, view target %s; %zu game gates",
              g.profile.source.c_str(), g.profile.name.empty() ? "" : ", ", g.profile.name.c_str(),
              g.profile.cursorGate ? "on" : "off", g.profile.pausedGate ? "on" : "off",
              g.profile.viewTargetGate ? "on" : "off", g.profile.gates.size());
    for (const ue::Path& path : g.profile.cursorUnless)
        log::Line("profile: the cursor gate stands aside while %s", path.text.c_str());
    for (const ue::Path& path : g.profile.stereo.without)
        log::Line("profile: 3D and VR leave out %s", path.text.c_str());
    for (const ue::Path& path : g.profile.vr.glass)
        log::Line("profile: in VR the player looks through glass while %s", path.text.c_str());
    for (const ue::Path& path : g.profile.vr.flatWhile)
        log::Line("profile: VR is on the headset's flat screen while %s", path.text.c_str());
    for (const ue::Path& path : g.profile.stereo.flatWhile)
        log::Line("profile: 3D shows both eyes the game's one picture while %s", path.text.c_str());
    if (!g.profile.stereo.flatUntilPlay.empty()) log::Line("profile: a level is flat in 3D and VR until play begins in it");
    if (g.profile.playerActor)
        log::Line("profile: where the controller has no pawn, the player is %s", g.profile.playerActor->text.c_str());
    for (const profile::Gate& gate : g.profile.gates) {
        std::string unless;
        for (const ue::Path& path : gate.unless) unless += (unless.empty() ? ", unless " : " and ") + path.text;
        for (const ue::Path& path : gate.unlessAny) unless += (unless.empty() ? ", unless " : " or ") + path.text;
        log::Line("profile: gate %s holds the pose off as '%s'%s", gate.path.text.c_str(), gate.reason.c_str(), unless.c_str());
    }
}

// g.aspectAxes off the enum; false, with `why`, when an entry is not found.
bool ReadAspectAxes(const cu::Objects& objects, std::string& why) {
    const char* entries[] = {"AspectRatio_MaintainYFOV", "AspectRatio_MaintainXFOV", "AspectRatio_MajorAxisFOV"};
    for (std::size_t i = 0; i < std::size(entries); ++i) {
        const auto v = cu::EnumValue(objects, "/Script/Engine.EAspectRatioAxisConstraint", entries[i], why);
        if (!v) return false;
        g.aspectAxes[i] = *v;
    }
    std::string absent;
    g.aspectAxes[kBestAxisFov] =
        cu::EnumValue(objects, "/Script/Engine.EAspectRatioAxisConstraint", "AspectRatio_BestAxisFOV", absent).value_or(-1);
    return true;
}

// The fields that say what MinimalViewInfo.FOV measures, for GameFov.
void FindFovFields(const ue::Discovery& discovery) {
    if (const std::uintptr_t local = discovery.objects.FindPath("/Script/Engine.LocalPlayer"); !local || g_scene->PlayerField() < 0) {
        log::Line("fov: LocalPlayer or PlayerController.Player is not reflected; GameFov is not drawn");
    } else if (const auto c = g.refl->Find(local, "AspectRatioAxisConstraint"); !c || c->size != 1) {
        log::Line("fov: LocalPlayer.AspectRatioAxisConstraint is not a reflected byte; GameFov is not drawn");
    } else if (std::string why; !ReadAspectAxes(discovery.objects, why)) {
        log::Line("fov: %s; GameFov is not drawn", why.c_str());
    } else {
        g.aspectConstraint = c->offset;
        if (const std::uintptr_t info = discovery.objects.FindPath("/Script/Engine.MinimalViewInfo"); info) {
            const auto ratio = g.refl->Find(info, "AspectRatio");
            const auto at = g.refl->Find(info, "Location");
            if (ratio && at && ratio->size == 4) g.aspectRatioAfterLocation = ratio->offset - at->offset;
            const auto constrain = g.refl->Find(info, "bConstrainAspectRatio");
            std::int32_t byte = 0;
            std::uint8_t bit = 0;
            if (constrain && at && g.aspectRatioAfterLocation && g.refl->BoolBit(*constrain, byte, bit)) {
                g.constrainAfterLocation = byte - at->offset;
                g.constrainBit = bit;
            } else {
                log::Line("fov: MinimalViewInfo.bConstrainAspectRatio or AspectRatio is not reflected; a view that constrains "
                          "its aspect ratio is drawn on the player's axis");
            }
        }
        std::string name;
        for (const char letter : std::string_view(kMaintainYFovSwitch)) name += {letter, '\0'};
        g.fovAtViewAspect = DoubleReals() ||
                            !cameraunlock::memory::FindBytes(*discovery.objects.mem, g.code->Map().readonly, name).empty();
        if (g.fovAtViewAspect && !g.aspectRatioAfterLocation)
            log::Line("fov: MinimalViewInfo.AspectRatio is not reflected; a MaintainYFOV view's FOV is taken as vertical");
        log::Line("fov: GameFov is drawn on MinimalViewInfo.FOV, on the axis LocalPlayer.AspectRatioAxisConstraint (+0x%x) names",
                  static_cast<unsigned>(c->offset));
    }
}

// A [reticle] the build cannot run holds the head pose at the clean view (aim_hold.h).
template <class Make>
void TryCrosshair(Make make) {
    try {
        make();
        hold::Installed("crosshair");
    } catch (const std::exception& e) {
        hold::Missing("crosshair", e.what());
    }
}

void StartCrosshair(const ue::Discovery& discovery, const cameraunlock::memory::LoadedModule& code) {
    if (g.profile.reticle && !g.profile.reticle->screenClass.empty()) {
        TryCrosshair([&] {
            WaitForDefaults(discovery, {"/Script/UMG.Default__WidgetLayoutLibrary"});
            g_screen.emplace(discovery, *g.refl, code, *g.profile.reticle);
        });
    } else if (g.profile.reticle && !g.profile.reticle->hud.empty()) {
        TryCrosshair([&] { g_hudTexture.emplace(discovery, *g.refl, code, *g.profile.reticle); });
    } else if (g.profile.reticle && !g.profile.reticle->im2dTextures.empty()) {
        TryCrosshair([&] {
            WaitForDefaults(discovery, {"/Script/UMG.Default__WidgetLayoutLibrary"});
            g_im2d.emplace(discovery, *g.refl, code, *g.profile.reticle);
        });
    } else if (g.profile.reticle && !g.profile.reticle->movies.empty()) {
        TryCrosshair([&] {
            WaitForDefaults(discovery, {"/Script/UMG.Default__WidgetLayoutLibrary"});
            g_movie.emplace(discovery, *g.refl, *g.profile.reticle);
        });
    } else if (g.profile.reticle) {
        TryCrosshair([&] {
            WaitForDefaults(discovery, {"/Script/UMG.Default__WidgetLayoutLibrary", "/Script/UMG.Default__SlateBlueprintLibrary"});
            const profile::Reticle& r = *g.profile.reticle;
            g_reticle.emplace(*g.refl, discovery.processEvent, cu::CrosshairWidgets{r.holder, r.property, r.widgets, r.names, r.within});
            log::Line("reticle: aim traced up to %.0f m out", r.distanceCm / 100.0);
        });
        if (const profile::Reticle& r = *g.profile.reticle; g_reticle && !r.covers.empty()) {
            try {
                g_cover.emplace(discovery, *g.refl, r.covers, r.within);
            } catch (const std::exception& e) {
                log::Line("reticle: no black can be laid beside the scope, so the scene shows there with the head turned: %s", e.what());
            }
        }
    } else if (g.profile.crosshair.rfind("backend:", 0) == 0) {
        // [game] crosshair names the code that puts the game's own crosshair on
        // the shot with no [reticle] (the game projecting it through the view
        // point this backend gives the head pose, or a steering module).
        log::Line("crosshair: %s", g.profile.crosshair.c_str());
        if (!g.profile.aimPoint) return feature::On("crosshair");
        TryCrosshair([&] { g_aimPoint.emplace(discovery, *g.refl, *g_scene, *g.profile.aimPoint); });
    } else {
        feature::Off("crosshair", profile::OffReason(g.profile, "crosshair", "no profile names the game's crosshair, so HeadStart leaves it where the game draws it"));
    }
}

void StartZoom() {
    if (g.profile.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (!g.profile.zoom.enabled) log::Line("zoom: the profile turns zoom compensation off");
    else if (g.profile.zoom.base) log::Line("zoom: compensated against the game's FOV setting, %s", g.profile.zoom.base->text.c_str());
    else log::Line("zoom: compensated against the FOV the view is drawn at longest");
}

// A weapon drawn through its own narrower projection (Gearbox's
// MinimalViewInfo.ForegroundFOV, Tiny Tina's Wonderlands) is turned so its
// sights stay on the clean aim with the head turned. Not with a
// first-person view of the game's own, which draws no weapon of its own.
void StartForeground(const ue::Discovery& discovery, const cameraunlock::memory::LoadedModule& code) {
    if (const std::uintptr_t info = discovery.objects.FindPath("/Script/Engine.MinimalViewInfo"); !info) {
        log::Line("foreground: MinimalViewInfo is not loaded; a weapon drawn through its own projection is not turned");
    } else if (const auto foregroundFov = g.refl->Find(info, "ForegroundFOV"); !foregroundFov) {
        log::Line("foreground: this build's MinimalViewInfo has no ForegroundFOV, so no foreground turn is made");
    } else if (foregroundFov->type != "FloatProperty") {
        log::Line("foreground: MinimalViewInfo.ForegroundFOV is a %s, not a FloatProperty; the weapon's projection is left alone",
                  foregroundFov->type.c_str());
    } else if (g.profile.firstPerson) {
        log::Line("foreground: the profile draws its own first-person view; the weapon's projection is left alone");
    } else {
        foreground::Start(code, discovery.renderFunctions, g.fovAfterLocation, foregroundFov->offset - discovery.viewInfo.location,
                          discovery.layout.realSize);
        g_foreground = true;
        log::Line("foreground: the weapon is drawn at MinimalViewInfo.ForegroundFOV (+0x%llx); its projection is looked for "
                  "from the render call",
                  static_cast<unsigned long long>(foregroundFov->offset));
    }
}

void StartAds(const ue::Discovery& discovery) {
    if (!g.profile.ads) {
        feature::Off("ads", profile::OffReason(g.profile, "ads", "no profile says when the sights are up"));
        return;
    }
    std::string any;
    for (const ue::Path& path : g.profile.ads->aiming) any += (any.empty() ? "" : " or ") + path.text;
    log::Line("ads: sights are up while %s; what that does is the player's aim mode", any.c_str());
    if (g.profile.adsForwardStopM > 0)
        log::Line("ads: a lean in stops %.2f m forward with the sights up", g.profile.adsForwardStopM);
    feature::On("ads");
    // The marker is an extra on top of the aim modes, like collision.
    try {
        g_marker.emplace(discovery, *g.refl);
    } catch (const std::exception& e) {
        log::Line("aim marker: free look with a marker draws no mark: %s", e.what());
    }
}

void StartFollows(const ue::Discovery& discovery, const Config& config) {
    if (g.profile.follows.empty()) {
        feature::Off("light-follow", profile::OffReason(g.profile, "light-follow", "no profile names a light that turns with the head"));
        return;
    }
    g_follow.emplace(discovery, *g.refl);
    bool light = false;
    for (const profile::Follow& f : g.profile.follows) {
        if (f.light)
            log::Line("follow: %s turns with the head, by %.2f of its turn", f.component.text.c_str(), config.light.multiplier);
        else
            log::Line("follow: %s is worn on the face and turns exactly with the view", f.component.text.c_str());
        light = light || f.light;
    }
    if (light)
        feature::On("light-follow");
    else
        feature::Off("light-follow", profile::OffReason(g.profile, "light-follow",
                                                        "the profile names only things worn on the face, no light"));
}

void StartStereo(const ue::Discovery& discovery, const cameraunlock::memory::LoadedModule& code) {
    g_headset = new headset::Headset;
    if (!g.profile.vr.off.empty()) g_headset->CannotBe(g.profile.vr.off);
    // Nothing looks for a headset without a Stereo, so this is said here and not once VR is up.
    const auto without = [](const std::string& why) {
        feature::Off("stereo", why);
        log::Line("vr: the player cannot be inside this game: %s", why.c_str());
    };
    if (!g.profile.stereo.off.empty()) return without(g.profile.stereo.off);
    if (!g.profile.stereo.without.empty()) {
        try {
            WaitForDefaults(discovery, {"/Script/Engine.Default__KismetStringLibrary"});
            g_leftOut.emplace(discovery, *g.refl);
        } catch (const std::exception& e) {
            log::Line("3d: what [stereo] without names stays drawn: %s", e.what());
        }
    }
    // 3D is an extra on top of tracking, like collision.
    try {
        WaitForDefaults(discovery, {"/Script/Engine.Default__GameplayStatics"});
        g_stereo = new eyes::Stereo(discovery, *g.refl, code, g.profile.stereo.screenM, g_gameWindow, &StereoAim, headset::SeenFor(g.profile.vr.cullsBeforeDraw, eyes::SeenFn(&StereoSeen)), *g_headset, g.profile.stereo.eyeByEye,
                                     g.profile.stereo.engineLimits, g.profile.stereo.flatUntilPlay);
        if (!g.profile.vr.ownScope.empty()) g_stereo->LeaveOutScope(g.profile.vr.ownScope);
        if (g.profile.stereo.engineLens) {
            WaitForDefaults(discovery, {"/Script/Engine.Default__LocalPlayer"});
            g_stereo->TakeEnginesLens();
        }
        if (g.profile.stereo.clientViewport) g_stereo->TakeClientViewport();
        if (!g_stereo->Refused()) feature::On("stereo");
    } catch (const std::exception& e) {
        return without(e.what());
    }
    std::string why;
    try {
        if (!g.kismetSystem) {
            g.getRealTimeSeconds = cu::ScriptFunction(*g.refl, discovery.processEvent, "/Script/Engine.GameplayStatics:GetRealTimeSeconds");
            g.getRealTimeSeconds.Param("WorldContextObject", sizeof(std::uintptr_t));
            g.getRealTimeSeconds.Param("ReturnValue", sizeof(float));
            g.gameplayStatics = discovery.objects.FindPath("/Script/Engine.Default__GameplayStatics");
        }
        if (!g.profile.vr.marksBy.empty()) {
            // A class that a patch renamed never comes, and is not waited for.
            std::vector<std::string> defaults;
            for (std::string path : g.profile.vr.marksBy)
                if (discovery.objects.FindPath(path)) defaults.push_back(path.insert(path.rfind('.') + 1, "Default__"));
            WaitForDefaults(discovery, defaults);
        }
        return void(g_panelView.emplace(discovery, *g.refl, code, g.profile.vr.marksLate, g.profile.vr.marksBy));
    } catch (const std::exception& e) {
        why = e.what();
    }
    log::Line("vr: what the game's interface pins to the world is off its object on the HUD's panel: %s", why.c_str());
}

void StartWeapon(const ue::Discovery& discovery) {
    const std::string& part = g.profile.weapon->parts.front().text;
    try {
        WaitForDefaults(discovery, {"/Script/Engine.Default__KismetStringLibrary"});
        if (!g.profile.weapon->fovCollection.empty()) WaitForDefaults(discovery, {"/Script/Engine.Default__KismetMaterialLibrary"});
        if (!g.profile.weapon->fovCollection.empty()) g_weaponCollection.emplace(discovery, *g.refl, g.profile.weapon->fovParameter);
        g_weapon.emplace(discovery, *g.refl, AnimatorWith(discovery, g.profile.weapon->viewBone), *g.profile.weapon);
        log::Line("weapon: %s drawn through %s, to be turned with the head so the aim lands under the crosshair",
                  part.c_str(),
                  g.profile.weapon->fov ? g.profile.weapon->fov->text.c_str()
                                        : ((g.profile.weapon->fovCollection.empty() ? "its material's FOV parameter " : g.profile.weapon->fovCollection + "'s ") +
                                           g.profile.weapon->fovParameter).c_str());
    } catch (const std::exception& e) {
        hold::Missing("weapon-view", part + " cannot be turned with the head: " + e.what());
    }
}

void StartHeld(const ue::Discovery& discovery) {
    try {
        g_held.emplace(AnimatorWith(discovery, g.profile.held->arms.front()), discovery, *g.refl, *g.profile.held);
    } catch (const std::exception& e) {
        log::Line("vr: what is held stays where the game has it: %s", e.what());
    }
}

void StartWeaponViewFov(const ue::Discovery& discovery) {
    const profile::WeaponViewFov& w = *g.profile.weaponViewFov;
    hold::Require("weapon-view");
    try {
        WaitForDefaults(discovery, {"/Script/Engine.Default__KismetStringLibrary", "/Script/Engine.Default__KismetMaterialLibrary"});
        g_weaponViewFov.emplace(discovery, *g.refl, w.parameter);
        log::Line("weapon: %s's %s is to be given the drawn view's FOV with the head pose, so the weapon is drawn as the world is",
                  w.collection.text.c_str(), w.parameter.c_str());
    } catch (const std::exception& e) {
        hold::Missing("weapon-view", std::string("the held weapon slides by another amount than the world: ") + e.what());
    }
}

void StartEyeFollowers(const ue::Discovery& discovery) {
    g_eyeFollowers.emplace(discovery, *g.refl);
    g_eyeUnread.assign(g.profile.eyeParameters.size(), std::string());
    for (const profile::EyeParameter& e : g.profile.eyeParameters)
        log::Line("eye: %s's vector parameter %s is given the drawn eye", e.material.text.c_str(), e.parameter.c_str());
    for (const profile::EyeAnchor& e : g.profile.eyeAnchors)
        log::Line("eye: %s is moved with the lean, kept in front of the drawn eye", e.component.text.c_str());
}

void StartHead(const ue::Discovery& discovery) {
    if (!g.profile.head) {
        feature::Off("head", profile::OffReason(g.profile, "head", "no profile names the character's head bones"));
        return;
    }
    // The head turn is an extra on top of tracking, like collision.
    try {
        g.actorRotation = cu::ScriptFunction(*g.refl, discovery.processEvent, "/Script/Engine.Actor:K2_GetActorRotation");
        g.actorRotation.Param("ReturnValue", discovery.layout.realSize * 3);
        g_head.emplace(AnimatorWith(discovery, g.profile.head->bone), *g.profile.head);
        feature::On("head");
    } catch (const std::exception& e) {
        log::Line("head: the character's head is the game's: %s", e.what());
        feature::Off("head", e.what());
        return;
    }
    if (g.profile.head->pieces.empty()) return;
    try {
        g_headPieces.emplace(discovery, *g.refl);
        log::Line("head: %zu pieces worn on it are placed again once it has turned", g.profile.head->pieces.size());
    } catch (const std::exception& e) {
        log::Line("head: what is worn on it does not turn with it: %s", e.what());
    }
}

void StartFirstPerson(const ue::Discovery& discovery, const cameraunlock::memory::LoadedModule& code) {
    if (!g.profile.firstPerson) {
        if (const auto absent = g.profile.absent.find("first-person"); absent != g.profile.absent.end())
            feature::Off("first-person", absent->second);
        return;
    }
    // First person is an extra on top of tracking, like the head turn.
    try {
        if (g.profile.firstPerson->aimByCameraView) g_cameraView = camera_view::FindGetter(*g.refl, code.Map());
        g_firstPerson.emplace(*g_scene, *g_gates, discovery, *g.refl, code, *g.profile.firstPerson, g.fovAfterLocation,
                              g_gameWindow);
        if (g_head && !g.profile.head->leanFrom.empty()) g_firstPerson->LeanHeadWith(*g_head);
        // The GTA Trilogy's steering turns the actor itself.
        if (g.profile.firstPerson->turnBodyYaw && g.profile.modules.empty()) {
            g_bodyTurner.emplace(AnimatorWith(discovery, g.profile.firstPerson->bone), discovery, *g.refl,
                                 g.profile.firstPerson->turnBodyExcept);
            g_firstPerson->TurnBodyWith(*g_bodyTurner);
        }
        feature::On("first-person");
    } catch (const std::exception& e) {
        g_firstPerson.reset();
        g_cameraView.reset();
        log::Line("first person: off, the view is the game's: %s", e.what());
        feature::Off("first-person", e.what());
    }
}

// A [[module]] that steers the game by the first-person view. A first-person
// view the game does not steer or aim by is worse than the game's own camera,
// so the one does not come up without the other.
template <class InstallModule>
void StartSteering(const char* game, Steering steering, InstallModule install) {
    if (!g_firstPerson) {
        log::Line("steering: off, since first person is");
        return;
    }
    try {
        install();
        g_firstPerson->SteerWith(steering);
    } catch (const std::exception& e) {
        g_firstPerson.reset();
        g_cameraView.reset();
        log::Line("first person: off, the view is the game's: %s's steering: %s", game, e.what());
        feature::Off("first-person", std::string(game) + "'s steering: " + e.what());
    }
}

bool HasModule(const char* name) {
    return std::find(g.profile.modules.begin(), g.profile.modules.end(), name) != g.profile.modules.end();
}

void StartSteeringModules(const ue::Discovery& discovery, const cameraunlock::memory::LoadedModule& code) {
    if (HasModule(ascent::kModuleName))
        StartSteering("The Ascent", Steering::Ascent, [&] {
            skeleton::Animator& animator = AnimatorWith(discovery, g.profile.firstPerson->bone);
            WaitForDefaults(discovery, {"/Script/UMG.Default__WidgetLayoutLibrary", "/Script/UMG.Default__SlateBlueprintLibrary",
                                        "/Script/UMG.Default__WidgetBlueprintLibrary", "/Script/Engine.Default__KismetStringLibrary"});
            ascent::Install(discovery, *g.refl, code, animator);
        });
    if (HasModule(weird_west::kModuleName))
        StartSteering("Weird West", Steering::WeirdWest, [&] { weird_west::Install(discovery, *g.refl, code); });
    if (HasModule(abzu::kModuleName))
        StartSteering("ABZU", Steering::Abzu, [&] { abzu::Install(discovery, *g.refl, code); });
    if (HasModule(gta_trilogy::kModuleName))
        StartSteering("the GTA Trilogy", Steering::GtaTrilogy,
                      [&] {
                          const profile::FirstPerson& first = *g.profile.firstPerson;
                          gta_trilogy::Install(discovery, *g.refl, code, first.followCamera == profile::FirstPerson::FollowCamera::Turning,
                                               first.turnBodyYaw);
                      });
}

void StartLeanCollision(const ue::Discovery& discovery) {
    if (!g.profile.collision.enabled) {
        log::Line("lean: the profile turns collision off, so a lean can go through walls");
        feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
        return;
    }
    // Collision is an extra on top of tracking; a build it cannot run on
    // still tracks, and the log says the lean is unguarded and why.
    try {
        g_lean.emplace(discovery, *g.refl, g.profile.collision);
        if (g_firstPerson && g.profile.firstPerson->keepOffWalls) g_firstPerson->KeepOffWalls(&EyeOffWalls);
        feature::On("lean-collision");
    } catch (const std::exception& e) {
        log::Line("lean: collision is off, a lean can go through walls: %s", e.what());
        feature::Off("lean-collision", e.what());
    }
}

// MinHook puts a hook's relay within 1 GB of the target, and Hogwarts Legacy has every 64 KB granule within
// 2 GB of its image taken by its own 16 MB blocks about 35 s after start, before its window is up and
// Headstart attaches. GetPlayerViewPoint is virtual, so the controllers' vtable
// entries are pointed at the detour instead, which needs no memory near the image.
struct VtableEntry {
    std::uintptr_t entry = 0;
    void* was = nullptr;
};

// Each entry is added to `written` before it is written, so a failure part way leaves the caller the ones to put back.
void PointVtablesAt(const cameraunlock::memory::LoadedModule& code, const ue::Discovery& discovery, std::uintptr_t target, std::size_t i,
                    std::vector<VtableEntry>& written) {
    const std::uintptr_t playerController = discovery.objects.FindPath("/Script/Engine.PlayerController");
    const auto entries = playerController
                             ? ue::GetPlayerViewPointEntries(*g.refl, playerController, discovery.viewPointSlot, target)
                             : std::unordered_set<std::uintptr_t>{};
    if (entries.empty())
        throw std::runtime_error("no detour on GetPlayerViewPoint: MinHook found no memory near it and no controller's "
                                 "vtable holds it");
    g_original[i] = reinterpret_cast<ViewPointFn>(target);
    for (const std::uintptr_t entry : entries) {
        // Listed first: a write that throws after the swap is still put back.
        written.push_back({entry, reinterpret_cast<void*>(target)});
        hooks::SwapSlot(reinterpret_cast<void**>(entry), kDetours[i], "GetPlayerViewPoint");
    }
    log::Line("view: GetPlayerViewPoint at RVA 0x%llx detoured through %zu vtable entries (no memory near it for MinHook)",
              static_cast<unsigned long long>(target - code.Map().base), entries.size());
}

ViewPointWatch g_viewPoints{kMaxTargets};
// The implementations detoured through vtable entries, whose new controllers' entries still hold them.
std::vector<std::pair<std::uintptr_t, std::size_t>> g_byVtable;

void DetourViewPoints(const ue::Discovery& discovery, const cameraunlock::memory::LoadedModule& code,
                      const std::vector<ViewPointWatch::Target>& fresh) {
    std::lock_guard<std::mutex> hold(RuntimeHooks());
    auto& hm = hooks::HookManager::Instance();
    cameraunlock::hooks::InitializeHooksOrThrow();
    const std::uintptr_t base = code.Map().base;
    // Every detour is made before any goes in, and a failure takes out the ones that went in:
    // a view detoured on some of a build's controllers would be tracked with no hotkeys.
    struct Target {
        std::uintptr_t address = 0;
        std::size_t index = 0;
        bool byVtable = false;
    };
    std::vector<Target> targets;
    for (const ViewPointWatch::Target& t : fresh) {
        const std::uintptr_t target = t.address;
        const std::size_t i = *t.detour;
        const auto created = hm.CreateHook(reinterpret_cast<void*>(target), kDetours[i], reinterpret_cast<void**>(&g_original[i]));
        if (created != hooks::HookStatus::Ok && created != hooks::HookStatus::ErrorMemoryAlloc) {
            for (const Target& made : targets)
                if (!made.byVtable) hm.RemoveHook(reinterpret_cast<void*>(made.address));
            throw std::runtime_error(std::string("no detour on GetPlayerViewPoint: ") + hooks::HookStatusToString(created));
        }
        targets.push_back({target, i, created == hooks::HookStatus::ErrorMemoryAlloc});
    }
    std::vector<void*> enabled;
    std::vector<VtableEntry> written;
    try {
        for (const Target& t : targets) {
            if (t.byVtable) {
                PointVtablesAt(code, discovery, t.address, t.index, written);
                continue;
            }
            if (const auto s = hm.EnableHook(reinterpret_cast<void*>(t.address)); s != hooks::HookStatus::Ok)
                throw std::runtime_error(std::string("detour on GetPlayerViewPoint not enabled: ") + hooks::HookStatusToString(s));
            enabled.push_back(reinterpret_cast<void*>(t.address));
            log::Line("view: detoured GetPlayerViewPoint at RVA 0x%llx", static_cast<unsigned long long>(t.address - base));
        }
    } catch (...) {
        // Disabled and left made: a thread may be inside a detour that went in, on its way to the trampoline.
        std::size_t disabled = 0;
        for (void* t : enabled)
            if (hm.DisableHook(t) == hooks::HookStatus::Ok) ++disabled;
        std::size_t putBack = 0;
        for (const VtableEntry& e : written) {
            try {
                hooks::SwapSlot(reinterpret_cast<void**>(e.entry), e.was, "GetPlayerViewPoint");
                ++putBack;
            } catch (const std::exception& again) {
                log::Line("view: %s", again.what());
            }
        }
        log::Line("view: %zu of the %zu GetPlayerViewPoint detours that went in were disabled, and %zu of %zu vtable entries put back",
                  disabled, enabled.size(), putBack, written.size());
        throw;
    }
    for (const Target& t : targets)
        if (t.byVtable) g_byVtable.emplace_back(t.address, t.index);
}

void PointNewVtables(std::uintptr_t playerController) {
    for (const auto& [target, i] : g_byVtable) {
        const auto entries = ue::GetPlayerViewPointEntries(*g.refl, playerController, g.d->viewPointSlot, target);
        for (const std::uintptr_t entry : entries) hooks::SwapSlot(reinterpret_cast<void**>(entry), kDetours[i], "GetPlayerViewPoint");
        if (!entries.empty())
            log::Line("view: GetPlayerViewPoint at RVA 0x%llx detoured through %zu more vtable entries, of controllers "
                      "made after attach",
                      static_cast<unsigned long long>(target - g.code->Map().base), entries.size());
    }
}

constexpr auto kViewPointsLookEvery = std::chrono::seconds(2);

void LookForViewPoints(std::uintptr_t playerController) {
    const std::uintptr_t base = g.code->Map().base;
    std::vector<ViewPointWatch::Target> fresh;
    for (const ViewPointWatch::Target& t : g_viewPoints.Take(
             ue::GetPlayerViewPointDefaults(*g.refl, g.code->Map(), playerController, g.d->viewPointSlot))) {
        if (t.detour) {
            log::Line("view: a controller class made after attach brings GetPlayerViewPoint at RVA 0x%llx",
                      static_cast<unsigned long long>(t.address - base));
            fresh.push_back(t);
        } else {
            log::Line("view: a controller class made after attach brings GetPlayerViewPoint at RVA 0x%llx, past the %zu "
                      "implementations the hook has detours for, so a view drawn through it has no head pose",
                      static_cast<unsigned long long>(t.address - base), kMaxTargets);
        }
    }
    if (!fresh.empty()) DetourViewPoints(*g.d, *g.code, fresh);
    PointNewVtables(playerController);
}

// A game's own PlayerController class can have no class default yet when the
// backend attaches, and its view is then drawn through an implementation
// nothing detoured, for the whole session.
void WatchViewPoints() {
    try {
        const std::uintptr_t playerController = g.d->objects.FindPath("/Script/Engine.PlayerController");
        if (!playerController) throw std::runtime_error("/Script/Engine.PlayerController is not in the object array");
        const auto started = std::chrono::steady_clock::now();
        LookForViewPoints(playerController);
        log::Line("view: the controller class defaults are looked over every %lld s for GetPlayerViewPoint implementations made after "
                  "attach; a look takes %lld ms",
                  static_cast<long long>(kViewPointsLookEvery.count()),
                  static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - started).count()));
        for (;;) {
            std::this_thread::sleep_for(kViewPointsLookEvery);
            LookForViewPoints(playerController);
        }
    } catch (const std::exception& e) {
        log::Line("view: no longer looking for GetPlayerViewPoint implementations made after attach, so a view drawn "
                  "through one has no head pose: %s",
                  e.what());
    }
}

}  // namespace

#ifdef UHT_DEV_INPUT
namespace {
std::wstring g_devDir;
}
void DevConsoleFrom(const std::wstring& dir) { g_devDir = dir; }
#endif

void ToggleFirstPerson() {
    if (!g_firstPerson) {
        log::Line("hotkey: first person is not running in this game");
        return;
    }
    g_firstPerson->Toggle();
}

void Install(const ue::Discovery& discovery, const cameraunlock::memory::LoadedModule& code, Trackers& trackers, const Config& config,
             profile::Profile profile) {
    g.d = &discovery;
    g.code = &code;
    g.trackers = &trackers;
    g.refl = std::make_unique<cu::Reflection>(discovery.objects, discovery.layout);
    const std::uintptr_t actorClass = discovery.objects.FindPath("/Script/Engine.Actor");
    if (!actorClass) throw std::runtime_error("/Script/Engine.Actor is not loaded");
    process_event::SetByVtables(
        {[&code, &discovery] { return ue::ObjectVtableEntries(*g.refl, code.Map(), discovery.processEvent); },
         [&discovery, actorClass](std::uintptr_t function) {
             return g.refl->IsA(discovery.objects.Outer(function), actorClass);
         }});
    g_scene.emplace(discovery, *g.refl, FindControllerFields(*g.refl));
    const auto defaults = discovery.objects.FindPaths({"/Script/Engine.Default__GameplayStatics",
                                                       "/Script/Engine.Default__KismetSystemLibrary",
                                                       "/Script/Engine.KismetSystemLibrary:GetFrameCount"});
    g_gates.emplace(*g_scene, discovery, *g.refl, defaults[0]);
    if (!defaults[0] || !defaults[1]) throw std::runtime_error("the GameplayStatics or KismetSystemLibrary default object is not loaded");
    if (defaults[2]) {
        g.getFrameCount = cu::ScriptFunction(*g.refl, discovery.processEvent, "/Script/Engine.KismetSystemLibrary:GetFrameCount");
        g.frameCountSize = static_cast<std::size_t>(g.getFrameCount.Param("ReturnValue").size);
        if (g.frameCountSize != 4 && g.frameCountSize != 8)
            throw std::runtime_error("KismetSystemLibrary:GetFrameCount returns " + std::to_string(g.frameCountSize) +
                                     " bytes, not an int32 or an int64");
        g.kismetSystem = defaults[1];
    }
    g.rotationAfterLocation = discovery.viewInfo.rotation - discovery.viewInfo.location;
    g.fovAfterLocation = discovery.viewInfo.fov - discovery.viewInfo.location;
    RootPathsAtWorld(profile);
    if (profile.head && profile.head->viewCarries) UseViewCarries(*profile.head->viewCarries);
    g.profile = std::move(profile);
    g_scene->Use(g.profile);
    g_gates->Use(g.profile);
    LogProfile();
    ApplierOf(0);
    FindFovFields(discovery);
    if (!g_scene->TellsPlayersApart())
        log::Line("players: PlayerController.Player, GameInstance.LocalPlayers or World.OwningGameInstance is not "
                  "reflected, so every view is player one's");
    else
        log::Line("players: up to %d local players, player n on UdpPort + n - 1 (from UDP port %d)",
                  Trackers::kMaxPlayers, config.udp_port);
    StartCrosshair(discovery, code);
    StartZoom();
    StartForeground(discovery, code);
    if (!g.profile.position.horizon) log::Line("position: the lean follows the full view, not the horizon");
    StartAds(discovery);
    StartFollows(discovery, config);
    StartStereo(discovery, code);
    if (g.profile.weapon) StartWeapon(discovery);
    if (g.profile.weaponViewFov) StartWeaponViewFov(discovery);
    if (g.profile.held) StartHeld(discovery);
    if (!g.profile.eyeParameters.empty() || !g.profile.eyeAnchors.empty()) StartEyeFollowers(discovery);
    if (g.profile.head && g.profile.head->online)
        g_online.emplace(*g.refl, g_scene->Paths(), ProcessEventOf(discovery), *g.profile.head);
    StartHead(discovery);
    StartFirstPerson(discovery, code);
    for (const profile::HideWhileTurned& h : g.profile.hideWhileTurned) {
        try {
            g_hideWhileTurned.emplace_back(discovery, *g.refl, h);
        } catch (const std::exception& e) {
            log::Line("hide while turned: %s stays drawn: %s", h.mesh.text.c_str(), e.what());
        }
    }
    StartSteeringModules(discovery, code);
    StartLeanCollision(discovery);
    SetTrackingEnabled(config.enable_on_startup);
    SetWorldSpaceYaw(config.world_space_yaw);
    if (g.profile.worldSpaceYaw) {
        PinWorldSpaceYaw(*g.profile.worldSpaceYaw);
        log::Line("view: yaw mode %s, pinned by the profile", *g.profile.worldSpaceYaw ? "world" : "camera");
    }

    const ControllerFields& fields = g_scene->Fields();
    log::Line("view: gates at Pawn 0x%x, PlayerCameraManager 0x%x, ViewTarget.Target 0x%x, bShowMouseCursor 0x%x mask 0x%02x",
              fields.pawn, fields.cameraManager, fields.viewTarget, fields.cursorByte, fields.cursorMask);
    if (g.kismetSystem)
        log::Line("view: a frame's repeat render calls are known by GetFrameCount (%zu bytes)", g.frameCountSize);
    else
        log::Line("view: this build has no GetFrameCount; a render call with the same clean view within %.1f ms is a repeat%s",
                  kSameFrameMs, g.gameplayStatics ? ", and with VR up one before the world's clock moves" : "");
#ifdef UHT_DEV_INPUT
    dev_console::Start(discovery, *g.refl, *g_scene, g_devDir);
    log::Line("dev console: CameraUnlockConsole.txt and CameraUnlockWatch.txt are read from beside the backend");
#endif
    const std::vector<ViewPointWatch::Target> found = g_viewPoints.Take(discovery.viewPointTargets);
    if (std::any_of(found.begin(), found.end(), [](const ViewPointWatch::Target& t) { return !t.detour; }))
        throw std::runtime_error(std::to_string(found.size()) + " GetPlayerViewPoint implementations, more than the " +
                                 std::to_string(kMaxTargets) + " the hook has detours for");
    DetourViewPoints(discovery, code, found);
    std::thread(WatchViewPoints).detach();
}

}  // namespace uht::view
