// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "pose_applier.h"
#include "steady_clock.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string_view>

#include <cameraunlock/camera/zoom_compensation.h>
#include <cameraunlock/effects/head_follow_light.h>
#include <cameraunlock/logging/file_log.h>

namespace uht::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace ads = ::cameraunlock::ads;

std::atomic<bool> g_enabled{true};
// Set once anti-cheat is found running in a game the backend runs in under its
// profile's start without anti-cheat (anticheat_guard.h); never cleared.
std::atomic<bool> g_stoppedForAntiCheat{false};
std::atomic<bool> g_worldSpaceYaw{true};
std::atomic<bool> g_yawPinned{false};
std::atomic<ads::AimMode> g_aimMode{ads::AimMode::SightsLocked};
std::atomic<bool> g_collision{true};
std::atomic<float> g_releaseSmoothing{0.9f};
std::atomic<int> g_freshnessMs{500};
std::atomic<float> g_lightMultiplier{cameraunlock::effects::kDefaultLightMultiplier};

double MsBetween(std::int64_t fromUs, std::int64_t toUs) { return static_cast<double>(toUs - fromUs) / 1000.0; }

constexpr double kRadPerDeg = 3.14159265358979323846 / 180.0;

Vec3 Forward(const Rot& r) {
    const double cosPitch = std::cos(r.pitch * kRadPerDeg);
    return {cosPitch * std::cos(r.yaw * kRadPerDeg), cosPitch * std::sin(r.yaw * kRadPerDeg), std::sin(r.pitch * kRadPerDeg)};
}

// How far the view's forward direction turned between two frames, in degrees.
// Through the forward vectors, so a wrap at 180 or 360 and a yaw swinging near
// straight up or down read as the small turns they are.
double TurnDeg(const Vec3& f, const Vec3& g) {
    return std::acos(std::clamp(f.x * g.x + f.y * g.y + f.z * g.z, -1.0, 1.0)) / kRadPerDeg;
}

bool Same(const Vec3& a, const Vec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
bool Same(const Rot& a, const Rot& b) {
    return a.pitch == b.pitch && a.yaw == b.yaw && a.roll == b.roll;
}

// The applied pose is logged again once it has moved this far from the one last logged and
// then stayed within that of where it stopped for kLogSettledMs: a head held still is logged,
// a head that keeps moving is not logged every half second for the whole session. A release
// build logs it at most once a minute.
constexpr float kLogTurnDeg = 2.0f;
constexpr float kLogLeanM = 0.02f;
constexpr double kLogSettledMs = 500.0;
#ifdef UHT_DEV_INPUT
constexpr double kPoseLogGapMs = 0.0;
constexpr double kContactFlickerLogMs = 5000.0;
#else
constexpr double kPoseLogGapMs = 60000.0;
constexpr double kContactFlickerLogMs = 60000.0;
#endif
// A gap this long between two wall checks restarts the wait before a contact change is logged.
constexpr double kWallsGapMs = 250.0;

bool Moved(const pose::HeadPose& head, const pose::HeadPose& logged) {
    return std::fabs(head.yaw - logged.yaw) > kLogTurnDeg || std::fabs(head.pitch - logged.pitch) > kLogTurnDeg ||
           std::fabs(head.roll - logged.roll) > kLogTurnDeg || std::fabs(head.x - logged.x) > kLogLeanM ||
           std::fabs(head.y - logged.y) > kLogLeanM || std::fabs(head.z - logged.z) > kLogLeanM;
}

enum class Tracker { Read, NoData, Silent, NotFinite };

// The tracker's pose for this frame into `head`, or why there is none to apply.
Tracker ReadTracker(Session& session, float dt, std::int64_t now, int freshMs, pose::HeadPose& head) {
    session.TakeRequest();
    if (!session.Update(dt) || !session.GetRotation(head.yaw, head.pitch, head.roll)) return Tracker::NoData;
    if (session.MsSinceLastPacket(now) > freshMs) return Tracker::Silent;
    session.GetPositionOffset(head.x, head.y, head.z);
    if (!pose::Finite(head)) return Tracker::NotFinite;
    return Tracker::Read;
}

}  // namespace

