// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <intrin.h>

#include <algorithm>
#include <cstring>
#include <exception>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/code_patch.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "aim_hold.h"
#include "feature_log.h"
#include "patch.h"
#include "view_state.h"

namespace uht::nd::view {

State* g = nullptr;

namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
namespace code_patch = ::cameraunlock::hooks::code_patch;

void Write(std::uint8_t* camera, std::uint32_t offset, const V3& v) {
    float* r = Row(camera, offset);
    r[0] = static_cast<float>(v.x);
    r[1] = static_cast<float>(v.y);
    r[2] = static_cast<float>(v.z);
}

Camera ReadCamera(std::uint8_t* c) {
    const found::Layout& l = g->layout;
    return {Read(c, l.left), Read(c, l.up), Read(c, l.dir), Read(c, l.position)};
}

template <class T>
bool Get(const std::uint8_t* p, std::uint32_t offset, T& out) {
    return cameraunlock::memory::SafeRead(reinterpret_cast<std::uintptr_t>(p) + offset, out);
}

// The walk from the manager to the classes, holding the manager's lock. Its reads are guarded, and one that faults
// is answered as Fault. isA is the game's, so it is handed only a type that reads; a process with no type yet is
// one still being made, answered as Gone.
Top WalkLocked(const std::uint8_t* manager, std::uint64_t& classes) {
    const found::CameraStack& c = g->cameras;
    const std::uint8_t *head = nullptr, *node = nullptr, *handle = nullptr, *process = nullptr;
    std::uint32_t id = 0, processId = 0;
    const void* type = nullptr;
    if (!Get(manager, c.stack, head)) return Top::Fault;
    if (!head) return Top::NoStack;
    if (!Get(head, c.first, node)) return Top::Fault;
    if (!node || node == head) return Top::Empty;
    if (!Get(node, c.handle, handle) || !Get(node, c.handleId, id)) return Top::Fault;
    if (!handle || !id) return Top::NoCamera;
    if (!Get(handle, c.process, process)) return Top::Fault;
    if (!process) return Top::Gone;
    if (!Get(process, c.processId, processId)) return Top::Fault;
    if (processId != id) return Top::Gone;
    if (!Get(process, c.type, type)) return Top::Fault;
    if (!type) return Top::Gone;
    if (!cameraunlock::memory::RangeReadable(reinterpret_cast<std::uintptr_t>(type), sizeof(void*))) return Top::Fault;
    classes = 0;
    for (std::size_t i = 0; i < std::size(kCameraClasses); ++i)
        if (g->isA(type, g->classHashes[i])) classes |= std::uint64_t{1} << i;
    return Top::Classes;
}

// The camera on top of the player's camera stack, walked under the manager's lock as CameraManager::IsAnimated
// walks it, and the classes it is as bits of kCameraClasses. The __finally catches nothing: it gives the lock back
// even if the game's isA unwinds.
Top WalkTop(std::uint64_t& classes) {
    const found::CameraStack& c = g->cameras;
    std::uint8_t* manager = g->getManager();
    if (!manager) return Top::NoManager;
    void* lock = manager + c.lockAt;
    g->lock(lock, g->lockFile, c.lockLine, g->lockFunction);
    Top top = Top::Fault;
    __try {
        top = WalkLocked(manager, classes);
    } __finally {
        g->unlock(lock, g->lockFile, c.lockLine, g->lockFunction);
    }
    return top;
}

// What the game's side reads once a frame, after its camera is final: the top camera, the clock and the aim
// probe's settings for the player, kept under sceneLock with why they hold the pose off. Returns the player, or null.
void* ReadScene() {
    std::uint64_t classes = 0;
    const Top top = WalkTop(classes);
    bool walkedSame = false;
    {
        std::lock_guard<std::mutex> lock(g->sceneLock);
        walkedSame = g->cameraWalked && top == g->cameraTop && classes == g->cameraClasses;
    }
    std::string camera = walkedSame ? std::string() : CameraName(top, classes);
    const std::uint8_t* clock = g->getComponent(static_cast<int>(g->clock.index), 0);
    const bool stopped = clock && At<float>(clock, g->clock.delta) == 0.0f;
    void* player = g->player();
    cast::Settings aim = g->caster->Settle(player);
    std::lock_guard<std::mutex> lock(g->sceneLock);
    if ((player != nullptr) != g->hadPlayer)
        log::Line(player ? "view: there is a player, and the casts carry it in their filter" : "view: there is no player, so the casts carry none");
    g->hadPlayer = player != nullptr;
    g->aim = std::move(aim);
    if (!walkedSame) {
        if (g->camera.empty()) log::Line("view: read the top of the camera stack under the camera manager's lock");
        if (camera != g->camera) log::Line("view: the camera is now %s", camera.c_str());
        g->camera = std::move(camera);
        g->cameraWalked = true;
        g->cameraTop = top;
        g->cameraClasses = classes;
        g->aiming = g->camera.find("CameraControlZoom") != std::string::npos;
    }
    if (!clock && g->clockRead) log::Line("view: the game clock cannot be read");
    if (clock && (stopped != g->clockStopped || !g->clockRead)) log::Line("view: the game clock %s", stopped ? "stopped" : "runs");
    const bool clockChanged = stopped != g->clockStopped || (clock != nullptr) != g->clockRead;
    g->clockStopped = stopped;
    g->clockRead = clock != nullptr;
    if (!walkedSame || clockChanged) g->held = HeldReason(g->camera, g->clockRead, g->clockStopped);
    return player;
}

void FirstPersonStep(const void* player) {
    if (!g->firstPerson || g->firstPersonFailed.load(std::memory_order_relaxed)) return;
    try {
        ReadEyeJoint(static_cast<const std::uint8_t*>(player));
    } catch (const std::exception& e) {
        g->firstPersonFailed = true;
        log::Line("FATAL: first person: reading the player's head joint threw, so the view stays on the game's camera from here: %s", e.what());
        feature::Off("first-person", "reading the player's head joint threw");
    }
}

void HeadStep(void* player) {
    if (!g->turnHead || g->headFailed.load(std::memory_order_relaxed)) return;
    try {
        if (g->failed) SayHead(false, 0, "the view is no longer posed");
        else if (HeldOff()) SayHead(false, 0, "the pose is held off");
        else TurnHead(static_cast<std::uint8_t*>(player));
    } catch (const std::exception& e) {
        g->headFailed = true;
        log::Line("FATAL: head: turning the character's head threw, so it is left to the game from here: %s", e.what());
        feature::Off("head", "turning the character's head threw");
    }
}

void __fastcall Finalized(std::uint64_t job) {
    g->finalized(job);
    if (g->finalizedFailed.load(std::memory_order_relaxed)) return;
    void* player = nullptr;
    try {
        player = ReadScene();
    } catch (const std::exception& e) {
        g->finalizedFailed = true;
        log::Line("FATAL: view: reading the player's camera threw, so the camera is no longer read: %s", e.what());
        return;
    }
    FirstPersonStep(player);
    HeadStep(player);
}

std::string Held() {
    std::lock_guard<std::mutex> lock(g->sceneLock);
    if (g->finalizedFailed) return "the player's camera could not be read";
    return g->held;
}

// Aiming hands the player a CameraControlZoom camera for as long as the aim button is held (run b2, 2026-11-11).
bool Aiming() {
    std::lock_guard<std::mutex> lock(g->sceneLock);
    return g->aiming;
}

std::string HeldAndNoted() {
    std::string held = Held();
    if (held != g->lastHeld) {
        if (held.empty()) log::Line("view: the head pose applies");
        else log::Line("view: the head pose is held off: %s", held.c_str());
        g->lastHeld = held;
    }
    return held;
}

void LogFirst(const Camera& c, const Rot& r, double m00, double m11) {
    if (g->loggedFirst) return;
    g->loggedFirst = true;
    log::Line("view: first frame: left (%.3f %.3f %.3f) up (%.3f %.3f %.3f) dir (%.3f %.3f %.3f) at (%.2f %.2f %.2f), "
              "(left x up) . dir = %.3f; pitch %.1f yaw %.1f roll %.1f; projection %.4f %.4f, %.1f degrees across",
              c.left.x, c.left.y, c.left.z, c.up.x, c.up.y, c.up.z, c.dir.x, c.dir.y, c.dir.z, c.pos.x, c.pos.y, c.pos.z,
              Dot(Cross(c.left, c.up), c.dir), r.pitch, r.yaw, r.roll, m00, m11, HorizontalFovDeg(m00));
}

void Pose(std::uint8_t* camera) {
    const found::Layout& l = g->layout;
    const Camera clean = ReadCamera(camera);
    const float* projection = Row(camera, l.projection);
    const double m00 = projection[0], m11 = projection[5];
    g->pictureShape.store(PictureShape(m00, m11), std::memory_order_relaxed);
    Vec3 location{};
    Rot rotation{};
    ToShared(clean, location, rotation);
    LogFirst(clean, rotation, m00, m11);
    cast::Settings& aim = g->poseAim;
    {
        std::lock_guard<std::mutex> lock(g->sceneLock);
        aim = g->aim;
    }
    const uht::view::LeanQuery lean = g->leanRadius > 0 ? uht::view::LeanQuery{&LeanCast, &aim} : uht::view::LeanQuery{};
    const bool moved = g->firstPerson && !g->firstPersonFailed.load(std::memory_order_relaxed) &&
                       FirstPersonFrame(clean, HorizontalFovDeg(m00), location, rotation);
    // From the eye, the game's camera is a metre or so behind and beside it. Aimed from there, the shot's point seen
    // from the eye leaps across the screen whenever the aim crosses from a near thing to a far one, so while the frame
    // is drawn from the eye the shot is aimed from the eye: the eye as first person places it, before the head pose.
    float heading[4];
    const bool fromEye = moved && g->shotRay && g->flight.Going() == uht::flight::Flight::Way::None && LevelHeading(clean.dir, heading);
    Camera aimFrom = clean;
    V3 eyeFrom;
    if (fromEye) {
        aimFrom.pos = FromShared(location, rotation).pos;
        const V3 ahead{heading[0], heading[1], heading[2]};
        const V3 off = aimFrom.pos - clean.pos;
        eyeFrom = {Dot(off, ahead), Dot(off, Cross(ahead, V3{0, 1, 0})), off.y};
    }
    // The body is let go the moment first person is switched off, not when the flight out lands.
    if (g->faceView) SetBodyFacing(moved && g->fromEye && g->firstPersonOn.load(), clean);
    g->applier->Compute(0, location, rotation, HorizontalFovDeg(m00), HeldAndNoted, lean, Aiming);
    pose::HeadPose head;
    const bool posed = g->applier->Last(head) || moved;
    // A probe that did not finish holds the pose briefly; while it is held so, the probe is cast on unposed frames
    // too, so the hold is renewed until a probe finishes and then lets go by itself.
    double aimMetres = 0;
    const bool probe = posed || !g->aimWasRead.load();
    const bool aimRead = probe && AimDistance(aim, aimFrom, aimMetres);
    if (probe) {
        g->aimWasRead.store(aimRead);
        if (!aimRead) uht::hold::HoldBriefly("crosshair", "the aim probe did not finish, so where the clean aim meets the world is not known");
    }
    if (!posed) {
        std::lock_guard<std::mutex> lock(g->viewLock);
        g->view.posed = false;
        g->view.fromEye = false;
        g->posedFrames[g->posedFrameNext++ % std::size(g->posedFrames)] = {camera, clean, clean, false};
        return;
    }
    const Camera drawn = FromShared(location, rotation);
    {
        std::lock_guard<std::mutex> lock(g->viewLock);
        g->view = {true, aimFrom, drawn, m00, m11, aimRead, aimMetres, aim.start + aim.length, fromEye, eyeFrom.x, eyeFrom.y, eyeFrom.z};
        g->posedFrames[g->posedFrameNext++ % std::size(g->posedFrames)] = {camera, clean, drawn, false};
    }
    Write(camera, l.left, drawn.left);
    Write(camera, l.up, drawn.up);
    Write(camera, l.dir, drawn.dir);
    Write(camera, l.position, drawn.pos);
    // The origin camera-relative rendering measures from stays where the game put it.
    alignas(16) float origin[4];
    std::memcpy(origin, Row(camera, l.origin), sizeof(origin));
    g->update(camera, origin);
}

void* __fastcall PosedCopy(void* dst, const void* src) {
    void* r = g->copy(dst, src);
    if (g->failed) return r;
    // The pose applier keeps one frame's state; two frames prepared at once would share it.
    if (g->posing.exchange(true)) {
        g->failed = true;
        log::Line("FATAL: view: two frames' render cameras were posed at once, so the head pose is off from here");
        return r;
    }
    try {
        auto* camera = static_cast<std::uint8_t*>(dst);
        std::memcpy(g->cleanRows[0], g->cleanRows[1], 32);
        std::memcpy(g->cleanRows[1], camera + g->layout.dir, 16);
        std::memcpy(g->cleanRows[1] + 16, camera + g->layout.position, 16);
        Pose(camera);
        std::swap(g->drawn, g->lastDrawn);
        g->copy(g->drawn, camera);
        ++g->framesDrawn;
        g->drawingJob = GetCurrentFiber();
    } catch (const std::exception& e) {
        // Nothing may unwind into the game's job; the pose stops for the rest of the run.
        g->failed = true;
        log::Line("FATAL: view: posing the frame's render camera threw, so the head pose is off from here: %s", e.what());
    }
    g->posing = false;
    return r;
}

// The job that prepares a frame copies last frame's render camera into the frame's last-frame matrices, which
// motion blur reads against this frame's, and checks the two for a still camera. Without the head pose in last
// frame's camera, a head turned and held blurs every frame (runs b3 and b9, 2026-11-11); so the job is handed the
// camera last frame was drawn from, as long as the game's own is that frame's camera before the pose: on a cut the
// game may hand something else, and then keeps it. The rest of the game keeps the one it set up.
void* __fastcall PreviousCamera() {
    const auto from = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    void* game = g->previous();
    if (std::find(g->previousReturns.begin(), g->previousReturns.end(), from) == g->previousReturns.end()) return game;
    if (g->failed || g->framesDrawn < 2) return game;
    if (g->drawingJob.load() != GetCurrentFiber()) {
        // Another frame's job took a copy while this one was still reading last frame's camera.
        g->failed = true;
        log::Line("FATAL: view: two frames were prepared at once, so the head pose is off from here");
        return game;
    }
    const auto* rows = static_cast<const std::uint8_t*>(game);
    if (std::memcmp(rows + g->layout.dir, g->cleanRows[0], 16) != 0 || std::memcmp(rows + g->layout.position, g->cleanRows[0] + 16, 16) != 0) {
        if (!g->loggedNotLast.exchange(true))
            log::Line("view: the game handed its job a last-frame camera that is not the last one drawn (a cut), and keeps it");
        return game;
    }
    return g->lastDrawn;
}

}  // namespace

