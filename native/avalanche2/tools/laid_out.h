// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

// An exe file read and laid out as the loader lays it out, for the offline
// scan and the installed-game test.
namespace uht::avalanche2::tools {

inline std::vector<std::uint8_t> ReadAll(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open the exe");
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The file's headers and sections at their RVAs.
inline std::vector<std::uint8_t> LaidOut(const std::vector<std::uint8_t>& file) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < 0x400 || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not an MZ file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386) throw std::runtime_error("not a 32-bit PE");
    std::vector<std::uint8_t> out(nt->OptionalHeader.SizeOfImage);
    std::memcpy(out.data(), file.data(), std::min<std::size_t>(nt->OptionalHeader.SizeOfHeaders, out.size()));
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        const std::size_t n = std::min(s->SizeOfRawData, s->Misc.VirtualSize);
        if (s->PointerToRawData + n > file.size() || s->VirtualAddress + n > out.size()) throw std::runtime_error("a section runs past the file");
        std::memcpy(out.data() + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    return out;
}

inline const IMAGE_NT_HEADERS32* Headers(const std::vector<std::uint8_t>& laidOut) {
    return reinterpret_cast<const IMAGE_NT_HEADERS32*>(laidOut.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(laidOut.data())->e_lfanew);
}

}  // namespace uht::avalanche2::tools
