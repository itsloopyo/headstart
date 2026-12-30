// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_view_hook.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>


#include "aim_marker_overlay.h"
#include "cry_aim.h"
#include "cry_body.h"
#include "cry_cvars.h"
#include "cry_eyes.h"
#include "cry_flash_reticle.h"
#include "cry_frame.h"
#include "cry_head.h"
#include "cry_head_light.h"
#include "cry_hud_cursor.h"
#include "cry_hud_projection.h"
#include "cry_lean.h"
#include "cry_lens.h"
#include "cry_punkbuster.h"
#include "cry_state.h"
#include "aim_hold.h"
#include "feature_log.h"
#include "game_fov.h"

namespace uht::cryview {
namespace {

namespace log = ::cameraunlock::logging;

// KCD2's Render takes a pass-info reference in rdx where KCD1's and Prey's take
// none; the detour hands every register argument on, so one signature fits all.
using RenderFn = void(__fastcall*)(void* system, void* a2, void* a3, void* a4);
using UpdateFrustumFn = void(__fastcall*)(void* camera);
using SetViewCameraFn = void(__fastcall*)(void* system, void* camera);
using PassInfoFn = void*(__fastcall*)(void* passInfo, void* camera, int flags);
using CullPrepFn = void(__fastcall*)(void* cullBuffer, void* camera);
using OcclusionPrepFn = void(__fastcall*)(void* cullThread, void* camera, void* a3, void* a4);
using MagnetismTestFn = bool(__fastcall*)(void* interactor, const float* point, float* screen, int mode);

RenderFn g_render = nullptr;
UpdateFrustumFn g_updateFrustum = nullptr;
std::uint32_t g_cameraOffset = 0;
std::optional<view::PoseApplier> g_applier;
bool g_cursorGate = true;
bool g_hudCursor = false;
bool g_hudProjection = false;
bool g_headLight = false;
bool g_head = false;
SetViewCameraFn g_setViewCamera = nullptr;
PassInfoFn g_passInfo = nullptr;
CullPrepFn g_cullPrep = nullptr;
OcclusionPrepFn g_occlusionPrep = nullptr;
MagnetismTestFn g_magnetismTest = nullptr;
std::uint32_t g_cameraSize = 0;
void* g_renderingCamera = nullptr;
std::uintptr_t g_moduleBase = 0;
bool g_reticle = false;
bool g_body = false;
// The wall check the lean is held by; a null query when there is none.
view::LeanQuery g_lean;

using GetViewCameraFn = void*(__fastcall*)(void* system);
using CallFn = void*(__fastcall*)(void* a1, void* a2, void* a3, void* a4);
GetViewCameraFn g_getViewCamera = nullptr;

// While the head pose is in the view camera: the game's own camera (whole, for
// the clean reader) and the thread that put the pose there, the one the clean
// call gives the game's camera back on.
std::atomic<bool> g_poseIn{false};
std::atomic<DWORD> g_poseThread{0};
float g_poseClean[12]{}, g_poseTracked[12]{};
float g_poseFov = 0;
// The game's own FOV and frustum edges while GameFov is in the view camera.
bool g_lensIn = false;
cry::lens::Saved g_lensSaved;
alignas(16) std::uint8_t g_cleanCamera[cry::profile::kMaxCameraSize];
// Where the camera-space body render's GetViewCamera call returns to, handed
// the game's own camera: the body it places on the view would otherwise turn
// with the head twice. 0 when the pose never goes into the view camera.
std::uintptr_t g_cleanReader = 0;

std::atomic<void*> g_system{nullptr};
// The thread Render runs on. The coverage buffer prep works out a frame's pose
// ahead of Render only on this thread, as g_prepared is not shared.
std::atomic<DWORD> g_renderThread{0};
// A tracked call or the coverage buffer prep ahead of Render works out the
// frame's pose, and Render draws that same pose while the game's camera has not
// moved since, so what was projected or culled ahead of it agrees with what
// Render draws.
bool g_inTrackedCall = false;
bool g_prepared = false;
float g_preparedClean[12]{}, g_preparedTracked[12]{};
float g_preparedFov = 0;
// The game's own FOV when the frame was prepared: a zoom step after that is a new frame.
float g_preparedGameFov = 0;
CallFn g_trackedOriginal = nullptr;
CallFn g_cleanOriginal = nullptr;

// With a pass-info builder found, the view camera is never written: the
// builder is handed a copy with the head pose in it, for the length of each
// Render that has a pose to draw (written on the render thread, read by the
// builder inside that Render).
std::atomic<void*> g_viewCamera{nullptr};
std::atomic<bool> g_pending{false};
float g_pendingTracked[12]{};
float g_pendingFov = 0;
// The lens as found when the frame was handed over: the builder may run on
// another thread while LensFound looks for it again.
cry::lens::Layout g_pendingLens;
bool g_pendingLensFound = false;

// The cameras the frame was drawn through. A ring, not one buffer: a pass may
// be built on another thread while the next is built, and a slot is not
// written again until every other one has been.
constexpr int kCopies = 8;
alignas(16) std::uint8_t g_copies[kCopies][cry::profile::kMaxCameraSize];
std::atomic<unsigned> g_nextCopy{0};
std::atomic<std::uint8_t*> g_trackedCopy{nullptr};
std::atomic<ULONGLONG> g_trackedCopyAt{0};
// A copy older than this is not handed to the occlusion prep: tracking went off, or a menu is up.
constexpr ULONGLONG kCopyFreshMs = 250;

// The cameras of the last frame drawn through the head, for what runs during
// the next update: the head light, and the magnetism test.
float g_lastClean[12]{}, g_lastTracked[12]{};
bool g_lastTrackedValid = false;
// Whether the last frame was drawn otherwise than the game set it, by the head
// pose or by GameFov alone (then g_lastTracked is the game's camera), and
// tan(fov / 2) of what it was drawn at over the game's own, 1 at the game's own.
bool g_lastDrawn = false;
float g_lastScale = 1;

// GameFov: the view's FOV override, the view camera's frustum edges once found
// (cry_lens.h), how far into the camera they are looked for, and the last
// reason the view was left at the game's own FOV, so each is said once.
std::optional<view::FovOverride> g_fov;
std::optional<cry::lens::Layout> g_lens;
std::size_t g_lensFloats = cry::lens::kWindow;
std::string g_lensWhy;
int g_lensWhys = 0;
// While the lens does not read, it is looked for again only when the camera's
// FOV or ratio changes, or this many frames on.
constexpr unsigned kLensRetryFrames = 120;
float g_lensTriedFov = 0, g_lensTriedRatio = 0;
unsigned g_lensRetry = 0;
constexpr double kRadToDeg = 57.29577951308232;
// A camera FOV (vertical radians) and width-to-height ratio outside these are
// not a view being drawn, and are left as they are.
constexpr float kMinFovRad = 0.05f, kMaxFovRad = 3.0f;
constexpr float kMinRatio = 0.1f, kMaxRatio = 10.0f;

// CCamera's FOV drawn with and its width-to-height ratio, as discovery read
// them off SetFrustum.
std::uint32_t g_fovField = 0;
std::uint32_t g_ratioField = 0;

// Prey's CSystem::Render draws 2D only while the camera's translation is within
// 0.05 m of the origin on every axis, its sign of a menu or a load. A lean added
// there makes the engine draw a world that is not loaded and a job worker
// crashes in the octree (found in prey-headtracking).
constexpr float kPlacedEpsilon = 0.05f;

bool CursorIsClipped() {
    RECT clip{};
    if (!GetClipCursor(&clip)) return false;
    const long vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const long vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return !(clip.left <= vx && clip.top <= vy && clip.right >= vx + vw && clip.bottom >= vy + vh);
}

// Both Cry mods tell play from a menu by the OS cursor: in play it is hidden or
// clipped to the window, and every menu shows it and lets it go (pause,
// inventory, map, TranScribe; prey-headtracking utility/GameState.cpp:11-64,
// and the same in kingdom-come-deliverance-headtracking). Dialogue and
// cutscenes keep it hidden; a profile holds the pose off in cutscenes and on
// death with the engine values `cutscene` and `dead` (cry_game.h).
std::string CursorHeldBy() {
    if (!g_cursorGate) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid != GetCurrentProcessId()) return "the game window is not in front";
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci)) return "the cursor's state does not read";
    if ((ci.flags & CURSOR_SHOWING) && !CursorIsClipped()) return "the cursor is up";
    return {};
}