bool HeldOff() {
    std::lock_guard<std::mutex> lock(g->sceneLock);
    return g->finalizedFailed || !g->held.empty();
}

namespace {

constexpr char kCopyName[] = "the render camera's copy";

// The state the detours read, from what discovery found and the profile. Asks the game for the aim probe's settings
// once, with no player, which throws when they do not read as a probe's.
void Fill(std::uintptr_t module, const found::Found& f, uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile) {
    g = new State();
    g->layout = f.layout;
    g->copy = reinterpret_cast<CopyFn>(module + f.copy);
    g->update = reinterpret_cast<UpdateFn>(module + f.updateMatrices);
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    g->cameras = f.cameras;
    g->getManager = reinterpret_cast<GetManagerFn>(module + f.cameras.getManager);
    g->isA = reinterpret_cast<IsAFn>(module + f.cameras.isA);
    g->lock = reinterpret_cast<LockFn>(module + f.cameras.lock);
    g->unlock = reinterpret_cast<LockFn>(module + f.cameras.unlock);
    g->lockFile = reinterpret_cast<const char*>(module + f.cameras.lockFile);
    g->lockFunction = reinterpret_cast<const char*>(module + f.cameras.lockFunction);
    g->clock = f.clock;
    g->getComponent = reinterpret_cast<GetComponentFn>(module + f.clock.getComponent);
    for (std::size_t i = 0; i < std::size(kCameraClasses); ++i) g->classHashes[i] = found::NameHash(kCameraClasses[i]);
    g->drawn = static_cast<std::uint8_t*>(_aligned_malloc(f.cameraBytes, 64));
    g->lastDrawn = static_cast<std::uint8_t*>(_aligned_malloc(f.cameraBytes, 64));
    if (!g->drawn || !g->lastDrawn) throw std::runtime_error("no memory for copies of the render camera");
    for (const std::uint32_t r : f.previousCameraReturns) g->previousReturns.push_back(module + r);
    g->reticle = f.reticle;
    g->shotOrigin = f.reticle.shotOrigin;
    g->shotDirection = f.reticle.shotDirection;
    g->caster = std::make_unique<cast::Caster>(module, f.cast);
    g->player = reinterpret_cast<PlayerFn>(module + f.player);
    g->aim = g->caster->Settle(nullptr);
    g->lookAt = f.lookAt;
    g->flashlights = f.flashlights;
    g->frameCamera = f.frameCamera;
    g->turnHead = !profile.absent.count("head") && f.lookAt.glance.has_value();
    g->firstPerson = profile.firstPerson;
    g->faceView = profile.firstPerson && profile.firstPerson->faceView;
    g->animOf = reinterpret_cast<AnimOfFn>(module + f.joints.animOf);
    g->jointIndex = reinterpret_cast<JointIndexFn>(module + f.joints.indexOf);
    g->jointLocator = reinterpret_cast<JointLocatorFn>(module + f.joints.locatorOf);
    g->jointCache = f.joints.cache;
    g->eyeJointHash = found::NameHash(kEyeJoint);
    g->turnLight = !profile.absent.count("light-follow");
    g->leanRadius = profile.collision.enabled ? profile.collision.radiusCm / kCmPerMetre : 0.0;
    for (const std::uint32_t r : f.reticle.hudReturns) g->hudReturns.push_back(module + r);
    for (const std::uint32_t r : f.reticle.placeReturns) g->placeReturns.push_back(module + r);
}

// The redirect of the copy's call, the reticle's entry patch and the hooks, all in or none: a step that fails takes
// the ones before it out again.
void Patch(std::uintptr_t module, const found::Found& f) {
    const code_patch::Redirect redirect =
        code_patch::PrepareRedirect(module + f.copyCall, reinterpret_cast<void*>(&PosedCopy), module + f.copy, kCopyName);
    const patch::EntryPatch canvas = patch::PrepareEntryPatch(module + f.reticle.canvas, reinterpret_cast<void*>(&ReticleOnCanvas));
    g->canvas = reinterpret_cast<CanvasFn>(canvas.trampoline);
    auto& hm = hooks::HookManager::Instance();
    cameraunlock::hooks::InitializeHooksOrThrow();
    std::vector<void*> enabled;
    const auto hook = [&](void* target, void* detour, void** original, const char* what) {
        cameraunlock::hooks::CreateHookOrThrow(target, detour, original, what);
        // A hook that fails to enable is left made: MinHook may already have moved threads into its trampoline,
        // which RemoveHook would free under them.
        cameraunlock::hooks::EnableHookOrThrow(target, what);
        enabled.push_back(target);
    };
    try {
        hook(reinterpret_cast<void*>(module + f.clock.cameraFinalized), reinterpret_cast<void*>(&Finalized),
             reinterpret_cast<void**>(&g->finalized), "PostRenderCameraFinalized");
        hook(reinterpret_cast<void*>(module + f.previousCamera), reinterpret_cast<void*>(&PreviousCamera), reinterpret_cast<void**>(&g->previous),
             "the getter of last frame's render camera");
        if (g->turnLight)
            hook(reinterpret_cast<void*>(module + f.flashlights.collector), reinterpret_cast<void*>(&Collect), reinterpret_cast<void**>(&g->collect),
                 "the job that gathers the frame's lights");
        if (g->firstPerson && f.reticle.shotRay)
            hook(reinterpret_cast<void*>(module + f.reticle.shotRay), reinterpret_cast<void*>(&ShotRay), reinterpret_cast<void**>(&g->shotRay),
                 "the ray through the reticle");
        if (f.reticle.place)
            hook(reinterpret_cast<void*>(module + f.reticle.place), reinterpret_cast<void*>(&ReticlePlaced), reinterpret_cast<void**>(&g->place),
                 "the widgets' layout placement");
        if (g->faceView)
            hook(reinterpret_cast<void*>(module + f.moveFacing), reinterpret_cast<void*>(&MoveFacing), reinterpret_cast<void**>(&g->moveFacing),
                 "the move controller's facing step");
        patch::SwapEntry(canvas, patch::Swap::In);
        code_patch::ApplyRedirect(redirect, kCopyName);
    } catch (const std::exception&) {
        // With no pose to gate, the camera stack is not read either, and the reticle is left as the game places it.
        for (void* target : enabled)
            if (const auto st = hm.DisableHook(target); st != hooks::HookStatus::Ok)
                log::Line("FATAL: view: the hook at %p could not be disabled: %s", target, hooks::HookStatusToString(st));
        if (canvas.applied) {
            try {
                patch::SwapEntry(canvas, patch::Swap::Back);
            } catch (const std::exception& e) {
                log::Line("FATAL: view: where the HUD places the reticle could not be put back: %s", e.what());
            }
        }
        throw;
    }
}

}  // namespace

