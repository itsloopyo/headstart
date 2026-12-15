// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Runs Dunia discovery with no game running: the render camera builder, the
// world ray query the lean is kept out of walls with, the sights, the
// headlight and the crosshair:
//   dunia_scan <FC_m64.dll, FC_m64d3d12.dll, FCPrimal.exe...>
// A 32-bit module (Far Cry 2's Dunia.dll, Far Cry 3 Blood Dragon's FC3.dll
// and FC3_d3d11.dll) gets the 32-bit searches: the builder, the weapon's
// reticle update, the Magma HUD's crosshair, the single-player state and the
// player's camera update.
// The file on disk is laid out at its section addresses. None of its code
// runs.

#include <Windows.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "dunia_discovery.h"
#include "dunia_light_discovery.h"
#include "dunia_magma_discovery.h"
#include "dunia_pawn_camera_discovery.h"
#include "dunia_ray_discovery.h"
#include "dunia_reticle_discovery.h"
#include "dunia_sights_discovery.h"
#include "dunia_state_discovery.h"
#include "dunia_vehicle_camera_discovery.h"
#include <cameraunlock/memory/process_memory.h>

namespace {

// The image laid out at its section addresses. The 32-bit and 64-bit headers
// differ only in the optional header, and the section table follows it either
// way.
template <typename Nt>
std::uintptr_t MapImageAs(const std::vector<char>& file, const Nt* nt) {
    const std::size_t size = nt->OptionalHeader.SizeOfImage;
    std::uint8_t* image = nullptr;
    if constexpr (std::is_same_v<Nt, IMAGE_NT_HEADERS32>) {
        // A 32-bit image's absolute addresses are 32 bits wide: it is laid out
        // below 4 GB, at its own base where that is free.
        image = static_cast<std::uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(static_cast<std::uintptr_t>(nt->OptionalHeader.ImageBase)), size,
                                                        MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        for (std::uintptr_t at = 0x01000000; !image && at + size < 0xF0000000ull; at += 0x01000000)
            image = static_cast<std::uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(at), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    } else {
        image = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    }
    if (!image) throw std::runtime_error("VirtualAlloc failed");
    std::memcpy(image, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        const std::size_t n = s->SizeOfRawData < s->Misc.VirtualSize ? s->SizeOfRawData : s->Misc.VirtualSize;
        if (!n) continue;
        if (s->PointerToRawData + n > file.size() || s->VirtualAddress + n > size)
            throw std::runtime_error("a section runs past the file or the image");
        std::memcpy(image + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    // Absolute addresses (a vtable an instruction stores, the slots of one) are
    // moved to where the image now lies, as the loader does.
    {
        using Address = std::conditional_t<std::is_same_v<Nt, IMAGE_NT_HEADERS32>, std::uint32_t, std::uint64_t>;
        constexpr int kMoved = sizeof(Address) == 4 ? IMAGE_REL_BASED_HIGHLOW : IMAGE_REL_BASED_DIR64;
        const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
        const Address delta = static_cast<Address>(reinterpret_cast<std::uintptr_t>(image) - nt->OptionalHeader.ImageBase);
        for (std::uint32_t at = dir.VirtualAddress; dir.Size && at + sizeof(IMAGE_BASE_RELOCATION) <= dir.VirtualAddress + dir.Size;) {
            const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(image + at);
            if (block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;
            const auto* entries = reinterpret_cast<const std::uint16_t*>(block + 1);
            const std::size_t count = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / 2;
            for (std::size_t i = 0; i < count; ++i) {
                if ((entries[i] >> 12) != kMoved) continue;
                const std::uint32_t rva = block->VirtualAddress + (entries[i] & 0xFFF);
                if (rva + sizeof(Address) > size) throw std::runtime_error("a relocation runs past the image");
                Address v = 0;
                std::memcpy(&v, image + rva, sizeof(v));
                v += delta;
                std::memcpy(image + rva, &v, sizeof(v));
            }
            at += block->SizeOfBlock;
        }
    }
    return reinterpret_cast<std::uintptr_t>(image);
}

struct Mapped {
    std::uintptr_t base = 0;
    bool x86 = false;
};

Mapped MapImage(const wchar_t* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open the file");
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not a PE image");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) throw std::runtime_error("not a PE image");
    if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) return {MapImageAs(file, nt), false};
    const auto* nt32 = reinterpret_cast<const IMAGE_NT_HEADERS32*>(nt);
    if (nt32->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) return {MapImageAs(file, nt32), true};
    throw std::runtime_error("neither a 32-bit nor a 64-bit PE image");
}

// A 32-bit image's sections, as LoadedModule maps a module of the host's own
// width: executable sections are code.
cameraunlock::memory::ModuleMap MapOf32(std::uintptr_t base) {
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    cameraunlock::memory::ModuleMap map;
    map.base = base;
    map.end = base + nt->OptionalHeader.SizeOfImage;
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        const cameraunlock::memory::Range r{base + s->VirtualAddress, base + s->VirtualAddress + s->Misc.VirtualSize};
        if (s->Characteristics & IMAGE_SCN_MEM_EXECUTE) map.code.push_back(r);
        else if (s->Characteristics & IMAGE_SCN_MEM_WRITE) map.writable.push_back(r);
        else map.readonly.push_back(r);
    }
    return map;
}

int Scan32(std::uintptr_t base) {
    const cameraunlock::memory::ProcessMemory mem;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    std::printf("fingerprint: 32-bit, timestamp 0x%08lx, image size 0x%08lx\n", nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
    const auto t0 = std::chrono::steady_clock::now();
    const uht::dunia::ResultX86 r = uht::dunia::DiscoverX86(mem, MapOf32(base));
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    // The rest is read whether or not the builder is found.
    int status = 0;
    if (r.found.empty()) {
        std::printf("not found in %lld ms: %s\n", static_cast<long long>(ms), r.why.c_str());
        status = 1;
    } else {
        for (const uht::dunia::Discovery& d : r.found)
            for (const std::string& line : uht::dunia::Describe(d, base)) std::printf("%s\n", line.c_str());
        std::printf("in %lld ms\n", static_cast<long long>(ms));
    }
    // The reticle and the camera are separate finds: a build may have one
    // without the other (Far Cry 2 has no weapon reticle update of this shape).
    const auto t1 = std::chrono::steady_clock::now();
    const uht::dunia::reticle::ResultX86 reticle = uht::dunia::reticle::DiscoverX86(mem, MapOf32(base));
    const auto ms1 = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t1).count();
    if (!reticle.found) {
        std::printf("reticle: not found in %lld ms: %s\n", static_cast<long long>(ms1), reticle.why.c_str());
        status = 1;
    } else {
        for (const std::string& line : uht::dunia::reticle::DescribeX86(*reticle.found, base)) std::printf("%s\n", line.c_str());
        std::printf("in %lld ms\n", static_cast<long long>(ms1));
    }
    // Far Cry 2's crosshair is the Magma HUD's, and its gate asks for a story game.
    const uht::dunia::magma::ResultX86 magma = uht::dunia::magma::DiscoverX86(mem, MapOf32(base));
    if (!magma.found) std::printf("magma: not found: %s\n", magma.why.c_str());
    else for (const std::string& line : uht::dunia::magma::DescribeX86(*magma.found, base)) std::printf("%s\n", line.c_str());
    const uht::dunia::pawn::SingleResultX86 single = uht::dunia::pawn::DiscoverSinglePlayerX86(mem, MapOf32(base));
    if (!single.found) std::printf("single player: not found: %s\n", single.why.c_str());
    else for (const std::string& line : uht::dunia::pawn::DescribeSinglePlayerX86(*single.found, base)) std::printf("%s\n", line.c_str());
    const auto t2 = std::chrono::steady_clock::now();
    const uht::dunia::pawn::ResultX86 camera = uht::dunia::pawn::DiscoverX86(mem, MapOf32(base));
    const auto ms2 = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t2).count();
    if (!camera.found) {
        std::printf("pawn camera: not found in %lld ms: %s\n", static_cast<long long>(ms2), camera.why.c_str());
        return 1;
    }
    for (const std::string& line : uht::dunia::pawn::DescribeX86(*camera.found, base)) std::printf("%s\n", line.c_str());
    std::printf("in %lld ms\n", static_cast<long long>(ms2));
    return status;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: dunia_scan <game module>\n");
        return 2;
    }
    try {
        const Mapped mapped = MapImage(argv[1]);
        if (mapped.x86) return Scan32(mapped.base);
        const std::uintptr_t base = mapped.base;
        const cameraunlock::memory::LoadedModule module(base, cameraunlock::memory::Pages::Copied);
        const cameraunlock::memory::ProcessMemory mem;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        std::printf("fingerprint: timestamp 0x%08lx, image size 0x%08lx\n", nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
        const auto t0 = std::chrono::steady_clock::now();
        const uht::dunia::Result r = uht::dunia::Discover(mem, module.Map());
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (!r.found) {
            std::printf("not found in %lld ms: %s\n", static_cast<long long>(ms), r.why.c_str());
            return 1;
        }
        for (const std::string& line : uht::dunia::Describe(*r.found, base)) std::printf("%s\n", line.c_str());
        std::printf("in %lld ms\n", static_cast<long long>(ms));
        const uht::dunia::ray::Result ray = uht::dunia::ray::Discover(mem, module.Map(), module);
        // The ray and the reticle are separate finds: Primal has a crosshair
        // update but no camera ray query of the known shape.
        int status = 0;
        if (!ray.found) {
            std::printf("ray: not found: %s\n", ray.why.c_str());
            status = 1;
        } else {
            for (const std::string& line : uht::dunia::ray::Describe(*ray.found, base)) std::printf("%s\n", line.c_str());
        }
        // Where the camera update is not read, the sights are read where the
        // eye's offset is picked (Far Cry 4, Primal).
        const uht::dunia::sights::Result sights = uht::dunia::sights::Discover(mem, module.Map(), module);
        if (!sights.found) std::printf("sights: not found: %s\n", sights.why.c_str());
        else for (const std::string& line : uht::dunia::sights::Describe(*sights.found, base)) std::printf("%s\n", line.c_str());
        if (ray.found) {
            const uht::dunia::vehicle::Result vehicles = uht::dunia::vehicle::Discover(mem, module.Map(), ray.found->update);
            if (!vehicles.found) std::printf("vehicle: not found: %s\n", vehicles.why.c_str());
            else for (const std::string& line : uht::dunia::vehicle::Describe(*vehicles.found, base)) std::printf("%s\n", line.c_str());
        }
        // Far Cry 5 alone has Arcade PvP.
        const uht::dunia::state::Result pvp = uht::dunia::state::Discover(mem, module.Map());
        if (!pvp.found) std::printf("pvp: not found: %s\n", pvp.why.c_str());
        else for (const std::string& line : uht::dunia::state::Describe(*pvp.found, base)) std::printf("%s\n", line.c_str());
        const uht::dunia::light::Result light = uht::dunia::light::Discover(mem, module.Map());
        if (!light.found) std::printf("light: not found: %s\n", light.why.c_str());
        else for (const std::string& line : uht::dunia::light::Describe(*light.found, base)) std::printf("%s\n", line.c_str());
        const uht::dunia::reticle::Result reticle = uht::dunia::reticle::Discover(mem, module.Map(), module);
        if (!reticle.found) {
            std::printf("reticle: not found: %s\n", reticle.why.c_str());
            return 1;
        }
        for (const std::string& line : uht::dunia::reticle::Describe(*reticle.found, base)) std::printf("%s\n", line.c_str());
        return status;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