std::string HeldBy() {
    std::string held = CursorHeldBy();
    return held.empty() ? crystate::HeldBy() : held;
}

bool g_ads = false;
bool g_marker = false;
// What Compute asks each frame, made once at Install rather than per call.
std::function<std::string()> g_heldBy;
std::function<bool()> g_aiming;

// The free look marker goes on the overlay of the Direct3D the game has loaded,
// D3D12 looked for first: a D3D12 game can have d3d11.dll loaded beside it.
view::Renderer LoadedRenderer(const char*& name) {
    if (GetModuleHandleW(L"d3d12.dll")) {
        name = "Direct3D 12";
        return view::Renderer::D3D12;
    }
    if (GetModuleHandleW(L"d3d11.dll")) {
        name = "Direct3D 11";
        return view::Renderer::D3D11;
    }
    name = "neither Direct3D 11 nor 12";
    return view::Renderer::Other;
}

float* CameraMatrix(void* system) {
    return reinterpret_cast<float*>(static_cast<std::uint8_t*>(system) + g_cameraOffset);
}

bool Placed(const float m[12]) {
    return std::fabs(m[3]) >= kPlacedEpsilon || std::fabs(m[7]) >= kPlacedEpsilon || std::fabs(m[11]) >= kPlacedEpsilon;
}

bool Finite(const float m[12]) {
    for (int i = 0; i < 12; ++i)
        if (!std::isfinite(m[i])) return false;
    return true;
}

void NoteUnplaced(bool unplaced) {
    static bool logged = false;
    if (unplaced == logged) return;
    logged = unplaced;
    log::Line(unplaced ? "view: clean view, the camera is not placed yet (a menu or a load)"
                       : "view: the camera is placed");
}

void NoteLens(const std::string& why) {
    constexpr int kWhys = 6;
    if (why == g_lensWhy || g_lensWhys > kWhys) return;
    g_lensWhy = why;
    if (++g_lensWhys > kWhys) log::Line("fov: the view is drawn at the game's own FOV for more reasons; not logged further");
    else log::Line("fov: the view is drawn at the game's own FOV: %s", why.c_str());
}

