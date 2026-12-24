// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include <cameraunlock/ads/ads_fade.h>
#include <cameraunlock/ads/aim_mode.h>
#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/camera/zoom_reference.h>
#include <cameraunlock/protocol/udp_receiver.h>
#include <cameraunlock/tracking/head_tracking_session.h>

#include "live_light.h"
#include "pose.h"
#include "srw_lock.h"

namespace uht::view {

// Microseconds on std::chrono::steady_clock, the clock UdpReceiver stamps
// packets with.
std::int64_t SteadyNowUs();

// What a player's session takes from the game's file: the five lean limits and the Accela
// stage. LocalSmoothing and RemoteSmoothing are not among them; the session runs at 0.
struct SessionTuning {
    cameraunlock::PositionSettings position;
    bool accela = false;
    float accelaAmount = 0.75f;
};

// A tracker's session, which also knows when its last packet came in and takes
// edited settings from any thread.
class Session : public cameraunlock::HeadTrackingSession<cameraunlock::UdpReceiver> {
public:
    explicit Session(cameraunlock::UdpReceiver& receiver)
        : HeadTrackingSession(receiver), receiver_(&receiver) {}
    // Milliseconds from the last packet to `nowUs` (SteadyNowUs); infinite before the first.
    double MsSinceLastPacket(std::int64_t nowUs) const;

    // The five lean limits and the Accela stage of `tuning`, for the render thread to
    // take at its next Compute; the rest of the session's position settings (an
    // engine's axis signs) stay. Any thread.
    void Request(const SessionTuning& tuning);
    // Puts a requested change on the session. The render thread, before Update.
    void TakeRequest();

private:
    const cameraunlock::UdpReceiver* receiver_;
    SRWLOCK requestLock_ = SRWLOCK_INIT;
    std::optional<SessionTuning> request_;
};

// False while toggled off, and for good once StopForAntiCheat is called.
bool TrackingEnabled();
void SetTrackingEnabled(bool enabled);
// Anti-cheat found running (anticheat_guard.h): the pose stays off for the rest
// of this run of the game, whatever the toggle says.
void StopForAntiCheat();
bool StoppedForAntiCheat();
bool WorldSpaceYaw();
void SetWorldSpaceYaw(bool worldSpaceYaw);
// A profile that pins the yaw mode ([view] yaw_mode) for a game where world up
// means nothing (a car banked, airborne or upside down): the yaw key then
// leaves it alone and nothing is saved.
void PinWorldSpaceYaw(bool worldSpaceYaw);
bool WorldSpaceYawPinned();

// What aiming down the sights does to the pose, in every game with an aiming
// test (cameraunlock::ads::AimMode): sights locked eases the lean out, or hands
// it to the rig; the two free look modes leave it; stock sights eases the turn
// and the lean out and leaves roll.
cameraunlock::ads::AimMode AimMode();
void SetAimMode(cameraunlock::ads::AimMode mode);

// The player's CollisionEnabled and CollisionReleaseSmoothing. Off leaves a
// lean as the tracker asked even where the backend gives a world query.
void SetCollision(bool enabled, float releaseSmoothing);
bool CollisionEnabled();
float CollisionReleaseSmoothing();
// The player's DataFreshnessMs: a tracker silent for longer holds the pose off.
void SetDataFreshnessMs(int ms);
int DataFreshnessMs();

// The world query that keeps a lean out of walls; a null query leaves the lean
// as the tracker asked.
struct LeanQuery {
    cameraunlock::camera::LeanQueryFn query = nullptr;
    void* context = nullptr;
};

// The FOV a view is drawn at, in degrees (0 where it is not known), and whose
// it is, for zoom compensation. The game camera's is scaled for and counted
// toward the FOV drawn at longest. A [first_person] fov is fixed: it does not
// zoom, so it is neither scaled for nor counted, and a long stint in first
// person cannot become the game camera's reference. The swoop's (swoop.h)
// flies between the two and is not counted; its scale goes from the game
// camera's to first person's full scale with the flight's `share` (0 at the
// game camera, 1 at the eye), so neither end of the flight jumps. A first
// person that keeps the game's FOV, and its swoop, draw at the game camera's.
struct DrawnFov {
    enum class Whose { GameCamera, FirstPerson, Flown };

    // Not explicit: a FOV given as a number is the game camera's.
    DrawnFov(double gameCameraDeg) : deg(gameCameraDeg) {}
    static DrawnFov FirstPerson(double deg) { return {deg, Whose::FirstPerson, 0.0}; }
    static DrawnFov Flown(double deg, double share) { return {deg, Whose::Flown, share}; }

