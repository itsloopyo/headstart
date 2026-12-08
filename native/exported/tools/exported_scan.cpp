// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Binds a profile against a game's files on disk, without running the game,
// and prints what every name bound to: the hook, its call sites, each path's
// members and instances, and what is off in this build.
//
//   exported_scan <profile.toml> <path to the game's executable> [module ...]
//
// The executable and the DLLs beside it (or only the modules named after it)
// are mapped as images, so no code of theirs runs, and read as the backend
// reads them in the game.

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <optional>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "game.h"
#include "profile.h"

namespace {

#if !defined(_WIN64)
// x86 code names globals by address, and the loader rebases those addresses
// along with every other pointer in the image, so a 32-bit image is laid out
// here as the loader would: sections at their addresses, base relocations
// applied for where it lands, the header left as it is. None of its code
// runs; an image with no relocations lands only at its own base.
//
// A 32-bit exe has no relocations and is linked at 0x400000, low in the
// address space, where the loader maps this process's own startup data once
// it runs (a file mapping sat there in every run of Dead Island's scan, its
// exe linked at 0x400000). So the scan runs in a copy of this process started
// suspended, with the exe's range reserved in it before it runs any code, and
// the copy lays the exe out in that reservation.
constexpr wchar_t kReservedVariable[] = L"UHT_EXPORTED_SCAN_RESERVED";

struct Range {
    std::uintptr_t base = 0;
    std::size_t size = 0;
};

// The first allocation in [at, at + size) in this process, for the error
// that says the range is taken.
std::string Holder(std::uintptr_t at, std::size_t size) {
    MEMORY_BASIC_INFORMATION held{};
    for (std::uintptr_t page = at; page < at + size; page = reinterpret_cast<std::uintptr_t>(held.BaseAddress) + held.RegionSize) {
        if (!VirtualQuery(reinterpret_cast<void*>(page), &held, sizeof held)) return "nothing that can be queried";
        if (held.State != MEM_FREE) break;
    }
    if (held.State == MEM_FREE) return "nothing this process can see";
    char name[MAX_PATH] = "";
    GetModuleFileNameA(static_cast<HMODULE>(held.AllocationBase), name, MAX_PATH);
    char text[MAX_PATH + 96];
    std::snprintf(text, sizeof text, "the %s allocation at 0x%08X%s%s",
                  held.Type == MEM_IMAGE ? "image" : held.Type == MEM_MAPPED ? "mapped" : "private",
                  static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(held.AllocationBase)), *name ? ", " : "", name);
    return text;
}

// The range the 32-bit image in `file` must sit at, when it has no
// relocations; nothing for any other file (MapRelocated says what is wrong
// with one that is no image).
std::optional<Range> FixedRange(const wchar_t* file) {
    const HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    alignas(8) std::uint8_t head[0x1000];
    DWORD got = 0;
    const BOOL read = ReadFile(h, head, sizeof head, &got, nullptr);
    CloseHandle(h);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(head);
    if (!read || got < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        got < static_cast<DWORD>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS32))
        return std::nullopt;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(head + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return std::nullopt;
    const auto& relocs = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (relocs.VirtualAddress && relocs.Size) return std::nullopt;
    return Range{nt->OptionalHeader.ImageBase, nt->OptionalHeader.SizeOfImage};
}

// Runs this scan again in a copy of this process with `range` reserved in it
// before it starts: the copy's exit code.
int RunReserved(const Range& range) {
    wchar_t self[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!length || length >= MAX_PATH) throw std::runtime_error("cannot name this program (error " + std::to_string(GetLastError()) + ")");
    if (!SetEnvironmentVariableW(kReservedVariable, L"1")) throw std::runtime_error("cannot mark the scan's copy");
    STARTUPINFOW start{};
    start.cb = sizeof start;
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    start.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    start.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    for (const HANDLE h : {start.hStdInput, start.hStdOutput, start.hStdError})
        if (h && h != INVALID_HANDLE_VALUE) SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    std::wstring command = GetCommandLineW();
    PROCESS_INFORMATION copy{};
    // The copy is closed with this process, however this one ends.
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) throw std::runtime_error("cannot make a job for the scan's copy (error " + std::to_string(GetLastError()) + ")");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) {
        const DWORD error = GetLastError();
        CloseHandle(job);
        throw std::runtime_error("cannot limit the scan copy's job (error " + std::to_string(error) + ")");
    }
    if (!CreateProcessW(self, command.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &start, &copy)) {
        const DWORD error = GetLastError();
        CloseHandle(job);
        throw std::runtime_error("cannot start the scan's copy (error " + std::to_string(error) + ")");
    }
    const auto fail = [&](const std::string& what) {
        const DWORD error = GetLastError();
        TerminateProcess(copy.hProcess, 1);
        CloseHandle(copy.hThread);
        CloseHandle(copy.hProcess);
        CloseHandle(job);
        throw std::runtime_error(what + " (error " + std::to_string(error) + ")");
    };
    if (!AssignProcessToJobObject(job, copy.hProcess)) fail("cannot put the scan's copy in its job");
    if (!VirtualAllocEx(copy.hProcess, reinterpret_cast<void*>(range.base), range.size, MEM_RESERVE, PAGE_NOACCESS)) {
        char at[16];
        std::snprintf(at, sizeof at, "0x%08X", static_cast<unsigned>(range.base));
        fail(std::string("cannot reserve the exe's range at ") + at + " in the scan's copy before it starts");
    }
    if (ResumeThread(copy.hThread) == static_cast<DWORD>(-1)) fail("cannot start the scan's copy running");
    WaitForSingleObject(copy.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(copy.hProcess, &code);
    CloseHandle(copy.hThread);
    CloseHandle(copy.hProcess);
    CloseHandle(job);
    return static_cast<int>(code);
}