std::int64_t SteadyNowUs() { return NowUs(); }

bool TrackingEnabled() { return g_enabled.load() && !g_stoppedForAntiCheat.load(); }
void SetTrackingEnabled(bool enabled) { g_enabled.store(enabled); }
void StopForAntiCheat() { g_stoppedForAntiCheat.store(true); }
bool StoppedForAntiCheat() { return g_stoppedForAntiCheat.load(); }
bool WorldSpaceYaw() { return g_worldSpaceYaw.load(); }
void SetWorldSpaceYaw(bool worldSpaceYaw) { g_worldSpaceYaw.store(worldSpaceYaw); }
void PinWorldSpaceYaw(bool worldSpaceYaw) {
    g_worldSpaceYaw.store(worldSpaceYaw);
    g_yawPinned.store(true);
}
bool WorldSpaceYawPinned() { return g_yawPinned.load(); }
ads::AimMode AimMode() { return g_aimMode.load(); }
void SetAimMode(ads::AimMode mode) { g_aimMode.store(mode); }
void SetCollision(bool enabled, float releaseSmoothing) {
    g_collision.store(enabled);
    g_releaseSmoothing.store(releaseSmoothing);
}
void SetDataFreshnessMs(int ms) { g_freshnessMs.store(ms); }
bool CollisionEnabled() { return g_collision.load(); }
float CollisionReleaseSmoothing() { return g_releaseSmoothing.load(); }
int DataFreshnessMs() { return g_freshnessMs.load(); }
void SetLightMultiplier(float multiplier) { g_lightMultiplier.store(multiplier); }
float LightMultiplier() { return g_lightMultiplier.load(); }

double Session::MsSinceLastPacket(std::int64_t nowUs) const {
    const std::int64_t last = receiver_->GetLastReceiveTimestamp();
    if (last == 0) return std::numeric_limits<double>::infinity();
    return MsBetween(last, nowUs);
}

void Session::Request(const SessionTuning& tuning) {
    AcquireSRWLockExclusive(&requestLock_);
    request_ = tuning;
    ReleaseSRWLockExclusive(&requestLock_);
}

void Session::TakeRequest() {
    AcquireSRWLockExclusive(&requestLock_);
    const std::optional<SessionTuning> r = request_;
    request_.reset();
    ReleaseSRWLockExclusive(&requestLock_);
    if (!r) return;
    SetLocalSmoothing(0.0f);
    SetRemoteSmoothing(0.0f);
    SetAccelaAmount(r->accelaAmount);
    SetAccela(r->accela);
    cameraunlock::PositionSettings next = GetPositionSettings();
    next.local_smoothing = 0.0f;
    next.remote_smoothing = 0.0f;
    next.limit_x = r->position.limit_x;
    next.limit_y = r->position.limit_y;
    next.limit_y_down = r->position.limit_y_down;
    next.limit_z = r->position.limit_z;
    next.limit_z_back = r->position.limit_z_back;
    SetPositionSettings(next);
}

bool PoseApplier::Replay(std::uintptr_t key, bool sameFrame, Vec3& location, Rot& rotation) const {
    if (!sameFrame || !valid_ || key_ != key || !Same(cleanLocation_, location) || !Same(cleanRotation_, rotation))
        return false;
    location = outLocation_;
    rotation = outRotation_;
    return true;
}

Rot PoseApplier::LeanFrame(const Rot& clean) const {
    if (!turnOnAxes_ || !horizonLean_) return clean;
    return {0, pose::HorizonYaw(clean), 0};
}

double PoseApplier::MsSinceComputed() const {
    return computedAt_ ? MsBetween(computedAt_, nowUs_()) : std::numeric_limits<double>::infinity();
}

