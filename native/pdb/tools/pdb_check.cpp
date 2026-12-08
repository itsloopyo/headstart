// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Binds every name in a profile against a game's PDB without running the game:
//   uht_pdb_check <game exe> <profile.toml>
// Prints what each name bound to, or the first one that does not and why.
//
//   uht_pdb_check <game exe> <profile.toml> --peek <pid> <path>...
// then reads each path out of the running game, once, without writing to it.
// Calls are refused: they would run here, not in the game.

#include <Windows.h>

#include <Psapi.h>

#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>

#include <cameraunlock/memory/memory_view.h>
#include "path.h"
#include "profile.h"
#include "symbols.h"
#include "view_hook.h"

namespace {

class RemoteMemory final : public cameraunlock::memory::Memory {
public:
    explicit RemoteMemory(HANDLE process) : process_(process) {}
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        SIZE_T got = 0;
        return ReadProcessMemory(process_, reinterpret_cast<const void*>(addr), out, size, &got) && got == size;
    }

private:
    HANDLE process_;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const bool peek = argc >= 6 && std::wstring(argv[3]) == L"--peek";
    if (argc != 3 && !peek) {
        std::fprintf(stderr, "usage: uht_pdb_check <game exe> <profile.toml> [--peek <pid> <path>...]\n");
        return 2;
    }
    try {
        const std::wstring exe = argv[1];
        std::ifstream in(argv[2], std::ios::binary);
        if (!in) throw std::runtime_error("cannot open the profile");
        std::ostringstream text;
        text << in.rdbuf();
        const uht::pdb::profile::Profile profile =
            uht::pdb::profile::Parse(text.str(), uht::profile::Narrow(argv[2]));

        std::ifstream image(exe, std::ios::binary);
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS64 nt{};
        if (!image.read(reinterpret_cast<char*>(&dos), sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
            !image.seekg(dos.e_lfanew) || !image.read(reinterpret_cast<char*>(&nt), sizeof(nt)) ||
            nt.Signature != IMAGE_NT_SIGNATURE || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
            throw std::runtime_error("not a 64-bit PE image");

        const std::wstring dir = exe.substr(0, exe.find_last_of(L"\\/"));
        const std::wstring searchPath = uht::pdb::SearchPath(dir, profile.pdbDirs);
        std::unique_ptr<void, decltype(&CloseHandle)> process(nullptr, &CloseHandle);
        auto base = static_cast<std::uintptr_t>(nt.OptionalHeader.ImageBase);
        if (peek) {
            const DWORD pid = static_cast<DWORD>(std::wcstoul(argv[4], nullptr, 10));
            process.reset(OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid));
            if (!process) throw std::runtime_error("cannot open process " + std::to_string(pid));
            HMODULE first = nullptr;
            DWORD needed = 0;
            if (!EnumProcessModulesEx(process.get(), &first, sizeof(first), &needed, LIST_MODULES_64BIT))
                throw std::runtime_error("cannot list the process's modules");
            base = reinterpret_cast<std::uintptr_t>(first);
        }
        const uht::pdb::Symbols symbols(exe, base, nt.OptionalHeader.SizeOfImage, searchPath);
        std::printf("%s: %s\n", profile.name.c_str(), uht::profile::Narrow(symbols.PdbPath()).c_str());
        for (const std::string& line : uht::pdb::view::Check(symbols, profile)) std::printf("  %s\n", line.c_str());
        std::printf("every name bound\n");
        if (peek) {
            const RemoteMemory mem(process.get());
            for (int i = 5; i < argc; ++i) {
                const std::string path = uht::profile::Narrow(argv[i]);
                if (path.find('(') != std::string::npos) throw std::runtime_error("peek reads no calls: " + path);
                const auto v = uht::pdb::Path::Parse(path).Bind(symbols).Number(mem);
                if (v) std::printf("%s = %.6f\n", path.c_str(), *v);
                else std::printf("%s unreadable\n", path.c_str());
            }
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
