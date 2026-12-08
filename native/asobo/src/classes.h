// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

#include "discover.h"
#include "game.h"

// The classes of the game's live objects, by the vtable each starts with and
// the RTTI that names it.
namespace uht::asobo::classes {

inline bool Plausible(std::uintptr_t p) { return p >= 0x10000 && p < 0x7FFFFFFFFFFF && !(p & 7); }

inline std::uint32_t PrimaryVtable(const cameraunlock::memory::pe::Rtti& rtti, const char* name) {
    const auto v = rtti.Vtables(name);
    if (v.empty() || v.front().offset != 0) throw std::runtime_error(std::string("the game has no ") + name + " class with a vtable of its own");
    return v.front().rva;
}

// ".?AVName@@" as "Name"; anything else as it is. A view into `decorated`.
inline std::string_view Plain(std::string_view decorated) {
    constexpr std::string_view head = ".?AV", tail = "@@";
    if (decorated.size() < head.size() + tail.size() || !decorated.starts_with(head) || !decorated.ends_with(tail)) return decorated;
    return decorated.substr(head.size(), decorated.size() - head.size() - tail.size());
}

// The decorated class name of the object at `object`, "" when it starts with
// no vtable of the image's. Not thread-safe: each thread keeps its own. A name
// is kept for the life of the Names, so a view of one stays good that long.
class Names {
public:
    Names(const cameraunlock::memory::pe::Image& image, const cameraunlock::memory::pe::Rtti& rtti) : image_(image), rtti_(rtti) {}

    const std::string& Of(std::uintptr_t object) {
        static const std::string none;
        if (!Plausible(object)) return none;
        const std::optional<std::uintptr_t> vt = game::Read<std::uintptr_t>(object);
        if (!vt) return none;
        const auto known = names_.find(*vt);
        if (known != names_.end()) return known->second;
        const std::optional<std::uint32_t> rva = image_.RvaOf(*vt);
        if (!rva) return none;
        return names_.emplace(*vt, rtti_.ClassOf(*rva)).first->second;
    }

private:
    const cameraunlock::memory::pe::Image& image_;
    const cameraunlock::memory::pe::Rtti& rtti_;
    std::map<std::uintptr_t, std::string> names_;
};

}  // namespace uht::asobo::classes
