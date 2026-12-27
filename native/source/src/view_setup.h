// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <string>

#include "trace_filter.h"
#include "view_types.h"

// Where the camera sits in a branch's CViewSetup. Every Source 1 branch keeps
// the same run of fields: fov, fovViewmodel, origin, angles, zNear, zFar. What
// comes before them differs (Half-Life 2 and Portal start the run at 0x38,
// Portal 2 at 0x68, Black Mesa at 0xB4), so the run is found in the frames
// RenderView is handed rather than pinned per game.
namespace uht::source {

// Source's unit is the inch.
inline constexpr double kInchToCm = 2.54;

struct ViewFields {
    std::uint32_t fov = 0;  // the run's offset into CViewSetup; the rest follow it
    std::uint32_t width = 0, height = 0;  // the view's rect, at the front of CViewSetup
    std::uint32_t FovViewmodel() const { return fov + 4; }
    std::uint32_t Origin() const { return fov + 8; }
    std::uint32_t Angles() const { return fov + 20; }
    std::uint32_t ZNear() const { return fov + 32; }
    // From fov to the end of angles, and to the end of zNear.
    static constexpr std::size_t kThroughAngles = 32, kThroughZNear = 36;
};

inline constexpr std::size_t kViewScan = 0x100;  // bytes of a CViewSetup read for the run

// The offset of the one place in `bytes` that holds a plausible run, or nothing
// when no place or more than one does.
std::optional<std::uint32_t> FindViewRun(const std::uint8_t* bytes, std::size_t size);

// Settles the run's offset over the first frames: the same single match on
// `kFrames` frames in a row. Feed returns the fields once settled; throws when
// `kGiveUp` frames have been fed without settling.
class ViewCalibration {
public:
    static constexpr int kFrames = 30;
    static constexpr int kGiveUp = 3600;

