// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Finds the world ray query the game's own camera keeps itself out of walls
// with, from the calls it makes to it: a query filter built with a layer mask,
// then
//   query(world, &start, &segment, &hits, &filter, ignored, 0x13, false)
// with the world read from a global, then the hit list and the filter
// destroyed. The call made from the camera update hands the query the
// player's collider, found from the camera just before. Read in Far Cry 4
// (FC64.dll 0x890ef8), Far Cry 5 (FC_m64.dll 0xf3eef4) and Far Cry 6
// (FC_m64d3d12.dll 0x12d9c9c and 0x12938e2, far-cry-6-headtracking
// src/camera_adapter.cpp QueryLean); nothing is pinned per build.
namespace uht::dunia::ray {

// The room the casts give the filter and the hit list each.
inline constexpr std::uint32_t kMaxLocal = 0x40;

// Where the owner's sights byte is set: by `calls` calls, each with byte
// `beside` of the component `component(owner)` returns, to the same value.
struct Setter {
    std::uintptr_t component = 0;
    std::uint32_t beside = 0;
    std::uint32_t sights = 0;
    std::size_t calls = 0;
};

// The game's own eye tracker: the global that points at it, and its byte that
// is set while a tracker is found and the player has eye tracking on
// (dunia_eye_tracker.h).
struct EyeTracker {
    std::uintptr_t global = 0;
    std::uint32_t active = 0;
};

struct Query {
    std::uintptr_t query = 0;
    std::uintptr_t filterConstruct = 0;  // (filter*, mask, flags)
    std::uintptr_t filterDestroy = 0;    // (filter*)
    std::uintptr_t hitsDestroy = 0;      // (hits*)
    std::uintptr_t world = 0;            // the global the world is read from
    std::uint32_t mask = 0;              // the layers the camera's own query is blocked by
    // The hit list is {hits*, ..., count}: where its count is, the top bit of
    // which is not part of it, and how far apart the hits are; each starts
    // with the point hit.
    std::uint32_t countAt = 0;
    std::uint32_t stride = 0;
    // How many bytes the filter's constructor writes, and how many of the hit
    // list the game clears before its calls (0x10 each in Far Cry 4, 5, 6 and
    // Primal): the casts hold both on the stack, kMaxLocal bytes each. When
    // either is unread or larger, `uncastable` says why and nothing is cast.
    std::uint32_t filterSize = 0;
    std::uint32_t hitsSize = 0;
    std::string uncastable;
    // Where the game's own calls return to.
    std::set<std::uintptr_t> sites;
    // The camera update one of those calls is made from, called with the
    // camera in rcx on the thread the world may be queried from, and the chain
    // it finds the player's own collider by, which the query leaves out:
    // collider(body(owner(camera), 0)).
    std::uintptr_t update = 0;
    std::uintptr_t owner = 0, body = 0, collider = 0;
    // The camera's byte the update returns at once on when it is clear.
    std::uint32_t live = 0;
    // The owner's byte that is set while the sights are up: the one the update
    // reads (Far Cry 5 FC_m64.dll 0xf3ea6d, +0x2a79; Far Cry 6
    // FC_m64d3d12.dll 0x12d9714, +0x2afa), or, where it reads none, the one
    // the game sets with a byte of one of the owner's components (`setter`).
    std::optional<std::uint32_t> sights;
    std::optional<Setter> setter;
    // What turns the player to their gaze as the sights come up, tested beside
    // the sights byte the update reads (Far Cry 5 FC_m64.dll 0xf3ea93, +0x18;
    // Far Cry 6 FC_m64d3d12.dll 0x12d9724, +0x41).
    std::optional<EyeTracker> eyeTracker;
};

struct Result {
    std::optional<Query> found;
    std::string why;
};

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code);

std::vector<std::string> Describe(const Query& q, std::uintptr_t base);

}  // namespace uht::dunia::ray
