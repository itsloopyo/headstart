// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "camera_hook.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "basis.h"
#include "dialog_gate.h"
#include "eyes.h"
#include "game_fov.h"
#include "game_memory.h"
#include "hooking.h"
#include "look_at.h"
#include "pose_applier.h"

namespace uht::saber::combine {
namespace {

namespace log = cameraunlock::logging;

using LookAtFn = float*(WINAPI*)(float* out, const float* eye, const float* at, const float* up);
// SnowRunner's combine::CAMERA setters (discovery.h).
using SetLookAtFn = void*(__fastcall*)(void* camera, const float* eye, const float* at, const float* up);
using SetPerspectiveFn = void*(__fastcall*)(void* camera, float verticalFov, float aspect, float zNear, float zFar,
                                            int flags, const void* depthRange);

struct State {
    Discovery found;
    std::uintptr_t base = 0;
    std::vector<std::uintptr_t> returns;
    std::optional<view::PoseApplier> applier;
};
State g;
std::mutex g_lock;
LookAtFn g_lookAt = nullptr;
SetLookAtFn g_setLookAt = nullptr;
SetPerspectiveFn g_setPerspective = nullptr;
// GameFov on the main camera, and the game's own vertical FOV, degrees, the
// last perspective it set there; 0 before one.
std::optional<view::FovOverride> g_fov;
double g_gameFov = 0;
// When the drive camera last set the main camera's view (GetTickCount64). It
// sets it in play, in the chase and cab views, and stops while the pause menu
// or photo mode is up (read in game 2026-11-08).
std::atomic<ULONGLONG> g_lastDriveView{0};
std::optional<basis::Basis> g_clean;  // under g_lock
float g_away = 0;                     // the same
eyes::OwnLens g_ownLens;              // the same
std::atomic<DWORD> g_drawnBy{0};
constexpr ULONGLONG kDriveViewLiveMs = 250;
// Where SPIN_TIRES keeps the main camera, learnt from the camera views: the one
// member that points at the camera a view was written into. Looked for on each
// view until found: in MudRunner the first views, and every view of its second
// camera, find none. ~0 when more than one member does.
std::atomic<unsigned> g_cameraMember{0};

void LearnCameraMember(std::uintptr_t camera) {
    std::uintptr_t game = 0;
    if (!ReadGameValue(g.base + g.found.spinTiresSlot, game) || !game) return;
    std::vector<unsigned> found;
    for (unsigned offset = 0; offset < 0x400; offset += 8) {
        std::uintptr_t value = 0;
        if (ReadGameValue(game + offset, value) && value == camera) found.push_back(offset);
    }
    if (found.empty()) {
        static bool logged = false;
        if (logged) return;
        logged = true;
        std::uintptr_t first = 0;
        ReadGameValue(game + 8, first);
        log::Line("view: SPIN_TIRES at 0x%llx does not hold the camera 0x%llx (its +8 is 0x%llx); nothing "
                      "is composed until a view goes into one it holds",
                      static_cast<unsigned long long>(game), static_cast<unsigned long long>(camera),
                      static_cast<unsigned long long>(first));
        return;
    }
    if (found.size() > 1) {
        log::Line("view: SPIN_TIRES points at one camera from %zu members, not one, so there is no main camera "
                  "to compose into", found.size());
        g_cameraMember.store(~0u);
        return;
    }
    log::Line("view: SPIN_TIRES keeps the main camera at +0x%x", found.front());
    g_cameraMember.store(found.front());
}

#ifdef UHT_DEV_INPUT
// Whether `caller` is new to `seen`, which keeps the first 16.
bool NewCaller(std::vector<std::uintptr_t>& seen, std::uintptr_t caller) {
    if (seen.size() >= 16 || std::find(seen.begin(), seen.end(), caller) != seen.end()) return false;
    seen.push_back(caller);
    return true;
}
#endif

// The horizontal FOV of the projection a combine::CAMERA keeps, or 0 when it
// does not read as a perspective projection.
double HorizontalFov(const float* view) {
    std::array<float, 16> p{};
    if (!ReadGameValue(reinterpret_cast<std::uintptr_t>(view) + g.found.projection, p)) return 0;
    const bool perspective = p[0] > 0 && p[5] > 0 && p[1] == 0 && p[2] == 0 && p[3] == 0 && p[4] == 0 && p[6] == 0 &&
                             p[7] == 0 && p[11] == 1 && p[15] == 0;
    return perspective ? 2.0 * std::atan(1.0 / p[0]) * basis::kDeg : 0;
}

float* WINAPI LookAtDetour(float* out, const float* eye, const float* at, const float* up) {
    float* const result = g_lookAt(out, eye, at, up);
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (std::find(g.returns.begin(), g.returns.end(), caller) == g.returns.end()) return result;

    // MudRunner also builds a second heap camera with a fixed downward view
    // through these calls; only the one SPIN_TIRES holds is drawn from.
    if (!g_cameraMember.load()) LearnCameraMember(reinterpret_cast<std::uintptr_t>(out));
    if (reinterpret_cast<std::uint8_t*>(out) != MainCamera()) return result;
    const std::lock_guard<std::mutex> guard(g_lock);
    basis::Neutral n = basis::ToNeutral(look_at::FromView(out, eye));
    g.applier->Compute(reinterpret_cast<std::uintptr_t>(out), n.location, n.rotation, HorizontalFov(out),
                       dialogs::HeldBy, {});
    look_at::ToView(basis::FromNeutral(n.location, n.rotation, n.mirror), out);
    return result;
}

// SnowRunner: the main camera's view goes through its look-at setter. The pose
// is composed into the eye, target and up it is given, so the setter builds the
// tracked view and marks both caches stale, and what the frame reads from the
// camera after that (culling, HUD markers) rebuilds from the tracked view. The
// camera keeps nothing of the call but the matrix, so nothing is put back.
void* __fastcall SetLookAtDetour(void* camera, const float* eye, const float* at, const float* up) {
    if (!g_cameraMember.load()) LearnCameraMember(reinterpret_cast<std::uintptr_t>(camera));
    if (static_cast<std::uint8_t*>(camera) != MainCamera()) return g_setLookAt(camera, eye, at, up);
#ifdef UHT_DEV_INPUT
    static std::vector<std::uintptr_t> callers;
    if (const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress()); NewCaller(callers, caller))
        log::Line("dev: the main camera's view is set from RVA 0x%llx", static_cast<unsigned long long>(caller - g.base));
#endif
    g_lastDriveView.store(GetTickCount64());
    basis::Basis clean{};
    float distance = 0;
    // A target on the eye has no direction; the frame is drawn as the game set it.
    if (!look_at::FromSetter(eye, at, up, clean, distance)) return g_setLookAt(camera, eye, at, up);
    basis::Basis b{};
    {
        const std::lock_guard<std::mutex> guard(g_lock);
        g_clean = clean;
        g_away = distance;
        basis::Neutral n = basis::ToNeutral(clean);
        g.applier->Compute(reinterpret_cast<std::uintptr_t>(camera), n.location, n.rotation, g_gameFov, dialogs::HeldBy,
                           {});
        b = basis::FromNeutral(n.location, n.rotation, n.mirror);
    }
    // What the game gets ready from the camera before it draws is for the head as a VR headset last had it.
    if (const std::optional<basis::Basis> head = eyes::HeadFrom(clean)) b = *head;
    float target[3];
    for (int k = 0; k < 3; ++k) target[k] = b.eye[k] + b.forward[k] * distance;
    return g_setLookAt(camera, b.eye, target, b.up);
}

// SnowRunner: GameFov on the main camera. The FOV the setter is given is
// vertical radians; 0 or less keeps the one the camera has, and so does an
// aspect of 0 or less, which the game passes when it changes the FOV alone.
// Photo mode sets its own slider's FOV on the main camera (73.1 vertical for
// its 130, read in game 2026-11-08) with the drive camera stopped, so GameFov
// is drawn only while the drive camera is setting the view.
void* __fastcall SetPerspectiveDetour(void* camera, float verticalFov, float aspect, float zNear, float zFar, int flags,
                                      const void* depthRange) {
    if (!g_cameraMember.load()) LearnCameraMember(reinterpret_cast<std::uintptr_t>(camera));
    const bool main = static_cast<std::uint8_t*>(camera) == MainCamera() && g_drawnBy != GetCurrentThreadId();
    if (!(verticalFov > 0) || !main || !DriveViewLive()) {
        if (main && aspect > 0) {
            const std::lock_guard<std::mutex> guard(g_lock);
            g_ownLens.Reshape(aspect);
        }
        return g_setPerspective(camera, verticalFov, aspect, zNear, zFar, flags, depthRange);
    }
#ifdef UHT_DEV_INPUT
    static std::vector<std::uintptr_t> callers;
    if (const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress()); NewCaller(callers, caller))
        log::Line("dev: the main camera's FOV is set to %.1f from RVA 0x%llx", verticalFov * basis::kDeg,
                  static_cast<unsigned long long>(caller - g.base));
#endif
    float shape = 0;
    ReadGameValue(reinterpret_cast<std::uintptr_t>(camera) + g.found.verticalFov + 4, shape);
    const std::optional<eyes::Wide> wide = eyes::LensOfBoth();
    double drawn = 0;
    {
        const std::lock_guard<std::mutex> guard(g_lock);
        shape = g_ownLens.Shape(aspect, shape);
        const double gameDeg = verticalFov * basis::kDeg;
        g_gameFov = gameDeg;
        // What the game sets here is its cab or chase slider times a factor
        // for the camera's state; GameFov replaces all of it with one FOV, as
        // the mod's Fov did (snowrunner-headtracking src/camera_hook.cpp:126-137).
        g_fov->SetBase(gameDeg);
        drawn = g_fov->Draw(gameDeg, !dialogs::HeldBy().empty(), ::cameraunlock::camera::FovAxis::Vertical, shape);
        // The game keeps the shape its camera has by giving none, and that is not to be a headset's.
        if (wide) g_ownLens.Keep({static_cast<float>(drawn / basis::kDeg), shape});
        else if (g_ownLens.Take() && !(aspect > 0)) aspect = shape;
    }
    if (wide) return g_setPerspective(camera, wide->vertical, wide->aspect, zNear, zFar, flags, depthRange);
    return g_setPerspective(camera, static_cast<float>(drawn / basis::kDeg), aspect, zNear, zFar, flags, depthRange);
}

}  // namespace

