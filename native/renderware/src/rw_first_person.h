// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "rw_math.h"
#include "rw_profile.h"
#include "rw_skeleton.h"
#include "rw_types.h"
#include "swoop.h"

// First person (the profile's [first_person]): the eye at the player's head,
// the head hidden while the view is there, the camera swooping between the
// game's camera and the eye, and the body turned to the view. Draw thread only,
// but for Switch::Flip.
namespace uht::rw::first_person {

// Bully's packed RpHAnimHierarchy: where it keeps its node count, matrices
// and node infos, and their sizes, are read off the game's matrix update (the
// profile's [layout]). Each matrix is packed (rw_packed.h), its position the
// tenth float on.
namespace hier {
inline constexpr std::size_t kPosition = 9 * sizeof(float);
inline constexpr int kMostNodes = 256;
// Enough to read the count, the matrices and the node infos.
inline std::size_t Extent() {
    const Layout& l = CurrentLayout();
    return std::max({l.hierarchyCount, l.hierarchyMatrices, l.hierarchyNodes}) + 4;
}
}  // namespace hier

// The clock first person reads, in milliseconds. nullptr puts back steady_clock.
void SetClock(double (*nowMs)());

// The way the view faces along the ground (about the world's up, z or y as
// the profile's [world] up says), unit length: its forward, or, looking
// straight down or up, its up turned the way the forward leans.
V3 Heading(const CameraAxes& view);

// A heading in radians as the game keeps a ped's: with z up 0 faces +y,
// turning toward -x; with y up 0 faces +z, turning toward +x (Ground).
double HeadingRadians(const V3& along);

// `from` turned toward `to` the short way round, by at most `most` (radians).
double TurnToward(double from, double to, double most);

// The eye: `offsetM` (right, up, ahead, in metres) from the head, laid on the
// view's heading and the world's up, in game units.
V3 EyeAt(const V3& head, const CameraAxes& view, const double offsetM[3], double unitsPerMetre);

// `a` turned by `radians` about the world's z through `pivot` (counterclockwise
// seen from above, as a heading grows). Z up only: a y-up profile turns no body.
Affine TurnAboutZ(const Affine& a, double radians, const V3& pivot);

// `a` with its axes collapsed to nothing at its own position: what draws there
// draws as a point.
Affine Collapsed(const Affine& a);

// The view's own look: a heading in radians as HeadingRadians gives it, and a
// pitch in radians, up from level.
struct Look {
    double heading = 0, pitch = 0;
};

// The look along `view`, its pitch kept at most kLookPitchLimitDeg from level.
Look LookAlong(const CameraAxes& view);

// `look` turned by a mouse that moved `dx` counts right and `dy` toward the
// player, `degreesPerCount` each: right turns right, forward looks up (down
// with `invert`). The pitch stops at kLookPitchLimitDeg from level.
Look Turned(const Look& look, double dx, double dy, double degreesPerCount, bool invert);

// The camera at `eye` looking along `look`, level across.
CameraAxes AxesOf(const Look& look, const V3& eye);

// Writes the level direction from `view`'s forward back toward its eye at
// each look_behind offset in the object look_behind_object holds now, when
// that object is there and its vtable is look_behind_vtable's. Empty when
// written (or when the section names no look_behind), else why nothing was.
std::string WriteBehind(const profile::FirstPerson& section, const CameraAxes& view);

// The player's skeleton as one kind of head reads it.
class Skeleton {
public:
    virtual ~Skeleton() = default;
    // The head's place as the game last posed it; empty when read, else why not.
    virtual std::string Head(V3& out) = 0;
    // The body's heading (radians, as HeadingRadians); empty when read, else why not.
    virtual std::string Body(double& heading) = 0;
    // Draws the body turned by `turn` radians about the head and, with `hide`,
    // the head and all below it shrunk to the head's place. Empty when done,
    // else why not; a second Dress before Undress does nothing.
    virtual std::string Dress(bool hide, double turn) = 0;
    // Puts back what Dress wrote, where the game has not written its own since.
    virtual void Undress() = 0;
};

// The skeleton for the section's kind of head.
std::unique_ptr<Skeleton> MakeSkeleton(const profile::FirstPerson& section);

class Player {
public:
    Player(const profile::FirstPerson& section, double unitsPerMetre);

    const profile::FirstPerson& Section() const { return section_; }

    // Whether the game's own camera is up (every `while` path).
    bool Allowed() const;
    // Whether the view stands out at the game's camera now (any `out_while` path).
    bool Out() const;

    // The eye for `view` (the game's camera this frame), in game units; false
    // when the player's head cannot be read now.
    bool Eye(const CameraAxes& view, V3& eye);

    // Draws the body turned toward `view`'s heading by `share` of the way
    // (with `turn_body_while`) and, with `hide`, the head hidden, once the game
    // has posed this frame's skeleton; true when something is drawn turned or
    // hidden. Undress puts back what still holds what was written.
    bool Dress(const CameraAxes& view, bool hide, double share);
    void Undress();

