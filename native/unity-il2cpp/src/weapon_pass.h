// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <string>

#include "runtime.h"
#include "unity_engine.h"

// [weapon] pass: a ScriptableRenderPass of the game's that draws what the player holds from a
// fixed view at the world's origin, with a projection it builds through Matrix4x4.Perspective, so
// a pose on the camera never reaches it. The projection it is handed has the head pose in it
// (HeldProjection), which its culling planes are built from too. The game's code outside the
// pass, and what the held things' transforms hold, stay the game's.
namespace uht::unity {

// The projection to hand the pass for the one it asked for. Called on the thread the pass runs on,
// and must not throw.
using HeldProjectionOf = std::function<Matrix4x4(const Matrix4x4& own)>;

// Detours `pass` (Type.Execute) and Matrix4x4.Perspective; never taken off. Throws when the build
// has no such method, with the signature ScriptableRenderPass declares. Call once.
void InstallWeaponPass(Runtime& rt, const std::string& type, const std::string& method, HeldProjectionOf held);

}  // namespace uht::unity