std::uintptr_t MapRelocated(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + file.string());
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(raw.data());
    if (raw.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        raw.size() < static_cast<std::size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS32))
        throw std::runtime_error(file.string() + " is not a PE image");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(raw.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        throw std::runtime_error(file.string() + " is not a 32-bit image");
    const DWORD size = nt->OptionalHeader.SizeOfImage;
    const std::uintptr_t preferred = nt->OptionalHeader.ImageBase;
    // The range RunReserved reserved for this image before the copy started.
    MEMORY_BASIC_INFORMATION there{};
    const bool reserved = VirtualQuery(reinterpret_cast<void*>(preferred), &there, sizeof there) && there.State == MEM_RESERVE &&
                          reinterpret_cast<std::uintptr_t>(there.AllocationBase) == preferred && there.RegionSize >= size;
    auto* image = static_cast<std::uint8_t*>(
        VirtualAlloc(reinterpret_cast<void*>(preferred), size, reserved ? MEM_COMMIT : MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    const auto& relocs = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (!image && reserved)
        throw std::runtime_error("cannot commit the range reserved for " + file.string() + " (error " + std::to_string(GetLastError()) + ")");
    if (!image) {
        if (!relocs.VirtualAddress || !relocs.Size)
            throw std::runtime_error(file.string() + " has no relocations and its base is taken in this process, by " + Holder(preferred, size));
        image = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!image) throw std::runtime_error("no memory to lay out " + file.string());
    }
    std::memcpy(image, raw.data(), std::min<std::size_t>({nt->OptionalHeader.SizeOfHeaders, raw.size(), size}));
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        const std::size_t length = std::min<std::size_t>(section->SizeOfRawData, section->Misc.VirtualSize ? section->Misc.VirtualSize : section->SizeOfRawData);
        if (std::uint64_t{section->PointerToRawData} + length > raw.size() || std::uint64_t{section->VirtualAddress} + length > size)
            throw std::runtime_error(file.string() + " has a section past its end");
        std::memcpy(image + section->VirtualAddress, raw.data() + section->PointerToRawData, length);
    }
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const std::uint32_t delta = static_cast<std::uint32_t>(base - nt->OptionalHeader.ImageBase);
    if (delta) {
        for (DWORD at = relocs.VirtualAddress; at < relocs.VirtualAddress + relocs.Size;) {
            const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(image + at);
            if (block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) throw std::runtime_error(file.string() + " has a broken relocation block");
            const auto* entry = reinterpret_cast<const WORD*>(block + 1);
            const std::size_t count = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
            for (std::size_t k = 0; k < count; ++k) {
                const int type = entry[k] >> 12;
                if (type == IMAGE_REL_BASED_ABSOLUTE) continue;
                if (type != IMAGE_REL_BASED_HIGHLOW) throw std::runtime_error(file.string() + " has a relocation of type " + std::to_string(type));
                *reinterpret_cast<std::uint32_t*>(image + block->VirtualAddress + (entry[k] & 0xFFF)) += delta;
            }
            at += block->SizeOfBlock;
        }
    }
    return base;
}
#endif

std::uintptr_t Map(const std::filesystem::path& file) {
#if !defined(_WIN64)
    return MapRelocated(file);
#else
    const HMODULE h = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!h) throw std::runtime_error("cannot map " + file.string() + " (error " + std::to_string(GetLastError()) + ")");
    // An image resource's handle carries flags in its low bits.
    return reinterpret_cast<std::uintptr_t>(h) & ~std::uintptr_t{3};
#endif
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: exported_scan <profile.toml> <game executable> [module ...]\n");
        return 2;
    }
#if !defined(_WIN64)
    if (!GetEnvironmentVariableW(kReservedVariable, nullptr, 0)) {
        if (const std::optional<Range> fixed = FixedRange(argv[2])) {
            try {
                return RunReserved(*fixed);
            } catch (const std::exception& e) {
                std::fprintf(stderr, "error: %s\n", e.what());
                return 1;
            }
        }
    }
#endif
    try {
        const std::filesystem::path profilePath = argv[1], exe = argv[2];
        std::ifstream in(profilePath, std::ios::binary);
        if (!in) throw std::runtime_error("cannot read " + profilePath.string());
        std::ostringstream text;
        text << in.rdbuf();
        const uht::exported::profile::Profile profile = uht::exported::profile::Parse(text.str(), profilePath.string());

        uht::exported::Game game;
        game.Add(exe.filename().string(), Map(exe));
        if (argc > 3) {
            for (int i = 3; i < argc; ++i) {
                const std::filesystem::path m = argv[i];
                game.Add(m.filename().string(), Map(m));
            }
        } else {
            for (const auto& entry : std::filesystem::directory_iterator(exe.parent_path())) {
                // Windows names are not case sensitive, and older games ship X.DLL.
                if (_wcsicmp(entry.path().extension().c_str(), L".dll") != 0) continue;
                game.Add(entry.path().filename().string(), Map(entry.path()));
            }
        }
        for (const auto& m : game.Names().Modules())
            std::printf("module %s, stamped 0x%08X\n", m.name.c_str(), m.timestamp);

        const cameraunlock::memory::ProcessMemory mem;
        const uht::exported::Bound bound = uht::exported::Bind(profile, game, mem);
        for (const std::string& line : bound.notes) std::printf("%s\n", line.c_str());
        std::printf("bound: %s\n", profile.name.c_str());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
