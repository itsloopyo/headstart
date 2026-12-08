// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/safe_memory.h>

#include "cast.h"

// The game's own values as discovery finds them (discovery.h), and reading them
// in the running game. Every link is a guarded read, since the objects along a
// chain come and go with levels and saves.
namespace uht::four_a::values {

enum class Width { U8, U16, U32, U64 };

// A field on one object along a chain that must read nonzero. Object n is the
// one the nth hop dereferenced (1 is the pointer held by the root).
struct Check {
    int object = 1;
    std::uint32_t offset = 0;
    Width width = Width::U8;

    bool operator==(const Check&) const = default;
};

// A virtual cast the engine makes on one object along a chain: the object at
// `at` from object n goes through its vtable's `slot`, and the hop is added
// to what the cast answers. Discovery finds the slot in the code; which
// function answers it is read off the live object's vtable, since only the
// running game knows the class.
struct Cast {
    int object = 1;
    std::int64_t at = 0;
    std::uint32_t slot = 0;

    bool operator==(const Cast&) const = default;
};

// A value read each frame: the module-relative address `root`, then for each
// hop the pointer there plus the hop (which may be negative, past an
// adjustor). A nonzero `mask` keeps only those bits of what is read. Truthy
// when nonzero, or when `truthy` lists it. A null link, a fault, a failed
// check or a cast that is not a plain adjustment reads as nothing.
struct Chain {
    std::uint32_t root = 0;
    std::vector<std::int64_t> hops;
    Width width = Width::U8;
    std::vector<std::uint64_t> truthy;
    std::vector<Check> checks;
    std::vector<Cast> casts;
    std::uint64_t mask = 0;

    bool operator==(const Chain&) const = default;
};

// The values discovery finds (discovery.h, DiscoverValues), by the name a
// profile reads each under, and how wide each reads: the equipment and the
// torch are objects' addresses.
inline const std::map<std::string, Width> kDiscovered = {
    {"equipment", Width::U64},  {"torch", Width::U64},     {"paused", Width::U8},
    {"aim_hand_1", Width::U8}, {"aim_hand_2", Width::U8}, {"aim_hand_3", Width::U8},
    // The Redux games: the player's vtable (nonzero while a level has a player),
    // its health (a float read as its bits), the CRC32 of the level's name and
    // the bit of the player's state word that is set while the sights are up.
    {"player", Width::U64},     {"health", Width::U32},    {"level", Width::U32},
    {"aiming", Width::U16},
};

namespace detail {

inline bool ReadWidth(std::uintptr_t at, Width w, std::uint64_t& out) {
    using cameraunlock::memory::SafeRead;
    switch (w) {
        case Width::U8: {
            std::uint8_t v = 0;
            if (!SafeRead(at, v)) return false;
            out = v;
            return true;
        }
        case Width::U16: {
            std::uint16_t v = 0;
            if (!SafeRead(at, v)) return false;
            out = v;
            return true;
        }
        case Width::U32: {
            std::uint32_t v = 0;
            if (!SafeRead(at, v)) return false;
            out = v;
            return true;
        }
        case Width::U64:
            return SafeRead(at, out);
    }
    return false;
}

}  // namespace detail

// The value, or nothing when a link is null, a read faults or a check fails.
inline std::optional<std::uint64_t> Read(const Chain& c, std::uintptr_t base) {
    std::uintptr_t at = base + c.root;
    for (std::size_t i = 0; i < c.hops.size(); ++i) {
        std::uintptr_t object = 0;
        if (!cameraunlock::memory::SafeRead(at, object) || object == 0) return std::nullopt;
        for (const Check& check : c.checks) {
            if (check.object != static_cast<int>(i + 1)) continue;
            std::uint64_t v = 0;
            if (!detail::ReadWidth(object + check.offset, check.width, v) || v == 0) return std::nullopt;
        }
        for (const Cast& cast : c.casts) {
            if (cast.object != static_cast<int>(i + 1)) continue;
            const std::uintptr_t from = object + static_cast<std::uintptr_t>(cast.at);
            std::uintptr_t vtable = 0, fn = 0;
            if (!cameraunlock::memory::SafeRead(from, vtable) || !cameraunlock::memory::SafeRead(vtable + cast.slot, fn)) return std::nullopt;
            const auto read = [](std::uint64_t a, std::uint8_t* out, std::size_t n) {
                std::array<std::uint8_t, 12> code{};
                if (n > code.size() || !cameraunlock::memory::SafeRead(static_cast<std::uintptr_t>(a), code)) return false;
                std::memcpy(out, code.data(), n);
                return true;
            };
            const std::optional<std::int64_t> shift = cast::Shift(read, fn);
            if (!shift) return std::nullopt;
            object = from + static_cast<std::uintptr_t>(*shift);
        }
        at = object + static_cast<std::uintptr_t>(c.hops[i]);
    }
    std::uint64_t v = 0;
    if (!detail::ReadWidth(at, c.width, v)) return std::nullopt;
    return c.mask ? v & c.mask : v;
}

inline bool Truthy(const Chain& c, std::uint64_t v) {
    if (c.truthy.empty()) return v != 0;
    for (std::uint64_t t : c.truthy)
        if (v == t) return true;
    return false;
}

}  // namespace uht::four_a::values
