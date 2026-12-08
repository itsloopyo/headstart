// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "scan.h"

#include <Windows.h>

#include <cameraunlock/memory/pattern_scanner.h>

namespace uht::bondi::scan {

namespace memory = ::cameraunlock::memory;

Image Exe() {
    Image image;
    if (!memory::GetModuleRange(GetModuleHandleW(nullptr), image.base, image.size))
        throw std::runtime_error("the game executable's range could not be read");
    return image;
}

std::uint8_t* Unique(const Image& image, const char* what, std::string_view pattern) {
    auto* first = static_cast<std::uint8_t*>(memory::ScanPatternInRange(image.base, image.size, pattern));
    if (!first) throw std::runtime_error(std::string(what) + " was not found in LANoire.exe");
    const std::uintptr_t next = reinterpret_cast<std::uintptr_t>(first) + 1;
    if (memory::ScanPatternInRange(next, image.base + image.size - next, pattern))
        throw std::runtime_error(std::string(what) + " matched more than once in LANoire.exe");
    return first;
}

int All(const Image& image, std::string_view pattern, std::uint8_t** found, int max) {
    int n = 0;
    std::uintptr_t from = image.base;
    while (auto* hit = static_cast<std::uint8_t*>(memory::ScanPatternInRange(from, image.base + image.size - from, pattern))) {
        if (n == max) return max + 1;
        found[n++] = hit;
        from = reinterpret_cast<std::uintptr_t>(hit) + 1;
    }
    return n;
}

const Actors& ActorList(const Image& image) {
    // The list global loaded, the player read off it and tested, then a field of the player read.
    static const Actors actors = [&] {
        const std::uint8_t* at = Unique(image, "the actor list", "A1 ?? ?? ?? ?? 8B 40 ?? 85 C0 74 14 8B 80 ?? ?? ?? ??");
        const std::uintptr_t list = Address(at + 1);
        if (!image.Holds(list, 4)) throw std::runtime_error("the actor list global is outside LANoire.exe");
        if (at[7] & 0x80) throw std::runtime_error("the actor list keeps the player before its start");
        return Actors{reinterpret_cast<std::uint8_t**>(list), at[7]};
    }();
    return actors;
}

std::uint32_t ActorRows(const Image& image) {
    // The transform setter's four stores of the rows (imm32 at +6).
    static const std::uint32_t rows = static_cast<std::uint32_t>(Address(
        Unique(image, "the actor's transform setter",
               "0F 28 06 0F 29 83 ?? ?? ?? ?? 0F 28 46 10 0F 29 83 ?? ?? ?? ?? 0F 28 46 20 0F 29 83 ?? ?? ?? ?? 0F 28 46 30 0F 29 83 ?? ?? ?? ?? 8B 83 ?? ?? ?? ??") +
        6));
    return rows;
}

const char* ClassName(const Image& image, const void* object) {
    if (!object) return "none";
    const std::uintptr_t vtable = *static_cast<const std::uintptr_t*>(object);
    if (!image.Holds(vtable - 4, 4)) return "?";
    const std::uintptr_t col = *reinterpret_cast<const std::uintptr_t*>(vtable - 4);
    if (!image.Holds(col, 16)) return "?";
    const std::uintptr_t td = *reinterpret_cast<const std::uintptr_t*>(col + 12);
    if (!image.Holds(td, 12)) return "?";
    return reinterpret_cast<const char*>(td + 8);
}

}  // namespace uht::bondi::scan
