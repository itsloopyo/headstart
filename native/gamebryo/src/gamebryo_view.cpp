// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gamebryo_view.h"

#include <Windows.h>
#include <d3d9.h>

#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>
#include <cameraunlock/time/qpc_clock.h>

#ifdef UHT_DEV_INPUT
#include "dev_frame.h"
#endif
#include "d3d9_probe.h"
#include "head_bone.h"
#include "live.h"
#include "view_crosshair.h"
#include "view_cull_fit.h"
#include "view_gates.h"
#include "view_passes.h"
#include "view_pick.h"
#include "view_state.h"
#include "world_query.h"

// The pose goes onto the world NiCamera when the culling process builds its
// planes from it, so the world is culled against the view it is drawn with,
// and comes off at Present. The game's aim and fire paths read the player's
// angles, not the camera; the auto-aim pick, which reads the camera between
// the two, is handed the clean one, so the aim stays on the mouse
// (view_pick). The first-person weapon is drawn by a camera of its own,
// turned by the head's turn so it stays on the aim; the sky is moved with the
// lean; the lateral lean rides the first-person skeleton while the sights are
// up so the sights stay on the eye (view_passes). All after
// fallout-new-vegas-headtracking src/d3d9_culling.cpp, d3d9_hook.cpp,
// d3d9_crosshair.cpp, weapon_view.cpp, sky_view.cpp and rig_view.cpp.
namespace uht::gamebryo::view {

State* g = nullptr;

namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;

using CullingFn = void(__thiscall*)(void*, void*, void*);
using SetFovFn = void(__thiscall*)(void*, float, bool, void*, bool);
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

// How far the camera may sit from what the pose wrote and still hold it.
constexpr float kRotationTolerance = 0.0001f;
constexpr float kPositionTolerance = 0.01f;
// How close two lenses' half tangents are to count as the same lens.
constexpr float kSameLens = 1e-5f;
constexpr ULONGLONG kFovReportEveryMs = 1000;

CullingFn g_culling = nullptr;
SetFovFn g_setFov = nullptr;
PresentFn g_present = nullptr;
ResetFn g_reset = nullptr;
log::LogLimit g_fovLines{12};

unsigned long long NowMs() { return cameraunlock::time::QpcNowMicros() / 1000; }

const float* LensOf(const std::uint8_t* camera) {
    return reinterpret_cast<const float*>(camera + live::L().cameraFrustum);
}

// ---- lean collision ------------------------------------------------------------

// The clamp works in the shared frame (centimetres); the world trace in game
// units. The eye is held off the wall by the near plane and one unit, as the
// fleet mod's clamp skin is, since geometry nearer than the near plane is not drawn.
cameraunlock::camera::LeanObstruction QueryLean(void*, const V3& start, const V3& direction, float maxDistance) {
    const float standoff = g->nearUnits + 1.0f;
    const auto cm = static_cast<float>(kCmPerUnit);
    const V3 from{start.x / cm, -start.y / cm, start.z / cm};
    const V3 dir{direction.x, -direction.y, direction.z};
    const WorldHit hit = TraceWorld(from, dir, maxDistance / cm + standoff, true);
    if (!hit.queried) return {false, false, 0.0f};
    if (!hit.blocked) return {true, false, 0.0f};
    const float room = hit.distance - standoff;
    return {true, true, (room > 0.0f ? room : 0.0f) * cm};
}

// ---- the world camera ------------------------------------------------------------

void RestoreCamera() {
    head::Restore();
    g->weapon.valid = false;
    cull_fit::Forget();
    g->rig.EndFrame();
    bool restored = false;
    if (StillPosed(g->matrix, true)) {
        std::memcpy(g->matrix, g->before, sizeof(g->before));
        restored = true;
    }
    if (PositionStillPosed(g->position, true)) {
        std::memcpy(g->position, g->positionBefore, sizeof(g->positionBefore));
        restored = true;
    }
    if (restored) UpdateProjection(reinterpret_cast<std::uint8_t*>(g->matrix) - live::L().cameraTransform);
    g->hasRotation = false;
    g->hasPosition = false;
}

// Where a shot along the clean aim lands, seen from the posed eye.
void PlaceAim(const float clean[9], const float posed[9], const float* lens, bool lensReadable, const float* position) {
    const V3 origin{g->positionBefore[0], g->positionBefore[1], g->positionBefore[2]};
    const V3 forward = Axis(clean, 0);
    const WorldHit hit = TraceWorld(origin, forward, lens[5], false);
    const V3 delta = origin + forward * hit.distance - V3{position[0], position[1], position[2]};
    for (int k = 0; k < 3; ++k) g->aim.inCamera[k] = V3::Dot(delta, Axis(posed, k));
    g->aim.valid = lensReadable && hit.queried;
}

// The frame's first culling of the world camera: computes the pose, writes it
// and the camera's share of the lean. False when no pose goes on.
bool Pose(std::uint8_t* camera, float* matrix, float* position, const float* frustum) {
    float clean[9];
    std::memcpy(clean, matrix, sizeof(clean));
    // The eye already carries the rig's share of last frame's lean.
    const V3 rigApplied = g->rig.Applied();
    const float cleanEye[3] = {position[0] - rigApplied.x, position[1] - rigApplied.y, position[2] - rigApplied.z};
    pick::AtFirstCull(camera, clean, cleanEye);
    Vec3 eye{};
    Rot rot{};
    ToShared(clean, cleanEye, eye, rot);
    // With [ads] the applier splits the lean between the camera and a rig and
    // judges walls from the view it is given less last frame's rig share, so
    // it is given that share on the clean eye. The whole lean, both shares,
    // is then split again below by the first-person skeleton's own hand-over.
    const Vec3 hadRig = g->applier->RigOffset();
    eye = {eye.x + hadRig.x, eye.y + hadRig.y, eye.z + hadRig.z};

    double base = 0;
    if (g->profile.zoom.base) base = live::Number(*g->profile.zoom.base).value_or(0.0);
    g->applier->SetZoomBase(base > 0 && base < 180 ? base : 0.0);
    // Measure the lens from the camera's own frustum. Culls of the world
    // camera also come with other frustums (one -0.397 high at a loading
    // screen); measured from the one handed in, the zoom compensation read
    // 178 degrees around sights-up and the camera toggle and scaled the head 81x.
    // In New Vegas, on a frame the mouse turns the view, the frame's first cull
    // can come with one 81 times the camera's (16.6 times with the sights up):
    // the weapon, sized against it, lost the head's turn for that frame and
    // the hand and gun jumped.
    const float* lens = LensOf(camera);
    if (!g->loggedOtherFrustum && std::fabs(frustum[2] - lens[2]) > 0.01f * lens[2]) {
        g->loggedOtherFrustum = true;
        log::Line("view: a cull of the world camera came with a frustum %.3f high, not the camera's %.3f; the camera's is measured",
                  frustum[2], lens[2]);
    }
    g->nearUnits = lens[4];
    const double fov = std::isfinite(lens[2]) && lens[2] > 0 ? SettingFovOfFrustum(lens[2]) : 0.0;
    const uht::view::LeanQuery lean = g->profile.collision ? uht::view::LeanQuery{&QueryLean, nullptr} : uht::view::LeanQuery{};
    std::function<bool()> aiming;
    if (g->profile.ads) aiming = [] { return AnyTruthy(g->profile.ads->aiming); };
    g->applier->Compute(reinterpret_cast<std::uintptr_t>(camera), eye, rot, fov, [] { return HeldBy(g->profile); }, lean, aiming);
    pose::HeadPose head;
    if (!g->applier->Last(head) || live::Failed()) {
        g->rig.Stop();
        g->markerOpacity = 0;
        return false;
    }
    const Vec3 rigNow = g->applier->RigOffset();
    eye = {eye.x - hadRig.x + rigNow.x, eye.y - hadRig.y + rigNow.y, eye.z - hadRig.z + rigNow.z};
    g->markerOpacity = g->applier->MarkerOpacity();
    // The fleet mod hands its weapon view and rig the free look state of the
    // mode, sights up or not (src/d3d9_culling.cpp:207,443).
    const bool freeLook = g->profile.ads && cameraunlock::ads::IsFreeLook(uht::view::AimMode());

    float posed[9], posedEye[3];
    FromShared(eye, rot, posed, posedEye);
    const V3 whole{posedEye[0] - cleanEye[0], posedEye[1] - cleanEye[1], posedEye[2] - cleanEye[2]};
    const unsigned long long now = NowMs();
    const bool up = g->profile.ads ? AnyTruthy(g->profile.ads->aiming) : live::Aiming();
    const V3 share = g->rig.Split(whole, Axis(clean, 0).Normalized(), up, freeLook, live::FirstPerson(), now);

    std::memcpy(g->before, clean, sizeof(clean));
    std::memcpy(matrix, posed, sizeof(posed));
    std::memcpy(g->after, posed, sizeof(posed));
    cull_fit::Forget();
    g->matrix = matrix;
    g->hasRotation = true;
    g->poseThread = GetCurrentThreadId();
    std::memcpy(g->posedLens, lens, sizeof(g->posedLens));
    std::memcpy(g->positionBefore, position, sizeof(g->positionBefore));
    position[0] += share.x;
    position[1] += share.y;
    position[2] += share.z;
    std::memcpy(g->positionAfter, position, sizeof(g->positionAfter));
    g->position = position;
    g->hasPosition = true;
    head::Turn(clean, posed);

    const bool lensReadable = std::isfinite(lens[1]) && std::isfinite(lens[2]) && lens[1] > 0 && lens[2] > 0;
    if (lensReadable) {
        g->aim.tanX = lens[1];
        g->aim.tanY = lens[2];
        const float wholeLean[3] = {whole.x, whole.y, whole.z};
        g->weapon.Capture(clean, posed, wholeLean, freeLook, now, lens[1], lens[2]);
    } else {
        g->weapon.valid = false;
    }
    PlaceAim(clean, posed, lens, lensReadable, position);

    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first posed frame on NiCamera %p, eye %.1f %.1f %.1f units, %.1f degrees across (setting terms), "
                  "base %.1f",
                  camera, position[0], position[1], position[2], fov, base);
    }
    return true;
}

