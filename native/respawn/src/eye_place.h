// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/unreal/ue_math.h>

#include "aim.h"
#include "eyes_math.h"
#include "view_setup.h"

// How far the eyes of a player inside the game go from the game's camera before something stops them. The player and the trace are
// handed in.
namespace uht::respawn::eyes {

// The live player, as the game has them this frame.
struct Player {
    bool titan = false, sightsUp = false;
    int observerMode = 0;
    bool scripted = false;  // a scene has them look from something of its own
    bool crouched = false;  // or on the way down or up
};

// Where a C_Player has what Player tells.
struct PlayerFields {
    std::uint32_t aiming = 0, observerMode = 0;
    std::uint32_t viewEntity = 0;  // the handle of what a scripted scene has the player look from, or -1
    std::uint32_t duckState = 0;   // 0 standing
};
inline Player PlayerAt(const std::uint8_t* at, const PlayerFields& f, bool titan) {
    std::int32_t viewEntity = 0, duck = 0;
    Player p{titan, at[f.aiming] != 0};
    std::memcpy(&p.observerMode, at + f.observerMode, sizeof(p.observerMode));
    std::memcpy(&viewEntity, at + f.viewEntity, sizeof(viewEntity));
    std::memcpy(&duck, at + f.duckState, sizeof(duck));
    p.scripted = viewEntity != -1;
    p.crouched = duck != 0;
    return p;
}

// Where the eyes are, in cm, from one frame to the next.
class EyePlace {
public:
    using FVector = ::cameraunlock::unreal::FVector;

    // How far over the clean camera the eyes are: the game's profile has them `gamesCm` up and the player `playersCm` on top.
    // The profile's part is for a player who stands. The game keeps their box, 72 inches high, out of the world, and that has the
    // eyes in it with the near plane over them, so nothing is asked of the world for it. The 47 of one who crouches
    // has not. A Titan's cockpit is built round the game's camera, and in a scripted scene or from a camera that watches the game
    // has set the view itself. That the weapon is taken away tells nothing: a wall run does it for a tenth of a second. A gun's sights line up with that camera, and with them up both parts go.
    double Up(const FVector& from, const std::optional<Player>& player, double gamesCm, double playersCm, const Trace& trace, double nowMs) {
        const double gap = nowMs - std::exchange(upAtMs_, nowMs), whole = gamesCm + playersCm;
        const bool cut = gap > kGapMs || Length(Minus(from, std::exchange(upFrom_, from))) > kCutCm;
        const bool stands = player && !player->titan && !player->crouched && player->observerMode == 0 && !player->scripted;
        const bool aims = player && player->sightsUp;
        games_ = cut ? stands : Toward(games_, stands, gap / kGamesMs);
        // The sights' part of the way that is left is a smoothstep, which is at its fastest half as fast again as its mean.
        aims_ = cut || !(whole > 0) ? aims : Toward(aims_, aims, gap * kSightsCmPerMs / (1.5 * whole));
        const double games = gamesCm * Smooth(games_), left = 1 - Smooth(aims_);
        return (games + Players({from.X, from.Y, from.Z + games}, playersCm, trace, cut, gap)) * left;
    }

    // How far a lean goes from `from`, which is where Up left the eyes.
    FVector Lean(const FVector& from, const FVector& lean, const Trace& trace, bool stops, float smoothing, double nowMs) {
        const double gap = nowMs - leanAtMs_;
        if (gap > kGapMs || Length(Minus(from, leanFrom_)) > kCutCm) clamp_.Reset();
        leanAtMs_ = nowMs;
        leanFrom_ = from;
        if (!stops) return lean;
        clamp_.SetSettings({0.0f, smoothing});  // the box that is traced is what keeps the eyes off a wall
        const auto to = clamp_.Apply(Of(from), Of(lean), static_cast<float>(std::min(gap, 100.0) / 1000), &Query, const_cast<Trace*>(&trace));
        return {to.x, to.y, to.z};
    }

