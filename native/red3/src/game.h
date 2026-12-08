// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <initializer_list>
#include <optional>

#include <cameraunlock/memory/safe_memory.h>
#include <string>

#include "discover.h"
#include "red_math.h"
#include "script_code.h"

// The running game, read through what discovery found. Everything here runs
// inside the game's camera calculation (view.h), but for FrameCode and
// SkipParameters, which a script native's detour calls, and reads the game's objects guarded: a handle the game is letting go of may
// already point at freed memory, and that must not take the game down.
namespace uht::red3::game {

// The image's load address, for the RVAs discovery found.
void Init(std::uintptr_t imageBase);
std::uintptr_t At(std::uint32_t rva);

template <class T>
std::optional<T> Read(std::uintptr_t from) {
    T v{};
    if (!from || !cameraunlock::memory::SafeRead(from, v)) return std::nullopt;
    return v;
}

// Where a THandle's block keeps its object (found::View::handleObject).
void InitHandles(std::uint32_t objectInBlock);
// The object a THandle field at `field` refers to: the field holds the
// object's handle block, which keeps the object. Null when it is empty or
// does not read.
std::uintptr_t Object(std::uintptr_t field);

// Calls a script native that takes no parameters on `object`, with a frame
// of its own, writing its result to `result`.
void Call(const found::Native& native, std::uintptr_t object, void* result);

// A script native as the game calls one: its object, the script's stack
// frame and where its result goes.
using NativeFn = void(__fastcall*)(void* context, void* frame, void* result);

// The code bytes the running game keeps `script.copyFour` under in its
// handlers' table. Nothing when the handler is under none, or when the
// handler under script::kLeftOut is not a lone ret.
std::optional<script::CopyFourCodes> CopyFourCodes(const found::Script& script);

// Calls the script native at `fn` on `context` (the object, with the native's
// this adjustment added), handing it `args` through `copyFour`. `result` may
// be null for a native that gives none.
void CallWith(NativeFn fn, std::uintptr_t context, std::uint8_t copyFour, std::initializer_list<script::Arg> args, void* result);

// Where the script frame a native was handed has its code pointer now.
const std::uint8_t* FrameCode(const void* frame);

// For a detour that stands in for a native: steps `frame` past `count`
// parameters and the byte after them, running each parameter's handler as the
// native would, so the script goes on as if the native had run.
void SkipParameters(const found::Script& script, void* frame, unsigned count);

// The CName for `text`, made through the game's names pool as its scripts'
// names are.
std::uint32_t Name(const found::Player& player, const char* text);

// The world matrix of the entity's bone `index` as the entity writes it: rows
// of four, the bone's axes and then its translation. Nothing when the vtable
// does not read or the translation is not finite.
std::optional<std::array<float, 16>> BoneMatrix(const found::Head& head, std::uintptr_t entity, int index);

// That matrix's translation.
std::optional<V3> BoneWorld(const found::Head& head, std::uintptr_t entity, int index);

// The groups StaticTrace takes when a script names none: each default
// group's bit is its place in the game's collision group table. 0 while the
// table does not read.
std::uint64_t DefaultGroups(const found::Trace& trace);

// The world's physics and the static trace in its vtable.
struct Physics {
    std::uintptr_t physics = 0, trace = 0;
};
// Nothing when the world has no physics or its vtable does not read.
std::optional<Physics> PhysicsOf(const found::Trace& trace, std::uintptr_t world);

// The static trace from `a` to `b` (metres) through `groups`: the hit's
// position and normal, or nothing when it hits nothing.
struct Hit {
    V3 position, normal;
};
std::optional<Hit> StaticTrace(const found::Trace& trace, const Physics& physics, std::uint64_t groups, const V3& a, const V3& b);

}  // namespace uht::red3::game
