// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Runs the image half of discovery on a game's engine module on disk (Core.dll
// and Engine.dll, or the executable an engine is linked into), mapped as an
// image resource so none of its code runs: `uht_unreal2_probe [--rendmap <hex>] <module>...`.
// --rendmap names PlayerController.RendMap's offset (the backend's log has it)
// for an executable without RTTI, whose FCameraSceneNode is found by reading it.

#include <Windows.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <exception>

#include "discovery.h"
#include "image.h"

namespace {

// An image resource handle carries flags in its low bits.
std::uintptr_t Map(const wchar_t* path) {
    const HMODULE mapped = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!mapped) {
        std::fprintf(stderr, "cannot map %ls: error %lu\n", path, GetLastError());
        std::exit(2);
    }
    return reinterpret_cast<std::uintptr_t>(mapped) & ~static_cast<std::uintptr_t>(3);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    int first = 1;
    std::uint32_t rendMap = 0;
    if (argc > 2 && std::wcscmp(argv[1], L"--rendmap") == 0) {
        rendMap = static_cast<std::uint32_t>(std::wcstoul(argv[2], nullptr, 16));
        first = 3;
    }
    if (argc <= first) {
        std::fprintf(stderr, "usage: uht_unreal2_probe [--rendmap <hex>] <module>...\n");
        return 2;
    }
    int failed = 0;
    for (int i = first; i < argc; ++i) {
        std::printf("%ls\n", argv[i]);
        try {
            const uht::source::Image image(Map(argv[i]), false);
            const auto t0 = GetTickCount64();
            const uht::ue2::ProcessEventSlot slot = uht::ue2::FindProcessEventSlot(image);
            for (const std::string& line : uht::ue2::Describe(slot, image)) std::printf("  %s\n", line.c_str());
            std::printf("  %llu ms\n", GetTickCount64() - t0);
            for (const std::uint32_t at : uht::ue2::FindSwfSetVariable(image))
                std::printf("  gameswf set_variable(const char*, const char*) at RVA 0x%x\n", at - image.Base());
            for (const char* type : {uht::ue2::kCameraSceneNodeType, uht::ue2::kPlayerSceneNodeType})
                for (const uht::ue2::Constructor& c : uht::ue2::FindConstructors(image, type, uht::ue2::kLeastSceneNodePops))
                    std::printf("  %s constructor at RVA 0x%x, pops 0x%x\n", type, c.entry - image.Base(), c.pops);
            if (rendMap)
                for (const std::uint32_t at : uht::ue2::FindReaders(image, rendMap, uht::ue2::kCameraSceneNodePops))
                    std::printf("  pops 0x24 and reads RendMap +0x%x at RVA 0x%x\n", rendMap, at - image.Base());
        } catch (const std::exception& e) {
            std::printf("  discovery failed: %s\n", e.what());
            ++failed;
        }
    }
    return failed ? 1 : 0;
}
