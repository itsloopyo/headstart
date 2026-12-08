// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <chrono>
#include <cstdint>

namespace uht {

// Milliseconds on the steady clock, for timing a swoop or a hold. GetTickCount64 moves in
// 15.6 ms steps, which judders a 0.6 s flight.
inline double NowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// Microseconds on the steady clock, the scale every pose and FOV timestamp is kept on.
inline std::int64_t NowUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace uht
