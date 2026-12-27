// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <optional>
#include <span>
#include <vector>

#include "headset_math.h"

// A game may work out its player's view for itself, outside the frame's draw, and leave out what its frustum does not hold
// (ABZU's fish). Such a call is told the clean view, whose frustum is the game's own camera's, and with a
// headset on that is neither where the player looks nor as wide as what they see. So the FSceneView it is handed has the
// planes of what the eyes see, and is the clean one in all else: what the game projects or aims by it stays the same.
// Another game may pick what to lock on to or to use by such a frustum, and that choice must not go by the head, so a
// profile has to say that it draws by it ([vr] culls_before_draw).
namespace uht::headset {

// What tells the eyes' view of such a game; nothing for one whose profile does not say so.
template <class SeenFrom>
SeenFrom SeenFor(bool cullsBeforeDraw, SeenFrom from) {
    return cullsBeforeDraw ? from : SeenFrom{};
}

// Its normal points out: what is seen has Dot(normal, point) < w.
struct Plane {
    cu::FVector normal{};
    double w = 0;
};

inline double Dot(const cu::FVector& a, const cu::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }

// What the player sees is asked about a frame before it is drawn, with the head where it was in the last.
inline constexpr double kSeenMargin = 10 * std::numbers::pi / 180, kSeenMost = 85 * std::numbers::pi / 180;

// The left, right, top and bottom of all that `eyes` see in a View, with the margin.
inline std::array<Plane, 4> SeenBy(const vr::View& view, const std::array<Place, 2>& eyes) {
    const cu::FQuat4d head = eyes[0].turn;
    const cu::FQuat4d toHead = cu::QuatInv(head);
    // Left, right, up, down.
    std::array<double, 4> most;
    most.fill(-kSeenMost);
    for (std::size_t i = 0; i < eyes.size(); ++i) {
        const vr::Edges e = EdgesOf(view.eyes[i].fov);
        for (const float aside : {e.left, e.right})
            for (const float up : {e.up, e.down}) {
                const cu::FVector at = cu::QuatRotateVec(toHead, cu::QuatRotateVec(eyes[i].turn, {1, aside, up}));
                const double right = std::atan2(at.Y, at.X), top = std::atan2(at.Z, at.X);
                most[0] = std::max(most[0], -right), most[1] = std::max(most[1], right);
                most[2] = std::max(most[2], top), most[3] = std::max(most[3], -top);
            }
    }
    std::array<Plane, 4> planes;
    for (std::size_t i = 0; i < planes.size(); ++i) {
        const double angle = std::min(most[i] + kSeenMargin, kSeenMost), ahead = -std::sin(angle), out = std::cos(angle);
        const double sign = i == 0 || i == 3 ? -1 : 1;
        planes[i].normal = cu::QuatRotateVec(head, i < 2 ? cu::FVector{ahead, sign * out, 0} : cu::FVector{ahead, 0, sign * out});
        planes[i].w = std::max(Dot(planes[i].normal, eyes[0].at), Dot(planes[i].normal, eyes[1].at));
    }
    return planes;
}

// An FConvexVolume: its planes, six of them in place, and the same again for four at a time, eight in place, X, Y, Z and
// W by turns. T is the engine's real. Each array ends in the pointer to what does not fit, and its count and room.
template <class T>
struct ConvexVolume {
    static constexpr std::size_t kPlane = 4 * sizeof(T), kFew = 6 * kPlane, kFours = kFew + 32, kEnd = kFours + 8 * kPlane + 32;

    static std::int32_t Count(const std::uint8_t* array, std::size_t inPlace) {
        std::uint64_t more;
        std::int32_t count;
        std::memcpy(&more, array + inPlace * kPlane, sizeof more);
        std::memcpy(&count, array + inPlace * kPlane + 16, sizeof count);
        return more ? 0 : count;
    }

    static std::array<T, 4> Plane4(const std::uint8_t* at, std::int32_t i) {
        std::array<T, 4> p;
        std::memcpy(p.data(), at + i * kPlane, sizeof p);
        return p;
    }

    // What a plane is to a view from `eye` the way `ahead` faces: one of its sides, the one things too near are beyond, or
    // another, as the one too far away is.
    enum class Kind { Side, Near, Other };
    static Kind KindOf(const std::array<T, 4>& p, const cu::FVector& eye, const cu::FVector& ahead) {
        const cu::FVector n{static_cast<double>(p[0]), static_cast<double>(p[1]), static_cast<double>(p[2])};
        const double facing = Dot(n, ahead);
        if (facing < -0.999) return Kind::Near;
        // A float has seven digits, and a world may be kilometres across.
        const double slack = 1 + 1e-5 * (std::fabs(eye.X) + std::fabs(eye.Y) + std::fabs(eye.Z));
        return facing < 0 && std::fabs(Dot(n, eye) - p[3]) < slack ? Kind::Side : Kind::Other;
    }

