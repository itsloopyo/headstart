// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "map_image.h"

#include <Windows.h>

#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace uht::cry::tools {

std::uintptr_t MapImage(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open the file");
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not a PE file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        throw std::runtime_error("not a 64-bit PE image");
    const std::size_t size = nt->OptionalHeader.SizeOfImage;
    // An image with its relocations stripped (Crysis Warhead's Crysis64.exe)
    // holds absolute pointers to its preferred base, where the loader always
    // puts it, so it is mapped there or not at all.
    const bool fixed = (nt->FileHeader.Characteristics & IMAGE_FILE_RELOCS_STRIPPED) != 0;
    auto* image = static_cast<std::uint8_t*>(VirtualAlloc(fixed ? reinterpret_cast<void*>(nt->OptionalHeader.ImageBase) : nullptr,
                                                          size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!image)
        throw std::runtime_error(fixed ? "the image has no relocations and its preferred base is taken (VirtualAlloc failed)"
                                       : "VirtualAlloc failed");
    std::memcpy(image, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (!s->SizeOfRawData) continue;
        if (s->PointerToRawData + static_cast<std::size_t>(s->SizeOfRawData) > file.size() ||
            s->VirtualAddress + static_cast<std::size_t>(s->SizeOfRawData) > size)
            throw std::runtime_error("a section runs past the file or the image");
        std::memcpy(image + s->VirtualAddress, file.data() + s->PointerToRawData, s->SizeOfRawData);
    }
    const std::int64_t delta = reinterpret_cast<std::intptr_t>(image) - static_cast<std::int64_t>(nt->OptionalHeader.ImageBase);
    const auto& relocDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (std::uint32_t at = 0; at < relocDir.Size;) {
        const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(image + relocDir.VirtualAddress + at);
        if (block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;
        const auto* entries = reinterpret_cast<const std::uint16_t*>(block + 1);
        const std::size_t count = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / 2;
        for (std::size_t k = 0; k < count; ++k) {
            if ((entries[k] >> 12) != IMAGE_REL_BASED_DIR64) continue;
            auto* slot = reinterpret_cast<std::int64_t*>(image + block->VirtualAddress + (entries[k] & 0xFFF));
            *slot += delta;
        }
        at += block->SizeOfBlock;
    }
    return reinterpret_cast<std::uintptr_t>(image);
}

}  // namespace uht::cry::tools
