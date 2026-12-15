// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include <cameraunlock/memory/memory_view.h>

// Finds a class of the game's by its name. Each has a type getter that
// registers the name the first time it runs and is slot 1 of the class's vtable,
// straight or through jumps. Read in Far Cry 5 (FC_m64.dll 0xa4fc460).
namespace uht::dunia::types {

struct Getter {
    std::optional<std::uintptr_t> at;
    std::string why;
};

Getter Find(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& name);

struct Vtable {
    std::optional<std::uintptr_t> at;
    std::string why;
};

Vtable VtableOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& name);

// Every byte of the code, a chunk at a time, each running `overlap` bytes into
// the next. A chunk that does not read is read a page at a time.
void ScanCode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::size_t overlap,
              const std::function<void(std::uintptr_t at, const std::uint8_t* b, std::size_t n)>& visit);

}  // namespace uht::dunia::types