    // How far over the eyes nothing is, in inches, all over what is under the player's own box. A trace that starts in something
    // leaves the box a lean is stopped by.
    static double Over(const FVector& from, const Trace& trace) {
        constexpr double kHalf = 11, kUp = 13;  // a square in a circle of 16
        const Vec3 at = InGame(from);
        const Vec3 start{at.x, at.y, at.z + kEyesBoxInches - kHalf}, end{start.x, start.y, start.z + kUp};
        const double share = trace(start, end, static_cast<float>(kHalf), Stops::Eyes);
        return kEyesBoxInches + kUp * (share > 0 ? std::min(share, 1.0) : 0);
    }

private:
    static constexpr double kGapMs = 250, kCutCm = 100;
    static constexpr double kGamesMs = 300, kSightsCmPerMs = 0.09;
    static constexpr double kPlayersUpCmPerMs = 0.09, kPlayersDownCmPerMs = 0.18;
    static constexpr double kEaseCm = 10;  // over the box, for the eyes to go down in before they would be in something
    // Further than a lean goes, so that one from there does not start against what is over it.
    static constexpr double kSkinCm = 1;

    static FVector Plus(const FVector& a, const FVector& b) { return {a.X + b.X, a.Y + b.Y, a.Z + b.Z}; }
    static FVector Minus(const FVector& a, const FVector& b) { return {a.X - b.X, a.Y - b.Y, a.Z - b.Z}; }
    static FVector Times(const FVector& a, double by) { return {a.X * by, a.Y * by, a.Z * by}; }
    static double Length(const FVector& a) { return std::sqrt(a.X * a.X + a.Y * a.Y + a.Z * a.Z); }
    static cameraunlock::math::Vec3 Of(const FVector& a) { return {static_cast<float>(a.X), static_cast<float>(a.Y), static_cast<float>(a.Z)}; }
    static double Toward(double from, double to, double most) { return from + std::clamp(to - from, -most, most); }
    static double Smooth(double t) { return t * t * (3 - 2 * t); }
    static Vec3 InGame(const FVector& a) { return source::ToSource(Vec3{a.X, a.Y, a.Z}); }

    // As Trace. At a full lean the near plane is in the box that is traced (PassesIn).
    static double Goes(const FVector& from, const FVector& way, const Trace& trace) {
        const double share = trace(InGame(from), InGame(Plus(from, way)), static_cast<float>(kEyesBoxInches), Stops::Eyes);
        if (share == kStartsIn) return share;
        return std::isfinite(share) ? std::clamp(share, 0.0, 1.0) : 0;
    }
    // How far over `from` the player's own height goes, by what is straight overhead and nothing else.
    double Players(const FVector& from, double playersCm, const Trace& trace, bool cut, double gap) {
        if (!(playersCm > 0)) return players_ = 0;
        const double reach = playersCm + kEaseCm + kSkinCm, share = Goes(from, {0, 0, reach}, trace);
        // One that starts in something tells nothing of what is over it. From there what the player set is not taken away.
        if (share == kStartsIn && cut) return players_ = playersCm;
        if (!(share > 0)) return players_ = std::min(players_, playersCm);
        const double room = share * reach - kSkinCm, to = std::clamp(room - kEaseCm, 0.0, playersCm);
        if (cut) players_ = to;
        else if (to > players_) players_ = std::min(to, players_ + gap * kPlayersUpCmPerMs);
        else players_ = std::max(to, players_ - gap * kPlayersDownCmPerMs);
        return players_ = std::min(players_, std::max(room, 0.0));
    }

    static cameraunlock::camera::LeanObstruction Query(void* trace, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction, float reach) {
        double share = Goes({start.x, start.y, start.z}, {direction.x * reach, direction.y * reach, direction.z * reach}, *static_cast<const Trace*>(trace));
        if (share == kStartsIn) share = 1;  // or the lean would be held for as long as it does
        cameraunlock::camera::LeanObstruction found;
        found.queried = true;
        found.blocked = share < 1;
        found.distance = static_cast<float>(share * reach);
        return found;
    }

    double upAtMs_ = -1e9, games_ = 0, aims_ = 0;
    FVector upFrom_{};
    double players_ = 0;
    cameraunlock::camera::LeanClamp clamp_;
    double leanAtMs_ = -1e9;
    FVector leanFrom_{};
};

}  // namespace uht::respawn::eyes
