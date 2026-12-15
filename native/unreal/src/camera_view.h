// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <cameraunlock/memory/process_memory.h>
#include <cameraunlock/unreal/ue_math.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "ue_engine.h"

// The view APlayerCameraManager keeps of the last camera update, which the
// engine hands out by reference from the virtual GetCameraCacheView. A game
// that aims by it (Hogwarts Legacy) never asks GetPlayerViewPoint, so it is
// given the first-person eye here instead.
namespace uht::camera_view {

// Where the kept view (a MinimalViewInfo) is in a camera manager, the byte
// offset of the virtual that returns its address in the manager's vtable, and
// where a player controller keeps its camera manager.
struct Getter {
    std::ptrdiff_t view = 0;
    std::size_t viewSize = 0;
    std::size_t slot = 0;
    std::uintptr_t function = 0;
    std::ptrdiff_t controllerManager = 0;
};

// The byte offset of the one entry of `vtable` that is `lea rax, [rcx + field];
// ret`. Throws when none or more than one is.
std::size_t FieldAddressSlot(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                             std::uintptr_t vtable, std::ptrdiff_t field);

// Read off the reflected CameraCachePrivate and the engine's own camera
// manager class. Throws when the build lacks either.
Getter FindGetter(const ::cameraunlock::unreal::Reflection& refl, const cameraunlock::memory::ModuleMap& module);

// Whether the getter's caller that returns to `returnAddress`, in the function
// starting at `function`, took the camera manager off a player controller: it
// loads a register from `controllerManager` past another before the call. The
// manager's own methods, which the render view goes through and which must see
// the game's view, call the getter on themselves.
bool TakesManagerOffController(const cameraunlock::memory::Memory& mem, std::uintptr_t function, std::uintptr_t returnAddress,
                               std::ptrdiff_t controllerManager);

// `kept`, a MinimalViewInfo, copied to `out` and looking from `eye` along
// `facing` at the FOV the frame is drawn at, `fov`, or its own where that is 0.
void FromEye(const void* kept, std::size_t size, const ue::ViewInfoLayout& layout, bool doubles,
             const ::cameraunlock::unreal::FVector& eye, const ::cameraunlock::unreal::FRotator& facing, float fov,
             std::vector<std::uint8_t>& out);

}  // namespace uht::camera_view
