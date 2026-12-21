// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Four cameras counted as play beside the player's own, CCameraPawnComponent:
// the third-person view of a vehicle, the passenger's, the helicopter's and the
// mortar's. Each runs the update of their base, CCameraComponent, either as its
// own (the third-person vehicle's) or from inside it. A camera in use has a byte
// set by the function three slots after its update and cleared by the next one
// (Far Cry 5 FC_m64.dll 0x83b3280, 0x83c81c0: +0x19). In Far Cry 6 the first also
// puts the camera on its entity's update list and the second takes it off, and
// the camera manager runs the second on the camera in use before it brings in the
// next (Ubisoft FC_m64d3d12.dll 0xea8be0, 0xeb1270, 0xf63160, 0x11d95c0), so the
// pawn's update stops while a vehicle's camera is in use. In Far Cry 5, on foot
// beside a truck, riding in it and leaning out, only the pawn's camera ran the
// update (measured 2026-12-15). Every other camera class is held: photo mode's, the death and
// spectator cameras and character customisation, and also CCameraBombComponent,
// CCameraDroneComponent, CCameraThirdComponent and CFCXAnimatableCameraComponent,
// whose use in the game is not known.
namespace uht::dunia::vehicle {

struct Cameras {
    std::uintptr_t update = 0;  // CCameraComponent's update
    std::array<std::uintptr_t, 4> vtables{};
    std::uintptr_t pawn = 0;   // CCameraPawnComponent's vtable
    std::uint32_t active = 0;  // camera + active: set while it is in use
};

struct Result {
    std::optional<Cameras> found;
    std::string why;
};

// `pawnUpdate`: the update of CCameraPawnComponent (dunia::ray::Query::update),
// which says what slot the update is.
Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t pawnUpdate);

// What a camera that has just run the update is to the gate. `Other` is in use
// and neither the pawn's nor a vehicle's.
enum class Kind { Idle, Pawn, Vehicle, Other };
Kind KindOf(const Cameras& c, std::uintptr_t vtable, std::uint8_t active);

std::vector<std::string> Describe(const Cameras& c, std::uintptr_t base);

}  // namespace uht::dunia::vehicle