    // Whether one lies at `at` that is the frustum of a view from `eye` the way `ahead` faces.
    static bool Is(const std::uint8_t* at, const cu::FVector& eye, const cu::FVector& ahead) {
        const std::int32_t count = Count(at, 6), fours = Count(at + kFours, 8);
        if (count < 4 || count > 6 || fours != (count + 3) / 4 * 4) return false;
        int sides = 0;
        for (std::int32_t i = 0; i < count; ++i) {
            const std::array<T, 4> p = Plane4(at, i);
            const cu::FVector n{static_cast<double>(p[0]), static_cast<double>(p[1]), static_cast<double>(p[2])};
            if (!(std::fabs(Dot(n, n) - 1) < 1e-2)) return false;
            sides += KindOf(p, eye, ahead) == Kind::Side;
        }
        return sides == 4;
    }

    // Its sides are `planes`. The near one, which cuts off all that is behind the game's camera, is the last of them
    // again, and any other stays: a game that draws nothing beyond a distance has one there.
    static void Put(std::uint8_t* at, const cu::FVector& eye, const cu::FVector& ahead, std::span<const Plane, 4> planes) {
        const std::int32_t count = Count(at, 6), fours = Count(at + kFours, 8);
        std::array<std::array<T, 4>, 6> now;
        std::size_t side = 0;
        for (std::int32_t i = 0; i < count; ++i) {
            auto& p = now[static_cast<std::size_t>(i)] = Plane4(at, i);
            const Kind kind = KindOf(p, eye, ahead);
            if (kind == Kind::Other) continue;
            const Plane& to = kind == Kind::Side ? planes[side++] : planes[3];
            p = {static_cast<T>(to.normal.X), static_cast<T>(to.normal.Y), static_cast<T>(to.normal.Z), static_cast<T>(to.w)};
        }
        std::memcpy(at, now.data(), static_cast<std::size_t>(count) * kPlane);
        for (std::int32_t i = 0; i < fours; ++i)
            for (int axis = 0; axis < 4; ++axis) {
                const T v = now[static_cast<std::size_t>(std::min(i, count - 1))][static_cast<std::size_t>(axis)];
                std::memcpy(at + kFours + (i / 4 * 16 + axis * 4 + i % 4) * sizeof(T), &v, sizeof v);
            }
    }
};

// Gives the frustum in `view`, the bytes of an FSceneView from `eye` the way `ahead` faces, those planes. Answers where it
// is, or nothing for a view that has none.
template <class T>
std::optional<std::size_t> PutSeen(std::span<std::uint8_t> view, const cu::FVector& eye, const cu::FVector& ahead, std::span<const Plane, 4> planes) {
    for (std::size_t at = 0; at + ConvexVolume<T>::kEnd <= view.size(); at += 16) {
        if (!ConvexVolume<T>::Is(view.data() + at, eye, ahead)) continue;
        ConvexVolume<T>::Put(view.data() + at, eye, ahead, planes);
        return at;
    }
    return std::nullopt;
}

// The same for the view at `view` in the game, of which no more than `span` bytes are looked through. How long one is
// differs by engine, so they are copied by `read`(address, to, bytes), as far as it can, and only the frustum is written.
template <class T, class Read>
std::optional<std::size_t> PutSeenAt(std::uintptr_t view, std::size_t span, const Read& read, const cu::FVector& eye, const cu::FVector& ahead,
                                     std::span<const Plane, 4> planes) {
    constexpr std::size_t kAtOnce = 0x100;
    std::vector<std::uint8_t> copy(span);
    std::size_t have = 0;
    while (have < span && read(view + have, copy.data() + have, std::min(kAtOnce, span - have))) have += std::min(kAtOnce, span - have);
    const auto at = PutSeen<T>(std::span(copy.data(), have), eye, ahead, planes);
    if (at) std::memcpy(reinterpret_cast<void*>(view + *at), copy.data() + *at, ConvexVolume<T>::kEnd);
    return at;
}

// Whose a call for a view is.
struct Asked {
    bool drawing = false;  // the thread that is in the engine's Draw makes it
    bool player = false;   // for the player the eyes are drawn for
    bool viewport = false; // and the viewport that is drawn into
    bool between = false;  // or the game does, of the player who stands inside, between two frames
};

// Works out a view: a frame's own by `frame`, and any other as the engine does, by `original`. One the game has asked for
// between two frames is shown to `own`.
template <class Views, class Original, class Own, class Frame>
void* WorkOut(Views& views, const Asked& asked, Original&& original, Own&& own, Frame&& frame) {
    if (views.Asked(asked.drawing, asked.drawing && asked.player, asked.drawing && asked.viewport)) return frame();
    void* const view = original();
    if (view && !asked.drawing && asked.player && asked.between) own(view);
    return view;
}

}  // namespace uht::headset
