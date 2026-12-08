// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

#include <cameraunlock/unreal/ue_math.h>

#include <cameraunlock/camera/head_bones.h>
#include "pose.h"
#include "profile.h"
#include "ue_path.h"
#include <cameraunlock/unreal/ue_reflection.h>

// [head] online: the head's turn goes to the server through a server RPC the
// game already has for a look or free-look rotation, so the server relays it
// and the other players see the head turn on an unmodded server. Stock Unreal
// has none that leaves the aim alone (RemoteViewPitch is the aim), so the
// function is named in the profile. It is called through ProcessEvent, which
// sends a server function on to the server, at most online_hz times a second,
// and only when the turn has moved or a second has gone by.
namespace uht::head_online {

namespace head_bones = ::cameraunlock::camera::head_bones;

namespace cu = ::cameraunlock::unreal;

// The turn the character's head is given for `pose`, relative to the way it
// faces, as the bones are turned: scaled by `multiplier` and held to a neck's
// limits, roll negated as the view's is.
inline cu::FRotator Turn(const pose::HeadPose& pose, double multiplier) {
    return {std::clamp(pose.pitch * multiplier, -head_bones::kDownLimit, head_bones::kUpLimit),
            std::clamp(pose.yaw * multiplier, -head_bones::kYawLimit, head_bones::kYawLimit),
            std::clamp(-pose.roll * multiplier, -head_bones::kRollLimit, head_bones::kRollLimit)};
}

class Carrier {
public:
    static constexpr int kPlayers = 4;
    // A turn this close to the last one sent is not sent again until a second has gone by.
    static constexpr double kSameDeg = 0.25;
    static constexpr double kKeepAliveMs = 1000;

    // `invoke` calls a function on an object through ProcessEvent.
    Carrier(const cu::Reflection& refl, ue::PathReader& paths, ue::PathReader::Invoke invoke, const profile::Head& head);

    // Game thread, once a frame for local player `player`, whose path root is
    // `root`: the turn is sent when it is due.
    void Update(int player, std::uintptr_t root, const cu::FRotator& turn, double nowMs);

private:
    struct Sent {
        cu::FRotator turn{};
        double atMs = -1e300;
        std::uint64_t calls = 0;
        double loggedMs = -1e300;
    };
    struct Resolved {
        std::uintptr_t cls = 0;
        std::uintptr_t function = 0;
        cu::Field param;
        std::int32_t size = 0;
        bool usable = false;
    };

    const Resolved& Resolve(std::uintptr_t object);
    void Log(const std::string& line);

    const cu::Reflection& refl_;
    ue::PathReader& paths_;
    ue::PathReader::Invoke invoke_;
    ue::Path object_;          // the path up to the call
    std::string function_, param_;
    // Read once, at the first function resolved.
    std::optional<cu::NetFunctionFlags> netFlags_;
    std::string netWhy_;
    bool netRead_ = false;
    double intervalMs_;
    Resolved resolved_;
    std::array<Sent, kPlayers> sent_{};
    std::string logged_;
};

}  // namespace uht::head_online
