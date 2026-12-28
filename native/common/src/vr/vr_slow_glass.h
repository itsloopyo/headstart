// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

#include <cameraunlock/logging/file_log.h>

#include "vr_view.h"

// The glass of vr_glass.h costs the engine one more view, and a game that cannot draw it in time is worse in a headset than
// one with no glass. This leaves the glass out when it takes the game under half the headset's rate for a second.
namespace uht::vr {

class SlowGlass {
public:
    struct Drop {
        double pictures, frames;  // a second, in the second that decided it
        bool forGood;             // until VR is switched off and on, or the game is started again
    };

    // Once a frame of play inside the headset. `through` is whether the player looks through a glass, `frame` the id of the
    // newest View, which goes up by one for each of the headset's frames, and `ups` counts how often VR came on.
    // `pictures` counts those the graphics card has finished, each from a newer View than the one before: what the headset
    // could show as new, and not what the game made. What it did show, only HeadStart's app knows.
    // Answers whether to draw the glass.
    bool Update(bool through, std::uint64_t frame, std::uint64_t pictures, std::uint64_t ups, double nowMs) {
        dropped_.reset();
        if (ups != ups_) {
            *this = {};
            ups_ = ups;
        }
        if (through != through_) {
            // A glass that was seen to keep up makes the next drop the first again.
            if (!through && !out_ && slow_ == 0 && good_ >= kQuarters) drops_ = 0;
            through_ = through;
            out_ = through && drops_ >= kMostDrops;
            raisedMs_ = nowMs;
            if (through) worthIt_ = hipKeptUp_;
            Restart(frame, pictures, nowMs);
            quarters_ = slow_ = good_ = 0;
            total_ = {};
        }
        if (out_) return false;
        // After a menu, or while nobody wears the headset.
        const bool gap = nowMs - lastMs_ > kGapMs || frame == 0 || frame < start_.frame;
        lastMs_ = nowMs;
        if (gap || (through && nowMs - raisedMs_ < kSettleMs)) {
            Restart(frame, pictures, nowMs);
            return through;
        }
        if (nowMs - start_.ms < kQuarterMs) return through;
        const Span span{static_cast<double>(pictures - start_.pictures), static_cast<double>(frame - start_.frame), nowMs - start_.ms};
        Restart(frame, pictures, nowMs);
        through ? Judge(span) : AtTheHip(span);
        return through && !out_;
    }

    // What the last Update left the glass out for, where it was that one that did.
    const std::optional<Drop>& Dropped() const { return dropped_; }

private:
    // A second is four quarters that are slow one after another, so that one hitch, however long, is only one of them.
    static constexpr double kQuarterMs = 250, kGapMs = 1000;
    static constexpr int kQuarters = 4, kMostDrops = 2;
    // What the glass is drawn into and with is made when it first comes.
    static constexpr double kSettleMs = 500;

    struct Span {
        double pictures = 0, frames = 0, ms = 0;
        bool Slow() const { return pictures * 2 < frames; }
        void Add(const Span& s) {
            pictures += s.pictures;
            frames += s.frames;
            ms += s.ms;
        }
    };

    void Restart(std::uint64_t frame, std::uint64_t pictures, double nowMs) { start_ = {frame, pictures, nowMs}; }

    void Judge(const Span& span) {
        if (!span.Slow()) {
            ++good_;
            slow_ = 0;
            total_ = {};
            return;
        }
        total_.Add(span);
        if (++slow_ < kQuarters || !worthIt_) return;
        out_ = true;
        ++drops_;
        dropped_ = Drop{total_.pictures * 1000 / total_.ms, total_.frames * 1000 / total_.ms, drops_ >= kMostDrops};
    }

    // A game that is under half without the glass as well keeps it. One slow quarter is a hitch. Until the hip has been seen
    // for a second there is nothing to go by, and the glass stays for as long as the scope is up.
    void AtTheHip(const Span& span) {
        slow_ += span.Slow();
        if (++quarters_ < kQuarters) return;
        hipKeptUp_ = slow_ <= 1;
        quarters_ = slow_ = 0;
    }

    struct Start {
        std::uint64_t frame = 0, pictures = 0;
        double ms = 0;
    };
    Start start_;
    Span total_;
    std::uint64_t ups_ = 0;
    double lastMs_ = -1e9, raisedMs_ = 0;
    int quarters_ = 0, slow_ = 0, good_ = 0, drops_ = 0;
    bool through_ = false, out_ = false, hipKeptUp_ = false, worthIt_ = false;
    std::optional<Drop> dropped_;
};

// The same for a backend, with the headset's side read from `reader`, whose newest View is `view`.
inline bool KeepsGlass(SlowGlass& slow, bool through, const ViewReader& reader, const View& view, double nowMs) {
    const bool draws = slow.Update(through, view.id, reader.Pictures(), reader.Ups(), nowMs);
    if (const auto& d = slow.Dropped())
        ::cameraunlock::logging::Line("vr: with the scope up the headset got %.0f new pictures a second for its %.0f frames, so the scope magnifies nothing %s", d->pictures,
                                      d->frames, d->forGood ? "until VR is switched off and on again" : "until it is raised again");
    return draws;
}

}  // namespace uht::vr
