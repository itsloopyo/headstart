// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The game's loaded modules as the discovery reads them: their sections, and the
// structures the LithTech game code leaves in them. Everything here reads
// memory with ReadProcessMemory on this process, so a page that is not there
// reads as nothing rather than faulting, and the tests run it on modules they
// lay out in a buffer.
namespace uht::lithtech {

struct Section {
    std::uintptr_t begin = 0, end = 0;
    bool writable = false;
    bool executable = false;
};

struct Module {
    std::uintptr_t base = 0, end = 0;
    std::string name;
    std::vector<Section> sections;

    bool Contains(std::uintptr_t at) const { return at >= base && at < end; }
    // Inside a section that is not writable: code or read-only data.
    bool InReadOnly(std::uintptr_t at) const;
    bool InWritable(std::uintptr_t at) const;
    // Inside a section that holds code.
    bool InCode(std::uintptr_t at) const;
};

// A loaded module's sections, read off its PE headers.
Module MapModule(HMODULE module);

// The bytes at `at`, or nothing when any of them cannot be read.
bool Read(std::uintptr_t at, void* out, std::size_t size);
template <class T>
std::optional<T> Read(std::uintptr_t at) {
    T v{};
    if (!Read(at, &v, sizeof v)) return std::nullopt;
    return v;
}

// Every address in the module's sections where `bytes` start.
std::vector<std::uintptr_t> FindBytes(const Module& m, const std::string& bytes);
// A run of code matched by its shape: hex bytes, ?? for any byte, and {name}
// or {name:4} for a one- or four-byte value read out of the match. A name
// given twice must read the same both times.
struct ShapeMatch {
    std::uintptr_t at = 0;
    std::map<std::string, std::uint32_t> values;
    std::uint32_t operator[](const std::string& name) const { return values.at(name); }
};
// Every match of `shape` starting in the module's read-only sections, from
// `from` up to `to`. Throws when the shape has no literal byte.
std::vector<ShapeMatch> FindShape(const Module& m, std::string_view shape, std::uintptr_t from = 0,
                                  std::uintptr_t to = UINTPTR_MAX);
// How many bytes `shape` matches.
std::size_t ShapeSize(std::string_view shape);
// Every 4-aligned address in the module's sections holding `value`, in its
// writable ones alone when `writableOnly`.
std::vector<std::uintptr_t> FindWords(const Module& m, std::uint32_t value, bool writableOnly);

// One CAPIHolder the game code keeps for an interface it uses:
// { vtable, const char* name, int32 version, I*& holder_var } (ltmodule.h, the
// F.E.A.R. 1.08 SDK), or the later form without the version,
// { vtable, const char* name, I*& holder_var } (F.E.A.R. 2's game code builds
// them so). The engine connects every holder of a name to the one
// implementation it registered, so `impl` (*holder_var) is the pointer the game
// itself calls. The two forms are told apart by the word after the name: a
// version is a small number, never an address in the module's writable data.
struct Holder {
    std::uintptr_t at = 0;
    std::optional<std::int32_t> version;  // none in the later form
    std::uintptr_t var = 0;
    std::uintptr_t impl = 0;
};
std::vector<Holder> FindHolders(const Module& m, const std::string& name);

// The primary vtable of the class with this MSVC RTTI name (".?AVName@@") in the
// module, through its type descriptor and complete object locator; 0 when the
// class is not there or the records are ambiguous.
std::uintptr_t FindVtable(const Module& m, const std::string& rttiName);

// The one object with `vtable` reached from the module's writable data: a
// pointer variable to it, or the object itself when it is a static. 0 when none
// is, or when two different objects are.
struct Reach {
    std::uintptr_t slot = 0;  // the pointer variable, or 0 for a static object
    std::uintptr_t object = 0;
};
Reach FindObject(const Module& m, std::uintptr_t vtable);

}  // namespace uht::lithtech
