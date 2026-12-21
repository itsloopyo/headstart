// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

namespace uht::first_person {

// When a copy of a body may be made again after one could not be, or did not
// last. Some causes pass (few objects have a serial number early in a load, the
// player's list is full), so it is tried again, but a cause that stays would
// have the game making an actor every frame.
class CopyTries {
public:
    static constexpr std::uint64_t kWaitMs = 5000;
    static constexpr int kMost = 5;

    struct Body {
        std::uintptr_t mesh = 0;
        std::int32_t index = -1;
        std::uintptr_t asset = 0;
        bool operator==(const Body&) const = default;
    };

    bool May(const Body& body, std::uint64_t nowMs) const {
        return !(body == body_) || (failed_ < kMost && nowMs - failedMs_ >= kWaitMs);
    }
    void Failed(const Body& body, std::uint64_t nowMs) {
        failed_ = body == body_ ? failed_ + 1 : 1;
        body_ = body;
        failedMs_ = nowMs;
    }
    // The player left the eye: first person starts over.
    void Clear() { *this = {}; }

private:
    Body body_;
    int failed_ = 0;
    std::uint64_t failedMs_ = 0;
};

}  // namespace uht::first_person