// Whether the view camera's frustum edges read where they were found, looking
// for them again while they do not: GameFov has to go into them with the FOV.
bool LensFound(const float* camera) {
    if (g_lens && cry::lens::Matches(camera, *g_lens)) return true;
    const float fov = camera[g_fovField / sizeof(float)], ratio = camera[g_ratioField / sizeof(float)];
    if (fov == g_lensTriedFov && ratio == g_lensTriedRatio && ++g_lensRetry % kLensRetryFrames != 0) return false;
    g_lensTriedFov = fov;
    g_lensTriedRatio = ratio;
    std::string why;
    const std::optional<cry::lens::Layout> found =
        cry::lens::Find(camera, g_lensFloats, g_fovField / sizeof(float), g_ratioField / sizeof(float), why);
    if (!found) {
        NoteLens(g_lens ? "the view camera's frustum edges no longer read where they were found, and " + why : why);
        return false;
    }
    if (!g_lens || !(*found == *g_lens))
        log::Line("fov: the view camera's frustum edges are at +0x%zx, +0x%zx and +0x%zx (the projection plane's +0x%zx); "
                  "GameFov goes into them and into the FOV at +0x%x",
                  found->edges[0] * 4, found->edges[1] * 4, found->edges[2] * 4, found->edges[found->pixels] * 4,
                  g_fovField);
    g_lens = found;
    g_lensWhy.clear();
    return true;
}

// The FOV the frame is drawn at, vertical radians: GameFov's, or the game's own
// `fovRad` while GameFov is the game's own or the lens does not read.
float DrawnFov(const float* camera, float fovRad, float ratio) {
    if (!(fovRad > kMinFovRad && fovRad < kMaxFovRad && ratio > kMinRatio && ratio < kMaxRatio)) return fovRad;
    const double game = fovRad * kRadToDeg;
    const double drawn = g_fov->Draw(game, g_ads && crystate::Aiming(), ::cameraunlock::camera::FovAxis::Vertical, ratio);
    if (drawn == game || !LensFound(camera)) return fovRad;
    return static_cast<float>(drawn / kRadToDeg);
}

// A frame drawn with no head turn: nothing is placed off centre.
void Unposed(const float clean[12]) {
    g_lastTrackedValid = false;
    if (g_marker) view::PublishAimMarker(false, 0, 0, 0);
    if (g_head) cryhead::Update(clean, nullptr);
    if (g_reticle) cryreticle::GiveBack();
}

// The game's camera in `clean`, the head pose's in `tracked` (the game's when
// only the FOV differs) and the FOV to draw at in `fov`, vertical radians.
// False when the frame is drawn as the game set it.
bool Prepare(void* system, float clean[12], float tracked[12], float& fov) {
    float* m = CameraMatrix(system);
    std::memcpy(clean, m, sizeof(float) * 12);
    cryeyes::Outside();
    if (!Finite(clean)) return false;
    const bool placed = Placed(clean);
    NoteUnplaced(!placed);
    if (!placed) return false;
    if (cryeyes::HeadsetUp() && cryeyes::Stand(m, LensFound(m) ? &*g_lens : nullptr, HeldBy().empty(), *g_applier, g_lean, tracked)) {
        fov = m[g_fovField / sizeof(float)];
        g_lastScale = 1;
        if (g_marker) view::PublishAimMarker(false, 0, 0, 0);
        if (g_head) cryhead::Update(clean, tracked);
        std::memcpy(g_lastClean, clean, sizeof(g_lastClean));
        std::memcpy(g_lastTracked, tracked, sizeof(g_lastTracked));
        g_lastTrackedValid = g_lastDrawn = true;
        return true;
    }

    Vec3 location{};
    Rot rotation{};
    cry::frame::FromMatrix(clean, location, rotation);
    const Vec3 cleanLocation = location;
    const Rot cleanRotation = rotation;
    float fovRad = 0;
    std::memcpy(&fovRad, reinterpret_cast<const std::uint8_t*>(m) + g_fovField, sizeof(fovRad));
    const double fovDeg = std::isfinite(fovRad) && fovRad > kMinFovRad && fovRad < kMaxFovRad ? fovRad * kRadToDeg : 0.0;

    // The applier is given the game's own FOV: zoom compensation is a ratio of
    // tangents, the same at any GameFov.
    g_applier->Compute(reinterpret_cast<std::uintptr_t>(system), location, rotation, fovDeg, g_heldBy, g_lean, g_aiming);
    float ratio = 0;
    std::memcpy(&ratio, reinterpret_cast<const std::uint8_t*>(m) + g_ratioField, sizeof(ratio));
    if (g_hudCursor) cryhud::NoteRatio(ratio);
    if (g_reticle) cryreticle::NoteShape(ratio);
    // GameFov is the picture's FOV, drawn whether the head pose is or not.
    fov = DrawnFov(reinterpret_cast<const float*>(m), fovRad, ratio);
    const bool widened = fov != fovRad;
    g_lastScale = widened ? static_cast<float>(std::tan(fov * 0.5) / std::tan(fovRad * 0.5)) : 1.0f;
    if (location.x == cleanLocation.x && location.y == cleanLocation.y && location.z == cleanLocation.z &&
        rotation.pitch == cleanRotation.pitch && rotation.yaw == cleanRotation.yaw && rotation.roll == cleanRotation.roll) {
        if (!widened) return false;
        std::memcpy(tracked, clean, sizeof(float) * 12);
        Unposed(clean);
        if (g_hudCursor) cryhud::Submit(clean, clean, fov, ratio);
        std::memcpy(g_lastClean, clean, sizeof(g_lastClean));
        std::memcpy(g_lastTracked, clean, sizeof(g_lastTracked));
        g_lastDrawn = true;
        return true;
    }
    cry::frame::ToMatrix(location, rotation, tracked);
    // Everything placed on the picture is projected at the FOV it is drawn at.
    if (g_hudCursor) cryhud::Submit(clean, tracked, fov, ratio);
    if (g_marker) {
        const cry::aim::Point aim = cry::aim::AimPoint(clean, tracked, 0.5f, 0.5f, fov, ratio);
        view::PublishAimMarker(aim.inFront, 2 * aim.x - 1, 1 - 2 * aim.y, static_cast<float>(g_applier->MarkerOpacity()));
    }
    if (g_reticle) cryreticle::Place(clean, tracked, fov, ratio);
    if (g_head) cryhead::Update(clean, tracked);
    std::memcpy(g_lastClean, clean, sizeof(g_lastClean));
    std::memcpy(g_lastTracked, tracked, sizeof(g_lastTracked));
    g_lastTrackedValid = true;
    g_lastDrawn = true;
    return true;
}

