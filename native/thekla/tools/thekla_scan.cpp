// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// thekla_scan <exe>: maps a copy of witness64_d3d11.exe as an image, so none
// of its code runs, and prints everything the backend's discovery finds in it
// as offsets from the image's base, or why a part was not found. Offline
// proof that discovery still reads a build.

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <string>

#include "discover.h"
#include <cameraunlock/memory/process_memory.h>
#include "scan_image.h"

using namespace uht::thekla;

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: thekla_scan <witness64_d3d11.exe>\n");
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
        std::printf("core: eye +%llX, orientation +%llX, simulate +%llX, setup +%llX, refresh +%llX, render camera +%llX, unproject +%llX\n",
                    o(c.eye), o(c.orientation), o(c.simulate), o(c.setup), o(c.refresh), o(c.renderCamera), o(c.unproject));
        const found::Basis& b = f.basis;
        std::printf("basis: scale +%X, origin +%X, corner +%X, u +%X, v +%X\n", b.scale, b.origin, b.corner, b.axisU, b.axisV);
        if (const auto& v = f.fov.value)
            std::printf("fov: projection +%llX, setting +%llX, alternate active +%llX, alternate +%llX\n", o(v->projection), o(v->setting),
                        o(v->altActive), o(v->altSetting));
        else std::printf("fov: none: %s\n", f.fov.why.c_str());
        if (const auto& h = f.hud.value)
            std::printf("hud: sprite +%llX, circle +%llX, reticle return +%llX, cursor return +%llX, circle return +%llX\n", o(h->drawSprite),
                        o(h->drawCircle), o(h->reticleReturn), o(h->cursorReturn), o(h->circleReturn));
        else std::printf("hud: none: %s\n", f.hud.why.c_str());
        if (const auto& r = f.ray.value)
            std::printf("ray: globals +%llX, gather +%llX, init +%llX, cast +%llX, free +%llX, masks 0x%X 0x%X 0x%X, hit flag +%X distance +%X in 0x%X "
                        "bytes, gathered 0x%X bytes with its block at +%X\n",
                        o(r->globals), o(r->gather), o(r->init), o(r->cast), o(r->free), r->gatherMask, r->include, r->exclude, r->hitFlag,
                        r->hitDistance, r->hitRecordBytes, r->gatheredBytes, r->gatheredData);
        else std::printf("ray: none: %s\n", f.ray.why.c_str());
        if (const auto& p = f.photo.value) std::printf("photo mode: session +%llX\n", o(p->session));
        else std::printf("photo mode: none: %s\n", f.photo.why.c_str());
        if (const auto& m = f.camera.value) std::printf("camera mode: +%llX, flythrough %d\n", o(m->mode), m->flythrough);
        else std::printf("camera mode: none: %s\n", f.camera.why.c_str());
        if (const auto& h = f.head.value)
            std::printf("body update: +%llX, the camera's turn +%llX and pitch +%llX, the head's override at [[body + 0x%X] + 0x%X] + 0x%X\n",
                        o(h->update), o(h->turn), o(h->pitch), h->layer, h->matrices, h->override);
        else std::printf("body update: none: %s\n", f.head.why.c_str());
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
    return 0;
}