    // While the player stands still, turns the body toward the view's heading
    // by at most what `seconds` allow. Nothing without a profile `face`.
    void Face(const CameraAxes& view, double seconds);

private:
    bool Position(V3& out) const;

    profile::FirstPerson section_;
    double unitsPerMetre_;
    std::unique_ptr<Skeleton> skeleton_;
    bool dressed_ = false;
    // Where the player stood when the head was last read: the game posed
    // the skeleton from there.
    bool havePrevious_ = false;
    V3 previous_{};
    std::int64_t previousAtMs_ = 0;
    // Where the player stood at the last Face, for its speed.
    bool haveStood_ = false;
    V3 stood_{};
    // The heading the last Face set; read back changed, the game is turning
    // the body itself (a fight, a ladder, a script) and Face leaves it alone.
    bool wrote_ = false;
    float wroteHeading_ = 0;
    std::int64_t gameTurnsUntilMs_ = 0;
    // Why the eye, the dressing or the turn last failed, logged as it changes.
    std::string eyeWhy_, dressWhy_, turnWhy_;
    bool loggedFace_ = false;
    bool loggedGameTurns_ = false;
    bool loggedTurned_ = false;
};

// First person switched on and off by the player, with the swoop between.
class Switch {
public:
    Switch(const profile::FirstPerson& section, double unitsPerMetre);

    // Any thread.
    void Flip();
    bool On() const { return on_.load(); }

    // A frame drawn with no Frame: nothing is moved, turned or hidden in it.
    void Skip() { moved_ = hideHead_ = false; }

    // Puts the profile's `hold` values back, as Frame does when the eye is no
    // longer where the view is going: for a draw that reaches no Frame, and
    // for when nothing is drawn through the hooks any more. Any thread.
    void LetGo() { Hold(false); }

    // True, with the view's heading along the ground (radians, as
    // HeadingRadians), while the eye is where the last Frame's view was going.
    // Any thread.
    bool AtEye(float& heading) const {
        heading = eyeHeading_.load();
        return atEye_.load();
    }

    // Where this frame is drawn from before the head pose, in the shared frame:
    // the eye while first person is on and the game's own camera is up, the
    // camera flying between the game's camera and the eye for a while after the
    // player switches (or `out_while` changes), else the game's camera (`eye`,
    // `rot`), which a gate (`held`), a camera of the game's own or a head that
    // cannot be read cuts back to at once. True when it moved the view off the
    // game's camera.
    bool Frame(const CameraAxes& game, const std::string& held, double fov, Vec3& eye, Rot& rot);

    // After Frame: whether the view was moved, and whether the head goes (once
    // the camera is all but at the eye).
    bool Moved() const { return moved_; }
    bool HideHead() const { return hideHead_; }
    // After Frame: true with `clean` set (the game's camera position, looking
    // along the view's own look) while the eye is drawn and the mouse turns
    // the view itself, for the game's camera frame and look_behind to hold.
    bool Steers(CameraAxes& clean) const;

    // Dresses the skeleton for the last Frame, once the game has posed it (the
    // body turned by the flight's share, the head hidden with HideHead);
    // nothing when the view did not move. True when something is drawn turned
    // or hidden. Undress puts it back.
    bool Dress();
    void Undress();

private:
    // Turns the look by this frame's mouse, starting it from `game` when it
    // was not running; false (and the look stopped) when the view does not
    // turn itself now.
    bool StepLook(const CameraAxes& game);
    void StopLook();
    // Marks whether the eye is where the view is going. Sets each `hold`
    // value while it is, and puts back what it read before when not, where it
    // still holds what was set.
    void Hold(bool on);

    Player player_;
    double cmPerUnit_;
    std::atomic<bool> on_;
    flight::Flight flight_;
    // The axes the eye looks along this frame: the look's, or the game's camera's.
    CameraAxes view_{};
    bool looking_ = false;
    Look look_{};
    bool steers_ = false;
    V3 gameEye_{};
    std::string lookWhy_;
    bool moved_ = false;
    bool hideHead_ = false;
    double share_ = 0;
    bool fromEye_ = false;
    double facedAtMs_ = 0;
    double heldSinceMs_ = 0;
    std::atomic<float> eyeHeading_{0};
    // Written under holdLock_, since LetGo may come from another thread:
    // atEye_, and where each `hold` value lies and what it read as it was set
    // (empty while none is held).
    std::mutex holdLock_;
    std::atomic<bool> atEye_{false};
    struct Held {
        std::uint8_t* at;
        std::uint8_t before;
    };
    std::vector<Held> held_;
    std::string holdWhy_;
    bool loggedHold_ = false, loggedPutBack_ = false, loggedKept_ = false;
};

}  // namespace uht::rw::first_person
