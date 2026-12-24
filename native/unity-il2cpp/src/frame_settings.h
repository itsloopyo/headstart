// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

namespace uht::unity {

// HDRP's BitArray128, a bit for each FrameSettingsField.
struct Bits128 {
    std::uint64_t part[2]{};

    void Set(int bit) { part[bit / 64] |= std::uint64_t{1} << (bit % 64); }
    bool Has(int bit) const { return (part[bit / 64] >> (bit % 64) & 1) != 0; }
};

// What a camera of HDRP's draws otherwise than the game's others do: the bits under `mask`, and none of them
// unless it is `custom`.
struct CameraFrameSettings {
    bool custom = false;
    Bits128 mask, bits;
};

// Those with every bit of `ours` as it is in `on`. The mask a camera that is not custom happens to carry says nothing.
constexpr CameraFrameSettings WithOurs(const CameraFrameSettings& was, const Bits128& ours, const Bits128& on) {
    CameraFrameSettings with{true};
    for (int i = 0; i < 2; ++i) {
        with.mask.part[i] = (was.custom ? was.mask.part[i] : 0) | ours.part[i];
        with.bits.part[i] = (was.bits.part[i] & ~ours.part[i]) | (on.part[i] & ours.part[i]);
    }
    return with;
}

}  // namespace uht::unity
