// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include "re_frame.h"

namespace uht::re {

// The engine takes whatever moves a projection off its centre for the jitter of its anti-aliasing, and leaves it out of
// the matrices a scene layer keeps for the frame before and for the picture without jitter. A headset's eye looks through
// a picture that is off centre by itself. Without that, everything seems to have moved sideways since the frame before,
// and TAA leaves pale halos and blotches with the head held still (Resident Evil 7, run x18). This puts the eye's own back.
class OffCentre {
public:
    // `layer` is what a scene layer keeps, just after the engine filled it in from `view` and `projection`, which is the
    // eye's without jitter. The places are looked for on the first calls. Answers how many matrices were given it.
    int Give(std::span<float> layer, int eye, const Mat4& view, const Mat4& projection);
    // The first calls are over.
    bool Looked() const { return calls_ >= kLooks; }
    std::size_t Places() const { return places_.size(); }

    static constexpr std::size_t kFloats = 0x2000 / sizeof(float);

private:
    static constexpr int kLooks = 16;
    struct Place {
        std::size_t at;
        bool withView;
    };
    void Look(std::span<const float> layer, const Mat4& withView, const std::optional<Mat4>& before, const Mat4& projection);

    std::vector<Place> places_;
    std::optional<Mat4> before_[2];
    int calls_ = 0;
};

}  // namespace uht::re
