// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace uht::unity {

// UnityEngine.LowLevel.PlayerLoopSystemInternal. The engine hands its player loop over as one row:
// each system, and right after it the `under` systems it holds, theirs counted in.
struct LoopSystem {
    void* type;
    void* updateDelegate;
    void* updateFunction;
    void* loopCondition;
    std::int32_t under;
};

// Puts `ours`, which holds none, right after the first system of `type` and what that one holds.
// Answers why it could not, with the loop as it was, or "".
std::string InsertAfter(std::vector<LoopSystem>& loop, const void* type, LoopSystem ours);

}  // namespace uht::unity
