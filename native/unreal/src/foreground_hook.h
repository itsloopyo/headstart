// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_set>

#include <cameraunlock/unreal/ue_math.h>

#include <cameraunlock/memory/process_memory.h>

// The weapon pass's projection (foreground.h) put right where the build draws
// one. Nothing in the engine names the function that builds it, so it is found
// from the render call: the LocalPlayer function the view came back to, or the
// one that called that, whose projection data out-parameter holds a second
// perspective matrix as much narrower than the world's as ForegroundFOV is
// against the FOV. Once found, each of its calls turns that matrix.
namespace uht::foreground {

// `foregroundAfterLocation`: MinimalViewInfo.ForegroundFOV from Location.
// `realSize`: 4 where the engine's matrices are float, 8 where double.
void Start(const cameraunlock::memory::LoadedModule& code, const std::unordered_set<std::uintptr_t>& localPlayerFunctions,
           std::ptrdiff_t fovAfterLocation, std::ptrdiff_t foregroundAfterLocation, std::size_t realSize);

// The view detour, on a render call on the game thread, with the view it
// handed back: `clean` is the game's, `tracked` the one drawn.
void Drawn(std::uintptr_t returnAddress, std::uintptr_t viewInfoLocation, const ::cameraunlock::unreal::FRotator& clean,
           const ::cameraunlock::unreal::FRotator& tracked);

}  // namespace uht::foreground
