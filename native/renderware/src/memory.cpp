// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "memory.h"

#include <Windows.h>

#include <algorithm>
#include <stdexcept>

namespace uht::rw::mem {
namespace {

constexpr DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                            PAGE_EXECUTE_WRITECOPY;
constexpr DWORD kWritable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

}  // namespace

RegionMap::RegionMap() {
    std::uintptr_t at = 0x10000;
    for (;;) {
        MEMORY_BASIC_INFORMATION m{};
        if (!VirtualQuery(reinterpret_cast<const void*>(at), &m, sizeof(m))) break;
        const auto start = reinterpret_cast<std::uintptr_t>(m.BaseAddress);
        const std::uintptr_t end = start + m.RegionSize;
        if (m.State == MEM_COMMIT && !(m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && (m.Protect & kReadable)) {
            // Uncached and write-combined pages are buffers the driver maps for the
            // GPU; reading them crawls and holds up the device the game renders with.
            const bool heap = m.Type == MEM_PRIVATE && (m.Protect & kWritable) && !(m.Protect & (PAGE_NOCACHE | PAGE_WRITECOMBINE));
            if (!regions_.empty() && regions_.back().end == start && regions_.back().heap == heap) regions_.back().end = end;
            else regions_.push_back({start, end, heap});
        }
        if (end <= at) break;
        at = end;
    }
}

bool RegionMap::Readable(std::uintptr_t address, std::size_t size) const {
    const auto it = std::upper_bound(regions_.begin(), regions_.end(), address,
                                     [](std::uintptr_t a, const Region& r) { return a < r.start; });
    if (it == regions_.begin()) return false;
    const Region& r = *(it - 1);
    return address >= r.start && address + size <= r.end && address + size >= address;
}

std::vector<std::pair<std::uintptr_t, std::size_t>> RegionMap::HeapRegions() const {
    std::vector<std::pair<std::uintptr_t, std::size_t>> out;
    for (const Region& r : regions_)
        if (r.heap) out.emplace_back(r.start, r.end - r.start);
    return out;
}

bool Image::InCode(std::uintptr_t address) const {
    for (const Section& s : sections)
        if (s.code && address >= s.start && address < s.end) return true;
    return false;
}

Image ThisImage() {
    Image image;
    image.base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto dos = Read<IMAGE_DOS_HEADER>(image.base);
    if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x100000)
        throw std::runtime_error("the game's image has no DOS header");
    const auto nt = Read<IMAGE_NT_HEADERS32>(image.base + dos->e_lfanew);
    if (!nt || nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        throw std::runtime_error("the game's image is not a 32-bit PE");
    image.timeDateStamp = nt->FileHeader.TimeDateStamp;
    image.sizeOfImage = nt->OptionalHeader.SizeOfImage;
    image.size = nt->OptionalHeader.SizeOfImage;
    const std::uintptr_t first =
        image.base + dos->e_lfanew + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) + nt->FileHeader.SizeOfOptionalHeader;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        const auto s = Read<IMAGE_SECTION_HEADER>(first + i * sizeof(IMAGE_SECTION_HEADER));
        if (!s) throw std::runtime_error("the game's section table cannot be read");
        const std::uintptr_t start = image.base + s->VirtualAddress;
        const std::uintptr_t extent = std::max<std::uintptr_t>(s->Misc.VirtualSize, s->SizeOfRawData);
        image.sections.push_back({start, start + extent, (s->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0,
                                  (s->Characteristics & IMAGE_SCN_MEM_WRITE) != 0});
    }
    return image;
}

}  // namespace uht::rw::mem
