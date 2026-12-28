// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gfx_movie.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>

namespace uht::reticle {
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

const char* const kSides[] = {"X", "Y", "Width", "Height"};

// "X IntProperty +0x0 4, ..." for a refusal that says what the function takes.
std::string Describe(const cu::Reflection& refl, std::uintptr_t function) {
    std::string out;
    for (const cu::Field& f : refl.Properties(function)) {
        char line[160];
        std::snprintf(line, sizeof line, "%s%s %s +0x%x %d", out.empty() ? "" : ", ", f.name.c_str(), f.type.c_str(),
                      static_cast<unsigned>(f.offset), f.size);
        out += line;
    }
    return out;
}

// The function takes the viewport as four int32 parameters X, Y, Width and
// Height, as UGFxMoviePlayer's GetViewport and SetViewport are declared.
bool TakesRect(const cu::ScriptFunction& fn) {
    for (const char* side : kSides) {
        try {
            const cu::Field& f = fn.Param(side);
            if (f.type != "IntProperty" || f.size != 4) return false;
        } catch (const std::logic_error&) {
            return false;
        }
    }
    return true;
}

}  // namespace

MovieMover::MovieMover(const ue::Discovery& discovery, const cu::Reflection& refl, const profile::Reticle& reticle)
    : d_(discovery), refl_(refl), reticle_(reticle), screen_(refl, discovery.processEvent) {
    std::string classes;
    for (const std::string& m : reticle_.movies) classes += (classes.empty() ? "" : ", ") + m;
    log::Line("reticle: moving the viewport of every %s Scaleform movie, aim traced up to %.0f m out", classes.c_str(),
              reticle_.distanceCm / 100.0);
}

bool MovieMover::ClassMatches(std::uintptr_t cls) {
    if (const auto it = classMatches_.find(cls); it != classMatches_.end()) return it->second;
    const bool match = cu::ClassMatches(d_.objects, refl_, cls, reticle_.movies);
    classMatches_.emplace(cls, match);
    return match;
}

void MovieMover::Sweep() {
    const cu::Objects& o = d_.objects;
    const bool ended = pace_.Step(cu::ObjectCount(*o.mem, o.array), cu::SweepNowUs, [&](std::int32_t from, std::int32_t to) {
        std::array<std::uintptr_t, cu::kSweepBlock> block;
        cu::ObjectsAt(*o.mem, o.array, from, to, block.data());
        for (std::int32_t i = from; i < to; ++i) {
            const std::uintptr_t obj = block[static_cast<std::size_t>(i - from)];
            if (!obj) continue;
            const std::uintptr_t cls = o.Class(obj);
            if (!cls || !ClassMatches(cls)) continue;
            if (o.IsTemplate(obj)) continue;
            found_.emplace_back(obj, i);
            // A new one is moved from now, not from the end of the pass.
            if (std::none_of(movies_.begin(), movies_.end(), [&](const Movie& m) { return m.object == obj && m.index == i; }))
                movies_.push_back(Movie{obj, i});
        }
    });
    if (!ended) return;
    // A movie already known keeps its state as it stands now, not as it stood
    // when the pass reached it: the sets made since are what it reads back.
    std::vector<Movie> movies;
    for (const auto& [obj, index] : found_) {
        Movie m{obj, index};
        for (const Movie& known : movies_)
            if (known.object == obj && known.index == index) m = known;
        movies.push_back(m);
    }
    movies_.swap(movies);
    found_.clear();
    if (movies_.size() != reported_) {
        reported_ = movies_.size();
        log::Line("reticle: %zu crosshair movie%s live", reported_, reported_ == 1 ? "" : "s");
    }
}

bool MovieMover::Bind(std::uintptr_t movie) {
    if (bound_) return true;
    if (bindFailed_) return false;
    const cu::Objects& o = d_.objects;
    std::uintptr_t player = 0;
    for (std::uintptr_t c = o.Class(movie); c && !player; c = refl_.Super(c))
        if (o.Name(c) == "GFxMoviePlayer") player = c;
    try {
        if (!player) throw std::runtime_error(o.Name(o.Class(movie)) + " is not a GFxMoviePlayer");
        const std::string base = o.PathName(player);
        getViewport_ = cu::ScriptFunction(refl_, d_.processEvent, base + ":GetViewport");
        setViewport_ = cu::ScriptFunction(refl_, d_.processEvent, base + ":SetViewport");
        if (!TakesRect(getViewport_) || !TakesRect(setViewport_))
            throw std::runtime_error(base + " GetViewport takes " + Describe(refl_, o.FindPath(base + ":GetViewport")) +
                                     " and SetViewport " + Describe(refl_, o.FindPath(base + ":SetViewport")) +
                                     "; four int32s X, Y, Width and Height are what is moved");
        log::Line("reticle: the movies are placed through %s:SetViewport and read back through GetViewport", base.c_str());
        bound_ = true;
    } catch (const std::exception& e) {
        hold::Missing("crosshair", std::string("the crosshair movie cannot be placed: ") + e.what());
        bindFailed_ = true;
    }
    return bound_;
}