std::uint8_t* MainCamera() {
    const unsigned member = g_cameraMember.load();
    std::uintptr_t game = 0, camera = 0;
    if (!member || member == ~0u || !ReadGameValue(g.base + g.found.spinTiresSlot, game) || !game ||
        !ReadGameValue(game + member, camera))
        return nullptr;
    return reinterpret_cast<std::uint8_t*>(camera);
}

std::optional<basis::Basis> CleanView() {
    const std::lock_guard<std::mutex> guard(g_lock);
    return g_clean;
}

float LookedAtAway() {
    const std::lock_guard<std::mutex> guard(g_lock);
    return g_away;
}

void SetEdges(std::uint8_t* camera, float verticalFov, float aspect) {
    std::array<float, 2> shift{};
    if (!ReadGameValue(reinterpret_cast<std::uintptr_t>(camera) + g.found.verticalFov + 0x10, shift)) return;
    g_setPerspective(camera, verticalFov, aspect, -1, -1, 0, shift.data());
}

void DrawnBy(unsigned long thread) { g_drawnBy = thread; }

void KeepLens(const std::uint8_t* camera) {
    std::array<float, 2> now{};
    if (!ReadGameValue(reinterpret_cast<std::uintptr_t>(camera) + g.found.verticalFov, now)) return;
    const std::lock_guard<std::mutex> guard(g_lock);
    g_ownLens.KeepFirst({now[0], now[1]});
}

