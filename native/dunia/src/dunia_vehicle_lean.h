// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

#include <cameraunlock/math/vec3.h>

// The lean while a vehicle's camera is in use. The wall check leaves one
// collider out of its casts, the player's own, and a vehicle's camera would need
// the vehicle left out as well, which nothing read so far gives. So there the eye
// is brought back to where the game puts it: from the lean it had, over kEaseMs,
// or at once when it is cut to another place, where that lean was never checked.
// It is let go again only on the pawn's camera's first answer, which the lean
// clamp eases out from.
namespace uht::dunia::vehicle {

inline constexpr std::uint64_t kEaseMs = 250;
// An eye further than this from the one asked about before was cut there, as
// PoseApplier takes it.
inline constexpr float kCutCm = 100.0f;

class LeanHold {
public:
    // The camera now in use. True when it is another than before, whose answers
    // were cast from another eye and are to be dropped.
    bool Use(bool vehicle, std::uint64_t nowMs) {
        if (vehicle == vehicle_) return false;
        vehicle_ = vehicle;
        if (vehicle && !held_) {
            since_ = nowMs;
            from_ = nowMs - leanedAt_ <= kEaseMs ? leaned_ : 0.0f;
        }
        held_ = true;
        return true;
    }

    // The pawn's camera has cast a lean from its own eye.
    void Answered() { held_ = vehicle_; }

    // The lean a view was drawn with, cm.
    void Leaned(float cm, std::uint64_t nowMs) { leaned_ = cm, leanedAt_ = nowMs; }

    // How far of `reach` is allowed from `eye` (cm); none when the lean is not held.
    std::optional<float> Allowed(const ::cameraunlock::math::Vec3& eye, float reach, std::uint64_t nowMs) {
        const bool cut = (eye - eye_).Magnitude() > kCutCm;
        eye_ = eye;
        if (!held_) return std::nullopt;
        if (cut) from_ = 0;
        const std::uint64_t held = nowMs - since_;
        const float left = held < kEaseMs ? from_ * (1.0f - static_cast<float>(held) / kEaseMs) : 0.0f;
        return std::min(reach, left);
    }

private:
    bool vehicle_ = false, held_ = false;
    std::uint64_t since_ = 0, leanedAt_ = 0;
    float from_ = 0, leaned_ = 0;
    ::cameraunlock::math::Vec3 eye_{};
};

}  // namespace uht::dunia::vehicle