void PoseApplier::ApplyLast(Vec3& location, Rot& rotation) const {
    AcquireSRWLockShared(&lastLock_);
    const bool applies = lastApplies_;
    const pose::HeadPose head = last_;
    const bool worldSpaceYaw = lastWorldSpaceYaw_;
    ReleaseSRWLockShared(&lastLock_);
    if (!applies) return;
    const Rot clean = rotation;
    rotation = turnOnAxes_ ? pose::ApplyRotationOnAxes(clean, head, worldSpaceYaw) : pose::ApplyRotation(clean, head, worldSpaceYaw);
    const Vec3 offset = pose::PositionOffset(LeanFrame(clean), head, horizonLean_);
    location = {location.x + offset.x, location.y + offset.y, location.z + offset.z};
}

void PoseApplier::ApplyLast(Vec3& location, Rot& rotation, const LeanQuery& lean) {
    AcquireSRWLockShared(&lastLock_);
    const bool applies = lastApplies_;
    const pose::HeadPose head = last_;
    const bool worldSpaceYaw = lastWorldSpaceYaw_;
    const Vec3 rig = rigOffset_;
    ReleaseSRWLockShared(&lastLock_);
    if (!applies) return;
    const Rot clean = rotation;
    rotation = turnOnAxes_ ? pose::ApplyRotationOnAxes(clean, head, worldSpaceYaw) : pose::ApplyRotation(clean, head, worldSpaceYaw);
    Vec3 offset = pose::PositionOffset(LeanFrame(clean), head, horizonLean_);
    if (lean.query && g_collision.load(std::memory_order_relaxed)) {
        // One cast, outside the clamp: its release ease and contact report stay Compute's.
        const Vec3 from{location.x - rig.x, location.y - rig.y, location.z - rig.z};
        const Vec3 whole{offset.x + rig.x, offset.y + rig.y, offset.z + rig.z};
        const double wanted = std::sqrt(whole.x * whole.x + whole.y * whole.y + whole.z * whole.z);
        if (wanted > 0) {
            const cameraunlock::math::Vec3 direction{static_cast<float>(whole.x / wanted), static_cast<float>(whole.y / wanted),
                                                     static_cast<float>(whole.z / wanted)};
            const float skin = clamp_.Settings().skin;
            const cameraunlock::camera::LeanObstruction hit =
                lean.query(lean.context, {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)}, direction,
                           static_cast<float>(wanted) + skin);
            const double room = hit.queried && hit.blocked ? std::max(0.0, double(hit.distance) - skin) : wanted;
            // The eye goes to where the cast stops, the rig's share included.
            if (room < wanted)
                offset = {direction.x * room - rig.x, direction.y * room - rig.y, direction.z * room - rig.z};
        }
    }
    location = {location.x + offset.x, location.y + offset.y, location.z + offset.z};
}

void PoseApplier::NoPose() {
    AcquireSRWLockExclusive(&lastLock_);
    lastApplies_ = false;
    rigOffset_ = {};
    markerOpacity_ = 0;
    ReleaseSRWLockExclusive(&lastLock_);
}

void PoseApplier::Stand(const pose::HeadPose& head, const std::string& why) {
    NoteHeld(why);
    valid_ = false;
    computedAt_ = nowUs_();
    poseSince_ = heldSince_ = 0;
    clamp_.Reset();
    AcquireSRWLockExclusive(&lastLock_);
    lastApplies_ = true;
    last_ = head;
    lastWorldSpaceYaw_ = true;
    rigOffset_ = {};
    markerOpacity_ = 0;
    sightsUp_ = 0;
    ReleaseSRWLockExclusive(&lastLock_);
}

Vec3 PoseApplier::RigOffset() const {
    AcquireSRWLockShared(&lastLock_);
    const Vec3 out = rigOffset_;
    ReleaseSRWLockShared(&lastLock_);
    return out;
}

bool PoseApplier::Last(pose::HeadPose& out) const {
    AcquireSRWLockShared(&lastLock_);
    const bool applies = lastApplies_;
    out = last_;
    ReleaseSRWLockShared(&lastLock_);
    return applies;
}

float PoseApplier::MarkerOpacity() const {
    AcquireSRWLockShared(&lastLock_);
    const float out = markerOpacity_;
    ReleaseSRWLockShared(&lastLock_);
    return out;
}

