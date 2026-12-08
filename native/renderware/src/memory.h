// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#include <cameraunlock/memory/process_memory.h>
#include <cameraunlock/memory/safe_memory.h>

// Reads and writes of the game's memory that never fault: each is checked
// against the pages it touches first. A guard page is never touched (the UE3
// x86 backend crashed Spec Ops on one).
namespace uht::rw::mem {

// A 32-bit field read with no check, at an address whose pages the caller has checked.
inline std::uint32_t U32(std::uintptr_t address) { return *reinterpret_cast<const std::uint32_t*>(address); }

// Through core's ProcessMemory: each thread keeps the readable regions it was told of for
// 100 ms, so a hop chain or a skeleton read every frame does not ask VirtualQuery each field,
// and the copy itself is guarded against a page freed in between.
template <class T>
std::optional<T> Read(std::uintptr_t address) {
    T out;
    if (!cameraunlock::memory::ProcessMemory{}.Read(address, &out, sizeof(T))) return std::nullopt;
    return out;
}

// The committed, readable pages of the process at one moment, for checking
// many candidate pointers quickly while scanning.
class RegionMap {
public:
    RegionMap();
    bool Readable(std::uintptr_t address, std::size_t size) const;
    // Private read-write regions (the heap): where objects live.
    std::vector<std::pair<std::uintptr_t, std::size_t>> HeapRegions() const;

private:
    struct Region {
        std::uintptr_t start, end;
        bool heap;
    };
    std::vector<Region> regions_;
};

// The running executable's image.
struct Image {
    std::uintptr_t base = 0;
    std::uint32_t size = 0;
    std::uint32_t timeDateStamp = 0;
    std::uint32_t sizeOfImage = 0;
    struct Section {
        std::uintptr_t start, end;
        bool code, writable;
    };
    std::vector<Section> sections;

    bool InCode(std::uintptr_t address) const;
};

// Reads the headers of the image this process started from. Throws when it is
// not a 32-bit PE.
Image ThisImage();

}  // namespace uht::rw::mem