// Whether the frame's pose was worked out ahead of Render for the game's camera
// as it is now, at the same FOV: a zoom step after that is a new frame.
bool PreparedFor(const float* camera) {
    return g_prepared && std::memcmp(camera, g_preparedClean, sizeof(g_preparedClean)) == 0 &&
           camera[g_fovField / sizeof(float)] == g_preparedGameFov;
}

// Whether `fov` is to be drawn into `camera`: only with the frustum edges found
// and still where they were found, never from a layout that was not.
bool Widens(const float* camera, float fov, const cry::lens::Layout& lens) {
    return fov != camera[lens.fov] && cry::lens::Matches(camera, lens);
}

bool Widens(const float* camera, float fov) { return g_lens && Widens(camera, fov, *g_lens); }

// A copy of `camera` in the ring, for the occlusion prep and the pass builder.
std::uint8_t* Copy(const void* camera) {
    std::uint8_t* copy = g_copies[g_nextCopy.fetch_add(1, std::memory_order_relaxed) % kCopies];
    std::memcpy(copy, camera, g_cameraSize);
    return copy;
}

void Publish(std::uint8_t* copy) {
    g_trackedCopy.store(copy, std::memory_order_release);
    g_trackedCopyAt.store(GetTickCount64(), std::memory_order_release);
}

void* __fastcall PassInfoDetour(void* passInfo, void* camera, int flags) {
    if (!g_pending.load(std::memory_order_acquire) || camera != g_viewCamera.load(std::memory_order_relaxed))
        return g_passInfo(passInfo, camera, flags);
    std::uint8_t* copy = Copy(camera);
    std::memcpy(copy, g_pendingTracked, sizeof(g_pendingTracked));
    // GameFov goes into the copy too; the game's camera keeps its own.
    if (float* lens = reinterpret_cast<float*>(copy); g_pendingLensFound && Widens(lens, g_pendingFov, g_pendingLens))
        cry::lens::Draw(lens, g_pendingLens, g_pendingFov);
    // The frustum planes are derived from the matrix; without this the frame is
    // culled against where the camera was (found in prey-headtracking).
    g_updateFrustum(copy);
    Publish(copy);
    return g_passInfo(passInfo, copy, flags);
}

// The occlusion prep builds the coverage buffer's projection from the camera it
// is handed, which is the game's own; given that, it culls what the head turned
// to against the view the body faces (kingdom-come-deliverance-headtracking
// src/view_hooks.cpp PrepareCullBuffer_Detour).
void __fastcall CullPrepDetour(void* cullBuffer, void* camera) {
    if (std::uint8_t* tracked = g_trackedCopy.load(std::memory_order_acquire);
        tracked && GetTickCount64() - g_trackedCopyAt.load(std::memory_order_acquire) < kCopyFreshMs)
        camera = tracked;
    g_cullPrep(cullBuffer, camera);
}

// The coverage buffer is built from the camera the prep is handed, and the 3D
// engine runs the prep on the view camera ahead of Render, while it still
// holds the game's own camera. Handed that, it culls what the head turned to
// against the view the body faces. It is handed a copy with the frame's head
// pose in it instead. The prep reads the camera only while it runs, so a ring
// copy outlives its use.
void __fastcall OcclusionPrepDetour(void* cullThread, void* camera, void* a3, void* a4) {
    void* system = g_system.load(std::memory_order_relaxed);
    if (!system || camera != CameraMatrix(system)) return g_occlusionPrep(cullThread, camera, a3, a4);
    if (GetCurrentThreadId() != g_renderThread.load(std::memory_order_relaxed)) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true))
            log::Line("view: the coverage buffer prep ran on thread %lu, not Render's, and was handed the game's own "
                      "camera; with the head turned it culls against the view the body faces",
                      GetCurrentThreadId());
        return g_occlusionPrep(cullThread, camera, a3, a4);
    }
    if (g_poseIn.load(std::memory_order_acquire)) return g_occlusionPrep(cullThread, camera, a3, a4);
    cryeyes::Begin(system);
    // Before any way out, or the first flat frames after a headset would be culled by a picture from before it.
    a3 = const_cast<int*>(cryeyes::CullsBy(static_cast<const int*>(a3)));
    if (!PreparedFor(static_cast<const float*>(camera))) {
        g_prepared = Prepare(system, g_preparedClean, g_preparedTracked, g_preparedFov);
        g_preparedGameFov = static_cast<const float*>(camera)[g_fovField / sizeof(float)];
        if (!g_prepared) return g_occlusionPrep(cullThread, camera, a3, a4);
    }
    std::uint8_t* copy = Copy(camera);
    std::memcpy(copy, g_preparedTracked, sizeof(g_preparedTracked));
    if (float* lens = reinterpret_cast<float*>(copy); cryeyes::Inside()) cryeyes::PutCulling(lens);
    else if (Widens(lens, g_preparedFov)) cry::lens::Draw(lens, *g_lens, g_preparedFov);
    g_updateFrustum(copy);
    static std::atomic<bool> said{false};
    if (!said.exchange(true)) log::Line("view: the coverage buffer prep was first handed the head's camera");
    g_occlusionPrep(cullThread, copy, a3, a4);
}