    double deg;
    Whose whose = Whose::GameCamera;
    double share = 0;

private:
    DrawnFov(double d, Whose w, double s) : deg(d), whose(w), share(s) {}
};

// The head pose for one render view per frame. The frame's first render call
// computes it; every later one of the same frame (the HUD's projections)
// replays it, so all of them agree.
class PoseApplier {
public:
    // `nowUs` is every clock the applier reads, on SteadyNowUs's scale; a test
    // hands it one it steps itself.
    explicit PoseApplier(Session& session, std::function<std::int64_t()> nowUs = SteadyNowUs)
        : session_(&session), nowUs_(std::move(nowUs)) {
        clamp_.SetSettings({0.0f, 0.9f});
    }

    // The frame's result, when this call repeats the frame's first one: same
    // key, same clean view, and `sameFrame`.
    bool Replay(std::uintptr_t key, bool sameFrame, Vec3& location,
                Rot& rotation) const;

    // Milliseconds since the frame's view was last computed; infinite before the first.
    double MsSinceComputed() const;

    // A new frame's view. `heldBy` is asked only while tracking is on, and
    // answers why the pose is held off, or nothing when it applies. `fov` is
    // the FOV the view is drawn at (DrawnFov).
    void Compute(std::uintptr_t key, Vec3& location, Rot& rotation,
                 const DrawnFov& fov, const std::function<std::string()>& heldBy, const LeanQuery& lean,
                 const std::function<bool()>& aiming = {});

    // For a backend that moves the first-person origin both the eye and the
    // weapon are built from: as the sights come up, the lean across the view
    // is handed to that origin (RigOffset) instead of eased out, so the eye
    // stays on the sight line wherever the head leans. The view this applier
    // is then given already carries the rig's share.
    void SetAdsRig(bool on) { rig_ = on; }
    // The eye relief, for a game where it was measured: while the sights are up
    // a lean in may take the eye no further forward than `metres`, so it never
    // passes the rear sight. The lean along the view then stays on the view in
    // every mode but stock sights, since it keeps the eye on the sight line;
    // without a stop it eases out with the rest of the lean. Easing with the
    // sights, after cameraunlock-core ads/lean_handover.h.
    void SetForwardStop(float metres) { forwardStop_ = metres; }
    // The world offset, cm in the neutral frame, the last Compute handed to the
    // rig; zero while it hands none. Any thread.
    Vec3 RigOffset() const;
    // While on, yaw turns about the view's own up whatever the yaw mode says,
    // for a view with no up worth keeping level (floating in zero gravity).
    // The yaw key and the saved setting are left alone. Any thread.
    void ForceLocalYaw(bool on) { std::atomic_ref<bool>(localYaw_).store(on, std::memory_order_relaxed); }

    // Who this applier's view belongs to, put before each line it logs
    // ("player 2"), for a game drawing several local players' views; none by
    // default.
    void SetLogLabel(const std::string& who) { label_ = who.empty() ? std::string() : who + ": "; }

    // Whether the lean is laid on the horizon (the default) or the full view; see pose::PositionOffset.
    void SetHorizonLean(bool horizon) { horizonLean_ = horizon; }
    // For a backend whose clean view is read off a camera's axes: the head
    // turns where the view points (pose::ApplyRotationOnAxes) and a lean on
    // the horizon follows the view's right (pose::HorizonYaw), not the angles
    // the axes were split into, which jump near straight up or down.
    void SetTurnOnAxes(bool on) { turnOnAxes_ = on; }
    // While on, the next Computes put no lean on the view, only the turn: for
    // a frame where something the game keeps with its eye cannot follow a
    // leaned one (eye_follow.h in the Unreal backend). Game thread.
    void HoldLean(bool on) { holdLean_ = on; }
    // While `why` is not empty the sights are stock sights whatever aim mode
    // the player picked, for a game that draws something at the middle of the
    // screen that only the clean view keeps on the shot: a scope's full-screen
    // overlay. The turn and the lean ease out as stock sights eases them, and
    // the change is logged with `why`. Before Compute, on its thread.
    void SetStockSights(std::string_view why);
    // The aim mode in force: stock sights while SetStockSights holds a
    // reason, else the player's.
    cameraunlock::ads::AimMode Mode() const;

