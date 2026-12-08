// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

// What both RAGE backends (x64 and GTA IV's x86) do the same way at startup.
namespace uht::rage::setup {

// The game's exe file name, like RDR2.exe.
std::wstring ExeName();

struct Image {
    std::uintptr_t base = 0;
    std::size_t size = 0;
};

// The game's own image, logged; throws when Windows will not say where it is.
Image MainImage();

// Starts MinHook, before the first hook; throws when it will not start.
void StartHooks();

// The config's world-space yaw, unless the profile pins it for this game.
void SetYaw(bool configWorldSpaceYaw, const std::optional<bool>& profilePin);

}  // namespace uht::rage::setup
