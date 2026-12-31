// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>

namespace uht::red::game {

// One of the game's names for what a line cast meets: a collision group, or a query preset, which is several of them.
// The cast begins `fromM` metres along the line.
struct MarkStop {
    std::string_view name;
    bool preset = false;
    double fromM = 0;
};

// Where the player's own vehicle is and which way it faces, in the game's metres. Its place is on the ground in its middle.
struct Vehicle {
    float at[4]{}, right[4]{}, forward[4]{}, up[4]{};
    bool bike = false;
};

// How far along the aim the middle of the player's vehicle is, and where the aim leaves the room that the vehicle takes up, if
// it goes through that at all.
struct Along {
    double middle = 0;
    std::optional<double> leaves;
};

// The aim goes from `from` towards `to`. The game does not say how large a vehicle is. The room is 8 m long, so
// another car close in front can be in the end of it, and is then met a little way in. To the sides it is close, for whatever
// is beside the window or the bike. What is longer than the room is met by its own front from behind.
inline Along AlongOwn(const float* from, const float* to, const Vehicle& own) {
    const double side = own.bike ? 0.6 : 1.3, end = own.bike ? 1.5 : 4, top = own.bike ? 2 : 3, under = 0.5;
    double way[3], off[3], length = 0;
    for (int i = 0; i < 3; ++i) way[i] = to[i] - from[i], off[i] = from[i] - own.at[i], length += way[i] * way[i];
    length = std::sqrt(length);
    Along a;
    for (int i = 0; i < 3; ++i) way[i] /= length, a.middle -= off[i] * way[i];
    double enters = 0, leaves = length;
    const auto between = [&](const float* axis, double least, double most) {
        double at = 0, goes = 0;
        for (int i = 0; i < 3; ++i) at += off[i] * axis[i], goes += way[i] * axis[i];
        if (std::fabs(goes) < 1e-6) {
            if (at < least || at > most) leaves = -1;
            return;
        }
        const double one = (least - at) / goes, other = (most - at) / goes;
        enters = std::max(enters, std::min(one, other));
        leaves = std::min(leaves, std::max(one, other));
    };
    between(own.right, -side, side);
    between(own.forward, -end, end);
    between(own.up, -under, top);
    if (enters < leaves) a.leaves = leaves;
    return a;
}

// How far along the aim the player and the vehicle they are in end, `cast` being from one distance along it to another and
// giving where that meets a group: at its start, when that is inside one. The camera can be behind them both. Both are cast
// back towards the eye, so what is met first is the far side.
template <class Cast>
double PastOwn(const std::optional<Along>& vehicle, Cast&& cast) {
    constexpr double kBodyM = 2.5, kSkinM = 0.05;
    double past = 0;
    // Nobody else is in this group.
    if (const std::optional<double> body = cast("Player", (vehicle ? std::max(0.0, vehicle->middle) : 0) + kBodyM, 0.0)) past = *body + kSkinM;
    // Everybody's vehicle is in this one, and what is met in the room of the player's is theirs.
    if (vehicle && vehicle->leaves)
        if (const std::optional<double> hull = cast("Vehicle", *vehicle->leaves, 0.0)) past = std::max(past, *hull + kSkinM);
    return past;
}

// How far off the nearest is of what the aim mark in a headset can lie on. "Bullet logic" is what the game's own shots meet:
// people, vehicles by their shape, walls and props. The player's body and their vehicle are in it too, so it is asked from
// `pastM`, where those end. What is closer than that is met by the groups that those are not in.
template <class Cast>
std::optional<double> MarkAlong(bool mounted, double pastM, Cast&& cast) {
    std::optional<double> best;
    const auto ask = [&](const MarkStop& stop) {
        const std::optional<double> at = cast(stop);
        if (at && (!best || *at < *best)) best = at;
    };
    ask({"Bullet logic", true, pastM});
    ask({"Static"});
    ask({"Terrain"});
    if (!mounted) {
        ask({"Dynamic"});
        ask({"Vehicle"});
    }
    return best;
}

// How far off the mark is. While the player gets into a vehicle or out of it the eye is inside its hull before the game says
// so, and that is met at once. Nothing so close can be aimed at, so the mark stays as far off as it was,
// for as long as that takes.
class MarkDistance {
public:
    double Next(const std::optional<double>& met, double farM, double seconds) {
        constexpr double kInsideM = 0.1, kMostSeconds = 2;
        const bool inside = met && *met < kInsideM;
        if (!inside) since_ = seconds;
        if (!inside || !last_ || seconds - since_ > kMostSeconds) last_ = std::max(met.value_or(farM), kInsideM);
        return *last_;
    }

private:
    std::optional<double> last_;
    double since_ = 0;
};

// Whether "Bullet logic" still is a preset of the game's: one that it does not know meets nothing. The player's own body is
// in it, so it is asked along a line that has met that. `cast` says whether that line meets a group or a preset. Nothing
// while the line has not met the body.
template <class Cast>
std::optional<bool> KnowsBullets(Cast&& cast) {
    if (!cast({"Player"})) return std::nullopt;
    return cast({"Bullet logic", true});
}

}  // namespace uht::red::game
