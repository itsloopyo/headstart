// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "iv_natives.h"

// Dev builds only (UHT_DEV_INPUT): what an unattended rig needs that a new game
// does not give it. A file CameraUnlockGiveWeapon.txt beside the backend
// holding "<weapon type> <ammo>" gives the local player that weapon from the
// HUD's crosshair update, once per time the file appears while there is a
// player; the file is renamed to .done after. The update logs the thread it runs on. Never in a release
// build.
namespace uht::rage::iv::dev {

void StartGiveWeapon(const std::wstring& dir, const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                     std::uintptr_t hud, std::uintptr_t playerPed);

// A file CameraUnlockWatch.txt beside the backend naming natives of the
// profile's [natives], one a line: WatchTick, called from the game's frame
// where the gates are read, reads each with no arguments every 250 ms and logs
// it when its value changes. Only natives that take no arguments belong in it.
// The names in the file, or none when there is no file.
std::vector<std::string> WatchedNames(const std::wstring& dir);
void Watch(std::vector<std::pair<std::string, std::uintptr_t>> natives, NativeReader read);
void WatchTick();

}  // namespace uht::rage::iv::dev