float PoseApplier::SightsUp() const {
    AcquireSRWLockShared(&lastLock_);
    const float out = sightsUp_;
    ReleaseSRWLockShared(&lastLock_);
    return out;
}

void PoseApplier::SetStockSights(std::string_view why) {
    if (why == stockWhy_) return;
    if (!why.empty())
        log::Line("%sads: stock sights while %.*s, whatever the aim mode: the turn and the lean ease out", label_.c_str(),
                  static_cast<int>(why.size()), why.data());
    else log::Line("%sads: stock sights over, back to the player's %s", label_.c_str(), ads::AimModeLabel(g_aimMode.load()));
    stockWhy_ = why;
}

ads::AimMode PoseApplier::Mode() const {
    return stockWhy_.empty() ? g_aimMode.load(std::memory_order_relaxed) : ads::AimMode::StockSights;
}

void PoseApplier::NoteHeld(const std::string& held) {
    if (held == lastHeld_) return;
    lastHeld_ = held;
    if (!held.empty()) log::Line("%sview: clean view, %s", label_.c_str(), held.c_str());
    else log::Line("%sview: head pose applied", label_.c_str());
}

void PoseApplier::NoteCut(const Vec3& location, const Rot& rotation, double fovDeg, double gapS, std::int64_t now,
                          bool gateHeld) {
    // A camera cut (a teleport, a level change, a long hitch) carries the last
    // room's walls into the next unless the clamp forgets them.
    const double jx = location.x - lastEye_.x, jy = location.y - lastEye_.y, jz = location.z - lastEye_.z;
    const double jump2 = jx * jx + jy * jy + jz * jz;
    if (gapS > kCutGapSeconds || jump2 > kCutCm * kCutCm) clamp_.Reset();
    lastEye_ = location;
    // A new shot, for a gate closing on it. The eye's jump is a shot's, not a car's
    // at speed (100 cm a frame is 200 km/h at 60 fps).
    const bool jumped = gapS > kCutGapSeconds || jump2 > kShotCm * kShotCm;
    const Vec3 forward = Forward(rotation);
    const bool turned = TurnDeg(forward, lastForward_) > kCutDeg;
    const bool zoomed = fovDeg > 0 && lastFov_ > 0 && std::abs(fovDeg - lastFov_) > kCutFovDeg;
    if (jumped || turned || zoomed) cutAt_ = now;
    if (gateHeld && !gateWasHeld_) gateAt_ = now;
    gateWasHeld_ = gateHeld;
    lastForward_ = forward;
    lastFov_ = fovDeg;
}

void PoseApplier::ShapeForSights(bool up, std::int64_t now, pose::HeadPose& head, pose::HeadPose& rigHead, float& marker,
                                 float& sights) {
    // After ready-or-not-headtracking src/pose_shaping.h AimPose::Shape.
    const ads::AimMode mode = Mode();
    if (up != loggedAiming_) {
        loggedAiming_ = up;
        const char* what = mode == ads::AimMode::StockSights ? "the turn and the lean ease"
                           : ads::IsFreeLook(mode)          ? "the lean stays"
                           : rig_ ? "the lean across the view goes to the eye and weapon together"
                                  : "the lean eases";
        log::Line("%sads: sights %s (%s), %s%s", label_.c_str(), up ? "up" : "down", ads::AimModeLabel(mode), what,
                  ads::IsFreeLook(mode) ? "" : up ? " out" : " back in");
    }
    const auto nowMs = static_cast<unsigned long long>(now / 1000);
    // A press of the aim key mid-aim rides these fades as the aim button does.
    const float leanScale = leanFade_.Update(up && !ads::IsFreeLook(mode), nowMs);
    const float turn = turnFade_.Update(ads::StockSightsEngaged(mode, up), nowMs);
    const float sightsUp = 1.0f - sightsFade_.Update(up, nowMs);
    marker = ads::AimMarkerOpacity(mode, sightsUp);
    sights = sightsUp;
    if (rig_) rigHead.x = head.x * (1.0f - leanScale) * turn, rigHead.y = head.y * (1.0f - leanScale) * turn;
    float along = -head.z * leanScale;
    if (forwardStop_) {
        along = -head.z;
        if (along > *forwardStop_) along += (*forwardStop_ - along) * sightsUp;
    }
    head.x *= leanScale * turn, head.y *= leanScale * turn, head.z = -along * turn;
    head.yaw *= turn, head.pitch *= turn;
}