bool SameLens(const float* a, const float* b) {
    return std::fabs(a[1] - b[1]) <= kSameLens * std::fabs(b[1]) && std::fabs(a[2] - b[2]) <= kSameLens * std::fabs(b[2]);
}

// Whether the camera's lens is the first-person camera's (TESMain's), whatever the pose.
bool HasFirstPersonLens(const std::uint8_t* camera) {
    const std::optional<void*> weaponCamera = live::WeaponCamera();
    if (!weaponCamera) return false;
    const auto* firstPerson = static_cast<const std::uint8_t*>(*weaponCamera);
    if (!firstPerson || firstPerson == camera || !live::IsCamera(firstPerson, "weapon NiCamera")) return false;
    const float* firstPersonLens = LensOf(firstPerson);
    return std::isfinite(firstPersonLens[1]) && std::isfinite(firstPersonLens[2]) && firstPersonLens[1] > 0 &&
           firstPersonLens[2] > 0 && SameLens(LensOf(camera), firstPersonLens);
}

// New Vegas sets the world camera to the first-person lens (SceneGraph::SetCameraFOV
// with the first-person FOV) in its first-person pass and leaves it there when
// the frame ends. A player's log showed the pose made at that lens as well as
// at the world lens, in turn every 10 to 20 ms: "zoom: drawn at 47.7" and
// "65.0" while aiming, 55.0 and 75.0 at the hip, with the hands and gun
// blinking. The first-person camera, TESMain's, carries that lens from its own
// last pass; a world camera at it, and not at the lens the last pose was made
// at, gets no pose. A frame that gets no pose at all is not in that case (a
// world FOV equal to the first-person one, or a lens reached while a gate held
// the pose off): its lens becomes the posed one at Present, so the next frame
// is posed there.
bool AtFirstPersonLens(const std::uint8_t* camera) {
    const float* lens = LensOf(camera);
    if (g->posedLens[1] > 0 && SameLens(lens, g->posedLens)) return false;
    if (!HasFirstPersonLens(camera)) return false;
    g->skippedLens = true;
    std::memcpy(g->skipped, lens, sizeof(g->skipped));
    if (!g->loggedFirstPersonCull) {
        g->loggedFirstPersonCull = true;
        log::Line("view: the world camera was culled at the first-person lens %.3f %.3f (the pose is made at %.3f %.3f); "
                  "culled clean, no pose made there", lens[1], lens[2], g->posedLens[1], g->posedLens[2]);
    }
    return true;
}

