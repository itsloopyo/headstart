// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "first_person.h"
#include "game.h"
#include "head_hide.h"
#include "held.h"
#include "pose_applier.h"
#include "reticle.h"
#include "volition_math.h"

namespace uht::ctg::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using volition::Basis;
using volition::Dot;
using volition::V3;
using RenderCamera = found::RenderCamera;

// The copy sets rcx to the game's camera block itself; only rdx, the render camera, is taken.
using CopyFn = std::uintptr_t(__fastcall*)(std::uintptr_t rcx, std::uintptr_t camera);
using FillFn = void(__fastcall*)(std::uintptr_t hudCamera);
// The game state's per-frame function, passed through as it is called; it reads no argument of its own.
using FrameFn = std::uintptr_t(__fastcall*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
// True when the HUD script took the offset.
using SendFn = bool(__fastcall*)(float x, float y);

// How long a pose put on the render cameras still goes on the HUD's camera, so
// one stops reaching the HUD soon after the render cameras stop being copied
// (a menu); a guess, longer than a frame, not measured.
constexpr std::uint64_t kHudPoseMs = 100;

// The render camera's orientation rows and position, four floats each as the
// game keeps them; the fourth is left as it is.
struct Drawn {
    float rows[3][4];
    float position[4];
};

// Why the view last said the pose was held off before the applier was asked.
enum class Unread { None, RowsNotCopied, NotARotation, NotAFov };

struct State {
    found::Found found;
    std::unique_ptr<uht::view::PoseApplier> applier;
    CopyFn original = nullptr;
    // The kept cameras are synced from the main loop and from jobs, which may
    // run at once; the applier and the log state are taken one call at a time.
    SRWLOCK lock = SRWLOCK_INIT;
    std::atomic<bool> dead{false};
    std::set<std::uintptr_t> cameras;
    bool loggedFirst = false;
    Unread lastSaid = Unread::None;
    // One bit per kept camera posed since the applier last computed. Each is
    // synced from the same camera block, so the first in a frame computes and
    // the rest replay it, and the cull and the drawn view carry one pose.
    unsigned posedSinceCompute = 0;
    // Where first person put the frame's first kept camera, for the rest.
    struct {
        bool moved = false;
        Vec3 location{};
        Rot rotation{};
    } fp;
    FillFn originalFill = nullptr;
    // The head pose the render cameras were last drawn with, for the HUD's
    // camera, relative to the clean view: the turn (drawn rows in the clean
    // rows' terms) and the eye's move along the clean rows. The HUD's camera
    // may come from the player's own camera entry rather than the block, so
    // the pose is put on whatever view it was filled with.
    struct {
        float turn[3][3];
        float move[3];
        float fov = 0;
        std::uint64_t atMs = 0;
        bool on = false;
    } hud;
    bool loggedHud = false;
    // The game's crosshair, moved by the game's own offset for it from the game state's
    // frame, on the thread the game hands its own offset over on. Touched there only.
    struct {
        found::Reticle found;
        double distanceM = 0;
        FrameFn originalFrame = nullptr;
        bool moved = false, logged = false, stopped = false;
    } reticle;
};
State* g = nullptr;

// Whether `why` is not the reason last logged, noting it. The numbers a line
// carries change each frame, so a reason is logged once, not per value, and
// again only after the camera has read in between (None).
bool Fresh(Unread why) {
    if (why == g->lastSaid) return false;
    g->lastSaid = why;
    return true;
}

void Die(const char* what) {
    g->dead.store(true);
    if (fp::Installed()) fp::Release();
    log::Line("FATAL: view: %s; the view is drawn as the game makes it from here on", what);
}

V3 Row(const Drawn& d, int i) { return {d.rows[i][0], d.rows[i][1], d.rows[i][2]}; }

// A global in the game's own image, which always reads.
template <class T>
T Global(std::uint32_t rva) {
    return *reinterpret_cast<const T*>(game::At(rva));
}

// Why the view is held to the game's camera; first person gives way to a cinematic whatever CutsceneTracking says.
std::string HeldFor(bool cutscenesTracked) {
    const found::Gates& gates = g->found.gates;
    held::State s;
    s.pauseCount = Global<std::int32_t>(gates.paused);
    s.photoMode = Global<std::uint8_t>(gates.photo);
    s.cinematicPlayer = Global<std::uintptr_t>(gates.cinematic);
    if (s.cinematicPlayer)
        if (const auto state = game::Read<std::uintptr_t>(s.cinematicPlayer + 8)) s.cinematicPlaying = game::Read<std::uint8_t>(*state);
    return held::For(s, cutscenesTracked);
}

std::string HeldBy() { return HeldFor(config::CutscenesTracked()); }

void Pose(std::uintptr_t camera, unsigned bit) {
    const RenderCamera& c = g->found.camera;
    if (!held::RowsCopied(reinterpret_cast<const float(*)[4]>(game::At(c.rows)))) {
        if (Fresh(Unread::RowsNotCopied)) log::Line("view: the game's camera orientation is not finite, so it was not copied this frame; the pose is held off");
        g->applier->NoPose();
        g->hud.on = false;
        head_hide::Set(false, {});
        return;
    }
    Drawn d;
    std::memcpy(&d, reinterpret_cast<const void*>(camera + RenderCamera::kRow0), sizeof d);
    const Basis clean{Row(d, 0), Row(d, 1), Row(d, 2)};
    const V3 position{d.position[0], d.position[1], d.position[2]};
    if (!volition::IsRotation(clean)) {
        if (Fresh(Unread::NotARotation))
            log::Line("view: the render camera's rows are not a right, up and forward rotation (%f %f %f); the pose is held off", clean.forward.x,
                      clean.forward.y, clean.forward.z);
        g->applier->NoPose();
        g->hud.on = false;
        head_hide::Set(false, {});
        return;
    }
    const float fov = held::DrawnFov(Global<float>(c.fovOverride), Global<float>(c.fov), Global<float>(c.fovClamp));
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame at (%.2f %.2f %.2f), right (%.3f %.3f %.3f), up (%.3f %.3f %.3f), forward (%.3f %.3f %.3f), FOV %.1f, on thread %lu",
                  position.x, position.y, position.z, clean.right.x, clean.right.y, clean.right.z, clean.up.x, clean.up.y, clean.up.z,
                  clean.forward.x, clean.forward.y, clean.forward.z, fov, GetCurrentThreadId());
    }
    if (!(fov > 0 && fov < 180)) {
        if (Fresh(Unread::NotAFov)) log::Line("view: the camera's FOV reads %f degrees, not a FOV; the pose is held off", fov);
        g->applier->NoPose();
        g->hud.on = false;
        head_hide::Set(false, {});
        return;
    }
    if (Fresh(Unread::None)) log::Line("view: the render camera reads again");
    Vec3 location = volition::ToSharedPoint(position);
    Rot rotation = volition::ToSharedRotation(clean);
    const bool sameFrame = (g->posedSinceCompute & bit) == 0 && g->posedSinceCompute != 0;
    if (sameFrame) g->posedSinceCompute |= bit;
    // The game's player and bone lookups are called once a frame; the other kept camera takes the same eye.
    if (!sameFrame) {
        g->fp.moved = fp::Installed() && fp::Frame(clean, position, fov, HeldFor(false), location, rotation);
        g->fp.location = location;
        g->fp.rotation = rotation;
    } else if (g->fp.moved) {
        location = g->fp.location;
        rotation = g->fp.rotation;
    }
    const bool moved = g->fp.moved;
    if (fp::Installed()) fp::HoldStrafe();
    if (!g->applier->Replay(1, sameFrame, location, rotation)) {
        g->posedSinceCompute = bit;
        g->applier->Compute(1, location, rotation, uht::view::DrawnFov(fov), HeldBy, uht::view::LeanQuery{});
    }
    pose::HeadPose head;
    if (!g->applier->Last(head) && !moved) {
        g->hud.on = false;
        return;
    }
    const Basis drawn = volition::FromSharedRotation(rotation);
    const V3 at = volition::FromSharedPoint(location);
    const V3 rows[3] = {drawn.right, drawn.up, drawn.forward};
    for (int i = 0; i < 3; ++i) {
        d.rows[i][0] = rows[i].x;
        d.rows[i][1] = rows[i].y;
        d.rows[i][2] = rows[i].z;
    }
    d.position[0] = at.x;
    d.position[1] = at.y;
    d.position[2] = at.z;
    std::memcpy(reinterpret_cast<void*>(camera + RenderCamera::kRow0), &d, sizeof d);
    const V3 cleanRows[3] = {clean.right, clean.up, clean.forward};
    const V3 move{at.x - position.x, at.y - position.y, at.z - position.z};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) g->hud.turn[i][j] = Dot(rows[i], cleanRows[j]);
        g->hud.move[i] = Dot(move, cleanRows[i]);
    }
    g->hud.fov = fov;
    g->hud.atMs = GetTickCount64();
    g->hud.on = true;
    // As the copy does after its own writes, so the camera's bounds are built
    // again from the posed view rather than kept from the clean one.
    *reinterpret_cast<std::uint32_t*>(camera + c.dirty) |= c.dirtyBits;
}

