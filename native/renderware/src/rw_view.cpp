// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_view.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "memory.h"
#include "pose_applier.h"
#include "profile_shared.h"
#include "rw_copies.h"
#include "rw_entity_cull.h"
#include "rw_first_person.h"
#include "rw_glow.h"
#include "rw_head.h"
#include "rw_hook.h"
#include "rw_lean.h"
#include "rw_live.h"
#include "rw_math.h"
#include "rw_pose_setup.h"
#include "rw_reticle.h"
#include "rw_types.h"
#include "rw_walk.h"
#include "rw_widescreen.h"

namespace uht::rw::view {
namespace {

namespace log = cameraunlock::logging;

using MatrixWrite = copies::Write;

struct State {
    profile::Profile profile;
    std::unique_ptr<uht::view::PoseApplier> applier;
    double cmPerUnit = 100;

    std::atomic<std::uintptr_t> camera{0};
    CameraFn begin = nullptr;
    CameraFn end = nullptr;

    // What the frame's pose wrote, to be put back when the camera ends its update.
    bool posed = false;
    std::uintptr_t posedCamera = 0;
    bool mainPass = false;
    MatrixWrite modelling, ltm;
    std::vector<MatrixWrite> copies;
    copies::Poser copyPoser;
    std::vector<reticle::FloatWrite> floats;

    std::unique_ptr<first_person::Switch> fp;
    // The near plane first person drew with, and the game's it put back.
    float nearOurs = 0;
    float nearGame = 0;
    bool nearSet = false;