bool PutLensBack(std::uint8_t* camera) {
    std::optional<eyes::Wide> own;
    {
        const std::lock_guard<std::mutex> guard(g_lock);
        own = g_ownLens.Take();
    }
    if (own) SetEdges(camera, own->vertical, own->aspect);
    return own.has_value();
}

bool MenuOpen() {
    const std::lock_guard<std::mutex> guard(g_lock);
    return !dialogs::HeldBy().empty();
}

bool DriveViewLive() {
    // Read first: the drive camera may set it between the two.
    const ULONGLONG last = g_lastDriveView.load();
    return GetTickCount64() - last <= kDriveViewLiveMs;
}

void Install(const Discovery& found, std::uintptr_t moduleBase, const profile::Profile& profile,
             view::Trackers& trackers) {
    g.found = found;
    g.base = moduleBase;
    for (unsigned rva : found.lookAtReturns) g.returns.push_back(moduleBase + rva);
    g.applier.emplace(trackers.Of(0));
    g.applier->SetZoomCompensation(profile.zoom.enabled);
    g.applier->SetHorizonLean(profile.position.horizon);
    dialogs::Configure(found, moduleBase, profile);

    cameraunlock::hooks::InitializeHooksOrThrow();
    if (found.setLookAt) {
        g_fov.emplace("the view", profile.keepGameFov);
        cameraunlock::hooks::ScopedHook lookAt, perspective;
        CreateHook(lookAt, reinterpret_cast<void*>(moduleBase + found.setLookAt),
                   reinterpret_cast<void*>(&SetLookAtDetour), reinterpret_cast<void**>(&g_setLookAt),
                   "the camera's look-at setter");
        CreateHook(perspective, reinterpret_cast<void*>(moduleBase + found.setPerspective),
                   reinterpret_cast<void*>(&SetPerspectiveDetour), reinterpret_cast<void**>(&g_setPerspective),
                   "the camera's perspective setter");
        lookAt.Release();
        perspective.Release();
        log::Line("view: hooked the camera's look-at and perspective setters, composed only into the main camera");
    } else {
        const HMODULE d3dx = GetModuleHandleW(L"d3dx9_43.dll");
        if (!d3dx) throw std::runtime_error("d3dx9_43.dll is not loaded in the game");
        void* target = reinterpret_cast<void*>(GetProcAddress(d3dx, "D3DXMatrixLookAtLH"));
        if (!target) throw std::runtime_error("d3dx9_43.dll exports no D3DXMatrixLookAtLH");
        cameraunlock::hooks::ScopedHook hook;
        CreateHook(hook, target, reinterpret_cast<void*>(&LookAtDetour), reinterpret_cast<void**>(&g_lookAt),
                   "D3DXMatrixLookAtLH");
        hook.Release();
        log::Line("view: hooked d3dx9_43!D3DXMatrixLookAtLH, composed only on its %zu camera calls that write the main "
                  "camera", g.returns.size());
    }
    if (profile.gates.menu)
        log::Line("gates: any open GUI_DIALOG holds the pose off, but %zu the profile lets stay up", profile.dialogsPass.size());
}

}  // namespace uht::saber::combine