void PoseApplier::ScaleForZoom(const DrawnFov& fov, bool up, float dt, pose::HeadPose& head, pose::HeadPose& rigHead) {
    const double fovDeg = fov.deg;
    using Whose = DrawnFov::Whose;
    // Time with the sights up is not the player's setting.
    aimedFor_ = up ? aimedFor_ + dt : 0.0;
    const bool aimCounts = referenceCountsAiming_ && aimedFor_ >= kAimedCountsAfterSeconds;
    if ((!up || aimCounts) && fov.whose == Whose::GameCamera) zoomReference_.Add(fovDeg, dt);
    const double base = zoomBase_ > 0 ? zoomBase_ : zoomReference_.Base();
    // A FOV wider than the reference (a car's speed widening) keeps the
    // pose at full scale, so the view never turns further than the head.
    const bool narrower = zoom_ && fov.whose != Whose::FirstPerson && fovDeg > 0 && base > 0 && base - fovDeg > ::cameraunlock::camera::ZoomReference::kBinDeg;
    float factor = 1.0f;
    if (narrower) {
        constexpr double kHalfDegToRad = 3.14159265358979323846 / 360.0;
        factor = static_cast<float>(std::tan(fovDeg * kHalfDegToRad) / std::tan(base * kHalfDegToRad));
    }
    if (fov.whose == Whose::Flown) factor += (1.0f - factor) * static_cast<float>(fov.share);
    if (factor != 1.0f) {
        head.yaw = cameraunlock::camera::ScaleAngleForZoom(head.yaw, factor);
        head.pitch = cameraunlock::camera::ScaleAngleForZoom(head.pitch, factor);
        // z is the lean along the view, which brings the scene closer and
        // moves nothing across the frame, and roll turns the picture by
        // the same angle at any FOV; neither scales.
        head.x *= factor, head.y *= factor;
        rigHead.x *= factor, rigHead.y *= factor;
    }
    // The flight's scale is logged where it settles, at either end.
    if (fov.whose != Whose::Flown) {
        if (narrower) {
            if (std::fabs(factor - loggedZoom_) > 0.1f) {
                loggedZoom_ = factor;
                log::Line("%szoom: drawn at %.1f degrees against %.1f (%s), the head pose scaled by %.2f", label_.c_str(), fovDeg, base,
                          zoomBase_ > 0 ? zoomBaseWhat_ : "the FOV drawn at longest", factor);
            }
        } else if (loggedZoom_ != 1.0f) {
            loggedZoom_ = 1.0f;
            if (!zoom_) log::Line("%szoom: compensation off, the head pose at full scale", label_.c_str());
            else if (fov.whose == Whose::FirstPerson)
                log::Line("%szoom: drawn at %.1f degrees, first person's own, the head pose at full scale", label_.c_str(), fovDeg);
            else if (!(fovDeg > 0)) log::Line("%szoom: no FOV read, the head pose at full scale", label_.c_str());
            else if (!(base > 0)) log::Line("%szoom: no reference FOV yet, the head pose at full scale", label_.c_str());
            else log::Line("%szoom: drawn at %.1f degrees against %.1f, not narrower, the head pose at full scale", label_.c_str(), fovDeg, base);
        }
    }
}