    bool loggedFirst = false;
    bool loggedNotRotation = false;
    bool loggedLeftOver = false;
};

State* g = nullptr;
// The trampoline the pose_at stub jumps to; a plain global for the stub's jmp.
void* g_poseAtOriginal = nullptr;

using mem::U32;

// The camera draws into a camera raster (the screen), not a camera texture
// (a mirror, a reflection, a shadow map).
bool OnScreen(std::uintptr_t camera) {
    const std::uint32_t raster = U32(camera + camera::kFrameBuffer);
    const auto type = mem::Read<std::uint8_t>(raster + raster::kType);
    return type && (*type & kRasterTypeMask) == kRasterTypeCamera;
}

void Write(MatrixWrite& w, Matrix* at, const Affine& value) {
    w.at = at;
    w.before = *at;
    w.after = w.before;
    ToMatrix(value, w.after);
    *at = w.after;
}

// Puts a matrix back when it still holds what was written; the game may have
// written its own since (a mirror pass), and that is left as it is.
bool PutBack(const MatrixWrite& w) {
    if (!w.at || std::memcmp(w.at, &w.after, sizeof(Matrix)) != 0) return false;
    *w.at = w.before;
    return true;
}

bool FrameWritable(std::uintptr_t frame) { return cameraunlock::memory::RangeWritable(frame, frame::Extent()); }

void Sync(std::uintptr_t camera) { reinterpret_cast<SyncFn>(U32(camera + camera::kSync))(reinterpret_cast<void*>(camera)); }

using SetNearClipFn = void*(__cdecl*)(void* camera, float nearPlane);

// Through the game's RwCameraSetNearClipPlane, which rebuilds the frustum.
void SetNear(std::uintptr_t camera, float value) {
    reinterpret_cast<SetNearClipFn>(live::FunctionAddress(g->profile.firstPerson->setNearClip))(reinterpret_cast<void*>(camera), value);
}

// With the eye inside the head, the game's near plane cuts the shoulders and
// the arms the view looks past; pulled in while the head is hidden.
void PullNearIn(std::uintptr_t camera) {
    if (g->profile.firstPerson->setNearClip.empty()) return;
    const float at = *reinterpret_cast<const float*>(camera + CurrentLayout().cameraNearPlane);
    const auto ours = static_cast<float>(g->profile.firstPerson->nearClipM * g->profile.unitsPerMetre);
    if (!(at > ours)) return;
    g->nearGame = at;
    g->nearOurs = ours;
    g->nearSet = true;
    SetNear(camera, ours);
}

// Back to the game's near plane, unless the game has set one of its own since.
void PutNearBack(std::uintptr_t camera) {
    if (!g->nearSet) return;
    g->nearSet = false;
    if (*reinterpret_cast<const float*>(camera + CurrentLayout().cameraNearPlane) == g->nearOurs) SetNear(camera, g->nearGame);
}

// A camera the game no longer keeps in [camera] pointer is not posed: Manhunt
// frees its scene camera when a level ends, before the watch has let it go.
bool Held(std::uintptr_t camera) {
    if (g->profile.cameraPointer.empty()) return true;
    const std::optional<double> held = live::Number(g->profile.cameraPointer);
    return held && static_cast<std::uintptr_t>(*held) == camera;
}

void Restore() {
    if (!g->posed) return;
    // Nothing is written to a camera the game has freed since it was posed.
    const bool held = Held(g->posedCamera);
    if (held) {
        PutBack(g->modelling);
        PutBack(g->ltm);
    }
    for (const MatrixWrite& c : g->copies) PutBack(c);
    reticle::PutBack(g->floats);
    if (g->fp) g->fp->Undress();
    head::Restore();
    if (held && cameraunlock::memory::RangeReadable(g->posedCamera, camera::kExtent)) {
        PutNearBack(g->posedCamera);
        const std::uint32_t frame = U32(g->posedCamera + camera::kFrame);
        if (frame && FrameWritable(frame)) Sync(g->posedCamera);
    }
    g->modelling = {};
    g->ltm = {};
    g->copies.clear();
    g->posed = false;
    g->mainPass = false;
}

// The frame's pose: computed, then written on the camera's frame and the
// game's copies of it. False when no pose goes on.
bool Pose(std::uintptr_t camera) {
    if (g->fp) g->fp->Skip();
    const std::uintptr_t frame = U32(camera + camera::kFrame);
    if (!FrameWritable(frame)) {
        live::Reject("the scene camera's frame cannot be written");
        return false;
    }
    Matrix* modelling = frame::Modelling(frame);
    Matrix* ltm = frame::Ltm(frame);
    const std::uint32_t parent = U32(frame + frame::kParent);
    Affine parentLtm;
    if (parent) {
        if (!cameraunlock::memory::RangeReadable(reinterpret_cast<std::uintptr_t>(frame::Ltm(parent)), sizeof(Matrix))) {
            live::Reject("the scene camera's parent frame cannot be read");
            return false;
        }
        parentLtm = FromMatrix(*frame::Ltm(parent));
    }
    const Affine clean = parent ? Compose(parentLtm, FromMatrix(*modelling)) : FromMatrix(*modelling);
    if (OrthonormalError(clean) > kMostSkew) {
        if (!g->loggedNotRotation) {
            g->loggedNotRotation = true;
            log::Line("view: the scene camera's frame is not a rotation now (error %.3f); no pose on it", OrthonormalError(clean));
        }
        return false;
    }
    const int handed = Handedness(clean);
    const CameraAxes axes = Axes(clean, handed);
    Vec3 eye{};
    Rot rot{};
    ToShared(axes, g->cmPerUnit, eye, rot);
    const V2 window = CurrentLayout().cameraViewWindow ? *reinterpret_cast<const V2*>(camera + CurrentLayout().cameraViewWindow) : V2{};
    const double fov = window.x > 0 && std::isfinite(window.x) ? HorizontalFovDeg(window.x) : 0.0;
    std::function<bool()> aiming;
    if (g->profile.ads) aiming = [] { return live::AnyTruthy(g->profile.ads->aiming); };
    // First person and the pose take the cutscene gates differently (CutsceneLifted); the
    // pose asks again when first person reached one.
    const ::uht::profile::FirstPersonAnswer firstPersonHeld =
        g->fp ? ::uht::profile::AskForFirstPerson([] { return live::HeldBy(g->profile); }) : ::uht::profile::FirstPersonAnswer{"", false};
    const std::string held = firstPersonHeld.standsForPose ? firstPersonHeld.held : live::HeldBy(g->profile);
    const bool moved = g->fp && g->fp->Frame(axes, firstPersonHeld.held, fov, eye, rot);
    g->applier->Compute(camera, eye, rot, fov, [&held] { return held; }, lean::Query(), aiming);
    pose::HeadPose head;
    const bool turned = g->applier->Last(head);
    const V2 gameWindow = widescreen::GameWindow(camera, window);
    if ((!turned && !moved) || live::Failed()) {
        // A picture widened from a shape other than the HUD's 4:3 still needs the crosshair moved onto the shot. Once a
        // frame: Begin asks again after pose_at, and a second move would start from the first one's place.
        const bool widened = gameWindow.x != window.x || gameWindow.y != window.y;
        if (widened && g->profile.reticle && !live::Failed() && g->floats.empty())
            reticle::Move(*g->profile.reticle, g->cmPerUnit, axes, axes, gameWindow, window, widescreen::HudScale(), g->floats);
        return false;
    }

    const CameraAxes posedAxes = FromShared(eye, rot, g->cmPerUnit);
    const Affine posed = FrameOf(posedAxes, handed);
    const Affine delta = Compose(posed, InverseRigid(clean));
    g->posedCamera = camera;
    g->posed = true;

    g->copyPoser.Pose(g->profile.copies, clean, delta, g->profile.unitsPerMetre, "scene camera", head.yaw, head.pitch, g->copies);
    if (g->profile.reticle) {
        reticle::PutBack(g->floats);
        reticle::Move(*g->profile.reticle, g->cmPerUnit, axes, posedAxes, gameWindow, window, widescreen::HudScale(), g->floats);
    }

    Write(g->modelling, modelling, parent ? Compose(InverseRigid(parentLtm), posed) : posed);
    Write(g->ltm, ltm, posed);
    Sync(camera);

    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first posed frame on RwCamera %p, eye %.2f %.2f %.2f, %.1f degrees across, frame %s, right points to "
                  "screen %s, %zu of %zu camera copies posed",
                  reinterpret_cast<void*>(camera), clean.t.x, clean.t.y, clean.t.z, fov, parent ? "under a parent" : "a root",
                  handed > 0 ? "left" : "right", g->copies.size(), g->profile.copies.size());
    }
    return true;
}

