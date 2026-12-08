// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Runs id Tech 5 discovery against a game executable on disk, with no game
// running, and prints what it found:
//   idtech5_scan <WolfNewOrder_x64.exe>
//   idtech5_scan <Dishonored2.exe> --gamestate <idGameLocal.gamestate offset>
// The second form reads only the game states off the code, for a build whose
// type tables are filled at start and so cannot be read on disk (Void); the
// offset is the one the running game's tables give.
// The file is laid out at its section addresses in memory this process owns
// and its relocations applied, so pointers in its data hold this copy's
// addresses. None of its code runs.

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "id_discovery.h"
#include <cameraunlock/memory/process_memory.h>

namespace {

std::uintptr_t MapImage(const wchar_t* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open the file");
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not a PE file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR_MAGIC)
        throw std::runtime_error("not a PE image of this tool's architecture; use the other build");
    const std::size_t size = nt->OptionalHeader.SizeOfImage;
    auto* image = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!image) throw std::runtime_error("VirtualAlloc failed");
    std::memcpy(image, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        const std::size_t raw = std::min<std::size_t>(s->SizeOfRawData, file.size() - std::min<std::size_t>(s->PointerToRawData, file.size()));
        if (!raw) continue;
        if (s->VirtualAddress + raw > size) throw std::runtime_error("a section runs past the image");
        std::memcpy(image + s->VirtualAddress, file.data() + s->PointerToRawData, raw);
    }
    const std::intptr_t delta = reinterpret_cast<std::intptr_t>(image) - static_cast<std::intptr_t>(nt->OptionalHeader.ImageBase);
    const auto& relocDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (std::uint32_t at = 0; at < relocDir.Size;) {
        const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(image + relocDir.VirtualAddress + at);
        if (block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;
        const auto* entries = reinterpret_cast<const std::uint16_t*>(block + 1);
        const std::size_t count = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / 2;
        for (std::size_t k = 0; k < count; ++k) {
            auto* slot = image + block->VirtualAddress + (entries[k] & 0xFFF);
            if ((entries[k] >> 12) == IMAGE_REL_BASED_DIR64) *reinterpret_cast<std::int64_t*>(slot) += delta;
            else if ((entries[k] >> 12) == IMAGE_REL_BASED_HIGHLOW) *reinterpret_cast<std::int32_t*>(slot) += static_cast<std::int32_t>(delta);
        }
        at += block->SizeOfBlock;
    }
    return reinterpret_cast<std::uintptr_t>(image);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const bool statesOnly = argc == 4 && std::wcscmp(argv[2], L"--gamestate") == 0;
    if (argc != 2 && !statesOnly) {
        std::fprintf(stderr, "usage: idtech5_scan <game executable> [--gamestate <offset>]\n");
        return 2;
    }
    try {
        const std::uintptr_t base = MapImage(argv[1]);
        const cameraunlock::memory::LoadedModule module(base, cameraunlock::memory::Pages::Copied);
        const cameraunlock::memory::ProcessMemory mem;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        std::printf("fingerprint: timestamp 0x%08lx, image size 0x%08lx\n", nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
        if (statesOnly) {
            wchar_t* end = nullptr;
            uht::idt::Layout l;
            l.gamestate = static_cast<std::int32_t>(std::wcstol(argv[3], &end, 0));
            if (*end || l.gamestate <= 0) throw std::runtime_error("the gamestate offset is not a positive number");
            std::string why;
            if (!uht::idt::ReadGameStates(mem, module.Map(), l, why)) {
                std::printf("not found: %s\n", why.c_str());
                return 1;
            }
            std::printf("gamestate +0x%x: ACTIVE %d, last %d\n", static_cast<unsigned>(l.gamestate), l.gameStateActive, l.gameStateLast);
            return 0;
        }
        const uht::idt::DiscoveryResult r = uht::idt::Discover(mem, module.Map(), module);
        if (!r.found) {
            std::printf("not found: %s\n", r.why.c_str());
            return 1;
        }
        for (const std::string& line : uht::idt::Describe(*r.found, module.Map())) std::printf("%s\n", line.c_str());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
