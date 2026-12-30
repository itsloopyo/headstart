// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>

#include <cameraunlock/unreal/ue_math.h>

#include "eye_lens.h"
#include "red_frame.h"
#include "view_types.h"

// Where a camera is and the way it faces, as the engine keeps it, and the head's pose on that.
namespace uht::red::view {

// The fixed-point position, then the orientation.
struct Pose {
    std::int32_t fixed[3];
    float q[4];
};

struct Posed {
    Pose pose;
    std::optional<int> slot;  // of the frame of a player who stands inside the game
};

inline void EyeMetres(const Pose& p, double m[3]) {
    for (int i = 0; i < 3; ++i) m[i] = p.fixed[i] / frame::kFixedPerMetre;
}

inline bool Unitish(const float q[4]) {
    const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    return std::isfinite(n) && n > 0.9f && n < 1.1f;
}

inline void Move(Pose& p, const double metres[3]) {
    for (int i = 0; i < 3; ++i) p.fixed[i] += static_cast<std::int32_t>(std::llround(metres[i] * frame::kFixedPerMetre));
}

// The head of a player who stands inside: `lean` in shared cm from the game's own eye, and the way it faces.
inline Posed Stood(const Pose& clean, const cameraunlock::unreal::FVector& lean, const cameraunlock::unreal::FQuat4d& turn, int slot) {
    Posed out{clean, slot};
    double m[3];
    frame::ToRed({lean.X, lean.Y, lean.Z}, m);
    frame::QuatToRed(turn, out.pose.q);
    Move(out.pose, m);
    out.pose.fixed[0] = lens::Marked(out.pose.fixed[0], slot);
    return out;
}

// `apply` puts a tracked head on a place and a turn in the shared frame.
template <class Apply>
Posed Tracked(const Pose& clean, Apply&& apply) {
    double m[3], posed[3];
    EyeMetres(clean, m);
    Vec3 location = frame::FromRed(m);
    Rot rotation = frame::RotFromRed(clean.q);
    apply(location, rotation);
    Posed out{clean, std::nullopt};
    frame::RotToRed(rotation, out.pose.q);
    frame::ToRed(location, posed);
    for (int i = 0; i < 3; ++i) posed[i] -= m[i];
    Move(out.pose, posed);
    return out;
}

// Whether the game goes on placing its camera, asked once a frame with how often it has. While it loads there is a player
// and no menu, and it draws without placing one: a picture for each eye then has no place in the headset.
class Placing {
public:
    static constexpr int kMostWithout = 30;
    bool Goes(std::uint32_t placed) {
        if (placed != std::exchange(placed_, placed)) without_ = 0;
        else if (without_ < kMostWithout) ++without_;
        return without_ < kMostWithout;
    }

private:
    std::uint32_t placed_ = 0;
    int without_ = 0;
};

// Where a camera of the engine's keeps its orientation, after its position.
constexpr std::size_t kCameraTurn = 0x10;

// Puts a camera that is only asked what is in view where the head is, by the engine's own `place`. `posedFrom` gives the
// head's pose on the camera's, or nothing where none applies. Returns what it gave.
template <class PosedFrom, class Place>
std::optional<Posed> FaceTheHead(std::uint8_t* camera, PosedFrom&& posedFrom, Place&& place) {
    Pose clean;
    std::memcpy(clean.fixed, camera, sizeof clean.fixed);
    std::memcpy(clean.q, camera + kCameraTurn, sizeof clean.q);
    if (!Unitish(clean.q)) return std::nullopt;
    const std::optional<Posed> posed = posedFrom(clean);
    if (posed) place(camera, posed->pose.fixed, posed->pose.q);
    return posed;
}

}  // namespace uht::red::view
