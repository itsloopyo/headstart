// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <intrin.h>

#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "pose_applier.h"
#include "volition_math.h"

namespace uht::volition::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using SetupFn = void(__cdecl*)();
using IntFn = int(__cdecl*)();
using ConvertFn = int(__cdecl*)(int);

// The views a frame sets up; The Third has two.
constexpr int kMaxSetups = 4;
SetupFn g_setup[kMaxSetups] = {};
IntFn g_offsetX = nullptr;
IntFn g_offsetY = nullptr;
ConvertFn g_convertY = nullptr;

struct Cam {
    V3 position;
    Basis rows;
    float fov = 0;  // horizontal degrees
};

struct State {
    Found found;
    std::unique_ptr<uht::view::PoseApplier> applier;
    // How many times the HUD has placed the reticle, and that count at the
    // last Compute: unchanged means the HUD was not updated in between.
    unsigned hudCount = 0, hudAtCompute = 0;
    // The setups run since the last Compute, a bit each: a setup that runs
    // again starts the next frame.
    unsigned setupsSinceCompute = 0;
    int depth = 0;
    bool posed = false;
    Cam clean;
    V3 drawnPosition;
    Basis drawnRows;
    // The reticle: the x offset the y getter worked out for the x getter to
    // answer, the y offset it answered, and the lift the update takes from
    // y besides the offset, read off the converter last frame.
    bool pendingX = false;
    int answerX = 0, answerY = 0;
    int lift = 0;
    bool liftKnown = false;
    bool loggedFirst = false, loggedReticle = false, loggedLift = false, loggedBadRows = false;
    // The cutscene player's states seen, each logged the first time.
    std::set<std::int32_t> cutsceneStates;
};
State* g = nullptr;

float* At(Va va) { return reinterpret_cast<float*>(va); }

V3 ReadV3(Va va) {
    const float* p = At(va);
    return {p[0], p[1], p[2]};
}

void WriteV3(Va va, V3 v) {
    float* p = At(va);
    p[0] = v.x;
    p[1] = v.y;
    p[2] = v.z;
}

