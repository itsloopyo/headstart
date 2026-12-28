// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::unity {

// Whether a camera draws a part of what is seen through a glass: the world and what lies behind it. The gun in the
// player's hands (`held`), and what another camera lays over the picture, stand between the eye and the glass.
// `headed` is whether the camera goes where the head goes, and `world` is the depth of the one the head moves, `first`.
constexpr bool DrawsInGlass(bool held, bool headed, bool first, float depth, float world) {
    return headed && !held && (first || depth < world);
}

}  // namespace uht::unity
