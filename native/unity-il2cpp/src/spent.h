// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace uht::unity {

// What no more frames are drawn into, kept until the GPU is through with those that were.
template <class T>
class Spent {
public:
    // The last frame that has a use for it is shown within `presents` from now.
    void Add(T what, int presents) { kept_.push_back({std::move(what), presents}); }

    // A frame is being shown, with everything it was drawn by on the queue. `signal` puts a mark after that and
    // answers its value, or 0 where the queue takes no more and nothing on it is left to wait for; `passed`
    // answers the last mark the GPU has come to.
    template <class Signal, class Passed>
    void Presented(Signal&& signal, Passed&& passed) {
        std::erase_if(kept_, [&](Kept& k) {
            if (k.presents > 0) {
                --k.presents;
                return false;
            }
            if (!std::exchange(k.marked, true)) {
                k.mark = signal();
                return false;
            }
            return passed() >= k.mark;
        });
    }

    bool Empty() const { return kept_.empty(); }

private:
    struct Kept {
        T what;
        int presents;
        bool marked = false;
        std::uint64_t mark = 0;
    };
    std::vector<Kept> kept_;
};

}  // namespace uht::unity