// A cull of the world camera with none of the pose on it: the lean the eye may
// still carry comes off for the call.
void CullClean(std::uint8_t* camera, void* planes, void* frustum, void* worldTransform) {
    auto* position = reinterpret_cast<float*>(camera + live::L().cameraPosition);
    const bool leaned = PositionStillPosed(position);
    if (leaned) std::memcpy(position, g->positionBefore, sizeof(g->positionBefore));
    g_culling(planes, frustum, worldTransform);
    if (leaned) std::memcpy(position, g->positionAfter, sizeof(g->positionAfter));
}

// The first-person pass, coming after the frame's pose. Its hands and gun are
// drawn through the first-person camera, which shares the clean camera's turn
// (the fleet mod's notes, "weapon alignment") and which
// RenderAccumulator turns by WeaponView, less far than the posed camera at
// this narrower lens. So the cull is made through the clean camera turned the
// same way.
void CullThroughWeaponView(float* matrix, float* position, const float* lens, void* planes, void* frustum,
                           void* worldTransform) {
    float posedMatrix[9], posedPosition[3];
    std::memcpy(posedMatrix, matrix, sizeof(posedMatrix));
    std::memcpy(posedPosition, position, sizeof(posedPosition));
    float drawnBy[12];
    std::memcpy(drawnBy, g->before, sizeof(g->before));
    std::memcpy(drawnBy + 9, PositionStillPosed(position) ? g->positionBefore : position, 3 * sizeof(float));
    if (g->weapon.valid) g->weapon.Apply(drawnBy, lens[1], lens[2]);
    std::memcpy(matrix, drawnBy, 9 * sizeof(float));
    std::memcpy(position, drawnBy + 9, 3 * sizeof(float));
    g_culling(planes, frustum, worldTransform);
    std::memcpy(matrix, posedMatrix, sizeof(posedMatrix));
    std::memcpy(position, posedPosition, sizeof(posedPosition));
    if (!g->loggedOtherLensCull) {
        g->loggedOtherLensCull = true;
        log::Line("cull: the posed world camera was culled at the first-person lens %.3f %.3f, after the pose was made at "
                  "%.3f %.3f; that cull is made through the first-person camera's turned view%s", lens[1], lens[2],
                  g->posedLens[1], g->posedLens[2], g->weapon.valid ? "" : " (not turned: the weapon view was not captured)");
    }
}

