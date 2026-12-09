// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_weapon.h"

#include <Windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/ads/ads_fade.h>
#include <cameraunlock/ads/aim_mode.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "creation_detour.h"
#include "creation_view.h"
#include "node_math.h"
#include "pose_applier.h"
#include <cameraunlock/memory/process_memory.h>
#include "weapon_pass.h"

namespace uht::creation::weapon {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;

const cameraunlock::memory::ProcessMemory g_mem;
Layout g_layout{};
Orientation g_orientation = Orientation::AxesInRows;

// The passes the builder is called for, in order: the world, then the weapon
// through the same camera with a narrower frustum (starfield-headtracking
// notes of 2026-09-07).
constexpr std::uint8_t kWorldPass = 0;
constexpr std::uint8_t kWeaponPass = 1;

// How near the camera a pass is drawn through must be to a submitted frame's
// view to be that frame: 10 mm of eye and a squared Frobenius norm of 4e-4
// over the axes, about 0.8 degrees, the nearest taken
// (starfield-headtracking src/game/camera_frame.h kMaxPositionErrorSq,
// kMaxRotationErrorSq). The view is composed here as the submission composes
// it, so a match sits at float rounding.
constexpr float kNearEyeSq = 1e-4f;
constexpr float kNearAxesSq = 4e-4f;

// The frames the player's NiCamera was submitted with, newest last; an
// invalid one for each submission that carried no head pose, so the old ones
// age out (starfield-headtracking src/game/camera_frame.h
// CameraFrameHistory). Under g_lock.
struct Submitted {
    bool valid = false;
    Frame frame{};
};
SRWLOCK g_lock = SRWLOCK_INIT;
std::array<Submitted, 32> g_submitted{};
std::size_t g_next = 0;

void Keep(const Submitted& s) {
    AcquireSRWLockExclusive(&g_lock);
    g_submitted[g_next] = s;
    g_next = (g_next + 1) % g_submitted.size();
    ReleaseSRWLockExclusive(&g_lock);
}

// False with `posed` false when no kept frame carried the head's pose.
bool Find(const Basis& drawn, Frame& out, float& eyeSq, float& axesSq, bool& posed) {
    bool found = false;
    posed = false;
    float best = 1.0f;
    AcquireSRWLockShared(&g_lock);
    for (std::size_t age = 1; age <= g_submitted.size(); ++age) {
        const Submitted& s = g_submitted[(g_next + g_submitted.size() - age) % g_submitted.size()];
        if (!s.valid) continue;
        posed = true;
        float e = 0, a = 0;
        Difference(drawn, s.frame.drawn, e, a);
        if (e < kNearEyeSq && a < kNearAxesSq && e + a < best) {
            best = e + a;
            out = s.frame;
            eyeSq = e;
            axesSq = a;
            found = true;
        }
    }
    ReleaseSRWLockShared(&g_lock);
    return found;
}

using SubmitFn = std::uint64_t (*)(std::uintptr_t, void*);
SubmitFn g_submit = nullptr;

// The submission composes the NiCamera's world from its local under the
// camera root as it stands now, which may have moved since the frame wrote
// the head's pose (starfield-headtracking notes of 2026-09-08), and
// builds the camera the passes are drawn through from it. The game's own local
// under the same root gives the clean camera.
std::uint64_t SubmitDetour(std::uintptr_t camera, void* context) {
    const bool player = camera != 0 && camera == view::Node();
    Transform own{}, written{};
    const bool posed = player && view::OwnLocalOf(camera, own, written);
    const std::uint64_t result = g_submit(camera, context);
    if (!player) return result;
    Submitted s;
    Transform world{};
    if (posed && ReadTransform(g_mem, camera + g_layout.world, g_layout.storage, world)) {
        s.valid = true;
        s.frame.drawn = BasisOf(world, g_orientation);
        s.frame.clean = BasisOf(Compose(ParentFor(world, written, g_orientation), own, g_orientation), g_orientation);
    }
    Keep(s);
    return result;
}

using BuildFn = void (*)(bool, bool, const float*, const float*, const bool*, std::uint64_t, std::uint8_t, void*);
BuildFn g_build = nullptr;
RenderLayout g_render{};

// The last weapon pass: whether it was handed a compensated camera, its
// projection over the world's, the share of the clean eye it was drawn from,
// and when. Under g_passLock.
struct PassView {
    bool compensated = false;
    float scaleX = 1.0f, scaleY = 1.0f, eyeShare = 1.0f;
    ULONGLONG at = 0;
};
SRWLOCK g_passLock = SRWLOCK_INIT;
PassView g_pass{};

void KeepPass(const PassView& p) {
    AcquireSRWLockExclusive(&g_passLock);
    g_pass = p;
    ReleaseSRWLockExclusive(&g_passLock);
}

std::atomic<bool> g_loggedFirst{false};
std::atomic<ULONGLONG> g_rateAt{0};
std::atomic<std::uint32_t> g_drawn{0}, g_unmatched{0};
std::atomic<std::uint32_t> g_worstEyeBits{0}, g_worstAxesBits{0};

void Raise(std::atomic<std::uint32_t>& bits, float v) {
    std::uint32_t before = bits.load(), want = 0;
    for (;;) {
        float had;
        std::memcpy(&had, &before, sizeof(had));
        if (!(v > had)) return;
        std::memcpy(&want, &v, sizeof(want));
        if (bits.compare_exchange_weak(before, want)) return;
    }
}

float Take(std::atomic<std::uint32_t>& bits) {
    const std::uint32_t b = bits.exchange(0);
    float v;
    std::memcpy(&v, &b, sizeof(v));
    return v;
}

void LogRate() {
    if (!Due(g_rateAt, kTallyLogMs)) return;
    const std::uint32_t drawn = g_drawn.exchange(0), unmatched = g_unmatched.exchange(0);
    const float eye = Take(g_worstEyeBits), axes = Take(g_worstAxesBits);
    if (drawn + unmatched == 0) return;
    log::Line("weapon: in the last %llu s %u weapon passes drawn on the clean aim (submitted frames matched to %.1e eye, %.1e axes at "
              "worst), %u left as the game has them (no submitted frame of the head's pose matched)",
              kTallyLogMs / 1000, drawn, eye, axes, unmatched);
}

// The weapon pass is drawn through the world pass's camera with a narrower
// frustum. The world pass, just before it on the same thread, finds the frame
// its camera was submitted with; the weapon pass is handed a copy turned and
// stretched by it.
void BuildDetour(bool previous, bool reset, const float* camera, const float* frustum, const bool* ortho, std::uint64_t jitter,
                 std::uint8_t pass, void* out) {
    thread_local const float* worldCamera = nullptr;
    thread_local float worldRight = 0, worldTop = 0;
    thread_local Frame frame{};
    thread_local bool matched = false, posed = false;
    thread_local bool held = false;
    thread_local cameraunlock::ads::AdsFade eyeFade;
    if (pass == kWorldPass) {
        worldCamera = camera;
        worldRight = frustum[1];
        worldTop = frustum[2];
        matched = false;
        float eyeSq = 0, axesSq = 0;
        Frame found{};
        posed = false;
        if (!*ortho && Find(RenderBasis(camera, g_render), found, eyeSq, axesSq, posed)) {
            frame = Rebase(found, RenderBasis(camera, g_render));
            matched = true;
            Raise(g_worstEyeBits, eyeSq);
            Raise(g_worstAxesBits, axesSq);
        }
        held = true;
    } else if (pass == kWeaponPass && held && camera == worldCamera) {
        held = false;
        const bool fits = matched && !*ortho && worldRight > 0 && worldTop > 0 && frustum[1] > 0 && frustum[2] > 0 &&
                          std::isfinite(worldRight / frustum[1]) && std::isfinite(worldTop / frustum[2]);
        if (!fits) {
            KeepPass(PassView{});
            // Without the head's pose the weapon is where the game draws it.
            if (posed) {
                g_unmatched.fetch_add(1, std::memory_order_relaxed);
                LogRate();
            }
            g_build(previous, reset, camera, frustum, ortho, jitter, pass, out);
            return;
        }
        // 1 in sights locked and stock sights, 0 in the free look modes,
        // eased between when the mode changes.
        const float cleanEyeShare = eyeFade.Update(cameraunlock::ads::IsFreeLook(uht::view::AimMode()), GetTickCount64());
        alignas(16) float adjusted[kRenderFloatsMax] = {};
        std::memcpy(adjusted, camera, g_render.floats * sizeof(float));
        const float scaleX = worldRight / frustum[1], scaleY = worldTop / frustum[2];
        Compensate(frame, scaleX, scaleY, cleanEyeShare, g_render, adjusted);
        KeepPass(PassView{true, scaleX, scaleY, cleanEyeShare, GetTickCount64()});
        g_drawn.fetch_add(1, std::memory_order_relaxed);
        if (!g_loggedFirst.exchange(true))
            log::Line("weapon: the weapon pass is handed a camera on the clean aim, its projection %.3f x %.3f narrower than the world's",
                      scaleX, scaleY);
        LogRate();
        g_build(previous, reset, adjusted, frustum, ortho, jitter, pass, out);
        return;
    }
    g_build(previous, reset, camera, frustum, ortho, jitter, pass, out);
}

// A weapon pass older than this is not the one the beam is drawn beside.
constexpr ULONGLONG kPassFreshMs = 250;
// A first-person weapon's laser module sits within this many metres of the
// player's eye; the beam of anyone else's weapon is left alone.
constexpr double kHeldReachMetres = 3.0;
// The node update is handed a struct this large at most.
constexpr std::int64_t kUpdateDataBytes = 0x100;

Beam g_beam{};
using BeamFn = std::uint64_t (*)(std::uintptr_t*);
BeamFn g_beamUpdate = nullptr;
std::atomic<bool> g_beamLogged{false}, g_beamFailLogged{false};

void BeamFailed(const char* why) {
    if (!g_beamFailLogged.exchange(true)) log::Line("laser: a laser sight's beam was left where the game put it: %s", why);
}

std::uint64_t BeamDetour(std::uintptr_t* entry) {
    const std::uint64_t result = g_beamUpdate(entry);
    const std::uintptr_t at0 = reinterpret_cast<std::uintptr_t>(entry);
    std::uint8_t firstPerson = 0;
    if (!g_mem.Read(at0 + static_cast<std::uintptr_t>(g_beam.firstPersonAt), &firstPerson, 1) || !firstPerson) return result;
    AcquireSRWLockShared(&g_passLock);
    const PassView pass = g_pass;
    ReleaseSRWLockShared(&g_passLock);
    // The game places the beam after the camera update (starfield-headtracking
    // src/game/laser_beam.h), so this is the frame the view was just given.
    const view::Shot shot = view::LastShot();
    if (!pass.compensated || GetTickCount64() - pass.at > kPassFreshMs || !shot.valid) return result;
    const std::uintptr_t node = g_mem.Ptr(at0 + static_cast<std::uintptr_t>(g_beam.beamAt));
    const std::uintptr_t module = g_mem.Ptr(at0 + static_cast<std::uintptr_t>(g_beam.moduleAt));
    const Storage s = g_layout.storage;
    Transform local{}, moduleWorld{};
    if (!cameraunlock::memory::PlausiblePtr(node) || !cameraunlock::memory::PlausiblePtr(module) || !ReadTransform(g_mem, node + g_layout.local, s, local) ||
        !ReadTransform(g_mem, module + g_layout.world, s, moduleWorld)) {
        BeamFailed("its node or its module could not be read");
        return result;
    }
    const double reach = kHeldReachMetres * g_layout.unitsPerMetre;
    double distanceSq = 0;
    for (int i = 0; i < 3; ++i) distanceSq += (moduleWorld.t[i] - shot.clean.t[i]) * (moduleWorld.t[i] - shot.clean.t[i]);
    if (distanceSq > reach * reach) return result;
    const Frame frame{BasisOf(shot.clean, g_orientation), BasisOf(shot.view, g_orientation)};
    const float point[3] = {static_cast<float>(moduleWorld.t[0]), static_cast<float>(moduleWorld.t[1]), static_cast<float>(moduleWorld.t[2])};
    float start[3], rows[3][3], at[3];
    PointInWorldPass(frame, pass.scaleX, pass.scaleY, pass.eyeShare, point, start);
    for (int r = 0; r < 3; ++r) {
        at[r] = static_cast<float>(local.t[r]);
        for (int c = 0; c < 3; ++c) rows[r][c] = static_cast<float>(local.rot[r][c]);
    }
    BeamFromStart(rows, at, start);
    for (int r = 0; r < 3; ++r) {
        local.t[r] = at[r];
        for (int c = 0; c < 3; ++c) local.rot[r][c] = rows[r][c];
    }
    // The node's update, handed what the game hands it: zeroes, then the
    // update flags from their global (starfield-headtracking
    // src/game/laser_beam.cpp NodeUpdateData).
    alignas(16) std::uint8_t data[kUpdateDataBytes] = {};
    std::uint32_t flags = 0;
    const std::uintptr_t vtable = g_mem.Ptr(node);
    const std::uintptr_t update = cameraunlock::memory::PlausiblePtr(vtable) ? g_mem.Ptr(vtable + static_cast<std::uintptr_t>(g_beam.nodeUpdateSlot) * 8) : 0;
    if (!cameraunlock::memory::PlausiblePtr(update) || !g_mem.Read(g_beam.updateFlags, &flags, sizeof(flags))) {
        BeamFailed("the beam node's update or its flags could not be read");
        return result;
    }
    if (!view::WriteTransform(node + g_layout.local, local, s)) {
        BeamFailed("its node could not be written");
        return result;
    }
    std::memcpy(data + g_beam.flagsAt, &flags, sizeof(flags));
    reinterpret_cast<void (*)(std::uintptr_t, void*)>(update)(node, data);
    if (!g_beamLogged.exchange(true)) log::Line("laser: a laser sight's beam was moved to start at the weapon as its pass draws it");
    return result;
}

}  // namespace

