// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "cry_code.h"
#include "cry_game.h"

// What a profile names for discovery to find in the game's own code: a light
// worn on the head by its component's name and a property its handler names,
// a reticle drawn by a Flash movie by the movie function and the console
// variable that place it, and a call to run with the head pose in the view
// camera by a name the code under it uses. Each is found or refused, with the
// reason; zero or several candidates at any step refuse it, and so does code
// on the way that does not decode.
namespace uht::cry {

// The light component's property handler names `brightness` and hands it to the
// capture setter, the first direct call after the name; the entity is the one pointer
// it loads off its this before the name. The component's class is what the
// factory registered under `component` constructs. SetPosRotScale follows the
// position, rotation and scale getters, every other entry of the one vtable in
// the constant data that holds such a run (IEntity's), and the getters give the
// entity's transform.
std::optional<HeadLight> FindHeadLight(const Module& m, const std::string& component, const std::string& brightness,
                                       std::string& why);

// Every place the movie function is named fetches the HUD element just before
// and hands it to the call just after; the height is the field the console
// variable `yVariable` is registered on, read off its block by the handler its
// change callback jumps to.
std::optional<FlashReticle> FindFlashReticle(const Module& m, const std::string& function, const std::string& yVariable,
                                             std::string& why);

// The one renderer projection the functions in the vtables of `classes`
// (RTTI-decorated names) call: a vtable call on the object a module global
// holds, with that object as this, at a slot where some RTTI vtable has a
// function whose first vtable call is the view camera getter at
// `getViewCameraSlot` on the object another module global holds. A class with
// no RTTI vtable, a function that does not decode, or other than one such call
// refuses it.
std::optional<HudProjection> FindHudProjection(const Module& m, const std::vector<std::string>& classes,
                                               std::uint32_t getViewCameraSlot, std::string& why);

// The function `callers` single callers above the one function that names
// `name`.
std::optional<std::uintptr_t> FindTrackedCall(const Module& m, const std::string& name, int callers, std::string& why);

// The one function `tracked` calls directly that makes a vtable call at
// ISystem::GetViewCamera's byte offset `getSlot`, which is handed the game's own
// camera back. Nothing ties that call's object to ISystem: a tracked call whose
// direct callees call another interface at the same offset must not be named.
std::optional<std::uintptr_t> FindCleanCall(const Module& m, std::uintptr_t tracked, std::uint32_t getSlot,
                                            std::string& why);

}  // namespace uht::cry
