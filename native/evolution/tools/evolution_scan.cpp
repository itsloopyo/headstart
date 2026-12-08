// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// evolution_scan <exe>: maps a copy of an Evolution engine exe as the loader
// would and prints everything the backend's discovery finds in it, or why a
// part was not found. Offline proof that discovery still reads a build.

#include <cstdio>
#include <exception>

#include "code.h"
#include "discover.h"
#include "map_image.h"

using namespace uht::evolution;
namespace code = ::uht::lionhead::code;
namespace tools = ::uht::lionhead::tools;

namespace {

unsigned U(std::uintptr_t v) { return static_cast<unsigned>(v); }

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: evolution_scan <DarknessII.exe>\n");
        return 2;
    }
    try {
        const code::Code code(code::FromHeaders(tools::MapImage(argv[1])));
        const found::Found f = found::Discover(code);
        const found::Core& c = f.core;
        std::printf("camera: vtable %08X update %08X transform handler %08X matrix update %08X\n", U(c.cameraVtable), U(c.update),
                    U(c.transformed), U(c.viewProjection));
        std::printf("camera fields: place +%X world +%X view +%X axes +%X FOV +%X aspect +%X\n", U(c.entityPosition), U(c.entityWorld),
                    U(c.cameraView), U(c.cameraAxes), U(c.cameraFov), U(c.cameraAspect));
        std::printf("player avatar: vtable %08X reticle byte +%X posture +%X health +%X player handle +%X\n", U(f.player.avatarVtable),
                    U(f.player.reticleShown), U(f.player.posture), U(f.player.health), U(f.player.playerHandle));
        if (f.player.humanPlayerVtable) std::printf("human player: vtable %08X IsLocal byte +%X\n", U(f.player.humanPlayerVtable), U(f.player.isLocal));
        else std::printf("human player NOT FOUND: %s\n", f.localMissing.c_str());
        if (f.player.zoomBit) std::printf("zoom bit %X\n", f.player.zoomBit);
        else std::printf("zoom bit NOT FOUND: %s\n", f.zoomMissing.c_str());
        if (f.hud)
            std::printf("flash instance: vtable %08X SetVariable %08X GetVariable %08X player +%X slots +%X +%X stage scale +%X +%X size +%X +%X\n",
                        U(f.hud->flashVtable), U(f.hud->setNumber), U(f.hud->getVariable), U(f.hud->player), U(f.hud->playerSetNumber),
                        U(f.hud->playerGetVariable), U(f.hud->scaleX), U(f.hud->scaleY), U(f.hud->width), U(f.hud->height));
        else std::printf("flash instance NOT FOUND: %s\n", f.hudMissing.c_str());
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
    return 0;
}