// The renderer projects through the last frame drawn, so the point is moved to
// sit in front of that frame's head pose, at its FOV, as it sat in front of the
// game's camera at the game's own; with the frame drawn as the game set it, it
// is left as it is.
bool __fastcall MagnetismTestDetour(void* interactor, const float* point, float* screen, int mode) {
    if (!g_lastDrawn) return g_magnetismTest(interactor, point, screen, mode);
    float carried[3];
    cry::aim::IntoTrackedView(g_lastClean, g_lastTracked, point, carried, g_lastScale);
    return g_magnetismTest(interactor, carried, screen, mode);
}

// The head pose, and GameFov at `fov` vertical radians, into the view camera;
// Restore puts the game's own back.
void PutPose(void* system, const float clean[12], const float tracked[12], float fov) {
    float* m = CameraMatrix(system);
    if (g_cleanReader) std::memcpy(g_cleanCamera, m, g_cameraSize);
    std::memcpy(g_poseClean, clean, sizeof(g_poseClean));
    std::memcpy(g_poseTracked, tracked, sizeof(g_poseTracked));
    g_poseFov = fov;
    std::memcpy(m, tracked, sizeof(float) * 12);
    if (cryeyes::Inside()) {
        cryeyes::PutLeft(m);
    } else if (Widens(m, fov)) {
        g_lensSaved = cry::lens::Save(m, *g_lens);
        cry::lens::Draw(m, *g_lens, fov);
        g_lensIn = true;
    } else if (fov != m[g_fovField / sizeof(float)]) {
        // What was placed for this frame took the drawn FOV; the next frame's will not.
        g_lastScale = 1;
        NoteLens("the view camera's lens changed between the frame's preparation and its drawing");
    }
    // The frustum planes are derived from the matrix; without this the frame is
    // culled against where the camera was (found in prey-headtracking).
    g_updateFrustum(m);
    g_poseThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    g_poseIn.store(true, std::memory_order_release);
    if (g_hudProjection) cryhudprojection::PoseIn(true);
    if (g_body) crybody::PoseIn(clean, tracked);
}

void Restore(void* system, const float clean[12]) {
    g_poseIn.store(false, std::memory_order_release);
    if (g_hudProjection) cryhudprojection::PoseIn(false);
    if (g_body) crybody::PoseOut();
    float* m = CameraMatrix(system);
    if (cryeyes::Inside()) cryeyes::GiveBack(m);
    std::memcpy(m, clean, sizeof(float) * 12);
    if (g_lensIn) {
        cry::lens::Put(m, *g_lens, g_lensSaved);
        g_lensIn = false;
    }
    g_updateFrustum(m);
}

// No C++ objects here: __try cannot share a function with unwinding. The
// restore runs even when Render throws, or the next frame would take the
// tracked camera for the game's own and turn it again.
void RenderTracked(void* system, void* a2, void* a3, void* a4, const float* clean) {
    __try {
        g_render(system, a2, a3, a4);
    } __finally {
        Restore(system, clean);
    }
}

void* CallTracked(CallFn original, void* a1, void* a2, void* a3, void* a4, void* system) {
    void* result = nullptr;
    __try {
        result = original(a1, a2, a3, a4);
    } __finally {
        Restore(system, g_preparedClean);
        g_inTrackedCall = false;
    }
    return result;
}

void* __fastcall TrackedCallDetour(void* a1, void* a2, void* a3, void* a4) {
    void* system = g_system.load(std::memory_order_relaxed);
    if (!system || g_inTrackedCall || g_poseIn.load(std::memory_order_acquire)) return g_trackedOriginal(a1, a2, a3, a4);
    // The coverage buffer prep may have worked out this frame's pose already,
    // and culled with it; the call puts in that same pose, which Render draws.
    if (const float* camera = CameraMatrix(system); !PreparedFor(camera)) {
        const float gameFov = camera[g_fovField / sizeof(float)];
        g_prepared = Prepare(system, g_preparedClean, g_preparedTracked, g_preparedFov);
        if (!g_prepared) return g_trackedOriginal(a1, a2, a3, a4);
        g_preparedGameFov = gameFov;
    }
    PutPose(system, g_preparedClean, g_preparedTracked, g_preparedFov);
    g_inTrackedCall = true;
    return CallTracked(g_trackedOriginal, a1, a2, a3, a4, system);
}

void* CallClean(CallFn original, void* a1, void* a2, void* a3, void* a4, void* system, const float* clean,
                const float* tracked, float fov) {
    void* result = nullptr;
    __try {
        result = original(a1, a2, a3, a4);
    } __finally {
        PutPose(system, clean, tracked, fov);
    }
    return result;
}