// Which of the cameras the game keeps `camera` is, as a bit, or 0 for none.
// Each is synced every frame from the one camera block, so each carries the
// head pose (discover.h).
unsigned Kept(std::uintptr_t camera) {
    const auto& globals = g->found.camera.globals;
    for (std::size_t i = 0; i < globals.size(); ++i)
        if (Global<std::uintptr_t>(globals[i]) == camera) return 1u << i;
    return 0;
}

std::uintptr_t __fastcall Copy(std::uintptr_t rcx, std::uintptr_t camera) {
    const std::uintptr_t result = g->original(rcx, camera);
    if (!camera || g->dead.load()) return result;
    const unsigned bit = Kept(camera);
    if (!bit) return result;
    AcquireSRWLockExclusive(&g->lock);
    if (g->dead.load()) {
        ReleaseSRWLockExclusive(&g->lock);
        return result;
    }
    try {
        if (g->cameras.insert(camera).second)
            log::Line("view: the game's camera is copied to render camera %p (thread %lu)", reinterpret_cast<void*>(camera), GetCurrentThreadId());
        Pose(camera, bit);
    } catch (const std::exception& e) {
        Die(e.what());
    } catch (...) {
        Die("a C++ exception that is not a std::exception");
    }
    ReleaseSRWLockExclusive(&g->lock);
    return result;
}

