// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <Windows.h>
#include <intrin.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/math/angle_utils.h>

#include "cockpit.h"
#include "crosshair_offset.h"
#include "eyes.h"
#include "session.h"
#include "steady_clock.h"
#include "view_setup.h"
#include "vr/vr_glass.h"

namespace uht::respawn::view {
namespace {

namespace log = cameraunlock::logging;

using BuildFn = std::uintptr_t(__fastcall*)(std::uint8_t*, std::uint8_t*);
using SubmitFn = std::uintptr_t(__fastcall*)(void*, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using FillFn = std::uintptr_t(__fastcall*)(std::uint8_t*, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using WorldToScreenFn = int(__fastcall*)(int*, int*, const float*, int, int, int, int);
using TraceFn = void(__fastcall*)(const float*, const float*, const float*, const float*, std::uint32_t, void*);

struct State {
    Setup setup;
    profile::Profile profile;
    std::optional<uht::view::PoseApplier> applier;
    std::optional<SessionGate> gate;
    std::optional<CockpitPlacement> cockpit;
    DWORD thread = 0;
    bool loggedOtherThread = false;
    bool loggedNoFov = false;
    int untilModuleCheck = 0;
    // GetLevelName's text as last read, and the level it names, so a frame on
    // the same level makes no new string.
    std::string rawLevel;
    std::string level;
    std::optional<std::string> loggedHeld;
    // The player the crosshair was last drawn for, and the level it was drawn
    // on. Taken by the next main view, so a reload that keeps the level's name
    // never hands the sights a player from before it.
    void* player = nullptr;
    std::uint64_t playerLevel = 0;
    bool loggedAiming = false;
    bool loggedCrosshair = false;
    std::string_view saidCockpit;
    // The main view BuildRenderView last built, while it was posed.
    std::optional<FramePose> frame;
    // How far along the clean aim the crosshair goes for that view, in inches,
    // taken once a view.
    std::optional<double> reach;
    // The traced distance, smoothed, and when the last trace ran.
    std::optional<double> smoothedReach;
    double tracedAtMs = -1e9;
    bool loggedReach = false;
    vr::Zoom zoom;
    bool magnified = false;
    // What the updater last built the main view from and into.
    std::uint8_t* mainSetup = nullptr;
    std::uint8_t* mainView = nullptr;
};
State g;
BuildFn g_build = nullptr;
SubmitFn g_submit = nullptr;
FillFn g_fill = nullptr;
WorldToScreenFn g_worldToScreen = nullptr;

// The posed main view for WorldToScreen, which the HUD's scripts may call off
// the render thread.
std::mutex g_markerLock;
std::optional<FramePose> g_marker;
double g_markerAtMs = 0;
// A main view not built for this long (a load, a level change) leaves the
// last pose unpublished rather than carried onto the screens after it.
constexpr double kMarkerFreshMs = 250;
std::atomic<bool> g_loggedMarker{false};

constexpr int kModuleCheckFrames = 300;
// 200 m: past it a lean's parallax is under a pixel.
constexpr double kTraceReachInches = 7874.0;
// A hit nearer than this is the player's own weapon or a surface the eye is in.
constexpr double kNearestHitInches = 8.0;
constexpr double kTraceIntervalMs = 66.0;
constexpr double kReachSmoothingMs = 120.0;

bool Readable(const void* at, std::size_t size) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(at, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    const auto end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return reinterpret_cast<std::uintptr_t>(at) + size <= end;
}

Vec3 ReadVec(const std::uint8_t* at) {
    float f[3];
    std::memcpy(f, at, sizeof(f));
    return {f[0], f[1], f[2]};
}

Rot ReadRot(const std::uint8_t* at) {
    float f[3];
    std::memcpy(f, at, sizeof(f));
    return {f[0], f[1], f[2]};
}

void Write(std::uint8_t* at, double a, double b, double c) {
    const float f[3] = {static_cast<float>(a), static_cast<float>(b), static_cast<float>(c)};
    std::memcpy(at, f, sizeof(f));
}

bool Same(const Vec3& a, const Vec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
bool Same(const Rot& a, const Rot& b) { return a.pitch == b.pitch && a.yaw == b.yaw && a.roll == b.roll; }

// Latches the gate once a module the profile refuses has loaded, looked for
// every kModuleCheckFrames frames.
void CheckRefusedModules() {
    if (--g.untilModuleCheck > 0) return;
    g.untilModuleCheck = kModuleCheckFrames;
    for (const std::string& m : g.profile.refuseModules)
        if (GetModuleHandleA(m.c_str())) g.gate->Latch(m + " is loaded, so the pose stays off until the game restarts");
}

const std::string& Held() {
    CheckRefusedModules();
    const char* raw = g.setup.getLevelName(g.setup.engineClient);
    if (!raw) raw = "";
    if (g.rawLevel != raw) {
        g.rawLevel = raw;
        g.level = LevelOf(raw);
    }
    const std::string& held = g.gate->Held(g.level, NowMs(), [] { return g.setup.isPaused(g.setup.engineClient); });
    if (held != g.loggedHeld) {
        g.loggedHeld = held;
        if (held.empty()) log::Line("session: tracking the level %s", g.level.c_str());
        else log::Line("session: held: %s", held.c_str());
    }
    return held;
}

bool Aiming() {
    void* const player = std::exchange(g.player, nullptr);
    if (!player || g.playerLevel != g.gate->LevelSerial()) return false;
    const auto* flag = static_cast<const std::uint8_t*>(player) + *g.setup.aimingField;
    if (!Readable(flag, 1)) return false;
    const bool up = *flag != 0;
    if (up && !g.loggedAiming) {
        g.loggedAiming = true;
        log::Line("ads: the sights are up (the player's byte at +0x%X)", *g.setup.aimingField);
    }
    return up;
}

// The pose is applied on the thread that built the first main view only.
bool OnRenderThread() {
    const DWORD self = GetCurrentThreadId();
    if (!g.thread) g.thread = self;
    if (g.thread == self) return true;
    if (!g.loggedOtherThread) {
        g.loggedOtherThread = true;
        log::Line("view: the main view was built on thread %lu after thread %lu; that view is drawn clean", self, g.thread);
    }
    return false;
}

// The setup's horizontal FOV in degrees, or nothing when its tan(fov/2) does
// not read as one.
std::optional<double> FovOf(const std::uint8_t* setup) {
    float tan = 0;
    std::memcpy(&tan, setup + g.setup.render.tanFov, sizeof(tan));
    if (std::isfinite(tan) && tan > 0) return 2.0 * std::atan(tan) / cameraunlock::math::kDegToRad;
    if (!g.loggedNoFov) {
        g.loggedNoFov = true;
        log::Line("view: the main view's tan(fov/2) at +0x%X reads %g, so that view is drawn clean", g.setup.render.tanFov, tan);
    }
    return std::nullopt;
}

// Writes the head pose into the main view's setup, and leaves it in g.frame; with no pose there is none.
void Apply(std::uint8_t* setup) {
    const RenderFound& r = g.setup.render;
    const Vec3 cleanOrigin = ReadVec(setup + r.origin);
    const Rot cleanAngles = ReadRot(setup + r.angles);
    g.frame.reset();
    g.reach.reset();
    const std::optional<double> fov = FovOf(setup);
    if (!fov) return;

    const Vec3 cleanLocation = source::ToNeutral(cleanOrigin);
    const Rot cleanRotation = source::ToNeutral(cleanAngles);
    Vec3 location = cleanLocation;
    Rot rotation = cleanRotation;
    // Asked before the sights, so a new level is seen before the player read
    // off the last one is.
    const std::string& held = Held();
    std::function<bool()> aiming;
    if (g.setup.aimingField && g.setup.crosshair) aiming = &Aiming;
    g.applier->Compute(reinterpret_cast<std::uintptr_t>(setup), location, rotation, *fov, [&held] { return held; }, {}, aiming);
    // Decided in the neutral frame: the trip to inches and back is not exact,
    // and an unposed frame writes nothing to the game.
    if (Same(location, cleanLocation) && Same(rotation, cleanRotation)) return;
    const Vec3 posedOrigin = source::ToSource(location);
    const Rot posedAngles = source::ToSource(rotation);
    g.frame = FramePose{cleanOrigin, posedOrigin, cleanAngles, posedAngles, *fov};
    Write(setup + r.origin, posedOrigin.x, posedOrigin.y, posedOrigin.z);
    Write(setup + r.angles, posedAngles.pitch, posedAngles.yaw, posedAngles.roll);
}

// A view other than the frame's main one, drawn clean, its cockpit too.
std::uintptr_t BuildOther(std::uint8_t* setup, std::uint8_t* out) {
    const bool unturned = g.cockpit && g.thread == GetCurrentThreadId() && g.cockpit->Unturn(setup);
    const std::uintptr_t result = g_build(setup, out);
    if (unturned) g.cockpit->Return(setup);
    return result;
}

void PutFloat(std::uint8_t* setup, std::uint32_t at, double value) {
    const float f = static_cast<float>(value);
    std::memcpy(setup + at, &f, sizeof f);
}

void PutPass(std::uint8_t* setup, const eyes::Pass& pass) {
    const RenderFound& r = g.setup.render;
    Write(setup + r.origin, pass.origin.x, pass.origin.y, pass.origin.z);
    Write(setup + r.angles, pass.angles.pitch, pass.angles.yaw, pass.angles.roll);
    if (!pass.lens) return;
    // The gun and the cockpit have lenses of their own, which on a screen may show them as if from nearer.
    PutFloat(setup, r.tanFov, pass.lens->across);
    for (const std::uint32_t at : g.setup.eyes->ownLenses) PutFloat(setup, at, pass.lens->across);
    PutFloat(setup, g.setup.eyes->shape, pass.lens->up / pass.lens->across);
}

// What the game has in its setup where a pass is put, given back after.
class Borrowed {
public:
    explicit Borrowed(std::uint8_t* setup) : setup_(setup) {
        const RenderFound& r = g.setup.render;
        Keep(r.origin, 12), Keep(r.angles, 12), Keep(r.tanFov, 4);
        if (!g.setup.eyes) return;
        for (const std::uint32_t at : g.setup.eyes->ownLenses) Keep(at, 4);
        Keep(g.setup.eyes->shape, 4);
    }
    ~Borrowed() {
        for (std::size_t i = 0; i < count_; ++i) std::memcpy(setup_ + was_[i].at, was_[i].bytes, was_[i].size);
    }
    Borrowed(const Borrowed&) = delete;
    Borrowed& operator=(const Borrowed&) = delete;

private:
    struct Was {
        std::uint32_t at;
        std::size_t size;
        std::uint8_t bytes[12];
    };
    void Keep(std::uint32_t at, std::size_t size) {
        Was& w = was_[count_++];
        w.at = at, w.size = size;
        std::memcpy(w.bytes, setup_ + at, size);
    }
    std::uint8_t* const setup_;
    std::array<Was, 6> was_;
    std::size_t count_ = 0;
};

double AimReach(const FramePose& f);

// Whether the player last drawn for can aim. One who is not known can.
bool Aims() {
    if (!g.player || g.playerLevel != g.gate->LevelSerial() || !g.setup.weaponDisabledField) return true;
    const auto* const player = static_cast<const std::uint8_t*>(g.player);
    const std::uint8_t* const disabled = player + *g.setup.weaponDisabledField;
    const std::uint8_t* const mode = player + *g.setup.observerModeField;
    if (!Readable(disabled, 1) || !Readable(mode, sizeof(int))) return true;
    int observer = 0;
    std::memcpy(&observer, mode, sizeof(observer));
    return eyes::AimsAtAll(*disabled != 0, observer);
}

// How much the game magnifies what the player looks at through a scope, or 1.
double Magnifies(double fovDeg) {
    if (g.profile.vr.glass.empty() || !g.setup.aimingField || !g.setup.crosshair) return 1;
    const bool aiming = Aiming();
    const double times = g.zoom.Update(fovDeg, aiming, aiming, NowMs(), 0, g.profile.vr.glassLeast, g.profile.vr.glassFrom);
    if (std::exchange(g.magnified, times > 1) != (times > 1)) {
        if (times > 1) log::Line("vr: the player looks through a scope: the game's view is %.1f degrees, and %.1f without the zoom", fovDeg, g.zoom.Unzoomed());
        else log::Line("vr: the scope is down");
    }
    return times;
}

void SayCockpit(const char* with) {
    if (!g.cockpit || g.saidCockpit == with) return;
    g.saidCockpit = with;
    log::Line("cockpit: the Titan cockpit's placement is turned with %s from here", with);
}

// The main view before it is built: the head's pose, the Titan cockpit turned to match, and with 3D or VR on what the first picture of the frame is drawn from.
std::optional<eyes::Pass> Prepare(std::uint8_t* setup) {
    const RenderFound& r = g.setup.render;
    const Vec3 origin = ReadVec(setup + r.origin);
    const Rot angles = ReadRot(setup + r.angles);
    const bool plays = Held().empty();
    const std::optional<double> fov = FovOf(setup);
    const eyes::How how = eyes::Begin(g.gate->Tracks() && fov, plays);
    const auto aim = [&](const FramePose& frame) {
        if (!g.reach) g.reach = plays ? AimReach(frame) : g.profile.reticle.distanceCm / source::kInchToCm;
        return eyes::Aim{*g.reach, 1, g.profile.vr.glassCross};
    };
    if (how == eyes::How::Inside) {
        g.frame.reset();
        g.reach.reset();
        eyes::Aim at = aim({origin, origin, angles, angles, *fov});
        at.mark = Aims();
        at.times = Magnifies(*fov);
        g.player = nullptr;
        if (const auto inside = eyes::BeginInside(origin, angles, at)) {
            if (g.cockpit) g.cockpit->PlaceInside(setup, origin, angles, inside->head);
            SayCockpit("the headset");
            return inside->pass;
        }
    }
    Apply(setup);
    if (g.cockpit) g.cockpit->Place(setup, g.frame);
    if (g.frame) SayCockpit("the head");
    if (how != eyes::How::Deep) return std::nullopt;
    const FramePose frame = g.frame.value_or(FramePose{origin, origin, angles, angles, *fov});
    return eyes::BeginDeep(frame, aim(frame));
}

std::uintptr_t __fastcall BuildDetour(std::uint8_t* setup, std::uint8_t* out) {
    if (reinterpret_cast<Va>(_ReturnAddress()) != g.setup.render.mainBuildReturn) return BuildOther(setup, out);
    if (!OnRenderThread()) return g_build(setup, out);
    const Borrowed borrowed(setup);
    g.mainSetup = setup;
    g.mainView = out;
    const std::optional<eyes::Pass> pass = Prepare(setup);
    {
        const std::lock_guard<std::mutex> lock(g_markerLock);
        g_marker = g.frame;
        g_markerAtMs = NowMs();
    }
    if (pass) PutPass(setup, *pass);
    return g_build(setup, out);
}

std::uintptr_t __fastcall SubmitDetour(void* player, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) {
    g.player = player;  // the aim is traced for them where no crosshair is drawn too
    g.playerLevel = g.gate->LevelSerial();
    if (eyes::WithoutCrosshair()) return 0;
    return g_submit(player, a, b, c);
}

// A ray, not a box: a hull stops short of the point the crosshair marks by its
// size and catches edges beside the aim.
constexpr float kRay[3] = {0, 0, 0};

// The distance in inches from the clean eye to what the clean aim hits, or
// nothing when it hits nothing in reach. The trace takes nothing of the
// game's but the wrapper discovery read, so it is called as the game's own
// callers make it.
std::optional<double> TraceOnce(const FramePose& f) {
    const Vec3 forward = source::Forward(f.cleanAngles);
    const float start[3] = {static_cast<float>(f.cleanOrigin.x), static_cast<float>(f.cleanOrigin.y), static_cast<float>(f.cleanOrigin.z)};
    const float end[3] = {static_cast<float>(f.cleanOrigin.x + forward.x * kTraceReachInches),
                          static_cast<float>(f.cleanOrigin.y + forward.y * kTraceReachInches),
                          static_cast<float>(f.cleanOrigin.z + forward.z * kTraceReachInches)};
    // Larger than the trace_t TraceLine keeps on its stack, and aligned as its vectors are.
    alignas(16) std::uint8_t trace[0x200] = {};
    reinterpret_cast<TraceFn>(g.setup.aimTrace->wrapper)(start, end, kRay, kRay, g.setup.aimTrace->mask, trace);
    float fraction = 1, hit[3] = {};
    std::memcpy(&fraction, trace + g.setup.aimTrace->fraction, sizeof(fraction));
    std::memcpy(hit, trace + g.setup.aimTrace->endpos, sizeof(hit));
    if (!std::isfinite(fraction) || fraction >= 1) return std::nullopt;
    const double dx = hit[0] - start[0], dy = hit[1] - start[1], dz = hit[2] - start[2];
    const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(d) || d <= kNearestHitInches) return std::nullopt;
    if (!g.loggedReach) {
        g.loggedReach = true;
        log::Line("crosshair: the first traced aim point is %.1f m out (fraction %.3f)", d * source::kInchToCm / 100.0, fraction);
    }
    return d;
}

// How far along the clean aim the crosshair goes, in inches: what it hits,
// traced at 15 Hz and smoothed so the crosshair rides over the jump where the
// aim crosses an edge (titanfall-2-headtracking src/aim_trace.cpp), or the
// trace's reach when it hits nothing (a point that far has no parallax to speak
// of). Without the trace, the profile's reticle distance.
double AimReach(const FramePose& f) {
    if (!g.setup.aimTrace) return g.profile.reticle.distanceCm / source::kInchToCm;
    const double now = NowMs();
    if (now - g.tracedAtMs >= kTraceIntervalMs) {
        const double since = now - g.tracedAtMs;
        g.tracedAtMs = now;
        const std::optional<double> d = TraceOnce(f);
        // Measured from the last trace, not the last frame: the smoothing steps only when a distance arrives.
        if (!d) g.smoothedReach.reset();
        else if (!g.smoothedReach) g.smoothedReach = d;
        else *g.smoothedReach += (*d - *g.smoothedReach) * (1 - std::exp(-since / kReachSmoothingMs));
    }
    return g.smoothedReach.value_or(kTraceReachInches);
}

// The block is the whole crosshair's: every element's instance holds the same
// one, so each fill writes the same offset.
std::uintptr_t __fastcall FillDetour(std::uint8_t* instance, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    const std::uintptr_t result = g_fill(instance, a, b, c, d);
    if (!g.frame || !instance) return result;
    const CrosshairFound& x = *g.setup.crosshair;
    float* block = nullptr;
    std::memcpy(&block, instance + x.transform, sizeof(block));
    if (!block) return result;
    float size[2];
    std::memcpy(size, instance + x.size, sizeof(size));
    if (!(size[0] > 0) || !(size[1] > 0)) return result;
    if (!g.reach) g.reach = AimReach(*g.frame);
    const std::array<float, 2> origin = CrosshairOffset(*g.frame, *g.reach * source::kInchToCm, size[0], size[1]);
    std::memcpy(block + x.blockOrigin / sizeof(float), origin.data(), sizeof(origin));
    if (!g.loggedCrosshair) {
        g.loggedCrosshair = true;
        log::Line("crosshair: moved %.1f, %.1f pixels off the centre of a %.0fx%.0f frame onto the clean aim", origin[0], origin[1], size[0],
                  size[1]);
    }
    return result;
}

// Moves the world point so the game's projection, made from the clean view,
// lands where the posed view drew it (titanfall-2-headtracking
// src/world_marker_hook.cpp).
int __fastcall WorldToScreenDetour(int* x, int* y, const float* world, int width, int height, int offsetX, int offsetY) {
    if (const std::optional<eyes::OnScreen> at = world ? eyes::OnPanel({world[0], world[1], world[2]}) : std::nullopt) {
        *x = offsetX + static_cast<int>(at->x * width);
        *y = offsetY + static_cast<int>(at->y * height);
        return at->behind;
    }
    std::optional<FramePose> f;
    {
        const std::lock_guard<std::mutex> lock(g_markerLock);
        if (NowMs() - g_markerAtMs < kMarkerFreshMs) f = g_marker;
    }
    if (!f || !world) return g_worldToScreen(x, y, world, width, height, offsetX, offsetY);
    Vec3 point{world[0], world[1], world[2]};
    Rot unused{};
    source::CarryPose(f->posedOrigin, f->posedAngles, f->cleanOrigin, f->cleanAngles, point, unused);
    const float moved[3] = {static_cast<float>(point.x), static_cast<float>(point.y), static_cast<float>(point.z)};
    if (!g_loggedMarker.exchange(true)) {
        log::Line("markers: the first world point placed on the HUD with the head posed was moved %.1f, %.1f, %.1f inches into the clean view",
                  moved[0] - world[0], moved[1] - world[1], moved[2] - world[2]);
    }
    return g_worldToScreen(x, y, moved, width, height, offsetX, offsetY);
}

}  // namespace

void BuildAgain(const eyes::Pass& pass) {
    const Borrowed borrowed(g.mainSetup);
    PutPass(g.mainSetup, pass);
    g_build(g.mainSetup, g.mainView);
}

void Install(const Setup& setup, const profile::Profile& profile, uht::view::Session& session) {
    g.setup = setup;
    g.profile = profile;
    g.gate.emplace(profile.session);
    if (setup.cockpit) g.cockpit.emplace(*setup.cockpit);
    g.applier.emplace(session);
    g.applier->SetZoomCompensation(profile.zoom.enabled);
    g.applier->SetHorizonLean(profile.position.horizon);
    if (profile.forwardStopM > 0) g.applier->SetForwardStop(static_cast<float>(profile.forwardStopM));

    cameraunlock::hooks::InitializeHooksOrThrow();
    if (setup.crosshair) {
        cameraunlock::hooks::InstallHookOrThrow(setup.crosshair->submitter, &SubmitDetour, &g_submit, "the crosshair submitter");
        cameraunlock::hooks::InstallHookOrThrow(setup.crosshair->filler, &FillDetour, &g_fill, "the crosshair filler");
    }
    if (setup.worldToScreen) cameraunlock::hooks::InstallHookOrThrow(setup.worldToScreen->function, &WorldToScreenDetour, &g_worldToScreen, "WorldToScreen");
    cameraunlock::hooks::InstallHookOrThrow(setup.render.buildRenderView, &BuildDetour, &g_build, "BuildRenderView");
}

}  // namespace uht::respawn::view
