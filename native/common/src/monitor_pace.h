// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

#include <optional>

namespace uht::view {

// Which frames of a Direct3D 9 game with vsync on go to the monitor while a headset sets the game's pace. A device takes
// another interval only at a Reset, which is the game's to do, and waits in Present even when it is told not to. It waits
// for no frame that comes later than the monitor's next refresh, though, so those that come sooner are left out.
class MonitorPace {
public:
    // `interval` is the device's, `hz` the monitor's, 0 where it does not say.
    bool Shows(double nowMs, UINT interval, UINT hz) {
        const int refreshes = interval == D3DPRESENT_INTERVAL_IMMEDIATE ? 0
                              : interval == D3DPRESENT_INTERVAL_TWO     ? 2
                              : interval == D3DPRESENT_INTERVAL_THREE   ? 3
                              : interval == D3DPRESENT_INTERVAL_FOUR    ? 4
                                                                        : 1;
        // At one refresh exactly the odd frame still waited (165 Hz, 2026-12-27).
        const double apart = 1.1 * refreshes * 1000 / (hz > 1 ? hz : 60);
        if (shown_ && nowMs - *shown_ < apart) return false;
        shown_ = nowMs;
        return true;
    }

private:
    std::optional<double> shown_;
};

}  // namespace uht::view