    // Zoom compensation: through an FOV narrower than the reference (the
    // game's setting given to SetZoomBase, else see ZoomReference), the head
    // turns and the lean across the view are scaled so the picture moves as
    // far as it does at the reference. A wider FOV leaves them at full scale.
    void SetZoomCompensation(bool on) { zoom_ = on; }
    // The game's FOV setting for the next Compute; 0 when it did not read.
    // `what` names it in the log.
    void SetZoomBase(double deg, const char* what = "the game's setting") {
        zoomBase_ = deg;
        zoomBaseWhat_ = what;
    }
    // The reference zoom compensation measures against, in degrees (the game
    // camera's FOV Compute is given); 0 before anything was drawn. Game thread.
    double ZoomBase() const { return zoomBase_ > 0 ? zoomBase_ : zoomReference_.Base(); }
    // Counts time with the sights up into the zoom reference too, once they
    // have stayed up for kAimedCountsAfterSeconds of posed frames in a row.
    // For a game whose sights are told by the view being narrower than that
    // reference: there, leaving aimed time out would let a narrower FOV
    // setting count as aimed for good, and the reference never take it up.
    // Counting every aim would make the sights' own FOV the reference after
    // one aim longer than the time at the hip before it, and from then no aim
    // would be told. An aim held as long as the reference's half-life is taken
    // as the view the player plays at.
    void SetZoomReferenceCountsAiming(bool on) { referenceCountsAiming_ = on; }
    // Forgets the FOVs counted so far, for a view whose picture changed shape:
    // what it was drawn at before is another picture's FOV.
    void ResetZoomReference() { zoomReference_ = {}; }
    static constexpr double kAimedCountsAfterSeconds = ::cameraunlock::camera::ZoomReference::kHalfLifeSeconds;

    // A render call on a thread other than the game thread: the pose the last
    // Compute applied, put onto this call's own clean view. Any thread.
    void ApplyLast(Vec3& location, Rot& rotation) const;
    // For a backend that computes the frame's pose before the frame's view is
    // known: the pose the last Compute applied, put onto the frame's own clean
    // view, with the lean cast again from this view's eye, and the eye stopped
    // where the cast stops if a wall is nearer than Compute found. The rig's
    // share, which the view already carries, is cast with the rest. The clamp's
    // ease and contact report are Compute's alone. Game thread.
    void ApplyLast(Vec3& location, Rot& rotation, const LeanQuery& lean);

    // The pose the last Compute put on the view, eased in and out; false when
    // it put none on. Any thread.
    bool Last(pose::HeadPose& out) const;

    // A frame the backend drew with no Compute (no camera to pose): Last,
    // ApplyLast, RigOffset and MarkerOpacity say no pose until the next Compute.
    void NoPose();

    // A frame that something else than the tracker's pose turns, which `why` names: a player who stands inside the
    // game with a VR headset on. Last then answers how far their head is off the clean view, for the character's
    // own, and the next Compute eases on as after a gate. Game thread.
    void Stand(const pose::HeadPose& head, const std::string& why);

    // How opaque the free look aim marker is drawn this frame: 0 outside free
    // look with a marker and at the hip, 1 with the sights fully up. Any thread.
    float MarkerOpacity() const;
    // How far the sights are up, eased: 0 at the hip, with no aim state and
    // once no pose is drawn, 1 with the sights fully up. While a closing gate
    // eases the pose off it keeps the last frame's value. Any thread.
    float SightsUp() const;

private:
    void NoteHeld(const std::string& held);
    // The view a lean is laid along (SetTurnOnAxes).
    Rot LeanFrame(const Rot& clean) const;

    // Compute's steps, in the order it takes them.
    // Forgets the clamp's walls on a camera cut, and notes a new shot and a gate closing.
    void NoteCut(const Vec3& location, const Rot& rotation, double fovDeg, double gapS, std::int64_t now,
                 bool gateHeld);
    // A pose the gates let through: eased on, shaped by the sights and scaled for zoom.
    void ShapePose(const DrawnFov& fov, const std::function<bool()>& aiming, float dt, std::int64_t now, pose::HeadPose& head,
                   pose::HeadPose& rigHead);
    void ShapeForSights(bool up, std::int64_t now, pose::HeadPose& head, pose::HeadPose& rigHead, float& marker, float& sights);
    void ScaleForZoom(const DrawnFov& fov, bool up, float dt, pose::HeadPose& head, pose::HeadPose& rigHead);
    // A held pose: the last one applied, eased off. False once nothing of it is left to apply.
    bool EaseOff(std::int64_t now, bool gateHeld, bool worldSpaceYaw, pose::HeadPose& head, pose::HeadPose& rigHead);
    // Shortens the lean, the camera's share and the rig's together, to what the world query allows.
    void KeepOutOfWalls(const LeanQuery& lean, const Vec3& location, float dt, std::int64_t now, Vec3& offset, Vec3& rig,
                        pose::HeadPose& head);

