// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// dark_scan <exe>: maps a copy of a Dark Engine exe as the loader would and
// prints everything the backend's discovery finds in it, or why a part was
// not found. Offline proof that discovery still reads a build.

#include <cstdio>
#include <exception>

#include "code.h"
#include "discover.h"
#include "map_image.h"

using namespace uht::dark;
namespace code = ::uht::lionhead::code;
namespace tools = ::uht::lionhead::tools;

namespace {

unsigned U(std::uintptr_t v) { return static_cast<unsigned>(v); }

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: dark_scan <THIEF.EXE | thief2.exe | SS2.exe>\n");
        return 2;
    }
    try {
        const code::Code code(code::FromHeaders(tools::MapImage(argv[1])));
        const found::Found f = found::Discover(code);
        const found::Core& c = f.core;
        std::printf("core: player camera %08X player object %08X world render %08X FOV scale %08X\n", U(c.playerCamera),
                    U(c.playerObject), U(c.renderFrame), U(c.zoomScale));
        std::printf("camera: mode +%X (%d attached) zoom +%X eye +%X angles +%X object +%X\n", U(c.camera.mode), c.camera.attached,
                    U(c.camera.zoom), U(c.camera.eye), U(c.camera.angles), U(c.camera.object));
        if (const auto& l = f.cell.value)
            std::printf("cell lookup: %08X, location in %s, point +%X cell +%X first try +%X\n", U(l->function), l->inEax ? "EAX" : "the stack",
                        U(l->point), U(l->cell), U(l->hint));
        else std::printf("cell lookup: none: %s\n", f.cell.why.c_str());
        if (f.mode.value) std::printf("player mode: [%08X]+%X, dead %d\n", U(f.mode.value->holder), U(f.mode.value->offset), f.mode.value->dead);
        else std::printf("player mode: none: %s\n", f.mode.why.c_str());
        if (f.cursor.value) std::printf("interface cursor flag: %08X\n", U(f.cursor.value->flag));
        else std::printf("interface cursor flag: none: %s\n", f.cursor.why.c_str());
        if (const auto& x = f.crosshair.value)
            std::printf("crosshair: draw %08X bitmap %08X centre %08X\n", U(x->draw), U(x->bitmap), U(x->centre));
        else std::printf("crosshair: none: %s\n", f.crosshair.why.c_str());
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
    return 0;
}
