// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace uht::re {

// The engine draws its layers on several threads. What a render pass keeps for itself hangs on the camera's GameObject,
// and layers that share a camera share it: two of them at once replace each other's (Resident Evil 7 ended at
// exe+2ed984c on a buffer that another thread had just let go of). Work for one owner goes on together, as the engine
// has it, and never beside another owner's.
class LayerTurns {
public:
    // Told once, of the first wait that lasts longer than `patience`: who is at work and who waits. The wait goes on.
    // It would last for ever if work within a turn waited for another owner's on a second thread.
    using Late = void (*)(int working, int waiting);
    explicit LayerTurns(Late late, std::chrono::milliseconds patience = std::chrono::seconds(2)) : late_(late), patience_(patience) {}

    class Turn {
    public:
        Turn(LayerTurns& turns, int owner) : turns_(turns), first_(!t_within) {
            // Work that a thread takes on within its turn runs in that turn, as waiting for itself would never end.
            if (!first_) return;
            std::unique_lock<std::mutex> hold(turns_.lock_);
            const auto mine = [&] { return !turns_.working_ || turns_.owner_ == owner; };
            if (!turns_.free_.wait_for(hold, turns_.patience_, mine)) {
                if (!turns_.said_) {
                    turns_.said_ = true;
                    turns_.late_(turns_.owner_, owner);
                }
                turns_.free_.wait(hold, mine);
            }
            turns_.owner_ = owner;
            ++turns_.working_;
            t_within = true;
        }
        ~Turn() {
            if (!first_) return;
            t_within = false;
            bool last;
            {
                const std::lock_guard<std::mutex> hold(turns_.lock_);
                last = --turns_.working_ == 0;
            }
            if (last) turns_.free_.notify_all();
        }
        Turn(const Turn&) = delete;
        Turn& operator=(const Turn&) = delete;

    private:
        LayerTurns& turns_;
        bool first_;
        static inline thread_local bool t_within = false;
    };

private:
    std::mutex lock_;
    std::condition_variable free_;
    int owner_ = 0, working_ = 0;
    bool said_ = false;
    Late late_;
    std::chrono::milliseconds patience_;
};

}  // namespace uht::re
