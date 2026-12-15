// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "nd_math.h"

// The arithmetic of a Frostbite camera block, with no game in it.
//
// A block holds camera-to-world transforms, 16 floats each, row-major for row
// vectors: rows right, up, back and eye, each row's fourth float not part of
// the transform. The world is in metres, Y up and right-handed, the camera
// looking down -Z (dead-space-headtracking src/view_pose.h:29-45, measured in
// game). That is the Naughty Dog engine's world exactly: left x up = the
// direction looked, so the conversion to the shared frame is its (nd_math.h).
namespace uht::frostbite {

using nd::Camera;
using nd::V3;

inline Camera ReadTransform(const float* m) {
    return {{-m[0], -m[1], -m[2]}, {m[4], m[5], m[6]}, {-m[8], -m[9], -m[10]}, {m[12], m[13], m[14]}};
}

inline void WriteTransform(const Camera& c, float* m) {
    const auto put = [&](int at, const V3& v) {
        m[at] = static_cast<float>(v.x);
        m[at + 1] = static_cast<float>(v.y);
        m[at + 2] = static_cast<float>(v.z);
    };
    put(0, -c.left);
    put(4, c.up);
    put(8, -c.dir);
    put(12, c.pos);
}

// `c` carried along with the move from `clean` to `drawn`: held where it sits
// relative to `clean`, now relative to `drawn`.
inline Camera Carry(const Camera& c, const Camera& clean, const Camera& drawn) {
    const auto local = [&](const V3& v) { return V3{nd::Dot(v, clean.left), nd::Dot(v, clean.up), nd::Dot(v, clean.dir)}; };
    const auto world = [&](const V3& l) { return drawn.left * l.x + drawn.up * l.y + drawn.dir * l.z; };
    return {world(local(c.left)), world(local(c.up)), world(local(c.dir)), drawn.pos + world(local(c.pos - clean.pos))};
}

// Where the frame being drawn stands in the game's simulation, which steps 30 times a second in Dead Space: the tick it
// is on, and how far from the tick before to this one the game draws everything that moves, 0 to 1.
struct FrameTimes {
    std::uint32_t tick = 0;
    float fraction = 0;
};

// The eye's place, and the way the head faces, at the head bone's pose of a tick.
struct HeadPose {
    V3 at{}, ahead{};
};

// The head between ticks as the game draws it. The head bone reads as the simulation left it and jumps once a tick,
// while the body and the gun are drawn on the straight line from one tick's pose to the next, by the frame's fraction.
// The simulation runs ahead of the frame drawn, by a tick in every frame at 30 frames a second and now and then at any
// rate, so each reading is kept under the tick the simulation had reached, and the frame's own two are looked up.
class HeadTicks {
public:
    // Keeps `pose` as the head at `tick`. A later reading of the same tick replaces it: the simulation counts a tick
    // before it has posed the head for it. At a low rate a tick is read only once, so a head that was moving, read just the
    // same at one tick and elsewhere at the next, is taken to have been read before it was posed, and that one is dropped.
    // A tick before the last one kept starts afresh.
    void Take(std::uint32_t tick, const HeadPose& pose) {
        if (count_ && Between(tick, Last().tick) > 0) count_ = 0;
        if (count_ && tick == Last().tick) {
            Last().pose = pose;
            return;
        }
        if (count_ >= 3 && Same(kept_[count_ - 2].pose, Last().pose) && !Same(kept_[count_ - 3].pose, Last().pose) && !Same(pose, Last().pose))
            --count_;
        if (count_ == kKept) {
            std::copy(kept_.begin() + 1, kept_.end(), kept_.begin());
            --count_;
        }
        kept_[count_++] = {tick, pose};
    }

    bool Empty() const { return count_ == 0; }
    void Forget() { count_ = 0; }

    // The head as the frame draws it. Past the last tick kept it goes on as it was going; before the first it waits there.
    HeadPose Drawn(const FrameTimes& t) const { return At(Between(Last().tick, t.tick) - 1.0 + t.fraction); }
    // How far `at` is from where the head was at the last tick kept, or from where it was going to be at `tick`, whichever is
    // nearer, in metres for each tick of moving there may be in it: those since, and one more where the last was read before
    // it was posed. Zero until two ticks say how the head is moving.
    double Missed(std::uint32_t tick, const V3& at) const {
        if (count_ < 2) return 0;
        const double since = Between(Last().tick, tick);
        return std::fmin(nd::Length(at - Last().pose.at), nd::Length(at - At(since).at)) / (std::fmax(1.0, since) + 1.0);
    }

private:
    struct Kept {
        std::uint32_t tick = 0;
        HeadPose pose;
    };
    // The simulation was at most three ticks ahead in the rig's slowest frames.
    static constexpr std::size_t kKept = 8;

