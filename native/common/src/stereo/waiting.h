// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <utility>

namespace uht::eyes {

// 3D is on and is not drawn, for something that may pass. None of it ends 3D. One that lasts gets a line in the
// log, and another when 3D is back, at most once a minute. Times are in milliseconds.
class Waiting {
public:
    // One more frame that could have been drawn in 3D and was not. Whether its reason is to be told.
    bool Frame(std::uint64_t now) { return ++frames_ > kFrames && Tell(now); }
    // The same for a reason that has been waited out already.
    bool Tell(std::uint64_t now) {
        if (told_ || now < tellAgain_) return false;
        tellAgain_ = now + kApartMs;
        return told_ = true;
    }
    // A frame was drawn in 3D. Whether that is to be told.
    bool Over() {
        frames_ = 0;
        return std::exchange(told_, false);
    }

private:
    static constexpr int kFrames = 120;
    static constexpr std::uint64_t kApartMs = 60000;
    int frames_ = 0;
    bool told_ = false;
    std::uint64_t tellAgain_ = 0;
};

}  // namespace uht::eyes