void Install(std::uintptr_t module, const found::Found& f, uht::view::Trackers& trackers, const Config& config,
             const profile::Profile& profile) {
    Fill(module, f, trackers, config, profile);
    Patch(module, f);
    log::Line("view: the frame's render camera copy at %p now goes through the head pose", reinterpret_cast<void*>(module + f.copyCall));
    log::Line("view: the job preparing a frame reads last frame's render camera in %zu places and is handed the one last drawn",
              g->previousReturns.size());
    log::Line("view: the HUD's reticle widgets place the reticle from %zu places, and it goes where the clean aim meets the world, cast "
              "as the camera's aim probe is (%.2f m ahead, %.0f m long, %.3f m wide)",
              g->hudReturns.size(), g->aim.start, g->aim.length, g->aim.radius);
    if (f.reticle.place)
        log::Line("view: a reticle widget moved off its place is drawn without its offscreen layer (+%X bit %X), which would show a black "
                  "shape in its box; %zu reticles hand their place to %p",
                  f.reticle.layerFlag, f.reticle.layerBit, g->placeReturns.size(), reinterpret_cast<void*>(module + f.reticle.place));
    else
        log::Line("view: where the reticle widgets hand over their place or their layer flag was not found (%s), so a moved reticle keeps "
                  "its offscreen layer and may show a black shape in its box",
                  f.reticle.layerMissing.c_str());
    if (g->firstPerson && f.reticle.shotRay)
        log::Line("first person: while the view is from the eyes, the ray the game aims through the reticle (%p) starts at the eye",
                  reinterpret_cast<void*>(module + f.reticle.shotRay));
    else if (g->firstPerson)
        log::Line("first person: the ray the game aims through the reticle was not found (%s), so in first person the shot and the reticle "
                  "are aimed from the game's camera",
                  f.reticle.shotRayMissing.c_str());
    if (g->faceView)
        log::Line("body: the move controller's facing step at %p is handed the view's heading while the view is from the eye",
                  reinterpret_cast<void*>(module + f.moveFacing));
    if (g->leanRadius > 0)
        log::Line("lean: a %.0f cm sphere swept with the engine's cast along the lean keeps the eye that far off walls", g->leanRadius * kCmPerMetre);
}

void ToggleFirstPerson() {
    if (g->firstPersonFailed.load()) {
        log::Line("first person: the key does nothing, first person stopped after an error earlier in this run");
        return;
    }
    // The hotkey thread is the only writer.
    const bool on = !g->firstPersonOn.load();
    g->firstPersonOn.store(on);
    log::Line("first person: switched %s", on ? "on" : "off");
}

}  // namespace uht::nd::view