void* __fastcall CleanCallDetour(void* a1, void* a2, void* a3, void* a4) {
    void* system = g_system.load(std::memory_order_relaxed);
    if (!system || !g_poseIn.load(std::memory_order_acquire) ||
        g_poseThread.load(std::memory_order_relaxed) != GetCurrentThreadId())
        return g_cleanOriginal(a1, a2, a3, a4);
    float clean[12], tracked[12];
    std::memcpy(clean, g_poseClean, sizeof(clean));
    std::memcpy(tracked, g_poseTracked, sizeof(tracked));
    const float fov = g_poseFov;
    Restore(system, clean);
    return CallClean(g_cleanOriginal, a1, a2, a3, a4, system, clean, tracked, fov);
}

void* __fastcall GetViewCameraDetour(void* system) {
    void* camera = g_getViewCamera(system);
    if (!g_poseIn.load(std::memory_order_acquire) || reinterpret_cast<std::uintptr_t>(_ReturnAddress()) != g_cleanReader)
        return camera;
    static std::atomic<bool> said{false};
    if (!said.exchange(true))
        log::Line("view: the GetViewCamera call returning to RVA 0x%llx was handed the game's own camera",
                  static_cast<unsigned long long>(g_cleanReader - g_moduleBase));
    return g_cleanCamera;
}

void __fastcall RenderDetour(void* system, void* a2, void* a3, void* a4) {
    static unsigned long long frame = 0;
    cry::WatchPunkBuster(++frame);
    g_system.store(system, std::memory_order_relaxed);
    g_renderThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    float* camera = CameraMatrix(system);
    cryeyes::Begin(system);
    struct EyesEnd { ~EyesEnd() { cryeyes::End(); } } eyesEnd;
    crycvars::Update(view::TrackingEnabled(), Finite(camera) && Placed(camera), g_lastScale, cryeyes::Drawing());
    float clean[12], tracked[12];
    float fov = 0;
    const bool prepared = PreparedFor(camera);
    g_prepared = false;
    if (prepared) {
        std::memcpy(clean, g_preparedClean, sizeof(clean));
        std::memcpy(tracked, g_preparedTracked, sizeof(tracked));
        fov = g_preparedFov;
    }
    if (!prepared && !Prepare(system, clean, tracked, fov)) {
        Unposed(clean);
        g_lastDrawn = false;
        g_lastScale = 1;
        if (g_hudProjection) cryhudprojection::Update(system, clean, nullptr, 1);
        if (Finite(clean) && Placed(clean)) cryeyes::Depth(clean, clean, camera[g_fovField / sizeof(float)], camera[g_ratioField / sizeof(float)]);
        g_render(system, a2, a3, a4);
    } else if (g_passInfo) {
        if (g_hudProjection) cryhudprojection::Update(system, clean, tracked, g_lastScale);
        g_viewCamera.store(camera, std::memory_order_relaxed);
        std::memcpy(g_pendingTracked, tracked, sizeof(tracked));
        g_pendingFov = fov;
        g_pendingLensFound = g_lens.has_value();
        if (g_lens) g_pendingLens = *g_lens;
        g_pending.store(true, std::memory_order_release);
        if (g_body) crybody::PoseIn(clean, tracked);
        g_render(system, a2, a3, a4);
        if (g_body) crybody::PoseOut();
        g_pending.store(false, std::memory_order_release);
        if (g_renderingCamera) std::memcpy(g_renderingCamera, camera, g_cameraSize);
    } else {
        if (g_hudProjection) cryhudprojection::Update(system, clean, tracked, g_lastScale);
        if (!cryeyes::Inside()) cryeyes::Depth(clean, tracked, fov, camera[g_ratioField / sizeof(float)]);
        PutPose(system, clean, tracked, fov);
        RenderTracked(system, a2, a3, a4, clean);
    }
    if (g_headLight) crylight::Restore();
}

void __fastcall SetViewCameraDetour(void* system, void* camera) {
    g_setViewCamera(system, camera);
    const float* clean = CameraMatrix(system);
    if (!Finite(clean) || !Placed(clean)) return;
    crylight::Apply(clean, g_lastTrackedValid ? g_lastClean : nullptr, g_lastTrackedValid ? g_lastTracked : nullptr);
}

void InstallLeanCheck(const cry::Discovery& discovery, const cameraunlock::memory::ModuleMap& physics, const cry::profile::Profile& profile) {
    if (profile.collision.enabled && discovery.physicalWorld) {
        g_lean = crylean::Install(physics, *discovery.physicalWorld, profile.collision.radiusCm);
        if (discovery.physicalWorld->envOffset)
            log::Line("lean: kept out of walls by a %.1f cm sphere of RayWorldIntersection lines (vtable +0x%x, the world "
                      "at +0x%x of gEnv, its arguments one by one)",
                      profile.collision.radiusCm, discovery.physicalWorld->slot, *discovery.physicalWorld->envOffset);
        else
            log::Line("lean: kept out of walls by a %.1f cm sphere of RayWorldIntersection lines (vtable +0x%x, the world "
                      "at RVA 0x%llx)",
                      profile.collision.radiusCm, discovery.physicalWorld->slot,
                      static_cast<unsigned long long>(discovery.physicalWorld->global - physics.base));
    }
}

