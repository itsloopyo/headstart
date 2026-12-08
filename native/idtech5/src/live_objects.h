// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>
#include "typeinfo.h"

// id Tech 5 keeps its game singletons on the heap with nothing in the image
// pointing at them (idGameLocal, idPresentablePlayer: wolfenstein-the-new-order-
// headtracking Headstart's notes "idGameLocal"), so the one handle on an object is
// its vtable, and the way to it is a sweep of the heap for that pointer. The
// engine leaves freed and copied objects behind that still carry the vtable,
// so a candidate must also have the shape the type tables give its class.
namespace uht::idt {

// What a live object of a class looks like: its vtable, and for each of its
// first few embedded polymorphic members that member's vtable at its offset,
// plus every pointer inside that member typed as the class itself (an
// owner back-pointer), which must point at the object. A copy of the object
// elsewhere fails the back-pointers; reused memory fails the vtables.
struct Shape {
    std::string cls;
    std::uintptr_t vtable = 0;
    std::size_t size = 0;
    struct Member {
        std::string name;
        std::int32_t offset = 0;
        std::uintptr_t vtable = 0;
        std::vector<std::int32_t> backPointers;  // offsets in the object
    };
    std::vector<Member> members;
};

// Throws when the class is not in the type tables or has no RTTI.
Shape ShapeOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const TypeInfo& types, const std::string& cls);

bool HasShape(const cameraunlock::memory::Memory& mem, const Shape& shape, std::uintptr_t object);

// The live object of one class, found by the shared sweep and kept until it
// stops looking live.
class LiveObject {
public:
    using Test = std::function<bool(std::uintptr_t)>;

    // `adopt` must also hold for a candidate to be taken; `keep` must go on
    // holding for it to be kept. Both default to the shape alone.
    LiveObject(const cameraunlock::memory::Memory& mem, Shape shape, Test adopt = {}, Test keep = {});
    ~LiveObject();
    LiveObject(const LiveObject&) = delete;
    LiveObject& operator=(const LiveObject&) = delete;

    // The object, or 0 while there is none. Any thread; asking is what keeps
    // the sweep looking for it.
    std::uintptr_t Get();

    const Shape& GetShape() const { return shape_; }

    // The sweep's side: a candidate whose first qword is the vtable.
    bool Offer(std::uintptr_t object);
    bool Wanted() const { return !found_.load() && wanted_.load(); }

private:
    const cameraunlock::memory::Memory& mem_;
    Shape shape_;
    Test adopt_, keep_;
    std::atomic<std::uintptr_t> found_{0};
    std::atomic<bool> wanted_{false};
};

// Starts the one thread that sweeps the heap every few seconds for each
// LiveObject asked for and not found, on the first call only. Logs what each
// sweep found.
void StartSweeper();

}  // namespace uht::idt