// The HUD places world markers through a camera it fills from the clean
// camera block; moved to the view the frame is drawn from, they stay on what
// they mark as the head turns. Aim and picking read the block, which is never written.
void __fastcall Fill(std::uintptr_t hudCamera) {
    g->originalFill(hudCamera);
    if (g->dead.load()) return;
    AcquireSRWLockExclusive(&g->lock);
    if (g->hud.on && GetTickCount64() - g->hud.atMs < kHudPoseMs) {
        const auto row = [&](int i) { return reinterpret_cast<float*>(hudCamera + found::HudCamera::kRow0 + 0x10 * i); };
        const V3 filled[3] = {{row(0)[0], row(0)[1], row(0)[2]}, {row(1)[0], row(1)[1], row(1)[2]}, {row(2)[0], row(2)[1], row(2)[2]}};
        V3 posed[3];
        V3 move{0, 0, 0};
        for (int i = 0; i < 3; ++i) {
            posed[i] = filled[0] * g->hud.turn[i][0] + filled[1] * g->hud.turn[i][1] + filled[2] * g->hud.turn[i][2];
            move = move + filled[i] * g->hud.move[i];
        }
        for (int i = 0; i < 3; ++i) {
            row(i)[0] = posed[i].x;
            row(i)[1] = posed[i].y;
            row(i)[2] = posed[i].z;
        }
        auto* position = reinterpret_cast<std::int32_t*>(hudCamera + found::HudCamera::kPosition);
        const float moved[3] = {move.x, move.y, move.z};
        for (int i = 0; i < 3; ++i) position[i] += static_cast<std::int32_t>(std::lround(moved[i] / g->found.hud.scale));
        if (!g->loggedHud) {
            g->loggedHud = true;
            log::Line("view: world markers are placed from the posed view");
        }
    }
    ReleaseSRWLockExclusive(&g->lock);
}

