// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image.h"

// What the engine's code says about itself, read from a mapped image without
// running any of it.
namespace uht::ue2 {

// Every native event wrapper the engine has (eventPlayerCalcView, eventTick,
// ...) is ProcessEvent(FindFunctionChecked(name), &Parms): a direct call to
// FindFunctionChecked whose result is pushed straight into a virtual call. The
// pair seen at the most call sites is that one, by far. Its vtable byte offset
// is ProcessEvent's slot, the same in every UObject subclass.
struct ProcessEventSlot {
    std::uint32_t offset = 0;        // byte offset in the vtable
    std::uint32_t findFunction = 0;  // FindFunctionChecked's address
    int votes = 0;
    int runnerUp = 0;            // the most sites any pair with another lookup has
    std::uint32_t sibling = 0;   // another slot the same lookup feeds, and at how many sites
    int siblingVotes = 0;
};

// Throws when no pair stands out.
ProcessEventSlot FindProcessEventSlot(const source::Image& image);

std::vector<std::string> Describe(const ProcessEventSlot& slot, const source::Image& image);

// gameswf's character::set_variable(const char* path, const char* value),
// thiscall, popping 8: of the functions that log both "error: NULL
// path_to_var passed to set_variable()" and "error: NULL passed to
// set_variable('%s', NULL)", the one that builds a string from the path and
// then one from the value with the same constructor (the other overload
// converts a wide value). BioShock 2 Remastered's HUD is a gameswf movie.
std::vector<std::uint32_t> FindSwfSetVariable(const source::Image& image);

// The constructors of a class with MSVC RTTI (".?AVFCameraSceneNode@@"): the
// functions that store its vtable and return popping `pops` bytes of
// arguments, so its destructors are left out. For an engine linked without
// exports (BioShock's), where the scene node a view is drawn from is built.
struct Constructor {
    std::uint32_t entry = 0;
    std::uint16_t pops = 0;
};
// The bytes of arguments a scene node's constructor pops: an FPlayerSceneNode
// (or BioShock's FCameraSceneNode) takes a viewport, target, view actor, eye,
// rotation and two FOVs; stock Unreal Engine 2's FCameraSceneNode a viewport,
// view actor, eye, rotation and FOV. A function that stores the vtable and
// pops fewer than kLeastSceneNodePops is not looked at.
constexpr std::uint16_t kPlayerSceneNodePops = 0x2c;
constexpr std::uint16_t kCameraSceneNodePops = 0x24;
constexpr std::uint16_t kLeastSceneNodePops = 0x10;
// MSVC's RTTI names of the scene node types.
constexpr const char* kPlayerSceneNodeType = ".?AVFPlayerSceneNode@@";
constexpr const char* kCameraSceneNodeType = ".?AVFCameraSceneNode@@";
std::vector<Constructor> FindConstructors(const source::Image& image, const char* typeName, std::uint16_t minPops);

// The functions that load a dword at `offset` past a register (mov r32,
// [reg+disp32]) and return popping `pops` bytes of arguments. In Thief:
// Deadly Shadows, which names no scene node type, FCameraSceneNode's
// constructor is the one that pops its viewport, view actor, eye, rotation and
// FOV and loads the viewport actor's RendMap this way, to compare it with the
// editor's orthographic views.
std::vector<std::uint32_t> FindReaders(const source::Image& image, std::uint32_t offset, std::uint16_t pops);

}  // namespace uht::ue2
