// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// kex_dark_scan <exe>: maps a copy of SystemShock2Remastered.exe as an image,
// so none of its code runs, and prints everything the backend's discovery
// finds in it as offsets from the image's base, or why a part was not found.
// Offline proof that discovery still reads a build.

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>

#include "discover.h"
#include <cameraunlock/memory/process_memory.h>
#include "scan_image.h"

using namespace uht::kexdark;

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: kex_dark_scan <SystemShock2Remastered.exe>\n");
        return 2;
    }
    try {
        const std::uintptr_t base = tools::MapImage(argv[1]);
        std::printf("mapped at %p\n", reinterpret_cast<void*>(base));
        const cameraunlock::memory::ProcessMemory mem;
        const cameraunlock::memory::LoadedModule module(base, cameraunlock::memory::Pages::Copied);
        const found::Found f = found::Discover(mem, module.Map(), module);
        const auto o = [&](std::uintptr_t a) { return static_cast<unsigned long long>(a - base); };
        const found::Core& c = f.core;
        std::printf("core: player camera +%llX, player object +%llX, world render +%llX, FOV scale +%llX\n", o(c.playerCamera),
                    o(c.playerObject), o(c.renderFrame), o(c.zoomScale));
        std::printf("camera: mode +%X, eye +%X, angles +%X, object +%X, interpolated eye +%X\n", c.camera.mode, c.camera.eye, c.camera.angles,
                    c.camera.object, c.camera.interpolatedEye);
        if (const auto& v = f.view.value)
            std::printf("view: setup +%llX, zoom setter +%llX, context +%llX, zoom +%X, ratio +%X\n", o(v->setup), o(v->zoomSet), o(v->context),
                        v->zoom, v->ratio);
        else std::printf("view: none: %s\n", f.view.why.c_str());
        if (const auto& r = f.raycast.value) std::printf("raycast: service +%llX, slot +%X\n", o(r->service), r->slot);
        else std::printf("raycast: none: %s\n", f.raycast.why.c_str());
        if (const auto& m = f.mode.value) std::printf("player mode: [+%llX]+%X, dead at %d\n", o(m->holder), m->offset, m->dead);
        else std::printf("player mode: none: %s\n", f.mode.why.c_str());
        if (const auto& m = f.cursor.value) std::printf("interface cursor flag: +%llX\n", o(m->flag));
        else std::printf("interface cursor flag: none: %s\n", f.cursor.why.c_str());
        if (const auto& x = f.crosshair.value)
            std::printf("crosshair: draw +%llX, bitmap +%llX, centre +%llX\n", o(x->draw), o(x->bitmap), o(x->centre));
        else std::printf("crosshair: none: %s\n", f.crosshair.why.c_str());
        if (const auto& p = f.pick.value) std::printf("pick: x +%llX, y +%llX\n", o(p->x), o(p->y));
        else std::printf("pick: none: %s\n", f.pick.why.c_str());
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
    return 0;
}