void PoseApplier::ShapePose(const DrawnFov& fov, const std::function<bool()>& aiming, float dt, std::int64_t now,
                           pose::HeadPose& head, pose::HeadPose& rigHead) {
    if (!poseSince_) {
        // A gate that opens while the view is still easing off eases it on from
        // the share of the pose it has left, not from none of it.
        const float left = heldSince_ ? entryShare_ * (1.0f - pose::EntryEase(MsBetween(heldSince_, now))) : 0.0f;
        poseSince_ = now - static_cast<std::int64_t>(pose::EntryEaseMsAt(left) * 1000.0);
    }
    heldSince_ = 0;
    entryShare_ = pose::EntryEase(MsBetween(poseSince_, now));
    head = pose::Scaled(head, entryShare_);
    const bool up = aiming && aiming();
    float marker = 0, sights = 0;
    if (aiming) ShapeForSights(up, now, head, rigHead, marker, sights);
    AcquireSRWLockExclusive(&lastLock_);
    markerOpacity_ = marker;
    sightsUp_ = sights;
    ReleaseSRWLockExclusive(&lastLock_);
    ScaleForZoom(fov, up, dt, head, rigHead);
    if (holdLean_) head.x = head.y = head.z = 0, rigHead.x = rigHead.y = rigHead.z = 0;
    lastApplied_ = head;
    lastRigApplied_ = rigHead;
}

bool PoseApplier::EaseOff(std::int64_t now, bool gateHeld, bool worldSpaceYaw, pose::HeadPose& head, pose::HeadPose& rigHead) {
    aimedFor_ = 0;
    // A gate closing eases the view off the pose it last had, as tracking
    // starting eases it on (pacific-drive-headtracking src/camera_hook.cpp:364-370).
    if (poseSince_) heldSince_ = now;
    poseSince_ = 0;
    // A cut just before the gate closed, or any cut after it while the view
    // eases off, ends the ease: the picture has already jumped to the new shot.
    if (heldSince_ && gateHeld && cutAt_ && MsBetween(cutAt_, gateAt_) <= kCutDropMs) {
        const double ms = MsBetween(gateAt_, cutAt_);
        log::Line("%sview: the camera cut %.0f ms %s the gate closed, so the pose goes at once, not eased", label_.c_str(), std::fabs(ms),
                  ms < 0 ? "before" : "after");
        heldSince_ = 0;
    }
    const double out = heldSince_ ? MsBetween(heldSince_, now) : pose::kEntryEaseMs;
    const bool easing = out < pose::kEntryEaseMs;
    if (easing) {
        // The rig's share eases off with the camera's, so a gate closing
        // with the sights up does not throw the eye off the sight line.
        const float keep = 1.0f - pose::EntryEase(out);
        head = pose::Scaled(lastApplied_, keep);
        rigHead = pose::Scaled(lastRigApplied_, keep);
    } else {
        heldSince_ = 0;
        lastRigApplied_ = {};
        clamp_.Reset();
        leanFade_.Reset();
        turnFade_.Reset();
        sightsFade_.Reset();
    }
    AcquireSRWLockExclusive(&lastLock_);
    if (!easing) {
        lastApplies_ = false;
        last_ = head;
        lastWorldSpaceYaw_ = worldSpaceYaw;
        rigOffset_ = {};
        sightsUp_ = 0;
    }
    markerOpacity_ = 0;
    ReleaseSRWLockExclusive(&lastLock_);
    return easing;
}

