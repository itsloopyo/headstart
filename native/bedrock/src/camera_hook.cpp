// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "camera_hook.h"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include "aim_projection.h"
#include "block_lean.h"
#include "cameraunlock/hooks/hook_manager.h"
#include "cameraunlock/logging/file_log.h"
#include "cameraunlock/memory/safe_memory.h"
#include "aim_hold.h"
#include "crosshair_hook.h"
#include "feature_log.h"
#include "head_turn.h"
#include "hit_result.h"
#include "matrix4.h"
#include "memory_probe.h"
#include "menu_state.h"
#include "pose_composition.h"
#include "session_policy.h"

namespace uht::bedrock::camera {
namespace {

using memory::IsReadable;
using memory::IsWritable;

using CameraSetupFn = void(__fastcall*)(void* self, void* camera, float alpha);
using GetCameraComponentFn = void*(__fastcall*)(void* clientInstance);

// ---------------------------------------------------------------------------
// What Install resolves: the trampolines, the game's own getter, and what
// discovery read off the running image.
// ---------------------------------------------------------------------------

view::PoseApplier* g_applier = nullptr;
const profile::Profile* g_profile = nullptr;

CameraSetupFn g_originalCameraSetup = nullptr;
GetCameraComponentFn g_getCameraComponent = nullptr;

// Read off the running game's own setupCamera, so these are the displacements
// the renderer itself uses.
discovery::ResolvedLayout g_layout;

// The post-view transform, and so also the buffer the frame's saved copy needs.
constexpr std::size_t kTransformFloats = 16;
constexpr std::size_t kTransformBytes = kTransformFloats * sizeof(float);

// What the crosshair hook reads, written here once per frame.
crosshair::AimFrame g_aim;

// Where along the clean aim the crosshair goes unless the level's pick hit
// something: the profile's [reticle] distance_m. On a hit it goes as far out as
// the hit, since the point has to be what the aim is on for the crosshair to
// stay on it while the head is off centre.
float g_noHitMetres = 100.0f;

constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;

// This frame's eye, aim and BlockSource for the lean's block query.
lean::Frame g_leanFrame;

// Which of the three AimHit kinds the log has spoken of. Each is logged the
// first time it is seen: on change, every glance between a block and the sky
// was a line written to disk.
bool g_aimLogged[3] = {};

// The level's pick is the game's, along the clean aim, so the crosshair lands
// on the same block the outline is drawn round.
// The pick also carries the clean eye and aim, which is where the lean's block
// query starts from.
float AimDistance(void* self) {
    g_leanFrame.ready = false;
    unsigned char bytes[kHitBytesMax];
    discovery::HitLayout layout;
    if (!session::HitResult(self, bytes, layout)) {
        return g_noHitMetres;
    }
    float metres = g_noHitMetres;
    const AimHit hit = ReadAimHit(bytes, layout, metres);
    if (hit != AimHit::Unreadable && g_profile->collision.enabled) {
        lean::Prepare(self, bytes, layout, g_leanFrame);
    }
    bool& logged = g_aimLogged[static_cast<int>(hit)];
    if (!logged) {
        logged = true;
        switch (hit) {
            case AimHit::Something:
                cameraunlock::logging::Line("aim: the clean aim hits something %.2f m out", metres);
                break;
            case AimHit::Nothing:
                cameraunlock::logging::Line("aim: the clean aim hits nothing in reach; the crosshair goes %.0f m out",
                                            g_noHitMetres);
                break;
            case AimHit::Unreadable:
                cameraunlock::logging::Line(
                    "aim: the level's hit result does not read as one; the crosshair goes %.0f m out", g_noHitMetres);
                break;
        }
    }
    return hit == AimHit::Something ? metres : g_noHitMetres;
}

void* CameraComponentOf(void* self) {
    const auto bytes = static_cast<unsigned char*>(self);
    const auto slot = bytes + g_layout.ClientInstance;
    // IsReadable, not IsBadReadPtr: the latter probes by touching the memory,
    // so a hit on a guard page consumes it, and on a thread stack that breaks
    // the growth mechanism for the rest of the process. On the render path, a
    // few hundred calls a second, that is not a probe worth keeping.
    if (!IsReadable(slot, sizeof(void*))) {
        return nullptr;
    }
    void* const clientInstance = *reinterpret_cast<void* const*>(slot);
    // The getter is called only on an object with the client instance vtable the
    // session gate last read: a pointer here that no longer holds that object
    // (one being let go) is refused rather than called through.
    if (!session::IsClientInstance(clientInstance)) {
        return nullptr;
    }
    return g_getCameraComponent(clientInstance);
}

// Split out so the fault boundaries are explicit and each one has exactly one
// meaning. Both are free of C++ objects, which __try requires.
bool ReadCameraState(const unsigned char* fields, float orientationOut[4]) {
    const auto& component = g_layout;
    float aspect = 0.0f;
    float fov = 0.0f;
    __try {
        aspect = CU_SEH_LOAD(reinterpret_cast<const float*>(fields + component.AspectRatio));
        fov = CU_SEH_LOAD(reinterpret_cast<const float*>(fields + component.FieldOfView));
        CU_SEH_MEMCPY(orientationOut, fields + component.Orientation, sizeof(float) * 4);
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
    // Committed only once they are believable, and the frame is skipped
    // otherwise. A readable field is not the same as the right field, and these
    // two are divided by: the crosshair's screen offset comes back non-finite
    // from a zero or NaN field of view and reaches a float-to-int conversion.
    if (!PlausibleProjection(fov, aspect)) {
        return false;
    }
    g_aim.aspect = aspect;
    g_aim.fovRadians = fov;
    return true;
}

// The world's up axis expressed in view space, which is the axis world-space
// yaw has to turn about.
//
// The game builds its view rotation as the inverse of mOrientation, so world
// up lands in column 1 of that quaternion's expansion and nothing else of the
// matrix is needed. The component order and the expansion are read off
// setupCamera's own code rather than assumed - it loads x, y, z, w from +0x30
// upwards and builds the row-vector rotation from them.
//
// False when the result is not a unit vector, which is the only check the raw
// floats get: this is game memory being read on the render path, and yawing
// about a garbage axis would shear the whole frame.
bool WorldUpInViewSpace(const float quaternion[4], float out[3]) {
    const float x = quaternion[0];
    const float y = quaternion[1];
    const float z = quaternion[2];
    const float w = quaternion[3];
    out[0] = 2.0f * (x * y + w * z);
    out[1] = 1.0f - 2.0f * (x * x + z * z);
    out[2] = 2.0f * (y * z - w * x);
    const float lengthSq = out[0] * out[0] + out[1] * out[1] + out[2] * out[2];
    return lengthSq > 0.99f && lengthSq < 1.01f;
}

// Taking the copy is its own fault boundary because the restore at the end of
// the frame writes these bytes straight back into the camera. A save that
// faulted part way would leave the buffer holding stack garbage, and restoring
// that is worse than never having tracked the frame at all: the engine system
// that resets this field early-outs on some frames, so the garbage would
// persist.
bool SaveTransform(const float* transform, float* savedOut) {
    __try {
        CU_SEH_MEMCPY(savedOut, transform, kTransformBytes);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

// The only write into the camera, used both to install the frame's transform
// and to put the original bytes back afterwards. Split from the composition so
// the fault boundary covers exactly the game-memory access and nothing else:
// the matrices themselves are built in local buffers, where nothing can fault.
bool WriteTransform(float* transform, const float* bytes) {
    __try {
        CU_SEH_MEMCPY(transform, bytes, kTransformBytes);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

// deltaOut receives the transform from the clean view to the tracked one,
// which is what the crosshair projects through. It is only written once the
// camera has actually taken the transform, so a fault leaves whatever the
// caller seeded it with rather than offsetting the crosshair by a pose the
// view never received.
bool ComposeInto(float* transform, const camera::Pose& pose, const float* worldUp,
                 const float* saved, float* deltaOut) {
    float composed[kTransformFloats];
    float delta[kTransformFloats];
    if (pose.WorldSpaceYaw) {
        ComposeWorldYaw(pose, worldUp, saved, composed, delta);
    } else {
        ComposeCameraLocal(pose, saved, composed, delta);
    }

    if (!WriteTransform(transform, composed)) {
        return false;
    }
    std::memcpy(deltaOut, delta, kTransformBytes);
    return true;
}

// Composes the frame's pose into the camera's post-view transform and records
// the clean-to-tracked delta for the crosshair. Returns the field it wrote so
// the caller can put the original bytes back after the game has rendered, or
// null when nothing was written and there is nothing to undo.
float* ApplyPoseToCamera(unsigned char* fields, const float orientation[4], const camera::Pose& pose,
                         float* savedOut) {
    float* const postView = reinterpret_cast<float*>(fields + g_layout.PostViewTransform);
    float worldUp[3] = {};

    // The orientation is the one input world-space yaw cannot do without.
    // Skipping the frame beats yawing about an axis we do not trust. Anything
    // that fails here leaves the component untouched, so there is nothing to
    // undo.
    if (!IsWritable(postView, kTransformBytes) ||
        (pose.WorldSpaceYaw && !WorldUpInViewSpace(orientation, worldUp)) || !SaveTransform(postView, savedOut)) {
        return nullptr;
    }

    // The detour seeded the crosshair's matrix with identity, which a compose
    // that faults part way leaves in place: the camera is untracked for the
    // frame, so the crosshair goes back to screen centre.
    //
    // The return is deliberately ignored, and postView is handed back either
    // way. If the write faulted part way the restore must still run: putting
    // the saved bytes back is safe whatever happened, and skipping it is not.
    // Head rotation left composed in would be permanent, because the engine
    // system that resets this field early-outs on some frames and the next
    // frame would then compose on top of our own output.
    ComposeInto(postView, pose, worldUp, savedOut, g_aim.headMatrix);
    return postView;
}

view::LeanQuery LeanQuery() {
    if (!g_profile->collision.enabled || !lean::Available()) return {};
    return {&lean::Query, &g_leanFrame};
}

// Why the pose is held off this frame, or empty when it applies. Asked by the
// pose applier only while tracking is switched on.
std::string HeldBy(void* self) {
    if (g_profile->gates.menu && ui::MenuIsOpen()) return "a menu is open (the cursor is showing)";
    return session::HeldBy(self);
}

void __fastcall DetourCameraSetup(void* self, void* camera, float alpha) {
    // Identity unless a transform actually reaches the camera this frame. The
    // crosshair projects through this matrix, so every path that skips the
    // camera write has to leave it here: offsetting the crosshair by a pose the
    // view never received unglues it from the aim point.
    math::Identity(g_aim.headMatrix);
    g_aim.aimMetres = AimDistance(self);
    // The session gate is polled on every frame a world's camera is set up,
    // through menus and with tracking off, so that a gap in its polls means no
    // world was drawn and the next world is confirmed afresh.
    session::HeldBy(self);

    float saved[kTransformFloats];
    float* transform = nullptr;
    void* const component = CameraComponentOf(self);
    float orientation[4];
    if (component != nullptr && ReadCameraState(static_cast<const unsigned char*>(component), orientation)) {
        // The pose path wants a clean view in the shared frame only for what it
        // logs and for the camera cut it watches for; the pose itself goes on
        // as Bedrock's own post-view transform below, so a zero view does.
        uht::Vec3 location{};
        uht::Rot rotation{};
        g_applier->Compute(reinterpret_cast<std::uintptr_t>(self), location, rotation, g_aim.fovRadians * kRadToDeg,
                           [self] { return HeldBy(self); }, LeanQuery());
        pose::HeadPose head;
        if (g_applier->Last(head)) {
            camera::Pose pose;
            // Bedrock's post-view transform turns pitch and roll the other way
            // from the tracker's convention (the fleet Bedrock mod's
            // axis_signs.h, settled in game).
            BuildPose(head.yaw, -head.pitch, -head.roll, cameraunlock::math::Vec3(head.x, head.y, head.z),
                      view::WorldSpaceYaw(), pose);
            transform = ApplyPoseToCamera(static_cast<unsigned char*>(component), orientation, pose, saved);
            bedrock::head::Turn(self, head.yaw);
        }
    }

    g_originalCameraSetup(self, camera, alpha);

    // A camera system rewrites this field on some frames and skips it on
    // others, so the value found is always put back rather than accumulated.
    // The result is deliberately ignored: there is nothing left to do about a
    // restore that faults, and not attempting it is the worse answer.
    if (transform != nullptr) {
        WriteTransform(transform, saved);
    }
}

}  // namespace

void Install(const discovery::ResolvedCode& code, const discovery::ResolvedLayout& layout,
             view::PoseApplier& applier, const profile::Profile& gameProfile) {
    g_applier = &applier;
    g_profile = &gameProfile;
    g_layout = layout;
    g_noHitMetres = static_cast<float>(gameProfile.reticle.distanceCm / 100.0);

    const auto base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    g_getCameraComponent = reinterpret_cast<GetCameraComponentFn>(base + code.GetRenderCameraComponent);

    // Through HookManager, so a FATAL after this disables these hooks (BackendFatal).
    cameraunlock::hooks::InitializeHooksOrThrow();
    if (gameProfile.reticle.enabled) uht::hold::Require("crosshair");
    cameraunlock::hooks::InstallHookOrThrow(base + code.CameraSetup, &DetourCameraSetup, &g_originalCameraSetup, "setupCamera");
    cameraunlock::logging::Line("hook: setupCamera at RVA 0x%X", code.CameraSetup);

    if (gameProfile.reticle.enabled) {
        crosshair::Install(base, code, g_aim);
    } else {
        cameraunlock::logging::Line("reticle: the profile leaves the crosshair at the centre");
        feature::Off("crosshair", "the profile leaves the crosshair at the centre");
    }
}

}  // namespace uht::bedrock::camera
