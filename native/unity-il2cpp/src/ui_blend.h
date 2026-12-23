// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "runtime.h"

namespace uht::unity {

// Whether this Unity's own UI material leaves its cover times itself in a picture's alpha, as a (source
// alpha, 1 - source alpha) blend of colour and alpha alike does, or the cover itself. Seen by drawing once
// with it at half cover, or told from Unity's version in a game whose build cannot. Game thread only.
bool UiAlphaSquared(Runtime& rt);

}  // namespace uht::unity