void __fastcall Culling(void* planes, void*, void* frustum, void* worldTransform) {
    if (live::Failed()) {
        g_culling(planes, frustum, worldTransform);
        return;
    }
    std::uint8_t* camera = live::Camera();
    if (!camera || worldTransform != camera + live::L().cameraTransform) {
        g_culling(planes, frustum, worldTransform);
        return;
    }
    auto* matrix = static_cast<float*>(worldTransform);
    auto* position = reinterpret_cast<float*>(camera + live::L().cameraPosition);
    auto* f = static_cast<float*>(frustum);
    // The world camera can be culled more than once a frame; the pose is put on
    // at the first and stands for the rest.
    bool posed = StillPosed(matrix);
    if (!posed && AtFirstPersonLens(camera)) {
        CullClean(camera, planes, frustum, worldTransform);
        return;
    }
    if (!posed) posed = Pose(camera, matrix, position, f);
    if (live::Failed()) {
        RestoreCamera();
        g->aim.valid = false;
        g_culling(planes, frustum, worldTransform);
        return;
    }
    if (!posed) {
        g->aim.valid = false;
        g_culling(planes, frustum, worldTransform);
        return;
    }
    if (g->reticleDrawn && crosshair::GameShowsCrosshair()) {
        crosshair::SetTileVisible(false);
        g->tileHidden = true;
    }
    const float* lens = LensOf(camera);
    if (SameLens(lens, g->posedLens)) {
        g_culling(planes, frustum, worldTransform);
        if (std::memcmp(f, lens, 4 * sizeof(float)) == 0) {
            cull_fit::Culled(planes, lens);
        } else if (!g->loggedExactOtherFrustum) {
            g->loggedExactOtherFrustum = true;
            log::Line("cull: a posed cull at the posed lens came with the frustum %.3f %.3f %.3f %.3f, not the camera's "
                      "%.3f %.3f %.3f %.3f; it is culled exactly at that frustum", f[0], f[1], f[2], f[3], lens[0], lens[1],
                      lens[2], lens[3]);
        }
    } else if (HasFirstPersonLens(camera) && GetCurrentThreadId() == g->poseThread) {
        CullThroughWeaponView(matrix, position, lens, planes, frustum, worldTransform);
    } else {
        g_culling(planes, frustum, worldTransform);
        if (!g->loggedOtherLensUnknown) {
            g->loggedOtherLensUnknown = true;
            log::Line("cull: the posed world camera was culled at the lens %.3f %.3f on thread %lu (the pose was made at %.3f %.3f "
                      "on thread %lu), not the first-person lens on the pose's thread; culled posed at that lens", lens[1], lens[2],
                      GetCurrentThreadId(), g->posedLens[1], g->posedLens[2], g->poseThread);
        }
    }
    // A world transform edit does not rebuild NiCamera's cached projection.
    UpdateProjection(camera);
}