// The aim marker, console variable holds and what discovery found for the HUD,
// the light, the head, the reticle and the body.
void InstallFeatures(const cry::Discovery& discovery, const cry::Game& game, const Modules& modules,
                     const cry::profile::Profile& profile) {
    const std::uintptr_t moduleBase = modules.engine.base;
    if (g_ads) {
        const char* name = "";
        const view::Renderer renderer = LoadedRenderer(name);
        view::StartAimMarker(renderer, name);
        g_marker = renderer != view::Renderer::Other;
    }
    crycvars::Install(discovery.console, profile.cvars);
    if (game.hudCursor) {
        cryhud::Install(moduleBase, *game.hudCursor);
        g_hudCursor = true;
    }
    if (game.hudProjection) {
        cryhudprojection::Install(moduleBase, *game.hudProjection, discovery.viewCamera);
        g_hudProjection = true;
    } else if (profile.hudProjection) {
        log::Line("hud: the HUD's world projection was not found (%s); what the HUD places over the world stays where "
                  "the game's own view puts it",
                  game.hudProjectionWhy.c_str());
    }
    if (game.headLight) {
        crylight::Install(moduleBase, *game.headLight);
        cameraunlock::hooks::InstallHookOrThrow(discovery.setViewCamera, &SetViewCameraDetour, &g_setViewCamera, "ISystem::SetViewCamera");
        g_headLight = true;
    }
    if (game.lookIk) {
        cryhead::Install(modules.framework.base, modules.framework, *game.lookIk, profile.headDistanceM);
        g_head = true;
    }
    g_cameraSize = game.cameraSize;
    // The frustum edges are looked for inside the camera only, where its size is known.
    if (g_cameraSize) g_lensFloats = std::min<std::size_t>(cry::lens::kWindow, g_cameraSize / sizeof(float));
    if (game.flashReticle) {
        cryreticle::Install(moduleBase, *game.flashReticle, profile.flashReticle->stage);
        g_reticle = true;
    }
    if (profile.body && discovery.body) {
        crybody::Install(*discovery.body, *profile.body, *g_applier, moduleBase);
        g_body = true;
    } else if (profile.body) {
        log::Line("body: the profile's [body] stands aside, as discovery found no camera-space body render");
    }
}

void InstallCleanReader(const cry::Discovery& discovery, const cry::Game& game, std::uintptr_t moduleBase) {
    if (discovery.body && !game.pass.builder && !game.cameraSize) {
        log::Line("view: the body render's GetViewCamera call is handed the head's camera, as sizeof(CCamera) was not "
                  "found (%s)",
                  game.cameraSizeWhy.c_str());
    } else if (discovery.body && !game.pass.builder) {
        g_cleanReader = discovery.body->viewCameraReturn;
        const std::uintptr_t getter =
            *reinterpret_cast<const std::uintptr_t*>(discovery.systemVtable + discovery.getViewCameraSlot);
        cameraunlock::hooks::InstallHookOrThrow(getter, &GetViewCameraDetour, &g_getViewCamera, "ISystem::GetViewCamera");
        log::Line("view: the body render's GetViewCamera call returning to RVA 0x%llx is handed the game's own camera "
                  "while the head pose is in it",
                  static_cast<unsigned long long>(g_cleanReader - moduleBase));
    }
}

void InstallTrackedCall(const cry::Game& game, const cry::profile::Profile& profile, std::uintptr_t moduleBase) {
    if (game.trackedCall) {
        cameraunlock::hooks::InstallHookOrThrow(moduleBase + game.trackedCall, &TrackedCallDetour, &g_trackedOriginal, "the tracked call");
        cameraunlock::hooks::InstallHookOrThrow(moduleBase + game.cleanCall, &CleanCallDetour, &g_cleanOriginal, "the call inside it handed the game's own camera");
        log::Line("view: the function at RVA 0x%x runs with the head pose in the view camera, and the one at RVA 0x%x it "
                  "calls is handed the game's own camera",
                  game.trackedCall, game.cleanCall);
    } else if (profile.tracked) {
        log::Line("view: the tracked call was not found (%s); what it projects is projected through the game's own "
                  "camera",
                  game.trackedCallWhy.c_str());
    }
}

void InstallPassBuilder(const cry::Game& game, const cry::profile::Profile& profile, std::uintptr_t moduleBase) {
    if (game.pass.builder) {
        cameraunlock::hooks::InstallHookOrThrow(moduleBase + game.pass.builder, &PassInfoDetour, &g_passInfo, "the rendering pass info builder");
        log::Line("view: the head pose goes into a copy of the view camera handed to the pass info builder at RVA 0x%x; "
                  "the game's own camera is never written", game.pass.builder);
    } else if (profile.passInfo) {
        log::Line("view: the pass info builder was not found (%s); the head pose goes into the view camera itself",
                  game.pass.builderWhy.c_str());
    }
    if (game.pass.builder && game.pass.renderingCamera) {
        g_renderingCamera = reinterpret_cast<void*>(moduleBase + game.pass.renderingCamera);
        log::Line("view: the rendering camera at RVA 0x%x is given the game's own camera after each Render, so what "
                  "runs between frames picks along the aim",
                  game.pass.renderingCamera);
    } else if (game.pass.builder) {
        log::Line("view: the rendering camera was not found (%s); what runs between frames picks along the head",
                  game.pass.renderingCameraWhy.c_str());
    }
}

void InstallOcclusionPrep(const cry::Game& game, const cry::profile::Profile& profile, std::uintptr_t moduleBase) {
    if (game.occlusionPrep) {
        cameraunlock::hooks::InstallHookOrThrow(moduleBase + game.occlusionPrep, &OcclusionPrepDetour, &g_occlusionPrep, "the coverage buffer prep");
        log::Line("view: the coverage buffer prep at RVA 0x%x is hooked; when Render's thread hands it the view camera it "
                  "gets a copy with the frame's head pose in it, and a line says so the first time",
                  game.occlusionPrep);
    } else if (profile.occlusionPrep) {
        log::Line("view: the coverage buffer prep was not found (%s); with the head turned it culls against the view the "
                  "body faces",
                  game.occlusionPrepWhy.c_str());
    }
}