void TryPose(std::uintptr_t camera) {
    try {
        if (g->posed) {
            // A pose the camera never ended an update on: the game skipped the
            // draw. Put it back before the next one.
            if (!g->loggedLeftOver) {
                g->loggedLeftOver = true;
                log::Line("view: a pose was still on when the next frame began; it was put back first");
            }
            Restore();
        }
        Pose(camera);
    } catch (const std::exception& e) {
        live::Reject(std::string("the pose threw: ") + e.what());
        Restore();
    }
}

void TurnHead() {
    pose::HeadPose head;
    if (!g->applier->Last(head)) return;
    try {
        head::Turn(head);
    } catch (const std::exception& e) {
        live::Reject(std::string("turning the head threw: ") + e.what());
        head::Restore();
    }
}

// The body turned and the head hidden for first person, else the head turned
// with the player's: first person draws from inside the head, so the two are
// not put on one skeleton together. The near plane comes in only once the
// head is hidden.
void Dress(std::uintptr_t camera) {
    if (g->fp && g->fp->Moved()) {
        try {
            if (g->fp->Dress()) {
                if (g->fp->HideHead()) PullNearIn(camera);
                return;
            }
        } catch (const std::exception& e) {
            live::Reject(std::string("dressing the player for first person threw: ") + e.what());
            g->fp->Undress();
            return;
        }
    }
    TurnHead();
}

Pass PassNow(std::uintptr_t camera) {
    const bool scene = camera == g->camera.load(std::memory_order_relaxed) && Held(camera);
    return PassOf(scene, scene && OnScreen(camera), g->profile.worldIntoTexture);
}

// After the game has animated and before it draws, whether the pose went on here or at pose_at. A world drawn into a
// texture is dressed at its first draw and stays so to the screen's.
void DressPosed(std::uintptr_t camera) {
    if (g->mainPass && g->profile.worldIntoTexture) return;
    g->mainPass = g->posed;
    if (g->posed) Dress(camera);
}

// What the game works out from its clean 4:3 view and draws with this one is given the view as it is drawn.
void FollowView(std::uintptr_t camera) {
    if (!CurrentLayout().cameraViewWindow) return;
    const V2 window = *reinterpret_cast<const V2*>(camera + CurrentLayout().cameraViewWindow);
    const V2 game = widescreen::GameWindow(camera, window);
    const bool changed = g->posed || game.x != window.x || game.y != window.y;
    if (changed) entity_cull::Fit(*frame::Ltm(U32(camera + camera::kFrame)), window);
    else entity_cull::Idle();
    glow::Frame(changed, game);
}

void* __cdecl Begin(void* camera) {
    const auto c = reinterpret_cast<std::uintptr_t>(camera);
    const Pass pass = PassNow(c);
    if (pass == Pass::Screen) {
        if (widescreen::Widen(c)) Sync(c);
        if (!g->posed && !live::Failed()) TryPose(c);
        // Moved() is the last Frame's: a draw that reached none moved nothing.
        if (g->fp && (live::Failed() || !g->fp->Moved())) g->fp->LetGo();
        DressPosed(c);
        FollowView(c);
    } else if (pass == Pass::WorldTexture) {
        DressPosed(c);
    }
    return g->begin(camera);
}

