// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// lionhead_scan <runblack.exe>: maps a copy of the exe as the loader would and
// prints everything the backend's discovery finds in it, or why a part was
// not found. Offline proof that discovery still reads a build.

#include <cstdio>
#include <exception>

#include "code.h"
#include "discover.h"
#include "map_image.h"

using namespace uht::lionhead;

namespace {

unsigned U(std::uintptr_t v) { return static_cast<unsigned>(v); }

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: lionhead_scan <runblack.exe>\n");
        return 2;
    }
    try {
        const code::Code code(code::FromHeaders(tools::MapImage(argv[1])));
        const found::Found f = found::Discover(code);
        const found::Core& c = f.core;
        std::printf("core: build %08X scripted %08X view %08X eye %08X scaled %08X mirror %08X inverse %08X invert %08X\n", U(c.build),
                    U(c.buildScripted), U(c.view), U(c.eye), U(c.scaled), U(c.mirror), U(c.inverse), U(c.invert));
        std::printf("core: scale %08X %08X ray %08X half %08X %08X near half %08X %08X near %08X world draw %08X\n", U(c.scaleX),
                    U(c.scaleY), U(c.screenToWorld), U(c.halfX), U(c.halfY), U(c.nearHalfX), U(c.nearHalfY), U(c.nearPlane),
                    U(c.worldDraw));
        for (const std::uintptr_t r : c.hudBuilds) std::printf("core: hud build returns to %08X\n", U(r));
        if (f.pick.value)
            std::printf("pick: %08X cursor %08X snapshot %08X ray returns to %08X object pick %08X\n", U(f.pick.value->pick),
                        U(f.pick.value->cursor), U(f.pick.value->snapshot), U(f.pick.value->rayReturn), U(f.pick.value->objectPick));
        else std::printf("pick: none: %s\n", f.pick.why.c_str());
        if (const auto& b = f.nameBox.value) {
            std::printf("name box: setup %08X rays return to", U(b->setup));
            for (const std::uintptr_t r : b->rayReturns) std::printf(" %08X", U(r));
            std::printf("\n");
        } else std::printf("name box: none: %s\n", f.nameBox.why.c_str());
        if (const auto& b = f.castBack.value) {
            std::printf("cast back: world to screen %08X returns to", U(b->project));
            for (const std::uintptr_t r : b->returns) std::printf(" %08X", U(r));
            std::printf(", marker ray returns to %08X, label %08X returns to %08X\n", U(b->markerRayReturn), U(b->label), U(b->labelReturn));
        } else std::printf("cast back: none: %s\n", f.castBack.why.c_str());
        if (const auto& b = f.gestureGlow.value) {
            std::printf("gesture glow: placed by %08X rays return to", U(b->place));
            for (const std::uintptr_t r : b->rayReturns) std::printf(" %08X", U(r));
            std::printf("\n");
        } else std::printf("gesture glow: none: %s\n", f.gestureGlow.why.c_str());
        if (f.sea.value) std::printf("sea: %08X\n", U(f.sea.value->draw));
        else std::printf("sea: none: %s\n", f.sea.why.c_str());
        if (f.land.value)
            std::printf("land: height %08X in volume %08X camera radius %08X\n", U(f.land.value->height), U(f.land.value->inVolume),
                        U(f.land.value->cameraRadius));
        else std::printf("land: none: %s\n", f.land.why.c_str());
        if (f.menu.value) std::printf("menu: active panel %08X\n", U(f.menu.value->activePanel));
        else std::printf("menu: none: %s\n", f.menu.why.c_str());
        if (const auto& s = f.scriptCamera.value) {
            std::printf("script camera: game %08X camera +%X mode index +%X modes +%X script vtables", U(s->game), U(s->camera),
                        U(s->modeIndex), U(s->modes));
            for (const std::uintptr_t v : s->scriptVtables) std::printf(" %08X", U(v));
            std::printf("\n");
        } else std::printf("script camera: none: %s\n", f.scriptCamera.why.c_str());
        if (const auto& m = f.multiplayer.value) {
            std::printf("multiplayer: game %08X session +%X IsSinglePlayer slot %08X session vtables", U(m->game), U(m->session),
                        U(m->isSinglePlayer));
            for (const std::uintptr_t v : m->sessionVtables) std::printf(" %08X", U(v));
            std::printf("\n");
        } else std::printf("multiplayer: none: %s\n", f.multiplayer.why.c_str());
        if (const auto& d = f.display.value) {
            std::printf("display: screen %08X set mode %08X flip %08X sprites %08X %08X lock %08X place %08X\n", U(d->screen), U(d->setMode), U(d->flip),
                        U(d->dropSprites), U(d->remakeSprites), U(d->spriteLock), U(d->placeScreen));
            std::printf("display: size %08X fov %08X sea free %08X make %08X picture %08X gesture place %08X bars %08X read at", U(d->setSize),
                        U(d->setFov), U(d->seaFree), U(d->seaMake), U(d->picture), U(d->gestureRect), U(d->barConstant));
            for (const std::uintptr_t r : d->barOperands) std::printf(" %08X", U(r));
            std::printf("\ndisplay: drag %08X read at %08X hardware tnl %08X text rect %08X returns to %08X\n", U(d->dragConstant), U(d->dragOperand),
                        U(d->hardwareTnl), U(d->textRect), U(d->textRectReturn));
        } else std::printf("display: none: %s\n", f.display.why.c_str());
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
    return 0;
}
