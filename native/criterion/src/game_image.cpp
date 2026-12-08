// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game_image.h"

#include <Windows.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/memory/pattern_scanner.h>

namespace uht::criterion::game_image {
namespace {

namespace mem = ::cameraunlock::memory;

// The headers are read from the image's first page.
constexpr std::size_t kHeaderBytes = 0x1000;

std::string Hex8(std::uintptr_t v) {
    char text[16];
    std::snprintf(text, sizeof text, "%08X", static_cast<unsigned>(v));
    return text;
}

}  // namespace

Image Copy() {
    std::uintptr_t base = 0;
    std::size_t size = 0;
    if (!mem::GetModuleRange(GetModuleHandleW(nullptr), base, size)) throw std::runtime_error("the game's executable image cannot be read");
    std::vector<std::uint8_t> headers(kHeaderBytes);
    SIZE_T headerBytes = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base), headers.data(), headers.size(), &headerBytes))
        throw std::runtime_error("the game's executable headers cannot be read");
    // Readable sections lie next to each other as mapped, and a run read
    // across them would put code and data in one run, where the recipes
    // cannot tell them apart. Each section is read whole as one run, as the
    // tests map the exe from its file.
    Image image;
    for (const scan::Section& section : scan::Layout(headers.data(), headerBytes).sections) {
        if (section.size == 0) continue;
        if (section.rva > size || size - section.rva < section.size)
            throw std::runtime_error("the game's executable section at +0x" + Hex8(section.rva) + " lies past its image");
        const std::uintptr_t start = base + section.rva;
        std::uintptr_t cursor = start, runBase = 0;
        std::size_t runSize = 0;
        if (!mem::NextReadableRange(cursor, start + section.size, runBase, runSize) || runBase != start || runSize != section.size)
            throw std::runtime_error("the game's executable section at 0x" + Hex8(start) + " is not readable whole");
        std::vector<std::uint8_t> copy(runSize);
        SIZE_T read = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(runBase), copy.data(), runSize, &read) || read != runSize)
            throw std::runtime_error("the game's executable section at 0x" + Hex8(start) + " could not be copied");
        image.copies.push_back(std::move(copy));
        image.runs.push_back({image.copies.back().data(), runSize, runBase, section.writable});
    }
    // A copy pushed may move the ones before it; the runs point into them once all are made.
    for (std::size_t i = 0; i < image.runs.size(); ++i) image.runs[i].bytes = image.copies[i].data();
    if (image.runs.empty()) throw std::runtime_error("no part of the game's executable image could be read");
    return image;
}

}  // namespace uht::criterion::game_image
