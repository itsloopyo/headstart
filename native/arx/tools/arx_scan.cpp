// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// arx_scan <arx.exe>: maps a copy of an Arx Fatalis exe as the loader would
// and prints everything the backend's discovery finds in it, or why a part was
// not found. Offline proof that discovery still reads a build.

#include <cstdio>
#include <exception>

#include "code.h"
#include "discover.h"
#include "map_image.h"

using namespace uht::arx;
namespace code = ::uht::lionhead::code;
namespace tools = ::uht::lionhead::tools;

namespace {

unsigned U(std::uintptr_t v) { return static_cast<unsigned>(v); }

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: arx_scan <arx.exe>\n");
        return 2;
    }
    try {
        const code::Code code(code::FromHeaders(tools::MapImage(argv[1])));
        const found::Found f = found::Discover(code);
        const found::Core& c = f.core;
        std::printf("core: camera %08X player angles %08X active camera setter %08X render %08X other view %08X\n", U(c.camera),
                    U(c.playerAngles), U(c.activate), U(c.render), U(c.otherView));
        std::printf("camera: eye +%X focal +%X angles +%X centre +%X far plane +%X\n", c.layout.eye, c.layout.focal, c.layout.angles,
                    c.layout.centre, c.layout.depth);
        if (const auto& x = f.controls.value) std::printf("controls: blocked %08X interface %08X panels %04X\n", U(x->blocked), U(x->interface), x->panels);
        else std::printf("controls: none: %s\n", f.controls.why.c_str());
        if (const auto& x = f.cinemascope.value) std::printf("cinemascope: %08X bars %08X\n", U(x->flag), U(x->bars));
        else std::printf("cinemascope: none: %s\n", f.cinemascope.why.c_str());
        if (const auto& x = f.crosshair.value) std::printf("crosshair: draw %08X returns to %08X\n", U(x->drawBitmap), U(x->returnsTo));
        else std::printf("crosshair: none: %s\n", f.crosshair.why.c_str());
        if (const auto& x = f.pick.value)
            std::printf("pick: object pick %08X returns to %08X mouse %08X\n", U(x->pickAt), U(x->returnsTo), U(x->mouse));
        else std::printf("pick: none: %s\n", f.pick.why.c_str());
        if (const auto& x = f.level.value) {
            const found::Polygons& p = x->polygons;
            const found::Grid& g = x->grid;
            std::printf("level: line walk %08X level pointer %08X polygon type +%X quad flag %X see-through %X passable %X size %X corners +%X "
                        "%X apart\n",
                        U(x->walk), U(x->background), p.type, p.quad, p.seeThrough, p.passable, p.size, p.corners, p.cornerSize);
            std::printf("grid: width +%X depth +%X x scale +%X z scale +%X cells +%X cell %X count +%X polygons +%X\n", g.width, g.depth,
                        g.xScale, g.zScale, g.cells, g.cellSize, g.cellPolyCount, g.cellPolys);
        } else std::printf("level: none: %s\n", f.level.why.c_str());
        if (const auto& x = f.objects.value) {
            const found::ObjectLayout& l = x->layout;
            std::printf("objects: list %08X count %08X number +%X flags +%X face type +%X character %X fixed %X no collision %X hidden %X\n",
                        U(x->list), U(x->count), l.number, l.flags, l.faceType, l.character, l.fixed, l.noCollisions, l.hidden);
            std::printf("objects: entry %X object +%X shown +%X mesh +%X bounds +%X +%X face count +%X faces +%X vertices +%X face %X "
                        "corners +%X vertex %X world +%X\n",
                        l.entrySize, l.entryObject, l.entryShown, l.mesh, l.boundsMin, l.boundsMax, l.faceCount, l.faces, l.vertices, l.faceSize,
                        l.faceCorners, l.vertexSize, l.vertexWorld);
        }
        else std::printf("objects: none: %s\n", f.objects.why.c_str());
        std::printf("active camera: %08X\n", U(c.activeCamera));
        if (const auto& x = f.roll.value) {
            std::printf("roll: projections");
            for (const auto p : x->projections) std::printf(" %08X", U(p));
            std::printf(", portal sites");
            for (const auto p : x->portals) std::printf(" %08X", U(p));
            std::printf(", object site %08X, view matrix %08X returns to %08X, portal type +%X quad flag %X, projected centre +%X, portal "
                        "corners +%X %X apart, vertex view +%X\n",
                        U(x->object), U(x->viewMatrix), U(x->viewReturnsTo), x->portalType, x->portalQuad, x->projectedCentre, x->portalCorners,
                        x->portalCornerSize, x->vertexView);
        } else std::printf("roll: none: %s\n", f.roll.why.c_str());
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
    return 0;
}
