// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>

#include <cameraunlock/memory/memory_view.h>

// The Ascent's own steering and aim functions, found in its code by shape and
// by the field offsets reflection gives, never by address. Each search answers
// every function that fits; the caller takes exactly one.
namespace uht::ascent {

// UTheAscentPlayerInputHandlerComponent's movement direction:
// FVector* f(handler, FVector* out, const float* input, USceneComponent* camera).
// It reads the second float of the input (movss xmm8, [r8+4]), loads
// MinSpeedModifiers' count from `this` in its first instructions and scales by
// mDefaultSpeed.
std::set<std::uintptr_t> FindMoveDirection(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                           std::uint32_t minSpeedModifiersNum, std::uint32_t defaultSpeed);

// The handler's desired aim yaw: float f(handler, input, pawnLocation, camera).
// It keeps its four arguments, reads ControlMode and, when it is `gamepad`
// (EControlModes::Gamepad), hands all four to another function, the gamepad's
// aim. Each match, with the gamepad's aim it calls.
std::map<std::uintptr_t, std::uintptr_t> FindAimYaw(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                                    std::uint32_t controlMode, std::uint8_t gamepad);

// Where the aim stick is in the input, in floats: the one pair of floats the
// gamepad's aim reads from the input, through the register its opening keeps
// it in (mov r64, rdx), before that register is loaded again. Every unwind
// part of the function is read, in address order. Steam build 26652125 keeps
// it in rbp and reads [rbp+0xC] and [rbp+8].
std::optional<std::size_t> FindAimStick(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t gamepadAim);

// What the radar asks the follow camera, ATheAscentCoopCamera::GetCameraRotation
// and GetAveragePlayerPoint: the function the reflected function's native thunk
// calls that opens by loading this->`field`, CameraComponent for the first and
// AveragePlayerPoint for the second.
std::set<std::uintptr_t> FindCameraQuery(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                         std::uintptr_t thunk, std::uint32_t field);

// Where the radar asks those two, as the addresses its calls return to.
struct RadarCalls {
    std::set<std::uintptr_t> point, rotation;
    // The function that puts a marker in its place, f(marker, component, const
    // FVector* fromThePoint), and the one that takes the marker's icon from its
    // component again, f(marker). The component keeps whether it is out of the
    // radar's range in one byte, at `outOfRange`, which the game writes just
    // before it has the icon taken again. Every match, of which one is wanted.
    std::set<std::uintptr_t> place, takeIcon;
    std::set<std::uint32_t> outOfRange;
};
// A marker is placed by a function that asks for the point and calls the one
// that asks for the rotation. The damage indicators ask for the rotation in a
// function that keeps the camera in their own field, at `indicatorCamera`. The
// game asks both queries from elsewhere too, and those are left out.
RadarCalls FindRadarCalls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                          std::uintptr_t rotation, std::uintptr_t point, std::uint32_t indicatorCamera);

// The gun's aim point query, actor* f(weapon, FVector* out, assist): reached
// from GetFireEndPoint's native thunk, through a function that opens its work
// with lea r8, [rcx+assist]; lea rdx, [rsp+out]; call query.
std::set<std::uintptr_t> FindAimPointQuery(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                           std::uintptr_t fireEndPointThunk);

// TheAscentGunWeaponBase::GetFireStartPoint itself: the function both its
// native thunk and the aim point query call.
std::set<std::uintptr_t> FindFireStartPoint(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                            std::uintptr_t fireStartPointThunk, std::uintptr_t aimPointQuery);

// Where a widget pinned to the world goes on screen, bool f(widget, const
// FVector* point, const FVector2D* offset, FVector2D* out): within a few calls
// of SetPositionOfWidget3D's native thunk, keeping four arguments in its
// opening and itself calling the game's own projection, which drops the sign of the depth before it tests it for zero.
std::set<std::uintptr_t> FindWidgetPlacement(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                             std::uintptr_t setPositionThunk);

}  // namespace uht::ascent