// Puts the game's crosshair where the shot lands in the drawn view, or back at the
// middle once the view is the game's again.
void MoveReticle() {
    std::optional<reticle::Offset> at;
    std::string why;
    AcquireSRWLockExclusive(&g->lock);
    const bool posed = g->hud.on && GetTickCount64() - g->hud.atMs < kHudPoseMs;
    if (posed)
        at = reticle::Place(g->hud.turn, g->hud.move, g->reticle.distanceM, g->hud.fov, Global<std::int32_t>(g->reticle.found.screenWidth),
                            Global<std::int32_t>(g->reticle.found.screenHeight), g->reticle.found, why);
    ReleaseSRWLockExclusive(&g->lock);
    const auto send = reinterpret_cast<SendFn>(game::At(g->reticle.found.send));
    if (at) {
        if (!send(at->x, at->y)) {
            uht::hold::HoldBriefly("crosshair", "the HUD script has no eyetracking_set_reticle_offset to take the crosshair's offset");
            return;
        }
        g->reticle.moved = true;
        if (!g->reticle.logged) {
            g->reticle.logged = true;
            log::Line("crosshair: the game's crosshair is moved onto the shot, first by %.1f %.1f HUD units", at->x, at->y);
        }
        return;
    }
    if (posed) uht::hold::HoldBriefly("crosshair", why);
    if (g->reticle.moved && send(0, 0)) g->reticle.moved = false;
}

// A crosshair that fails is put back in the middle and left there; the head pose goes on.
void StopReticle(const char* why) {
    g->reticle.stopped = true;
    if (g->reticle.moved) reinterpret_cast<SendFn>(game::At(g->reticle.found.send))(0, 0);
    uht::hold::Missing("crosshair", std::string("moving the game's crosshair failed: ") + why);
}

std::uintptr_t __fastcall Frame(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    const std::uintptr_t result = g->reticle.originalFrame(a, b, c, d);
    if (g->reticle.stopped) return result;
    // Once the view has died or the crosshair has failed, the crosshair goes back to the middle for good.
    if (g->dead.load()) {
        if (g->reticle.moved && reinterpret_cast<SendFn>(game::At(g->reticle.found.send))(0, 0)) g->reticle.moved = false;
        return result;
    }
    try {
        MoveReticle();
    } catch (const std::exception& e) {
        StopReticle(e.what());
    } catch (...) {
        StopReticle("a C++ exception that is not a std::exception");
    }
    return result;
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const found::Found& found) {
    g = new State();
    g->found = found;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    const std::uintptr_t copy = game::At(found.camera.copy);
    hooks::InstallHookOrThrow(copy, reinterpret_cast<void*>(&Copy), reinterpret_cast<void**>(&g->original), "the copy of the game's camera to the render camera");
    log::Line("view: the copy of the game's camera to the render camera (%p) hooked", reinterpret_cast<void*>(copy));
    const std::uintptr_t fill = game::At(found.hud.fill);
    hooks::InstallHookOrThrow(fill, reinterpret_cast<void*>(&Fill), reinterpret_cast<void**>(&g->originalFill), "the HUD's camera fill");
    log::Line("view: the HUD's camera fill (%p) hooked", reinterpret_cast<void*>(fill));
}

void InstallReticle(const found::Reticle& reticle, const uht::profile::ReticleShared& placed) {
    g->reticle.found = reticle;
    g->reticle.distanceM = placed.distanceCm / 100.0;
    const std::uintptr_t frame = game::At(reticle.frame);
    hooks::InstallHookOrThrow(frame, reinterpret_cast<void*>(&Frame), reinterpret_cast<void**>(&g->reticle.originalFrame), "the game state's frame");
    log::Line("view: the game state's frame (%p) hooked, to move the game's crosshair onto the shot", reinterpret_cast<void*>(frame));
}

}  // namespace uht::ctg::view