// A weapon lens reuses the world camera for a moment; when the engine goes back
// to the world lens it rebuilds the projection from the transform, which has to
// be the posed one again.
void __fastcall SetCameraFov(void* sceneGraph, void*, float fov, bool force, void* camera, bool lod) {
    g_setFov(sceneGraph, fov, force, camera, lod);
    if (live::Failed() || !live::Camera()) return;
    auto* target = camera ? static_cast<std::uint8_t*>(camera)
                          : *reinterpret_cast<std::uint8_t**>(static_cast<std::uint8_t*>(sceneGraph) + live::L().sceneCamera);
    if (!g->hasRotation || !target || target + live::L().cameraTransform != reinterpret_cast<std::uint8_t*>(g->matrix)) return;
    if (!SameLens(LensOf(target), g->posedLens)) return;
    const bool lost = !StillPosed(g->matrix);
    std::memcpy(target + live::L().cameraTransform, g->after, sizeof(g->after));
    if (g->hasPosition) std::memcpy(target + live::L().cameraPosition, g->positionAfter, sizeof(g->positionAfter));
    UpdateProjection(target);
    const ULONGLONG now = GetTickCount64();
    if (lost && now - g->fovLoggedAt >= kFovReportEveryMs) {
        g->fovLoggedAt = now;
        if (const char* more = g_fovLines.Take())
            log::Line("view: the camera's FOV was rebuilt at %.2f degrees; the pose was put back on it%s", fov, more);
    }
}

// ---- Present ----------------------------------------------------------------------

// The game's crosshair tile is hidden while the pose is on and the reticle
// drawn in its place where the game would show one; the free look aim marker
// is drawn where it would not. A frame the reticle could not be drawn into
// gives the tile back to the game until one can.
void ShowCrosshair(IDirect3DDevice9* device) {
    const bool posed = g->hasRotation;
    const bool shown = crosshair::GameShowsCrosshair();
    if (posed) {
        if (!shown) {
            if (g->tileHidden) crosshair::SetTileVisible(false);
            g->tileHidden = false;
            if (g->markerOpacity > 0.0f) crosshair::Draw(device, g->aim, false, g->markerOpacity);
        } else {
            g->reticleDrawn = crosshair::Draw(device, g->aim, true, g->markerOpacity);
            if (g->reticleDrawn != g->tileHidden) crosshair::SetTileVisible(!g->reticleDrawn);
            g->tileHidden = g->reticleDrawn;
        }
    } else if (g->tileHidden) {
        crosshair::SetTileVisible(shown);
        g->tileHidden = false;
    }
}

HRESULT STDMETHODCALLTYPE Present(IDirect3DDevice9* device, const RECT* source, const RECT* destination, HWND window,
                                  const RGNDATA* dirty) {
    if (!live::Failed()) {
        ShowCrosshair(device);
    } else if (g->tileHidden) {
        g->tileHidden = false;
        log::Line(crosshair::SetTileVisible(true, true)
                      ? "reticle: a live check failed with the game's crosshair hidden; it is shown again"
                      : "reticle: a live check failed with the game's crosshair hidden, and the HUD or its tile no longer "
                        "passes its check, so the crosshair was not shown again");
    }
#ifdef UHT_DEV_INPUT
    dev::SavePresentedFrameIfAsked(device);
#endif
    if (g->skippedLens && !g->hasRotation) std::memcpy(g->posedLens, g->skipped, sizeof(g->posedLens));
    g->skippedLens = false;
    if (!live::Failed()) cull_fit::AtPresent();
    // EndScene also runs between world passes; only Present ends the frame.
    const V3 rigApplied = g->rig.Applied();
    RestoreCamera();
    pick::AtPresent(rigApplied);
    return g_present(device, source, destination, window, dirty);
}

HRESULT STDMETHODCALLTYPE Reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params) {
    crosshair::ReleaseDeviceObjects();
    const HRESULT result = g_reset(device, params);
    if (FAILED(result)) log::Line("d3d9: Reset returned 0x%08lX", static_cast<unsigned long>(result));
    return result;
}

}  // namespace

