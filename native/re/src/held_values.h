// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

namespace uht::re {

// Values of the game's own that are held at one of ours, and given back as they were.
class HeldValues {
public:
    // Holds it at `at`, which `is` now. Answers whether it has to be written: a value that is there already is not ours
    // to give back.
    bool Hold(void* of, int which, std::int32_t is, std::int32_t at) {
        if (is == at) return false;
        for (const Was& w : was_)
            if (w.of == of && w.which == which) return true;
        was_.push_back({of, which, is});
        return true;
    }
    template <class Give>
    void GiveBack(const Give& give) {
        for (const Was& w : was_) give(w.of, w.which, w.value);
        was_.clear();
    }
    bool Any() const { return !was_.empty(); }

private:
    struct Was {
        void* of;
        int which;
        std::int32_t value;
    };
    std::vector<Was> was_;
};

}  // namespace uht::re
