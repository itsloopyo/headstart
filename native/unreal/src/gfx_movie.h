// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include "profile.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_reflection.h>
#include <cameraunlock/unreal/ue_screen.h>

// Moves a crosshair that is a Scaleform movie of its own (UE4's ScaleformUI
// plugin), for a game whose profile names the movie player's class: Dead
// Island 2 draws its reticle as SWF_HUD_Reticle in a BP_GFxMoviePlayer_Reticle_C
// whose viewport is a small square at the middle of the screen. The whole
// viewport is moved through the player's own GFxMoviePlayer::SetViewport, so
// the movie draws where the shot lands and nothing of it is redrawn.
//
// The viewport the game gave the movie is its home, and the home of a
// crosshair is centred on the screen: so the middle of the home, in whatever
// units the movie's viewport is in, is the middle of the screen, and the ratio
// of the two is the units per pixel. A home that is not centred is left where
// the game put it, named in the log, rather than moved by a guess. A viewport
// the game sets again (the window resized) is a new home.
namespace uht::reticle {

namespace cu = ::cameraunlock::unreal;

// A movie's viewport, in the units its player's GetViewport and SetViewport use.
struct MovieRect {
    std::int32_t x = 0, y = 0, w = 0, h = 0;
    bool operator==(const MovieRect& o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
    bool operator!=(const MovieRect& o) const { return !(*this == o); }
};

// The movie's units per screen pixel, read off a home centred on a screen of
// `width` x `height` pixels; 0 for a home whose middle is not the screen's,
// across and down on one scale within 2%.
inline double MovieUnitsPerPixel(const MovieRect& home, double width, double height) {
    if (!(width > 0 && height > 0 && home.w > 0 && home.h > 0)) return 0;
    const double perX = (home.x + home.w / 2.0) / (width / 2);
    const double perY = (home.y + home.h / 2.0) / (height / 2);
    if (!(perX > 0) || std::fabs(perX - perY) > 0.02 * perX) return 0;
    return perX;
}

// The home moved by (dx, dy) screen pixels.
inline MovieRect MovieMoved(const MovieRect& home, double perPixel, double dx, double dy) {
    return {home.x + static_cast<std::int32_t>(std::lround(dx * perPixel)),
            home.y + static_cast<std::int32_t>(std::lround(dy * perPixel)), home.w, home.h};
}

// The viewports set lately. GetViewport reads back what SetViewport was given
// a frame or more before, and a unit or so off it: in Dead Island 2 a set
// y of 276 read back 275, and while the head turned an x a few sets old. So a
// viewport is the game's own only when it is within kSlack of none of them, or
// the moved home would be taken for a new home and moved again.
class MovieSetHistory {
public:
    void Add(const MovieRect& r) {
        recent_[next_] = r;
        next_ = (next_ + 1) % recent_.size();
        if (count_ < recent_.size()) ++count_;
    }
    bool Holds(const MovieRect& r) const {
        const auto close = [](std::int32_t a, std::int32_t b) { return a - b <= kSlack && b - a <= kSlack; };
        for (std::size_t i = 0; i < count_; ++i) {
            const MovieRect& s = recent_[i];
            if (close(s.x, r.x) && close(s.y, r.y) && close(s.w, r.w) && close(s.h, r.h)) return true;
        }
        return false;
    }
    static constexpr std::int32_t kSlack = 2;
    void Reset() { count_ = next_ = 0; }

private:
    std::array<MovieRect, 16> recent_{};
    std::size_t next_ = 0, count_ = 0;
};

// One movie's place: the home the game gave it, and what was set here since.
struct MoviePlace {
    bool homed = false;
    MovieRect home;
    double perPixel = 0;
    MovieRect set;  // the viewport last set here
    MovieSetHistory sets;

    enum class Read { Kept, NewHome, NotCentred };
    // The viewport as it reads now, on a screen of `width` x `height` pixels. One that is neither the home nor set here is
    // the game's own: a new home, or not a crosshair's.
    Read See(const MovieRect& now, double width, double height) {
        if (homed && now == home) set = now;  // the game may have put it back
        if (homed && (now == home || sets.Holds(now))) return Read::Kept;
        const double per = MovieUnitsPerPixel(now, width, height);
        if (!(per > 0)) return Read::NotCentred;
        *this = {true, now, per, now, {}};
        return Read::NewHome;
    }
    // Whole, off the right of a screen `width` pixels across.
    MovieRect Away(double width) const { return MovieMoved(home, perPixel, 1.5 * width, 0); }
};

class MovieMover {
public:
    // Throws when UMG's projection functions are not loaded.
    MovieMover(const ue::Discovery& discovery, const cu::Reflection& refl, const profile::Reticle& reticle);

    // Game thread, once a frame, after the view is decided: places every
    // crosshair movie where `aim` lands in the view being drawn.
    void Update(std::uintptr_t controller, const cameraunlock::unreal::FVector& aim);

    double DistanceCm() const { return reticle_.distanceCm; }

    // Game thread, once a frame that shows a mark of ours instead: every crosshair movie with a home is off the screen until the next
    // Update or Clear.
    void PutAway(std::uintptr_t controller);

    // Puts every moved movie back on its home, for a frame that takes no pose.
    void Clear();

private:
    using Rect = MovieRect;
    struct Movie {
        std::uintptr_t object = 0;
        std::int32_t index = -1;
        MoviePlace place;
        Rect refusedAt;  // the last uncentred viewport named in the log
    };

    void Sweep();
    // Finds the movies and their homes, and sets each to what `to` makes of its place on a screen of that size.
    void PlaceAll(std::uintptr_t controller, const std::function<Rect(const MoviePlace&, double width, double height)>& to);
    bool ClassMatches(std::uintptr_t cls);
    // GetViewport and SetViewport, found off the first movie's own class.
    bool Bind(std::uintptr_t movie);
    Rect Viewport(std::uintptr_t movie) const;
    void Place(Movie& m, const Rect& r);

    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    profile::Reticle reticle_;
    cu::Screen screen_;
    cu::ScriptFunction getViewport_;
    cu::ScriptFunction setViewport_;
    bool bound_ = false;
    bool bindFailed_ = false;

    std::vector<Movie> movies_;
    std::vector<std::pair<std::uintptr_t, std::int32_t>> found_;  // the pass in progress: object, index
    cu::SweepPace pace_;
    std::size_t reported_ = static_cast<std::size_t>(-1);
    double lastX_ = 0, lastY_ = 0;  // where the aim lands, in viewport pixels off the centre
    std::unordered_map<std::uintptr_t, bool> classMatches_;
};

}  // namespace uht::reticle