    Session* session_;
    std::function<std::int64_t()> nowUs_;
    std::string label_;
    bool valid_ = false;
    std::uintptr_t key_ = 0;
    Vec3 cleanLocation_{}, outLocation_{};
    Rot cleanRotation_{}, outRotation_{};
    // Times are nowUs_ readings, 0 for never.
    std::int64_t computedAt_ = 0;
    std::int64_t tickedAt_ = 0;
    // An alt-tab or a breakpoint feeds the smoothing no longer a frame than this.
    static constexpr float kMaxDt = 0.1f;
    std::int64_t poseSince_ = 0;
    std::int64_t heldSince_ = 0;      // when a gate closed, while the view eases off
    float entryShare_ = 0;            // how much of the pose the ease on let through last
    pose::HeadPose lastApplied_{};    // the last pose a gate let through, eased and zoomed
    pose::HeadPose lastRigApplied_{}; // the rig's share of it (SetAdsRig), x and y only
    // Not a reason any call gives, so the first call is always logged.
    std::optional<std::string> lastHeld_;
    pose::HeadPose logged_{1e9f, 1e9f, 1e9f, 0, 0, 0};
    std::int64_t loggedAt_ = 0;
    pose::HeadPose settled_{1e9f, 1e9f, 1e9f, 0, 0, 0};  // where the head last stopped
    std::int64_t settledAt_ = 0;

    // Held short of walls; skin 0 because the sweep's radius is the standoff.
    cameraunlock::camera::LeanClamp clamp_{};
    static constexpr double kCutCm = 100.0;
    static constexpr float kCutGapSeconds = 0.25f;
    Vec3 lastEye_{};
    // A new shot: the eye jumping kShotCm, the view turning or the FOV changing
    // more than a player's own input does in one frame, or a gap in the frames.
    // A gate closing within kCutDropMs after one, or one after the gate closed
    // while the view eases off, drops the pose at once: the picture has already cut, so
    // easing would swing the new shot (Requiem's cut scenes open with the camera
    // moved, turned and zoomed in one frame). The toggle and a lost tracker ease
    // as before.
    static constexpr double kCutDeg = 45.0;
    static constexpr double kCutFovDeg = 10.0;
    static constexpr double kCutDropMs = 150.0;
    static constexpr double kShotCm = 500.0;
    std::int64_t cutAt_ = 0;
    std::int64_t gateAt_ = 0;
    bool gateWasHeld_ = false;
    // The forward of the view NoteCut last saw; a view with no turn points along X.
    Vec3 lastForward_{1, 0, 0};
    double lastFov_ = 0;
    static constexpr double kContactCm = 0.5;
    bool inContact_ = false;  // as last logged
    bool touching_ = false;   // as the last frame found it
    std::int64_t touchingSince_ = 0;
    std::int64_t wallsAt_ = 0;
    std::int64_t briefSince_ = 0;  // the first and last of the brief changes
    std::int64_t briefAt_ = 0;
    unsigned briefContacts_ = 0;  // changes back to inContact_ before one held
    bool zoom_ = true;
    bool horizonLean_ = true;
    bool turnOnAxes_ = false;
    bool holdLean_ = false;
    // The lean's fade (sights locked and stock sights), the turn's (stock
    // sights) and the sights' own (the marker's opacity).
    cameraunlock::ads::AdsFade leanFade_;
    cameraunlock::ads::AdsFade turnFade_;
    cameraunlock::ads::AdsFade sightsFade_;
    bool loggedAiming_ = false;
    std::string stockWhy_;
    float releaseSmoothing_ = 0.9f;
    ::cameraunlock::camera::ZoomReference zoomReference_;
    bool referenceCountsAiming_ = false;
    double aimedFor_ = 0;  // seconds of posed frames the sights have stayed up
    double zoomBase_ = 0;
    const char* zoomBaseWhat_ = "the game's setting";
    float loggedZoom_ = 1.0f;
    bool queryFailing_ = false;
    bool rig_ = false;
    std::optional<float> forwardStop_;
    // Read and written through atomic_ref, so the applier stays copyable.
    bool localYaw_ = false;

    mutable SRWLOCK lastLock_ = SRWLOCK_INIT;
    bool lastApplies_ = false;
    pose::HeadPose last_{};
    bool lastWorldSpaceYaw_ = true;
    Vec3 rigOffset_{};
    float markerOpacity_ = 0;
    float sightsUp_ = 0;
};

}  // namespace uht::view