void PoseApplier::KeepOutOfWalls(const LeanQuery& lean, const Vec3& location, float dt, std::int64_t now, Vec3& offset, Vec3& rig,
                                 pose::HeadPose& head) {
    // The view already carries last frame's rig share; the walls are
    // judged from the eye without it, against both shares together.
    const Vec3 had = RigOffset();
    const Vec3 from{location.x - had.x, location.y - had.y, location.z - had.z};
    const Vec3 whole{offset.x + rig.x, offset.y + rig.y, offset.z + rig.z};
    const double wanted = std::sqrt(whole.x * whole.x + whole.y * whole.y + whole.z * whole.z);
    const cameraunlock::math::Vec3 allowed = clamp_.Apply(
        {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)},
        {static_cast<float>(whole.x), static_cast<float>(whole.y), static_cast<float>(whole.z)}, dt,
        lean.query, lean.context);
    // The clamp only shortens the offset along its own direction, so
    // the head's position scales by the same amount.
    const double kept = wanted > 0 ? allowed.Magnitude() / wanted : 1.0;
    offset = {offset.x * kept, offset.y * kept, offset.z * kept};
    rig = {rig.x * kept, rig.y * kept, rig.z * kept};
    head.x *= static_cast<float>(kept), head.y *= static_cast<float>(kept), head.z *= static_cast<float>(kept);
    // The clamp reports contact for any shortfall at all, so a head at
    // rest beside a rock flapped between "0.0 of 0.0 cm" and clear.
    // Only a cut the player could see counts, and it has to fall well
    // back under that before it reads as clear. A lean grazing a wall
    // still went in and out of contact every few frames (82 lines in one
    // second in Jedi: Fallen Order), so a change is logged once it has
    // held for kLogSettledMs, and contact that keeps coming and going is
    // summed up every kContactFlickerLogMs instead.
    const double cut = wanted - allowed.Magnitude();
    // Frames the walls were not checked on (a gate, collision off) do not count towards a hold.
    if (wallsAt_ && MsBetween(wallsAt_, now) > kWallsGapMs) touchingSince_ = now;
    wallsAt_ = now;
    const bool touching = touching_ ? cut >= kContactCm / 2 : cut >= kContactCm;
    if (touching != touching_) {
        touching_ = touching;
        touchingSince_ = now;
        if (touching == inContact_) {
            if (briefContacts_++ == 0) briefSince_ = now;
            briefAt_ = now;
        }
    }
    if (touching_ != inContact_ && MsBetween(touchingSince_, now) >= kLogSettledMs) {
        inContact_ = touching_;
        char brief[96] = "";
        if (briefContacts_ == 1)
            std::snprintf(brief, sizeof brief, " (it came and went once before this, for under %.0f ms)", kLogSettledMs);
        else if (briefContacts_)
            std::snprintf(brief, sizeof brief, " (it came and went %u times before this, never for %.0f ms)", briefContacts_, kLogSettledMs);
        briefContacts_ = 0;
        if (inContact_)
            log::Line("%slean: something is in the way, the eye stops %.1f of %.1f cm out%s", label_.c_str(), allowed.Magnitude(), wanted,
                      brief);
        else
            log::Line("%slean: clear again%s", label_.c_str(), brief);
    } else if (briefContacts_ && MsBetween(briefSince_, now) >= kContactFlickerLogMs) {
        if (briefContacts_ == 1)
            log::Line("%slean: the eye went in and out of contact once, for under %.0f ms", label_.c_str(), kLogSettledMs);
        else
            log::Line("%slean: the eye went in and out of contact %u times in %.0f s, never for %.0f ms", label_.c_str(), briefContacts_,
                      MsBetween(briefSince_, briefAt_) / 1000.0, kLogSettledMs);
        briefContacts_ = 0;
    }
    // A backend that casts on the game's own tick answers a frame late, so the first query of a
    // run can fail before the cast has answered once. Both ways are logged, so a failure that
    // lasted one frame reads as one.
    if (clamp_.LastQueryFailed() != queryFailing_) {
        queryFailing_ = !queryFailing_;
        if (queryFailing_)
            log::Line("%slean: the world query could not run, so this lean is not kept out of walls", label_.c_str());
        else
            log::Line("%slean: the world query runs again, so the lean is kept out of walls", label_.c_str());
    }
}

