// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// hpl3_scan <game exe> <script API listing>: runs discovery over an HPL3
// executable mapped as an image resource (nothing in it runs) and prints what it
// finds. The listing is the file the game writes as hps_api.hps; the backend has
// the running game write it, which a mapped image cannot do.
// With HPL3_SCAN_SHOW=<function name> set it also prints every registration of
// that name (where it is made, the function it was paired with and its
// declaration) with the eight on either side, for a pairing that went wrong.

#include <Windows.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "discovery.h"
#include <cameraunlock/memory/process_memory.h>

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::fwprintf(stderr, L"usage: hpl3_scan <game exe> <script API listing>\n");
        return 2;
    }
    const std::wstring exe = argv[1];
    const std::wstring api = argv[2];
    const HMODULE image = LoadLibraryExW(exe.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!image) {
        std::fwprintf(stderr, L"could not map %ls (error %lu)\n", exe.c_str(), GetLastError());
        return 1;
    }
    // The handle of an image-resource mapping carries a tag in its low bits.
    const auto base = reinterpret_cast<std::uintptr_t>(image) & ~std::uintptr_t{3};
    std::ifstream in(api, std::ios::binary);
    if (!in) {
        std::fwprintf(stderr, L"could not read %ls\n", api.c_str());
        return 1;
    }
    std::stringstream text;
    text << in.rdbuf();

    const cameraunlock::memory::ProcessMemory mem;
    const cameraunlock::memory::LoadedModule module(base, cameraunlock::memory::Pages::Copied);
    const auto t0 = std::chrono::steady_clock::now();
    const auto writer = uht::hpl3::FindListingWriter(mem, module.Map(), module);
    if (!writer) {
        std::printf("no listing writer\n");
        return 1;
    }
    std::printf("listing writer: %llx on [[%llx] + %x]\n", static_cast<unsigned long long>(writer->writer - base),
                static_cast<unsigned long long>(writer->global - base), static_cast<unsigned>(writer->offset));
    uht::hpl3::RegistrationScan scan = uht::hpl3::ScanRegistrations(mem, module.Map(), module);
    const auto t1 = std::chrono::steady_clock::now();
    std::size_t paired = 0;
    for (const auto& r : scan.all) paired += r.function != 0;
    std::printf("registrations: %zu in %zu functions, %zu with a function (%lld ms)\n", scan.all.size(),
                scan.functionsScanned, paired,
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count()));
    if (const wchar_t* asked = _wgetenv(L"HPL3_SCAN_SHOW")) {
        std::string want;
        for (const wchar_t* c = asked; *c; ++c) want.push_back(static_cast<char>(*c));
        // "*" prints every registration on one line each, for comparing two scans.
        if (want == "*")
            for (const auto& r : scan.all)
                std::printf("reg %llx %llx %s\n", (unsigned long long)(r.site - base),
                            (unsigned long long)(r.function ? r.function - base : 0), r.decl.c_str());
        for (std::size_t k = 0; want != "*" && k < scan.all.size(); ++k) {
            if (scan.all[k].name != want) continue;
            for (std::size_t j = k >= 8 ? k - 8 : 0; j < std::min(scan.all.size(), k + 9); ++j)
                std::printf("%s %llx %llx %s\n", j == k ? "->" : "  ", (unsigned long long)(scan.all[j].site - base),
                            (unsigned long long)(scan.all[j].function ? scan.all[j].function - base : 0), scan.all[j].decl.c_str());
            std::printf("\n");
        }
    }
    const uht::hpl3::Registry registry(std::move(scan), uht::hpl3::ParseScriptApi(text.str()));
    const uht::hpl3::Result result = uht::hpl3::Discover(mem, module.Map(), module, registry);
    for (const std::string& n : result.notes) std::printf("  %s\n", n.c_str());
    if (!result.found) {
        std::printf("discovery failed: %s\n", result.why.c_str());
        return 1;
    }
    std::printf("discovery complete\n");
    return 0;
}