MovieMover::Rect MovieMover::Viewport(std::uintptr_t movie) const {
    cu::ScriptFunction::Frame f(getViewport_);
    f.Call(movie);
    return {f.Get<std::int32_t>("X"), f.Get<std::int32_t>("Y"), f.Get<std::int32_t>("Width"), f.Get<std::int32_t>("Height")};
}

void MovieMover::Place(Movie& m, const Rect& r) {
    if (r == m.place.set) return;
    cu::ScriptFunction::Frame f(setViewport_);
    f.Set("X", r.x);
    f.Set("Y", r.y);
    f.Set("Width", r.w);
    f.Set("Height", r.h);
    f.Call(m.object);
    m.place.set = r;
    m.place.sets.Add(r);
}

void MovieMover::Clear() {
    if (!bound_) return;
    for (Movie& m : movies_)
        if (m.place.homed && cu::Live(d_.objects, m.object, m.index)) Place(m, m.place.home);
}

void MovieMover::Update(std::uintptr_t controller, const cu::FVector& aim) {
    bool projected = false;
    PlaceAll(controller, [&](const MoviePlace& p, double width, double height) {
        // An aim the head has turned out of view holds the mark at the frame's edge.
        if (const auto at = std::exchange(projected, true) ? std::nullopt : screen_.Project(controller, aim)) {
            const double halfW = width / 2, halfH = height / 2;
            const double x = (*at)[0] - halfW;
            const double y = (*at)[1] - halfH;
            lastX_ = x < -halfW ? -halfW : x > halfW ? halfW : x;
            lastY_ = y < -halfH ? -halfH : y > halfH ? halfH : y;
        }
        return MovieMoved(p.home, p.perPixel, lastX_, lastY_);
    });
}

void MovieMover::PutAway(std::uintptr_t controller) {
    PlaceAll(controller, [](const MoviePlace& p, double width, double) { return p.Away(width); });
}

void MovieMover::PlaceAll(std::uintptr_t controller, const std::function<Rect(const MoviePlace&, double, double)>& to) {
    if (bindFailed_) return;
    Sweep();
    for (const Movie& m : movies_)
        if (!cu::Live(d_.objects, m.object, m.index)) pace_.Soon();
    if (movies_.empty()) return;
    if (!Bind(movies_.front().object)) return;

    const std::array<double, 2> size = screen_.Size(controller);
    const double width = size[0], height = size[1];
    if (!(width > 0 && height > 0)) return;

    for (Movie& m : movies_) {
        if (!cu::Live(d_.objects, m.object, m.index)) continue;
        const Rect now = Viewport(m.object);
        if (!(now.w > 0 && now.h > 0)) continue;
        const Rect before = m.place.home;
        const bool homed = m.place.homed;
        switch (m.place.See(now, width, height)) {
        case MoviePlace::Read::Kept: break;
        case MoviePlace::Read::NotCentred:
            if (now != m.refusedAt)
                log::Line("reticle: %s's viewport is %d,%d %dx%d on a %.0fx%.0f screen, not centred, so it is not moved",
                          d_.objects.Name(m.object).c_str(), now.x, now.y, now.w, now.h, width, height);
            // One this moved, read back past what the history holds, goes
            // home rather than stay where the head last put it.
            if (homed) Place(m, before);
            m.refusedAt = now;
            m.place = {};
            continue;
        case MoviePlace::Read::NewHome:
            log::Line("reticle: %s's viewport is %d,%d %dx%d on a %.0fx%.0f screen, %.4f of its units a pixel",
                      d_.objects.Name(m.object).c_str(), now.x, now.y, now.w, now.h, width, height, m.place.perPixel);
            break;
        }
        Place(m, to(m.place, width, height));
    }
}

}  // namespace uht::reticle