void InstallMagnetismTest(const cry::Game& game, const cry::profile::Profile& profile, std::uintptr_t moduleBase) {
    if (game.magnetismTest) {
        cameraunlock::hooks::InstallHookOrThrow(moduleBase + game.magnetismTest, &MagnetismTestDetour, &g_magnetismTest, "the interaction magnetism's screen box test");
        log::Line("view: the interaction magnetism's screen box test at RVA 0x%x judges points on the game's own camera",
                  game.magnetismTest);
    } else if (profile.magnetism) {
        hold::Missing("pick", "the interaction magnetism's screen box test, which keeps its box round the aim, was not found: " +
                                  game.magnetismTestWhy);
    }
}

void InstallCullPrep(const cry::Game& game, std::uintptr_t moduleBase) {
    if (game.pass.cullPrep) {
        cameraunlock::hooks::InstallHookOrThrow(moduleBase + game.pass.cullPrep, &CullPrepDetour, &g_cullPrep, "the occlusion cull buffer prep");
        log::Line("view: the occlusion prep at RVA 0x%x culls against the camera the frame is drawn through",
                  game.pass.cullPrep);
    } else if (game.pass.builder) {
        log::Line("view: the occlusion prep was not found (%s); with the head turned it culls against the view the body "
                  "faces", game.pass.cullPrepWhy.c_str());
    }
}

void LogFeatures(const cry::Discovery& discovery, const cry::Game& game, const cry::profile::Profile& profile) {
    if (g_head) feature::On("head");
    else if (!profile.headLook) feature::Off("head", game.lookIkWhy);
    else feature::Off("head", "the player's look IK was not found: " + game.lookIkWhy);
    if (g_hudCursor || g_reticle) feature::On("crosshair");
    else if (profile.hudCursor || profile.flashReticle) hold::Missing("crosshair", game.hudCursorWhy + "; " + game.flashReticleWhy);
    else feature::Off("crosshair", game.hudCursorWhy + "; " + game.flashReticleWhy);
    if (g_headLight) feature::On("light-follow");
    else feature::Off("light-follow", game.headLightWhy);
    if (!profile.collision.enabled) feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
    else if (!g_lean.query)
        feature::Off("lean-collision", "the physical world's ray query was not found (" + discovery.physicalWorldWhy +
                                           "), so a lean can go through walls");
    else feature::On("lean-collision");
    if (profile.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (g_ads) feature::On("ads");
    else if (!profile.ads) feature::Off("ads", uht::profile::AdsOff(profile, "no profile says when the sights are up"));
    else feature::Off("ads", "discovery did not find every value [ads] reads");
}

}  // namespace

void Install(const cry::Discovery& discovery, const cry::Game& game, const Modules& modules, view::Session& session,
             const Config& config, const cry::profile::Profile& profile) {
    const std::uintptr_t moduleBase = modules.engine.base;
    g_moduleBase = moduleBase;
    g_applier.emplace(session);
    g_fov.emplace("the view", profile.keepGameFov);
    // The wall check is in place before Render is detoured: Prepare reads it.
    InstallLeanCheck(discovery, modules.physics, profile);
    crystate::Install(modules.framework.base, modules.framework, profile, game.values, game.missing, discovery.multiplayer,
                      discovery.multiplayerEnv, modules.code);
    g_heldBy = [] { return cryeyes::HeldBy(HeldBy()); };
    if (crystate::AdsReady()) {
        g_ads = true;
        g_aiming = crystate::Aiming;
        log::Line("ads: the sights are up while %zu value(s) read true", profile.ads->aiming.size());
    }
    g_applier->SetZoomCompensation(profile.zoom.enabled);
    g_applier->SetHorizonLean(profile.position.horizon);
    g_cursorGate = profile.cursorGate;
    view::SetTrackingEnabled(config.enable_on_startup);
    view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    g_cameraOffset = discovery.viewCamera;
    g_fovField = discovery.fovField;
    g_ratioField = discovery.ratioField;
    g_updateFrustum = reinterpret_cast<UpdateFrustumFn>(discovery.updateFrustum);

    cameraunlock::hooks::InitializeHooksOrThrow();
    InstallFeatures(discovery, game, modules, profile);
    InstallCleanReader(discovery, game, moduleBase);
    InstallTrackedCall(game, profile, moduleBase);
    InstallPassBuilder(game, profile, moduleBase);
    InstallOcclusionPrep(game, profile, moduleBase);
    InstallMagnetismTest(game, profile, moduleBase);
    InstallCullPrep(game, moduleBase);
    cameraunlock::hooks::InstallHookOrThrow(discovery.render, &RenderDetour, &g_render, "ISystem::Render");
    if (!profile.zoom.enabled) log::Line("zoom: the profile turns zoom compensation off");
    if (!profile.position.horizon) log::Line("position: the lean follows the full view, not the horizon");
    if (!profile.cursorGate) log::Line("gates: the profile turns the cursor gate off");
    log::Line("view: detoured ISystem::Render at RVA 0x%llx; the head pose is in the view camera only while it runs",
              static_cast<unsigned long long>(discovery.render - moduleBase));

    LogFeatures(discovery, game, profile);
}

}  // namespace uht::cryview