    static bool Same(const HeadPose& a, const HeadPose& b) {
        return a.at.x == b.at.x && a.at.y == b.at.y && a.at.z == b.at.z && a.ahead.x == b.ahead.x && a.ahead.y == b.ahead.y && a.ahead.z == b.ahead.z;
    }
    static double Between(std::uint32_t from, std::uint32_t to) { return static_cast<std::int32_t>(to - from); }
    Kept& Last() { return kept_[count_ - 1]; }
    const Kept& Last() const { return kept_[count_ - 1]; }

    // `sinceLast` in ticks from the last one kept.
    HeadPose At(double sinceLast) const {
        if (count_ == 1) return Last().pose;
        std::size_t to = count_ - 1;
        while (to > 1 && Between(Last().tick, kept_[to - 1].tick) >= sinceLast) --to;
        const Kept& a = kept_[to - 1];
        const Kept& b = kept_[to];
        const double along = std::fmax(0.0, (sinceLast - Between(Last().tick, a.tick)) / Between(a.tick, b.tick));
        const auto line = [&](const V3& from, const V3& end) { return from + (end - from) * along; };
        const V3 ahead = line(a.pose.ahead, b.pose.ahead);
        const double length = nd::Length(ahead);
        return {line(a.pose.at, b.pose.at), length > 0 ? ahead * (1.0 / length) : b.pose.ahead};
    }

    std::array<Kept, kKept> kept_{};
    std::size_t count_ = 0;
};

// Which of the head's readings the eye follows. One that cannot be the player's head is passed over, and the eye carries on
// as it was moving, for up to kHeldMs.
class HeadWatch {
public:
    // Distant, Torn and Apart are readings nothing can be drawn from any more: the view goes back to the game.
    enum class Reading { Followed, Carried, Distant, Torn, Apart };

    static constexpr double kHeldMs = 250;
    // A reading that misses by more than this for each tick is not a walk, a sprint or a fall: 18 m/s.
    static constexpr double kJumpM = 0.6;
    // The head's facing is a rotation's row, so one that is not one long to within this was read half written.
    static constexpr double kUnitSlack = 1e-3;
    // How many ticks the simulation may be ahead of the frame drawn. The rig saw three at most; outside this the two
    // counts are not of the same thing.
    static constexpr double kMostTicksAhead = 6;

    // The head read as `pose` with the simulation at `tick`, for the frame at `t`; `distant` when it is too far from the
    // game's camera to be the head that camera follows.
    Reading Read(const FrameTimes& t, std::uint32_t tick, const HeadPose& pose, bool distant, double now) {
        if (now - drawnMs_ >= kHeldMs) ticks_.Forget();
        const bool torn = !(std::fabs(nd::Length(pose.ahead) - 1.0) <= kUnitSlack);
        const double ahead = static_cast<std::int32_t>(tick - t.tick);
        const bool apart = !Whole(t) || ahead < 0 || ahead > kMostTicksAhead;
        if (distant || torn || apart || ticks_.Missed(tick, pose.at) > kJumpM) {
            if (!passedOverMs_) passedOverMs_ = now;
            if (!ticks_.Empty() && now - *passedOverMs_ < kHeldMs) {
                drawnMs_ = now;
                return Reading::Carried;
            }
            if (distant) return Reading::Distant;
            if (torn) return Reading::Torn;
            if (apart) return Reading::Apart;
            // A jump that lasted is where the head now is (a teleport, a cut): the ticks start afresh there.
            ticks_.Forget();
        }
        passedOverMs_.reset();
        drawnMs_ = now;
        ticks_.Take(tick, pose);
        return Reading::Followed;
    }

    // The head as the frame draws it, after a reading followed or carried.
    HeadPose Drawn(const FrameTimes& t) const { return ticks_.Drawn(Whole(t) ? t : FrameTimes{t.tick, 1.0f}); }

    void Forget() {
        ticks_.Forget();
        passedOverMs_.reset();
    }

private:
    static bool Whole(const FrameTimes& t) { return t.fraction >= 0 && t.fraction <= 1; }

    HeadTicks ticks_;
    double drawnMs_ = 0;
    std::optional<double> passedOverMs_;
};

// The `lean` with `share` (0 to 1) of its part back along the unit `ahead` taken off; a lean ahead or across is left
// as it is.
inline V3 NoLeanBack(const V3& lean, const V3& ahead, double share) {
    const double back = nd::Dot(lean, ahead);
    return back < 0 ? lean - ahead * (back * share) : lean;
}

}  // namespace uht::frostbite
