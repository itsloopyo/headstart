// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "gamebryo_discovery.h"
#include "gamebryo_profile.h"

// The game's live objects, reached through what discovery found and checked
// before each use: committed, writable for their whole extent, and of the
// class discovery named. A check that fails is logged once and switches every
// dependent write off for the rest of the session; nothing is guessed past it.
// After fallout-new-vegas-headtracking src/runtime_discovery.cpp RuntimeObject.
namespace uht::gamebryo::live {

void Set(Bindings bindings);
const Bindings& B();
inline const Addresses& A() { return B().addr; }
inline const Layout& L() { return B().layout; }

// True once a live check failed; the hooks then only put back what they wrote.
bool Failed();
void Reject(const char* reason);

// `object` is committed and writable for `size` bytes and, unless `vtable` is
// 0, starts with that vtable. `restoring` checks even after a failure, so the
// last write can still be put back.
bool Object(const void* object, std::size_t size, std::uint32_t vtable, const char* identity, bool restoring = false);
bool Object(const void* object, std::size_t size, const std::vector<std::uint32_t>& vtables, const char* identity,
            bool restoring = false);

// The Win32 protection of the page holding `address`, or 0 when it is not
// committed or is a no-access or guard page.
std::uint32_t Protection(std::uintptr_t address);

// `object` is an NiCamera (Object's check, through the end of its frustum).
bool IsCamera(const void* object, const char* identity, bool restoring = false);

// The first-person weapon camera the game's main object holds (may be null);
// nothing when the main object fails its check.
std::optional<void*> WeaponCamera();

// Each null while the game has none (the main menu) or when it fails its check.
std::uint8_t* Player();
std::uint8_t* Camera(bool restoring = false);
std::uint8_t* Interface();

// The first-person body is the one shown (not only the camera's point of view).
bool FirstPerson();
bool Aiming();

// A profile path's value; nothing when it cannot be read now.
std::optional<bool> Truth(const profile::Path& path);
// A setting path's value; nothing when it does not read as a finite number.
std::optional<double> Number(const profile::Path& path);

}  // namespace uht::gamebryo::live