void* __cdecl End(void* camera) {
    const auto c = reinterpret_cast<std::uintptr_t>(camera);
    // What pose_at put on is still wanted by the passes that follow, up to the one on the screen.
    if (PassNow(c) == Pass::WorldTexture) return g->end(camera);
    widescreen::CoverSides(c);
    void* result = g->end(camera);
    const bool narrowed = widescreen::Narrow(c);
    if (g->mainPass && c == g->posedCamera) Restore();
    else {
        if (narrowed) Sync(c);
        if (c == g->camera.load(std::memory_order_relaxed)) reticle::PutBack(g->floats);
    }
    return result;
}

extern "C" void __cdecl PoseAtEntry() {
    const std::uintptr_t camera = g->camera.load(std::memory_order_relaxed);
    if (!camera || !Held(camera) || !OnScreen(camera)) return;
    if (widescreen::Widen(camera)) Sync(camera);
    if (!live::Failed()) TryPose(camera);
    FollowView(camera);
}

__declspec(naked) void PoseAtStub() {
    __asm {
        pushad
        pushfd
        call PoseAtEntry
        popfd
        popad
        jmp dword ptr [g_poseAtOriginal]
    }
}

void Swap(std::uintptr_t camera) {
    auto* begin = reinterpret_cast<volatile LONG*>(camera + camera::kBeginUpdate);
    auto* end = reinterpret_cast<volatile LONG*>(camera + camera::kEndUpdate);
    const auto oldBegin = reinterpret_cast<CameraFn>(static_cast<std::uintptr_t>(*begin));
    const auto oldEnd = reinterpret_cast<CameraFn>(static_cast<std::uintptr_t>(*end));
    if (oldBegin == &Begin && oldEnd == &End) return;
    if (!cameraunlock::memory::RangeWritable(camera + camera::kBeginUpdate, 8)) throw std::runtime_error("the scene camera's callbacks cannot be written");
    if (g->begin && (oldBegin != g->begin || oldEnd != g->end))
        throw std::runtime_error("a new scene camera calls other update functions than the first did");
    g->begin = oldBegin;
    g->end = oldEnd;
    // End first: the game draws meanwhile, and a Begin that posed the camera with the game's own end after it would
    // leave the pose on. End alone does nothing, as only Begin marks the main pass.
    InterlockedExchange(end, static_cast<LONG>(reinterpret_cast<std::uintptr_t>(&End)));
    InterlockedExchange(begin, static_cast<LONG>(reinterpret_cast<std::uintptr_t>(&Begin)));
    log::Line("view: RwCamera %p begins and ends its updates through the backend (begin %p, end %p)",
              reinterpret_cast<void*>(camera), reinterpret_cast<void*>(oldBegin), reinterpret_cast<void*>(oldEnd));
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, profile::Profile profile, std::uintptr_t camera) {
    g = new State();
    g->profile = std::move(profile);
    g->cmPerUnit = 100.0 / g->profile.unitsPerMetre;
    g->applier = StartPose(trackers, config, g->profile, g->cmPerUnit, g->profile.zoom.enabled);
    head::Install(g->profile);
    if (g->profile.firstPerson) g->fp = std::make_unique<first_person::Switch>(*g->profile.firstPerson, g->profile.unitsPerMetre);
    if (g->fp && g->profile.firstPerson->walk) walk::Install(*g->profile.firstPerson->walk, *g->fp);

    if (!g->profile.poseAt.empty()) {
        HookFunction(g->profile.poseAt, reinterpret_cast<void*>(&PoseAtStub), g_poseAtOriginal);
        log::Line("view: the pose goes on at %s (%p), before the game culls", g->profile.poseAt.c_str(),
                  reinterpret_cast<void*>(live::FunctionAddress(g->profile.poseAt)));
    }
    if (camera) Rebind(camera);
}

std::uintptr_t Camera() { return g ? g->camera.load() : 0; }

void LetGoHeld() {
    if (g && g->fp) g->fp->LetGo();
}

void Forget() { g->camera.store(0); }

void Rebind(std::uintptr_t camera) {
    Swap(camera);
    g->camera.store(camera);
}

void FlipFirstPerson() { g->fp->Flip(); }

bool IsHook(std::uintptr_t address) {
    return address == reinterpret_cast<std::uintptr_t>(&Begin) || address == reinterpret_cast<std::uintptr_t>(&End);
}

}  // namespace uht::rw::view
