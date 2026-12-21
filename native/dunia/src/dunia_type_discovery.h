// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Finds a class of the game's by its name. Each has a type getter that
// registers the name the first time it runs and is slot 1 of the class's vtable,
// straight or through jumps. Read in Far Cry 5 (FC_m64.dll 0xa4fc460) and Far
// Cry 6 (FC_m64d3d12.dll, Ubisoft 0x12a4ba0, Steam 0x12b6b40), whose getter
// makes the type's record under a lock before it registers the name.
namespace uht::dunia::types {

struct Getter {
    std::optional<std::uintptr_t> at;
    std::string why;
};

Getter Find(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& name);

struct Vtables {
    std::vector<std::uintptr_t> at;  // empty: none, and `why`
    std::string why;
};

// For each of the names in turn, every vtable that holds the class's type getter:
// the class's own, and those of classes derived from it that have no type of
// their own. The image is read once for all the names, since Far Cry 6's is over
// 500 MB.
std::vector<Vtables> VtablesOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                               const std::vector<std::string>& names);

// Every byte of the code, a chunk at a time, each running `overlap` bytes into
// the next. A chunk that does not read is read a page at a time.
void ScanCode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::size_t overlap,
              const std::function<void(std::uintptr_t at, const std::uint8_t* b, std::size_t n)>& visit);

}  // namespace uht::dunia::types