bool SameV3(V3 a, V3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

Cam ReadCam() {
    const Camera& cam = g->found.camera;
    Cam c;
    c.position = ReadV3(cam.position);
    c.rows = {ReadV3(cam.right), ReadV3(cam.Up()), ReadV3(cam.Forward())};
    c.fov = *At(cam.fov);
    return c;
}

void WriteCam(V3 position, const Basis& rows) {
    const Camera& cam = g->found.camera;
    WriteV3(cam.position, position);
    WriteV3(cam.right, rows.right);
    WriteV3(cam.Up(), rows.up);
    WriteV3(cam.Forward(), rows.forward);
}

using GameCheck = bool(__cdecl*)();
using CharacterCheck = bool(__cdecl*)(std::uintptr_t);

// Why the pose is held off this frame, or nothing: the game's own answer to
// whether a cutscene plays, then the HUD's (it is not updated under the pause
// menu), then whether the local player is dead. The dead check hands the game
// the player global's character, so it is asked only while the HUD ticks, and
// not under the menus.
std::string HeldBy(bool hudUpdated) {
    const Play& play = g->found.play;
    const std::int32_t cutscene = *reinterpret_cast<const std::int32_t*>(play.cutsceneState);
    if (g->cutsceneStates.insert(cutscene).second) log::Line("game: the cutscene player's state is %d", cutscene);
    if (reinterpret_cast<GameCheck>(play.cutscenePlaying)() || reinterpret_cast<GameCheck>(play.cutsceneExiting)()) return "a cutscene plays";
    if (!hudUpdated) return "the HUD did not place its reticle since the last frame (it is not updated under the pause menu)";
    const std::uintptr_t player = *reinterpret_cast<const std::uintptr_t*>(play.localPlayer);
    if (!player) return "there is no local player";
    if (reinterpret_cast<CharacterCheck>(play.characterDead)(player)) return "the player is dead";
    return {};
}

void Enter(int setup) {
    if (g->depth++ > 0) return;
    g->posed = false;
    g->clean = ReadCam();
    if (!IsRotation(g->clean.rows)) {
        if (!g->loggedBadRows) log::Line("view: the camera's rows are not a rotation (%.3f %.3f %.3f), so this view is drawn clean",
                                         g->clean.rows.forward.x, g->clean.rows.forward.y, g->clean.rows.forward.z);
        g->loggedBadRows = true;
        return;
    }
    Vec3 location = ToSharedPoint(g->clean.position);
    Rot rotation = ToSharedRotation(g->clean.rows);
    const Va key = g->found.camera.position;
    const unsigned bit = 1u << setup;
    const bool sameFrame = (g->setupsSinceCompute & bit) == 0 && g->setupsSinceCompute != 0;
    if (sameFrame) g->setupsSinceCompute |= bit;
    if (!g->applier->Replay(key, sameFrame, location, rotation)) {
        g->setupsSinceCompute = bit;
        const bool hudUpdated = g->hudCount != g->hudAtCompute;
        g->hudAtCompute = g->hudCount;
        const double fov = g->clean.fov;
        g->applier->Compute(
            key, location, rotation, uht::view::DrawnFov(fov),
            [hudUpdated] { return HeldBy(hudUpdated); },
            uht::view::LeanQuery{},
            [fov] { return g->applier->ZoomBase() > 0 && fov < 0.9 * g->applier->ZoomBase(); });
        if (!g->loggedFirst) {
            g->loggedFirst = true;
            const Rot clean = ToSharedRotation(g->clean.rows);
            log::Line("view: first frame, camera at (%.2f %.2f %.2f) m, forward (%.3f %.3f %.3f), yaw %.1f pitch %.1f roll %.1f, FOV %.1f",
                      g->clean.position.x, g->clean.position.y, g->clean.position.z, g->clean.rows.forward.x, g->clean.rows.forward.y,
                      g->clean.rows.forward.z, clean.yaw, clean.pitch, clean.roll, g->clean.fov);
        }
    }
    pose::HeadPose head;
    if (!g->applier->Last(head)) return;
    g->drawnPosition = FromSharedPoint(location);
    g->drawnRows = FromSharedRotation(rotation);
    WriteCam(g->drawnPosition, g->drawnRows);
    g->posed = true;
}

// The clean camera back, each part of it the game did not write during the
// setup.
void Leave() {
    if (--g->depth > 0 || !g->posed) return;
    g->posed = false;
    const Camera& cam = g->found.camera;
    const auto restore = [](Va va, V3 drawn, V3 clean) {
        if (SameV3(ReadV3(va), drawn)) WriteV3(va, clean);
    };
    restore(cam.position, g->drawnPosition, g->clean.position);
    restore(cam.right, g->drawnRows.right, g->clean.rows.right);
    restore(cam.Up(), g->drawnRows.up, g->clean.rows.up);
    restore(cam.Forward(), g->drawnRows.forward, g->clean.rows.forward);
}

template <int N>
void __cdecl Setup() {
    Enter(N);
    g_setup[N]();
    Leave();
}
constexpr SetupFn kSetupHooks[kMaxSetups] = {&Setup<0>, &Setup<1>, &Setup<2>, &Setup<3>};

// The reticle's clean screen point, as the update will work it out, moved to
// where its direction shows on the view last drawn. The direction is taken
// at infinity, so a lean leaves it where the turn alone puts it.
int __cdecl OffsetY() {
    ++g->hudCount;
    const int oy = g_offsetY();
    const int ox = g_offsetX();
    g->answerX = ox;
    g->answerY = oy;
    g->pendingX = true;
    const Reticle& r = g->found.reticle;
    const double w = *reinterpret_cast<const int*>(r.width), h = *reinterpret_cast<const int*>(r.height);
    const Cam cam = ReadCam();
    if (!g->liftKnown || w <= 0 || h <= 0 || cam.fov <= 0 || !IsRotation(cam.rows)) return oy;
    Vec3 location = ToSharedPoint(cam.position);
    Rot rotation = ToSharedRotation(cam.rows);
    const Rot clean = rotation;
    g->applier->ApplyLast(location, rotation);
    if (rotation.yaw == clean.yaw && rotation.pitch == clean.pitch && rotation.roll == clean.roll) return oy;
    const ReticlePlace p = PlaceReticle(cam.rows, FromSharedRotation(rotation), cam.fov, w, h, g->lift, ox, oy);
    g->answerX = p.offsetX;
    g->answerY = p.offsetY;
    if (!g->loggedReticle) {
        g->loggedReticle = true;
        log::Line("view: the reticle is placed at (%.0f, %.0f) on the drawn view, off its clean point (%.0f, %.0f) on a %.0fx%.0f screen", p.drawnX,
                  p.drawnY, p.cleanX, p.cleanY, w, h);
    }
    return g->answerY;
}

int __cdecl OffsetX() {
    if (!g->pendingX) return g_offsetX();
    g->pendingX = false;
    return g->answerX;
}

// The y the update ends with is half the height less the lift less the y
// offset answered, so the lift is read off it for the next frame.
int __cdecl ConvertY(int y) {
    if (reinterpret_cast<Va>(_ReturnAddress()) == g->found.reticle.convertYReturn) {
        const int h = *reinterpret_cast<const int*>(g->found.reticle.height);
        g->lift = h / 2 - g->answerY - y;
        g->liftKnown = true;
        if (!g->loggedLift) {
            g->loggedLift = true;
            log::Line("view: the HUD lifts the reticle %d px above the y offset", g->lift);
        }
    }
    return g_convertY(y);
}

template <class Fn>
void Create(Va target, void* detour, Fn& original, const std::string& what) {
    cameraunlock::hooks::CreateHookOrThrow(reinterpret_cast<void*>(target), detour, reinterpret_cast<void**>(&original), what.c_str());
}

void Enable(Va target, const std::string& what) {
    auto& hm = hooks::HookManager::Instance();
    if (const auto s = hm.EnableHook(reinterpret_cast<void*>(target)); s != hooks::HookStatus::Ok) {
        // The hooks already on are turned off, so the view is not posed by a backend that did not start.
        const auto off = hm.DisableAllHooks();
        throw std::runtime_error("cannot enable the hook on " + what + ": " + hooks::HookStatusToString(s) +
                                 (off == hooks::HookStatus::Ok ? "" : std::string("; the hooks already on could not be turned off: ") +
                                                                          hooks::HookStatusToString(off)));
    }
    log::Line("view: hooked %s at %s", what.c_str(), source::Hex(target).c_str());
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Found& found) {
    if (found.scene.setups.size() > kMaxSetups)
        throw std::runtime_error(std::to_string(found.scene.setups.size()) + " functions set up a view from the camera, more than the " +
                                 std::to_string(kMaxSetups) + " the backend hooks");
    g = new State();
    g->found = found;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetZoomReferenceCountsAiming(true);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    cameraunlock::hooks::InitializeHooksOrThrow();
    // Every hook is made before any is enabled, so one that cannot be made
    // leaves the game untouched.
    std::vector<std::string> setups;
    for (std::size_t i = 0; i < found.scene.setups.size(); ++i)
        setups.push_back("a render view's setup (" + std::to_string(i + 1) + " of " + std::to_string(found.scene.setups.size()) + ")");
    Create(found.reticle.convertY, reinterpret_cast<void*>(&ConvertY), g_convertY, "the HUD's y converter");
    Create(found.reticle.offsetX, reinterpret_cast<void*>(&OffsetX), g_offsetX, "the reticle's x offset");
    Create(found.reticle.offsetY, reinterpret_cast<void*>(&OffsetY), g_offsetY, "the reticle's y offset");
    for (std::size_t i = 0; i < setups.size(); ++i) Create(found.scene.setups[i], reinterpret_cast<void*>(kSetupHooks[i]), g_setup[i], setups[i]);
    Enable(found.reticle.convertY, "the HUD's y converter");
    Enable(found.reticle.offsetX, "the reticle's x offset");
    Enable(found.reticle.offsetY, "the reticle's y offset");
    for (std::size_t i = 0; i < setups.size(); ++i) Enable(found.scene.setups[i], setups[i]);
}

}  // namespace uht::volition::view