void PoseApplier::Compute(std::uintptr_t key, Vec3& location, Rot& rotation, const DrawnFov& fov,
                          const std::function<std::string()>& heldBy, const LeanQuery& lean,
                          const std::function<bool()>& aiming) {
    valid_ = true;
    key_ = key;
    cleanLocation_ = location;
    cleanRotation_ = rotation;
    const std::int64_t now = nowUs_();
    computedAt_ = now;

    const double gapS = tickedAt_ ? MsBetween(tickedAt_, now) / 1000.0 : 0.0;
    const float dt = std::clamp(static_cast<float>(gapS), 0.0f, kMaxDt);
    tickedAt_ = now;
    const bool stopped = g_stoppedForAntiCheat.load(std::memory_order_relaxed);
    const bool enabled = g_enabled.load(std::memory_order_relaxed) && !stopped;
    // Why the pose is held off, empty when it applies: a view of a literal, of `gate` or of
    // `silent`, so a frame held for the reason the last one was builds no string on the heap.
    std::string gate;
    char silent[80];
    std::string_view held;
    if (stopped) {
        held = "anti-cheat found running";
    } else if (!enabled) {
        held = "tracking toggled off";
    } else {
        gate = heldBy();
        held = gate;
    }
    // The game's own gate, not the toggle or the tracker: only a gate drops the pose on a camera cut.
    const bool gateHeld = enabled && !held.empty();
    pose::HeadPose head;
    if (held.empty()) {
        const int freshMs = g_freshnessMs.load(std::memory_order_relaxed);
        switch (ReadTracker(*session_, dt, now, freshMs, head)) {
            case Tracker::Read: break;
            case Tracker::NoData: held = "no tracker data"; break;
            case Tracker::Silent: {
                const int length =
                    std::snprintf(silent, sizeof silent, "the tracker has sent nothing for %d ms (DataFreshnessMs)", freshMs);
                held = std::string_view(silent, static_cast<std::size_t>(length));
                break;
            }
            case Tracker::NotFinite: held = "the tracker sent a pose that is not finite"; break;
        }
    }
    if (!lastHeld_ || std::string_view(*lastHeld_) != held) NoteHeld(std::string(held));
    const bool worldSpaceYaw = g_worldSpaceYaw.load(std::memory_order_relaxed) &&
                               !std::atomic_ref<bool>(localYaw_).load(std::memory_order_relaxed);
    NoteCut(location, rotation, fov.deg, gapS, now, gateHeld);
    // The lean across the view the rig carries this frame, kept apart from the
    // camera's share.
    pose::HeadPose rigHead;
    bool apply = held.empty();
    if (apply) ShapePose(fov, aiming, dt, now, head, rigHead);
    else apply = EaseOff(now, gateHeld, worldSpaceYaw, head, rigHead);
    if (apply) {
        if (holdLean_) head.x = head.y = head.z = 0, rigHead.x = rigHead.y = rigHead.z = 0;
        const Rot clean = rotation;
        rotation = turnOnAxes_ ? pose::ApplyRotationOnAxes(clean, head, worldSpaceYaw) : pose::ApplyRotation(clean, head, worldSpaceYaw);
        const Rot leanFrame = LeanFrame(clean);
        Vec3 offset = pose::PositionOffset(leanFrame, head, horizonLean_);
        Vec3 rig = pose::PositionOffset(leanFrame, rigHead, horizonLean_);
        const float release = g_releaseSmoothing.load(std::memory_order_relaxed);
        if (release != releaseSmoothing_) {
            releaseSmoothing_ = release;
            clamp_.SetSettings({0.0f, release});
        }
        if (lean.query && g_collision.load(std::memory_order_relaxed)) KeepOutOfWalls(lean, location, dt, now, offset, rig, head);
        AcquireSRWLockExclusive(&lastLock_);
        lastApplies_ = true;
        last_ = head;
        lastWorldSpaceYaw_ = worldSpaceYaw;
        rigOffset_ = rig;
        ReleaseSRWLockExclusive(&lastLock_);
        location = {location.x + offset.x, location.y + offset.y, location.z + offset.z};
        if (Moved(head, settled_)) {
            settled_ = head;
            settledAt_ = now;
        }
        if (Moved(head, logged_) && held.empty() && MsBetween(poseSince_, now) >= pose::kEntryEaseMs &&
            MsBetween(settledAt_, now) >= kLogSettledMs && (!loggedAt_ || MsBetween(loggedAt_, now) >= kPoseLogGapMs)) {
            logged_ = head;
            loggedAt_ = now;
            log::Line("%sview: head yaw %.1f pitch %.1f roll %.1f, view rotation %.1f %.1f %.1f -> %.1f %.1f %.1f, eye moved %.1f %.1f %.1f cm", label_.c_str(),
                      head.yaw, head.pitch, head.roll, clean.pitch, clean.yaw, clean.roll, rotation.pitch, rotation.yaw,
                      rotation.roll, offset.x, offset.y, offset.z);
        }
    }
    outLocation_ = location;
    outRotation_ = rotation;
}

}  // namespace uht::view
