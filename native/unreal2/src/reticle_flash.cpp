// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// [reticle] flash_clip: a clip of a gameswf movie (BioShock's HUD), moved
// through the movie's own set_variable by where the clean aim lands in the
// drawn view, in the clip's units, from where the movie places it. The root
// sprite is looked for again whenever the movie's movie_interface changes (a
// level or HUD load makes a new one), never kept across that. With the view
// not turned off the clean one, the clip is put back once and then left to the
// game. The clip is placed in the picture the scene node draws, by how the
// movie reports it is displayed each frame; where FlashDisplayWhy knows no
// place for the movie, the clip stays where the game puts it.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "reticle_kinds.h"
#include "session.h"
#include "swf_root.h"

namespace uht::ue2::reticle::flash {
namespace {

namespace log = cameraunlock::logging;

// How far off its place the clip must be put to be logged as moved (the clip's units).
constexpr double kMoveLogged = 0.5;

// gameswf's set_variable, the FlashMovie playing the clip, and the root
// sprite set_variable is called on.
struct State {
    std::uintptr_t setVariable = 0, movie = 0, movieRoot = 0, root = 0;
    std::optional<Property> movieInterface;
    // The movie_root vtable the display report was looked for in, what was found, and what it last said.
    std::uintptr_t displayTable = 0, displayRect = 0;
    std::optional<SwfViewportFields> displayFields;
    double displayLogged[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    bool moved = false, logged = false, placed = false;
    std::string why;
};
State g;

// Finds the movie and its root sprite; why not, when there is none to move.
std::string FindRoot(const FlashClip& f) {
    const Reflection& r = session::Refl();
    if (!g.movie || r.Name(g.movie) != f.movie) {
        g.movie = r.FindObject("FlashMovie", f.movie);
        g.movieRoot = g.root = 0;
        if (g.movie && !g.movieInterface) g.movieInterface = r.FindProperty(r.Class(g.movie), "movie_interface");
    }
    if (!g.movie) return "no FlashMovie " + f.movie;
    if (!g.movieInterface) return "FlashMovie has no movie_interface";
    const std::uintptr_t movieRoot = Ptr(g.movie + g.movieInterface->offset);
    if (movieRoot != g.movieRoot) {
        g.movieRoot = movieRoot;
        g.root = movieRoot ? SwfRoot(movieRoot, g.setVariable) : 0;
        g.placed = false;
    }
    if (!movieRoot) return f.movie + " is not loaded";
    if (!g.root) return f.movie + "'s movie hands set_variable to no object this backend can tell";
    return {};
}

void MoveTo(const FlashClip& f, double x, double y) {
    char path[256], value[32];
    const auto set = [&](const std::string& clip, const char* member, double v) {
        std::snprintf(path, sizeof(path), "%s.%s", clip.c_str(), member);
        std::snprintf(value, sizeof(value), "%.2f", v);
        SetSwfVariable(g.setVariable, g.root, path, value);
    };
    set(f.clip, "_x", x);
    set(f.clip, "_y", y);
    if (f.also.empty()) return;
    set(f.also, "_x", f.alsoX + (x - f.x));
    set(f.also, "_y", f.alsoY + (y - f.y));
}

// The movie's display as its movie_root reports it; why not, when it does not.
std::optional<scene::MovieDisplay> Display(std::string& why) {
    const std::uintptr_t table = Ptr(g.movieRoot);
    if (table != g.displayTable) {
        g.displayTable = table;
        g.displayRect = SwfDisplayRect(g.movieRoot);
        g.displayFields = g.displayRect ? std::nullopt : FindSwfViewportFields(g.movieRoot);
    }
    if (!g.displayRect && !g.displayFields) {
        why = "the movie's movie_root has no one virtual that reports its display (eight out-pointers) or sets its viewport, so where the "
              "movie lies on the screen is not known";
        return std::nullopt;
    }
    const SwfDisplay d = g.displayRect ? ReadSwfDisplay(g.displayRect, g.movieRoot) : ReadSwfDisplay(*g.displayFields, g.movieRoot);
    const double shown[8] = {double(d.x), double(d.y), double(d.width), double(d.height), double(d.x0), double(d.x1), double(d.y0), double(d.y1)};
    if (!std::equal(shown, shown + 8, g.displayLogged)) {
        std::copy(shown, shown + 8, g.displayLogged);
        log::Line("reticle: the movie is displayed %d by %d at %d, %d, showing its twips %d..%d across and %d..%d down", d.width, d.height, d.x,
                  d.y, d.x0, d.x1, d.y0, d.y1);
    }
    return scene::MovieDisplay{double(d.width), double(d.height), double(d.x0), double(d.x1), double(d.y0), double(d.y1), double(d.x), double(d.y)};
}

void Rest(const FlashClip& f) {
    if (!g.placed) return;
    MoveTo(f, f.x, f.y);
    g.placed = false;
}

}  // namespace

void Start(std::uintptr_t setVariable) { g.setVariable = setVariable; }

void Place(const PosedView& view, const scene::Tangents& picture) {
    const FlashClip& f = *session::GameProfile().reticle->flash;
    const std::string rootWhy = FindRoot(f);
    // A movie that is not loaded draws no crosshair to leave off the aim.
    const bool unloaded = !g.movie || (g.movieInterface && !g.movieRoot);
    std::string why = rootWhy;
    std::optional<scene::MovieDisplay> display;
    if (why.empty()) {
        display = Display(why);
        if (display) why = scene::FlashDisplayWhy(*display, picture);
    }
    if (why != g.why || !g.logged) {
        g.logged = true;
        g.why = why;
        if (why.empty()) log::Line("reticle: moving %s in %s", f.clip.c_str(), f.movie.c_str());
        else if (unloaded) log::Line("reticle: %s", why.c_str());
        else log::Line("reticle: %s is not moved, so it stays where the game puts it: %s", f.clip.c_str(), why.c_str());
        if (why.empty() || unloaded) hold::Ready("crosshair");
        else hold::Missing("crosshair", why);
    }
    if (!rootWhy.empty()) return;
    if (!why.empty() || (view.cleanEye == view.eye && view.clean == view.drawn)) {
        Rest(f);
        return;
    }
    const std::optional<scene::ClipPlace> to = scene::FlashDisplayPlace(view, AimReach(), picture, *display, f.x, f.y, f.height);
    if (!to) {
        Rest(f);
        hold::HoldBriefly("crosshair", "the clean aim is behind the drawn view");
        return;
    }
    MoveTo(f, to->x, to->y);
    g.placed = true;
    if (!g.moved && (std::abs(to->x - f.x) > kMoveLogged || std::abs(to->y - f.y) > kMoveLogged)) {
        g.moved = true;
        log::Line("reticle: %s first moved off its place, to %.1f, %.1f", f.clip.c_str(), to->x, to->y);
    }
}

void PutBack() {
    if (!g.placed) return;
    const FlashClip& f = *session::GameProfile().reticle->flash;
    g.placed = false;
    const std::string why = FindRoot(f);
    if (!why.empty()) {
        log::Line("reticle: %s is not put back where the movie places it: %s", f.clip.c_str(), why.c_str());
        return;
    }
    MoveTo(f, f.x, f.y);
    log::Line("reticle: %s put back where the movie places it, %.1f, %.1f", f.clip.c_str(), f.x, f.y);
}

void LevelChanged() {
    g.movie = g.movieRoot = g.root = g.displayTable = g.displayRect = 0;
    g.placed = false;
}

#ifdef UHT_DEV_INPUT
std::uintptr_t SetVariable() { return g.setVariable; }
#endif

}  // namespace uht::ue2::reticle::flash
