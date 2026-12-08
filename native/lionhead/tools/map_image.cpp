// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "map_image.h"

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "code.h"

namespace uht::lionhead::tools {

std::uintptr_t MapImage(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("cannot open ") + path);
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not an MZ file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386)
        throw std::runtime_error("not a 32-bit PE file");
    const std::uintptr_t base = nt->OptionalHeader.ImageBase;
    // The exe carries no base relocations, so its code names addresses at its
    // own base; the copy goes wherever there is room and is read through the offset.
    auto* at = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, nt->OptionalHeader.SizeOfImage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!at) throw std::runtime_error("cannot allocate the image");
    code::SetCopyOffset(static_cast<std::intptr_t>(reinterpret_cast<std::uintptr_t>(at) - base));
    std::memcpy(at, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (s->VirtualAddress > nt->OptionalHeader.SizeOfImage) throw std::runtime_error("a section starts past the image");
        std::size_t n = (std::min)(static_cast<std::size_t>(s->SizeOfRawData),
                                   file.size() - (std::min)(file.size(), static_cast<std::size_t>(s->PointerToRawData)));
        n = (std::min)(n, static_cast<std::size_t>(nt->OptionalHeader.SizeOfImage - s->VirtualAddress));
        if (n) std::memcpy(at + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    std::printf("mapped at %08X, read as at %08X\n", static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(at)), static_cast<unsigned>(base));
    return base;
}

}  // namespace uht::lionhead::tools
