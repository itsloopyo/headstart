// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "path.h"
#include "reflection.h"

namespace uht::ue2 {

// Walks profile paths through live objects. A property step reads an object,
// class, bool, byte, int, float, name or string property, or an array as its
// length; a call step runs the function through ProcessEvent.
class PathReader {
public:
    // Runs `function` on `object` with `params`, a zeroed block of the function's ParmsSize.
    using Invoke = std::function<void(std::uintptr_t object, std::uintptr_t function, std::uint8_t* params)>;

    PathReader(const Reflection& refl, Invoke invoke) : refl_(refl), invoke_(std::move(invoke)) {}

    // The value at the end of `path`, walked from `root`. nullopt with `why`
    // when a link is null or a name does not resolve; `missing`, when given,
    // says it was a name.
    std::optional<Value> Read(const Path& path, std::uintptr_t root, std::string& why, bool* missing = nullptr);

    // Forgets every class it has looked a name up in; after a level change,
    // when a class can be freed and its memory given to another.
    void Forget() { functions_.clear(); }

private:
    std::optional<Value> ReadProperty(const Property& p, std::uintptr_t at, std::string& why) const;

    const Reflection& refl_;
    Invoke invoke_;
    std::map<std::pair<std::uintptr_t, std::string>, std::uintptr_t> functions_;
};

}  // namespace uht::ue2
