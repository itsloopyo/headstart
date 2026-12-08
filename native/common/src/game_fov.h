// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include <cameraunlock/camera/fov_axis.h>
#include <cameraunlock/camera/zoom_reference.h>

// The player's GameFov: the field of view the game is drawn at, in VERTICAL degrees,
// 0 for the game's own (cameraunlock-core data/config-schema.json, [View] GameFov).
//
// Set, it replaces the game's un-zoomed FOV, and every FOV the game draws at keeps its
// ratio to that one: a scope drawn at half the tangent of the game's setting is drawn at
// half the tangent of the player's. So zoom compensation, which scales the pose by the
// tangent of the drawn FOV over the tangent of the un-zoomed one, gives the same factor
// either way, and a backend hands PoseApplier::Compute the game's own FOV as before. What
// the backend draws, and every reticle or marker it projects, takes the FOV Draw returns.
//
// It applies whatever the gates and the toggle say: it is the picture's FOV, not part of
// the head pose, and changing it as a menu opens would be a jump the game never makes.
namespace uht::view {

// The player's GameFov, vertical degrees, 0 for the game's own. Any thread; Trackers sets
// it from the config at load and on every reread.
void SetGameFov(double verticalDeg);
double GameFov();
// GameFov changes since load, for a backend that caches anything built from the FOV.
std::uint32_t GameFovRevision();

// One view's FOV override: what the backend draws at, from the game's own FOV each frame.
// The game's un-zoomed FOV is its setting where the backend reads one (SetBase), else the
// FOV it was drawn at for longest outside aiming (ZoomReference), as zoom compensation
// takes it. Not thread safe: one per view, stepped on the thread that draws it.
class FovOverride {
public:
    // `what` names this view in the log ("the view", "player 2's view"). `keep` is the
    // profile's [view] keep_game_fov: why the game's own FOV is drawn whatever GameFov says,
    // "" to let GameFov apply. Kept, Draw still learns the un-zoomed FOV (Base) and returns
    // the game's own, so zoom compensation runs against the game's FOV as before.
    FovOverride(std::string what, std::string keep) : what_(std::move(what)), keep_(std::move(keep)) {}

    // The game's FOV setting on the engine's axis, read this frame; 0 when it did not read.
    void SetBase(double deg) { base_ = deg; }
    // Forgets the FOVs counted so far, for a view whose picture changed shape.
    void ResetReference() { reference_ = {}; }

    // A first person drawn at its own fixed FOV (`ownDeg` on the engine's axis, 0 for none),
    // and how far the view is at it (`share`: 0 at the game camera, 1 at the eye, the swoop's
    // flight::Share between). That FOV does not zoom, so with any share it is kept out of the
    // reference, and the un-zoomed FOV GameFov replaces goes from the game's to it by the
    // share, eased on the tangent as the swoop eases the FOV: the drawn FOV does not jump
    // where a flight starts or lands.
    void SetOwn(double ownDeg, double share) {
        own_ = ownDeg;
        share_ = share < 0 ? 0 : share > 1 ? 1 : share;
    }

    // The FOV to draw this frame on `axis` for the game's own `gameDeg` on that axis, in a
    // picture `aspect` wide. `aiming` keeps a scope, or a camera a gate holds, out of the
    // reference, which counts the time between calls (at most 0.1 s each, so a pause counts
    // as a frame). Returns `gameDeg` while GameFov is 0, while the profile keeps the game's
    // FOV, or while aiming with no base known, and logs each change of what it draws.
    double Draw(double gameDeg, bool aiming, ::cameraunlock::camera::FovAxis axis, double aspect);
    // The same with the time since the last call given, for a test.
    double DrawFor(double seconds, double gameDeg, bool aiming, ::cameraunlock::camera::FovAxis axis, double aspect);

    // The last Draw's base, on the engine's axis; 0 before one is known.
    double Base() const { return lastBase_; }

private:
    std::string what_;
    std::string keep_;
    double base_ = 0;
    double own_ = 0;
    double share_ = 0;
    double lastBase_ = 0;
    ::cameraunlock::camera::ZoomReference reference_;
    std::int64_t lastUs_ = 0;
    // What was last logged, so a line is written only when the picture's FOV changes.
    double loggedTarget_ = -1;
    double loggedBase_ = -1;
    bool loggedUnread_ = false;
};

}  // namespace uht::view
