// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// The engine's AngelScript registrations, read out of its code. HPL3 registers
// each script function in one statement: the declaration string is built into
// a stack temporary, the native function's address is loaded beside it, both
// go to the registering call, and the temporary is destroyed. Compilers order
// the two loads either way round, so a statement is bounded by data flow rather
// than by position: it ends at the last call that takes the declaration's stack
// temporary in rcx (the destructor), and holds exactly one declaration and one
// function address.
namespace uht::hpl3 {

struct Registration {
    std::string decl;
    std::string name;            // FunctionName(decl)
    std::uintptr_t function = 0; // 0 when the statement held no single function address
    std::uintptr_t site = 0;     // the instruction that loads the declaration
};

struct RegistrationScan {
    // In code order: by registering function, then by statement. Statements
    // whose function could not be read are kept (function 0) so that a run of
    // names still lines up with the game's own listing.
    std::vector<Registration> all;
    std::size_t functionsScanned = 0;
};

// Whether a constant string reads as a script declaration: printable, an
// identifier before a bracket, ending in ")" or ") const".
bool LooksLikeDeclaration(const std::string& s);

RegistrationScan ScanRegistrations(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code);

// The engine's writer for its own script API listing, the file it saves as
// hps_api.hps when asked to. It belongs to the documentation object at
// [[global] + offset] and takes the path as a std::wstring. Found at the one
// place the engine calls it, beside the wide string "hps_api.hps".
struct ListingWriter {
    std::uintptr_t global = 0;
    std::int32_t offset = 0;
    std::uintptr_t writer = 0;
};

std::optional<ListingWriter> FindListingWriter(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code);

}  // namespace uht::hpl3
