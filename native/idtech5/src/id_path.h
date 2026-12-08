// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>
#include "typeinfo.h"

// A profile path in an id Tech 5 game: a root, then fields by the names the
// engine's type tables give them, through embedded members and pointers.
//
//   game.gameIsPaused                    the live idGameLocal
//   client.<field>                       the live idClientGame
//   <idPresentablePlayer>.wantZoom       the live object of a named class
//   game.m_gameLogic.<arkGameLogicStatePause>.m_isStateActive
//                                        an object the type tables do not
//                                        list as a field, held by a pointer
//                                        somewhere in the one before it and
//                                        known by its class's vtable
//
// A path names fields only; which object a root is found at is the backend's
// business, so a profile carries no offsets.
namespace uht::idt {

struct Path {
    std::string text;
    std::string root;  // "game", "client", or a class name for <Class>
    bool classRoot = false;
    std::vector<std::string> fields;
};

// Throws std::invalid_argument on a path that does not parse.
Path ParsePath(const std::string& text);

// The class a root stands for.
std::string RootClass(const Path& path);

struct BoundPath {
    Path path;
    struct Step {
        std::int32_t offset = 0;
        bool deref = false;
        // A <Class> step: the pointer to an object of `held` among the
        // `span` bytes of the object before it. Found by its vtable, which
        // FindVtables fills; the slot it was last found in is tried first.
        std::string held;
        std::int32_t span = 0;
        std::uintptr_t vtable = 0;
        std::shared_ptr<std::atomic<std::int32_t>> slot;
    };
    std::vector<Step> steps;
    // Bit: a one-bit bool, read as 1 or 0 from the byte at leafOffset.
    enum class Leaf { Int, Float, Double, Pointer, Object, Bit };
    Leaf leaf = Leaf::Int;
    std::string leafType;  // the class an object path ends at
    std::int32_t leafOffset = 0;
    std::int32_t leafSize = 0;
    std::uint8_t leafMask = 0;  // Bit only
};

// Resolves every field against the type tables; throws std::runtime_error
// naming the field that is missing or cannot be read through.
BoundPath Bind(const Path& path, const TypeInfo& types);

// Fills the vtable of each <Class> step from RTTI; throws std::runtime_error
// when the class has none.
void FindVtables(BoundPath& path, const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map);

// A path that ends at an object of class `type` or a pointer to one: an
// embedded member, or a pointer field followed. Throws std::runtime_error as
// Bind does, and when the field holds anything else.
BoundPath BindObject(const Path& path, const TypeInfo& types, const std::string& type);

// Where an object path's object is, or nothing when a pointer on the way, or
// the one at its end, is null or does not read.
std::optional<std::uintptr_t> Address(const cameraunlock::memory::Memory& mem, const BoundPath& path, std::uintptr_t root);

// The value at the path from the root object, or nothing when a pointer on
// the way is null or a read fails.
std::optional<double> Read(const cameraunlock::memory::Memory& mem, const BoundPath& path, std::uintptr_t root);

}  // namespace uht::idt
