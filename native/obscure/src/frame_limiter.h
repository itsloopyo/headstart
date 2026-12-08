// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <stdexcept>
#include <string>

namespace uht::obscure::remaster {

// Holds each frame back to its slot at the limit: a high-resolution waitable
// timer for all but the last half millisecond, then a spin, so the frames
// come out evenly spaced rather than in Sleep's whole milliseconds.
class Limiter {
public:
    Limiter() {
        QueryPerformanceFrequency(&freq_);
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer_) throw std::runtime_error("no high-resolution waitable timer: " + std::to_string(GetLastError()));
    }

    // `fps` 0 or less waits for nothing and starts the count afresh.
    void Wait(int fps) {
        const long long now = Now();
        if (fps <= 0) {
            next_ = 0;
            return;
        }
        const long long period = freq_.QuadPart / fps;
        // A frame that ran over its slot, or the first one, starts the count afresh.
        if (next_ == 0 || now - next_ > period) next_ = now;
        const long long spinFrom = next_ - freq_.QuadPart / kSpinsPerSecond;
        if (now < spinFrom) {
            LARGE_INTEGER due;
            due.QuadPart = -((spinFrom - now) * kTimerTicksPerSecond / freq_.QuadPart);
            if (!SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE))
                throw std::runtime_error("SetWaitableTimer failed: " + std::to_string(GetLastError()));
            if (WaitForSingleObject(timer_, INFINITE) != WAIT_OBJECT_0)
                throw std::runtime_error("the frame timer's wait failed: " + std::to_string(GetLastError()));
        }
        while (Now() < next_) YieldProcessor();
        next_ += period;
    }

private:
    // The spin takes the last 1/2000 s (half a millisecond).
    static constexpr long long kSpinsPerSecond = 2000;
    // SetWaitableTimer counts in 100 ns.
    static constexpr long long kTimerTicksPerSecond = 10'000'000;

    static long long Now() {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }

    LARGE_INTEGER freq_{};
    HANDLE timer_ = nullptr;
    long long next_ = 0;
};

}  // namespace uht::obscure::remaster
