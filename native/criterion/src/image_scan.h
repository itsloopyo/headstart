// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Reading a Criterion game's executable image by the shape of its code: the
// runs it is read as, byte patterns, strings named once, and the bounds of
// the function around an address. The recipes (gate_recipes.h,
// cull_recipes.h) are built from these; no address is pinned.
namespace uht::criterion::scan {

// One run of the game's image as mapped: its bytes and the address of the first.
// A run never spans two of the image's sections (ImageLayout): the recipes
// tell the code's section from the data's by the run an address lies in.
// `writable` runs hold what the game writes as it runs (a copied string, a
// pointer, bytes that look like code), which grows the later the backend is
// injected, so strings, references and code are looked for only in the
// others. A value a recipe finds may still lie in a writable run.
struct Run {
    const std::uint8_t* bytes;
    std::size_t size;
    std::uintptr_t base;
    bool writable;
};

// A PE32 image's sections, read from its headers, which are the same on disk
// and as mapped: where each lies in the mapped image (rva, size) and in the
// file (raw, rawSize), and whether the game may write it: IMAGE_SCN_MEM_WRITE
// without IMAGE_SCN_MEM_EXECUTE, as an exe's code section may be marked both.
struct Section {
    std::uint32_t rva;
    std::uint32_t size;
    std::uint32_t raw;
    std::uint32_t rawSize;
    bool writable;
};
struct ImageLayout {
    std::uint32_t preferredBase;
    std::vector<Section> sections;
};

// The layout from the image's first `size` bytes. Throws std::runtime_error
// when they are not a PE32 image's headers or do not hold its section table.
ImageLayout Layout(const std::uint8_t* headers, std::size_t size);

// A byte pattern: each entry a byte, or -1 for any byte ("??").
using Pattern = std::vector<int>;

// "89 1D ?? ??" as a Pattern. Throws std::invalid_argument on anything else.
Pattern Parse(std::string_view text);

// The addresses in the runs that are not writable where `pattern` matches.
std::vector<std::uintptr_t> FindAll(const std::vector<Run>& runs, const Pattern& pattern);

// "0x" and `v` in upper-case hex, for refusals.
std::string Hex(std::uintptr_t v);

bool MatchesAt(const Run& run, std::size_t at, const Pattern& pattern);

// The run holding [address, address + length), or null.
const Run* RunOf(const std::vector<Run>& runs, std::uintptr_t address, std::size_t length);

std::uint32_t U32(const Run& run, std::size_t at);

// The four bytes of `address`, low first.
Pattern AddressBytes(std::uintptr_t address);

// Where `text` and a 0 lie in the image's read-only sections, found once.
// Throws std::runtime_error when it is there none or more times.
std::uintptr_t StringOnce(const std::vector<Run>& runs, std::string_view text);

// Where the image's read-only sections hold the address of the string
// `text`, found once: the one piece of code that names it. Throws
// std::runtime_error otherwise.
std::uintptr_t NamedOnce(const std::vector<Run>& runs, std::string_view text);

// A function's bytes in its run: [start, end), end at its ret, and how many
// bytes of arguments the ret pops (0 for a plain ret).
struct Function {
    const Run* run;
    std::size_t start;
    std::size_t end;
    std::uint8_t pops;
};

// The function holding `at`: back to push ebp; mov ebp, esp after int3, on to
// its first ret. `what` names `at` in the refusals. The bytes are not decoded:
// a ret or prologue shape inside another instruction's operand would misplace
// the function without a refusal.
Function FramedAround(const Run& r, std::size_t at, const std::string& what);

// The function holding `at` when it need not start with a frame: back to the
// ret and int3 padding that end the function before it, on to its own ret.
Function PaddedAround(const Run& r, std::size_t at, const std::string& what);

// Whether `pattern` matches anywhere in [from, to) of `r`.
bool Holds(const Run& r, std::size_t from, std::size_t to, const Pattern& pattern);

}  // namespace uht::criterion::scan