    std::optional<ViewFields> Feed(const std::uint8_t* bytes, std::size_t size);

private:
    std::optional<std::uint32_t> last_;
    std::optional<std::pair<std::uint32_t, std::uint32_t>> rect_;
    std::optional<ViewFields> fields_;
    int streak_ = 0, fed_ = 0;
};

// A CViewSetup's camera in Source's frame: inches, (pitch down, yaw left, roll).
struct SourceView {
    float fov;
    Vec3 origin;
    Rot angles;  // pitch, yaw, roll as Source stores them
    float zNear;
};

// The view's width and height at the front of CViewSetup: x, y, width and
// height each followed by an unscaled copy (width at 0x10, height at 0x18), or
// packed without them (INFRA: width at 8, height at 0xC). The offsets of the
// one layout whose width and height both read as a screen size; when both do
// (a split-screen view lower down), the spaced one if each value matches its
// unscaled copy; nothing otherwise.
std::optional<std::pair<std::uint32_t, std::uint32_t>> FindViewRect(const std::uint8_t* bytes);

// One frame's view before and after the head pose, in Source's frame.
struct FrameViews {
    Vec3 cleanOrigin;
    Rot cleanAngles;
    Vec3 posedOrigin;
    Rot posedAngles;
    float fov;  // horizontal, degrees
    int width, height;
    float fovViewmodel;  // the held weapon's pass, horizontal, degrees
    unsigned serial = 0;  // new for every view posed, so what is worked out from one view can be kept for it
    // The local player the aim's trace passes through; none out of a game or
    // where the trace hits no entities.
    EntityPass pass;
    // The player is inside the game with a VR headset on. The posed view is then their head's, and a mark in the world
    // stands in for the crosshair.
    bool inside = false;
};

// Whether the held weapon's pass is drawn at a FOV of its own in frame `f`.
inline bool HasOwnWeaponFov(const FrameViews& f) {
    return f.fovViewmodel > 0 && f.fovViewmodel < 180 && std::fabs(f.fovViewmodel - f.fov) > 0.01;
}

SourceView ReadView(const std::uint8_t* setup, const ViewFields& f);
void WriteView(std::uint8_t* setup, const ViewFields& f, const Vec3& origin, const Rot& angles);

// Where `point` lands on a view drawn from `origin` at `angles` with horizontal
// FOV `fovDeg` into a `width` by `height` rect, in pixels from its top left.
// False when the point is behind the view.
bool Project(const Vec3& point, const Vec3& origin, const Rot& angles, double fovDeg, int width, int height, double& x,
             double& y);
// The unit vector a QAngle looks along.
Vec3 Forward(const Rot& angles);
// The one to its right.
Vec3 RightOf(const Rot& angles);
// Turns `dir`, `right` and `up` (a light aimed along the `clean` view) by the
// head's turn from `clean` to `posed` times `multiplier`.
void FollowHead(const Rot& clean, const Rot& posed, double multiplier, Vec3& dir, Vec3& right, Vec3& up);
// The angles to draw the held weapon from. The weapon points along the
// `clean` aim; drawn from the `posed` view with its own, narrower FOV it would
// swing out by the ratio of the half-angle tangents. Turned by the shortest
// arc so the aim lands where the world's projection puts it:
// `tanRatio` = tan(world FOV / 2) / tan(weapon FOV / 2).
Rot WeaponPassAngles(const Rot& clean, const Rot& posed, double tanRatio);
// WeaponPassAngles' `tanRatio` for horizontal FOVs in degrees.
double FovTanRatio(double worldFovDeg, double weaponFovDeg);
// Source keeps its FOV settings (fov_desired, m_iDefaultFOV) as the
// horizontal FOV of a 4:3 view and widens them for the screen's aspect before
// the view is drawn: `fov4x3` widened the same way for a `width` by `height`
// view, in degrees.
double WidenedFov(double fov4x3, int width, int height);
// Moves a thing at `origin` and `angles` by the rigid move taking the camera
// `from` onto the camera `to`, so `to` draws it where `from` drew it before.
void CarryPose(const Vec3& fromOrigin, const Rot& fromAngles, const Vec3& toOrigin, const Rot& toAngles, Vec3& origin, Rot& angles);
// The held weapon posed at `origin` and `angles` from the clean eye `eye`,
// `eyeAngles`, moved so the posed view shows it where the turned weapon pass
// (WeaponPassAngles) would. The posed view is `last`'s, as it stood to that
// frame's clean eye, laid on this eye; `last` has fov and fovViewmodel set and
// apart.
void CarryViewModel(const FrameViews& last, const Vec3& eye, const Rot& eyeAngles, Vec3& origin, Rot& angles);
// A Source Quaternion (x, y, z, w) as forward, right and up, and back
// (QuaternionMatrix's columns are forward, left and up).
void QuaternionAxes(const double q[4], Vec3& forward, Vec3& right, Vec3& up);
void AxesQuaternion(const Vec3& forward, const Vec3& right, const Vec3& up, double q[4]);
// The flashlight's origin moved onto the drawn view's axis. The game sets its
// light back from the eye along the light's own forward (Source's flashlight
// backs off from what is close in front of it), so a light turned further than
// the view sits off to the side of the eye. `origin` and `forward` are the light the game made,
// `eye` the eye it was handed and `viewForward` the drawn view's forward: the
// distance it was set back along `forward` is laid along `viewForward` instead.
// The light keeps its own forward. Unchanged when it was not set back.
Vec3 LightOnViewAxis(const Vec3& origin, const Vec3& forward, const Vec3& eye, const Vec3& viewForward);

// Source's world and the neutral frame (centimetres, X forward, Y right, Z up,
// pitch up, yaw right) the pose path works in.
Vec3 ToNeutral(const Vec3& sourceOrigin);
Rot ToNeutral(const Rot& sourceAngles);
Vec3 ToSource(const Vec3& neutralOrigin);
// A direction, which keeps its length: the axes turn, the units do not change.
Vec3 ToSourceDirection(const Vec3& neutralDirection);
Rot ToSource(const Rot& neutralAngles);

}  // namespace uht::source