void UpdateProjection(std::uint8_t* camera) {
    reinterpret_cast<void(__thiscall*)(void*)>(live::A().updateCameraProjection)(camera);
}

bool StillPosed(float* matrix, bool restoring) {
    if (!matrix || !g->hasRotation || matrix != g->matrix) return false;
    std::uint8_t* camera = live::Camera(restoring);
    if (!camera || camera + live::L().cameraTransform != reinterpret_cast<std::uint8_t*>(matrix)) return false;
    for (int i = 0; i < 9; ++i)
        if (std::fabs(matrix[i] - g->after[i]) > kRotationTolerance) return false;
    return true;
}

bool PositionStillPosed(float* position, bool restoring) {
    if (!position || !g->hasPosition || position != g->position) return false;
    std::uint8_t* camera = live::Camera(restoring);
    if (!camera || camera + live::L().cameraPosition != reinterpret_cast<std::uint8_t*>(position)) return false;
    for (int i = 0; i < 3; ++i)
        if (std::fabs(position[i] - g->positionAfter[i]) > kPositionTolerance) return false;
    return true;
}

void Install(uht::view::Trackers& trackers, const Config& config, profile::Profile gameProfile) {
    g = new State{std::move(gameProfile)};
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(g->profile.zoom.enabled);
    g->applier->SetHorizonLean(g->profile.position.horizon);
    if (g->profile.ads) {
        g->applier->SetAdsRig(true);
        // The fleet mod eases the lean only in stock sights
        // (src/stock_sights.h); in the other modes the lean along the aim
        // stays on the camera, since it moves the eye along the sight line
        // and never off it, and only the lean across goes to the skeleton
        // (src/rig_lean.h). No eye relief was measured, so no stop short of
        // the sights.
        g->applier->SetForwardStop(std::numeric_limits<float>::infinity());
    }
    if (g->profile.head) head::Install(g->profile.head->bone);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    if (g->profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*g->profile.worldSpaceYaw);
    else uht::view::SetWorldSpaceYaw(config.world_space_yaw);

    auto& hm = hooks::HookManager::Instance();
    cameraunlock::hooks::InitializeHooksOrThrow();
    const DeviceFunctions device = ProbeD3D9Device();
    const Addresses& a = live::A();
    cameraunlock::hooks::CreateHookOrThrow(device.present, &Present, &g_present, "IDirect3DDevice9::Present");
    cameraunlock::hooks::CreateHookOrThrow(device.reset, &Reset, &g_reset, "IDirect3DDevice9::Reset");
    cameraunlock::hooks::CreateHookOrThrow(a.calcCullingPlanes, &Culling, &g_culling, "the culling plane builder");
    cameraunlock::hooks::CreateHookOrThrow(a.setCameraFov, &SetCameraFov, &g_setFov, "SceneGraph::SetCameraFOV");
    passes::Install();
    pick::Install();
    if (const auto s = hm.EnableAllHooks(); s != hooks::HookStatus::Ok)
        throw std::runtime_error(std::string("the render hooks were not enabled: ") + hooks::HookStatusToString(s));
    log::Line("view: hooked Present, Reset, culling 0x%08X, SetCameraFOV 0x%08X, weapon draw 0x%08X, sky 0x%08X, "
              "first-person update 0x%08X, auto-aim pick 0x%08X (%s)",
              static_cast<unsigned>(a.calcCullingPlanes), static_cast<unsigned>(a.setCameraFov),
              static_cast<unsigned>(a.renderAccumulator), static_cast<unsigned>(a.setupSkyGeometry),
              static_cast<unsigned>(a.updateFirstPerson), static_cast<unsigned>(a.aimPick),
              a.aimPickSceneLoads.empty() ? "hooked" : "its SceneGraph loads redirected at the first frame with a camera");
    log::Line("view: profile %s, %zu gates, zoom compensation %s, lean collision %s, ads %s", g->profile.source.c_str(),
              g->profile.gates.size(), g->profile.zoom.enabled ? "on" : "off", g->profile.collision ? "on" : "off",
              !g->profile.ads ? "rig (the lean across the aim rides the skeleton with the sights up)"
                              : "the player's aim mode (sights locked hands the lean across the aim to the skeleton)");
}

}  // namespace uht::gamebryo::view
