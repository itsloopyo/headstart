// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "map_module.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace uht::titanium::tools {
namespace {

std::vector<std::uint8_t> ReadAll(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open the module");
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

Mapped Map(const std::vector<std::uint8_t>& file) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < 0x400 || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not an MZ file");
    if (dos->e_lfanew < 0 || std::size_t(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS32) > file.size()) throw std::runtime_error("the PE header runs past the file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386) throw std::runtime_error("not a 32-bit PE");
    std::vector<std::uint8_t> image(nt->OptionalHeader.SizeOfImage, 0);
    std::memcpy(image.data(), file.data(), (std::min<std::size_t>)(nt->OptionalHeader.SizeOfHeaders, file.size()));
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        const std::size_t n = (std::min)(s->SizeOfRawData, s->Misc.VirtualSize);
        if (std::size_t{s->PointerToRawData} + n > file.size() || std::size_t{s->VirtualAddress} + n > image.size())
            throw std::runtime_error("a section runs past the file or the image");
        std::memcpy(image.data() + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    return {std::move(image), nt->OptionalHeader.ImageBase};
}

}  // namespace

Mapped MapModule(const std::wstring& path) { return Map(ReadAll(path)); }

}  // namespace uht::titanium::tools
