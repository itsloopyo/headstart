// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// The draws the pose reaches past the world camera: the first-person weapon,
// drawn by a camera of its own and turned by the head's turn so it stays on
// the aim (RenderAccumulator); the sky dome, moved with the lean
// (SkyShader's geometry upload); and the first-person skeleton, which carries
// the rig's share of the lean (the first-person update).
namespace uht::gamebryo::view::passes {

// Hooks the three; throws when one does not go in.
void Install();

}  // namespace uht::gamebryo::view::passes
