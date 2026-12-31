// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// red_scan <Cyberpunk2077.exe>: maps a copy of the exe as the loader lays it
// out, reads the address file beside it, and prints what the backend's
// discovery finds, or why a part was not found. Offline proof that discovery
// reads a build.

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "addresses.h"
#include "discover.h"
#include "image.h"
#include "stereo_sites.h"

using namespace uht::red;

namespace {

const std::uint8_t* Map(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open the exe");
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not an MZ file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
        throw std::runtime_error("not a 64-bit PE file");
    auto* at = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, nt->OptionalHeader.SizeOfImage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!at) throw std::runtime_error("cannot allocate the image");
    std::memcpy(at, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (s->VirtualAddress > nt->OptionalHeader.SizeOfImage) throw std::runtime_error("a section starts past the image");
        std::size_t n = (std::min)(static_cast<std::size_t>(s->SizeOfRawData),
                                   file.size() - (std::min)(file.size(), static_cast<std::size_t>(s->PointerToRawData)));
        n = (std::min)(n, static_cast<std::size_t>(nt->OptionalHeader.SizeOfImage - s->VirtualAddress));
        if (n) std::memcpy(at + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    return at;
}

void Show(const char* what, const discover::Found::Direction& d) {
    if (d) std::printf("  %-22s +0x%X, in xmm%d\n", what, d.rva, d.xmm);
    else std::printf("  %-22s not found: %s\n", what, d.why.c_str());
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: red_scan <Cyberpunk2077.exe>\n");
        return 2;
    }
    try {
        const std::wstring exe = argv[1];
        const image::Image image(Map(exe));
        const std::wstring json = exe.substr(0, exe.find_last_of(L"\\/") + 1) + L"cyberpunk2077_addresses.json";
        const DWORD started = GetTickCount();
        const addresses::File file = addresses::Load(json, image);
        std::printf("address file: %zu entries for the build linked at %08X, read in %lu ms\n", file.Count(), file.Timestamp(),
                    GetTickCount() - started);
        const discover::Found f = discover::Discover(image, file);
        std::printf("reflection: get +0x%X, stack vtable +0x%X, scripted +0x%X, native +0x%X, engine +0x%X, find property +0x%X, "
                    "property value +0x%X, count block free +0x%X\n",
                    f.getRtti, f.stackVtbl, f.executeScripted, f.executeNative, f.gameEngine, f.findProperty, f.valuePtr, f.freeRefCount);
        std::printf("a call's object at stack +0x%X; type kind at vtable +0x%X: fundamental %u, class %u, enum %u, handle %u, weak "
                    "handle %u\n",
                    f.stackContext, f.kinds.slot, f.kinds.fundamental, f.kinds.cls, f.kinds.enm, f.kinds.handle, f.kinds.weakHandle);
        std::printf("tick +0x%X, the camera publish's params builder +0x%X, called from the publish returning to +0x%X, the camera's pose at "
                    "+0x%X, its quaternion +0x%X\n",
                    f.tick, f.publishParams, f.publishReturn, f.poseOffset, f.poseQuat);
        std::printf("aim:\n");
        Show("fire direction", f.fireDirection);
        Show("hitscan direction", f.hitscanDirection);
        const stereo_sites::Foliage foliage = stereo_sites::FindFoliage(image);
        std::printf("culling: place +0x%X, the foliage goes on at +0x%X, one camera of both eyes +0x%X\n", foliage.place, foliage.told, stereo_sites::FindCullPair(image));
        std::printf("how far still things moved +0x%X\n", stereo_sites::FindStillMoved(image));
        std::printf("what darkens corners and creases +0x%X\n", stereo_sites::FindShaded(image));
        const stereo_sites::Sites s = stereo_sites::Find(image);
        std::printf("both eyes: the switch +0x%X and +0x%X, asked at +0x%X to +0x%X and +0x%X to +0x%X, frame generation +0x%X to +0x%X and +0x%X to +0x%X, handed on unless +0x%X; renderer +0x%X, "
                    "view bits +0x%X, eye pair +0x%X, update +0x%X, place +0x%X; HUD +0x%X to +0x%X, done +0x%X; textures +0x%X, "
                    "output size +0x%X, window size +0x%X to +0x%X, held +0x%X, on the picture +0x%X and +0x%X\n",
                    s.overridden, s.stereo, s.asksScreen, s.screenYes, s.asksEyes, s.eyesTold, s.frames[0].at, s.frames[0].no, s.frames[1].at, s.frames[1].no, s.keepsFrame, s.renderer, s.viewBits, s.eyePair,
                    s.update, s.place, s.hudAsks, s.hudOnce, s.hudDone, s.textures, s.outputSize, s.windowAsks, s.windowTold, s.heldLens, s.onScreen, s.onScreenOfEye);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "red_scan: %s\n", e.what());
        return 1;
    }
}