void InstallBeam(const Beam& beam) {
    if (beam.flagsAt < 0 || beam.flagsAt + 4 > kUpdateDataBytes)
        throw std::runtime_error("the beam's update flags sit past the bytes handed to the node update");
    g_beam = beam;
    Hook(beam.update, reinterpret_cast<void*>(&BeamDetour), &g_beamUpdate, "the laser beam's update");
}

void Install(const Layout& layout, Orientation orientation, const Code& code) {
    if (code.eyeAt % 4 || code.viewAt % 4 || code.extent % 4 || code.extent > static_cast<std::int64_t>(kRenderFloatsMax * sizeof(float)))
        throw std::runtime_error("the pass builder reads a camera of floats this backend does not lay out (eye +" +
                                 std::to_string(code.eyeAt) + ", view +" + std::to_string(code.viewAt) + ", " +
                                 std::to_string(code.extent) + " bytes)");
    g_render = {static_cast<std::size_t>(code.eyeAt / 4), static_cast<std::size_t>(code.viewAt / 4), static_cast<std::size_t>(code.extent / 4)};
    g_layout = layout;
    g_orientation = orientation;
    // The submission first: alone it only keeps the frames it saw.
    Hook(code.submit, reinterpret_cast<void*>(&SubmitDetour), &g_submit, "the NiCamera's submission");
    try {
        Hook(code.build, reinterpret_cast<void*>(&BuildDetour), &g_build, "the render pass builder");
    } catch (...) {
        hooks::HookManager::Instance().RemoveHook(reinterpret_cast<void*>(code.submit));
        throw;
    }
}

}  // namespace uht::creation::weapon
