// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// titanium_scan <prototype2engine.dll>: maps the module as the loader would
// (map_module.h) and prints what the backend's discovery finds in it, or why
// a part was not found. Offline proof that discovery reads a build.

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <string>

#include "discover.h"
#include <cameraunlock/memory/pe_image.h>
#include "map_module.h"

using namespace uht::titanium;

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: titanium_scan <prototype2engine.dll>\n");
        return 2;
    }
    try {
        const tools::Mapped m = tools::MapModule(argv[1]);
        const cameraunlock::memory::pe::Image image(m.bytes.data(), m.imageBase);
        const DWORD started = GetTickCount();
        const found::Found f = found::Discover(image);
        std::printf("found in %lu ms\n", GetTickCount() - started);
        const found::Camera& c = f.camera;
        std::printf("camera: vtable RVA 0x%X, view +0x%X, world +0x%X, hfov +0x%X, near +0x%X\n", c.vtable, c.view, c.world, c.hfov, c.nearPlane);
        std::printf("        SetFOV RVA 0x%X: orthographic +0x%X, aspect +0x%X, tangents +0x%X across, +0x%X down\n", c.setFov, c.ortho, c.aspect, c.tanAcross,
                    c.tanDown);
        std::printf("hand-over: RVA 0x%X, the camera's copy RVA 0x%X\n", f.handover.function, f.handover.copy);
        if (f.cameras.value)
            std::printf("camera manager: global RVA 0x%X, flags +0x%X, bits game %d dramatic %d scripted %d framer %d\n", f.cameras.value->global,
                        f.cameras.value->flags, f.cameras.value->game, f.cameras.value->dramatic, f.cameras.value->scripted,
                        f.cameras.value->framer);
        else
            std::printf("camera manager: not found: %s\n", f.cameras.why.c_str());
        if (f.states.value)
            std::printf("game states: table RVA 0x%X, %u bytes an entry, running RVA 0x%X, NIS state %u, InGameState vtable RVA 0x%X\n", f.states.value->table,
                        f.states.value->stride, f.states.value->running, f.states.value->nis, f.states.value->inGame);
        else
            std::printf("game states: not found: %s\n", f.states.why.c_str());
        if (const auto& h = f.hud.value) {
            std::printf("HUD: FEHudTargeting's update RVA 0x%X, variable RVA 0x%X, set RVA 0x%X, flush RVA 0x%X\n", h->update, h->variable, h->set, h->flush);
            std::printf("     stage units across RVA 0x%X, down RVA 0x%X, offsets left RVA 0x%X, top RVA 0x%X\n", h->across, h->down, h->left, h->top);
            std::printf("     floating lock RVA 0x%X, lock target RVA 0x%X (point +0x%X, +0x%X)\n", h->floatingLock, h->lockTarget, h->markerX, h->markerY);
            for (const found::Reticle* r : {&h->weapon, &h->vehicle, &h->powers})
                std::printf("     %s: element +0x%X, _x +0x%X, _y +0x%X\n", r->path.c_str(), r->element, r->x, r->y);
        } else
            std::printf("HUD: not found: %s\n", f.hud.why.c_str());
        if (const auto& p = f.player.value)
            std::printf("player: go_GetLocalPlayer RVA 0x%X, go_GetJointPosition RVA 0x%X, go_IsInVehicle RVA 0x%X, go_IsDead RVA 0x%X\n", p->local, p->joint,
                        p->inVehicle, p->dead);
        else
            std::printf("player: not found: %s\n", f.player.why.c_str());
        if (const auto& st = f.strafe.value)
            std::printf("strafe: heading step RVA 0x%X, object handle +0x%X\n", st->step, st->handle);
        else
            std::printf("strafe: not found: %s\n", f.strafe.why.c_str());
        if (const auto& ch = f.chase.value)
            std::printf("chase: update RVA 0x%X (frame message 0x%X), look-ahead RVA 0x%X, look clock +0x%X, tunables +0x%X, wall speed +0x%X, "
                        "look-ahead yaw +0x%X pitch +0x%X\n",
                        ch->update, ch->frameMessage, ch->lookAhead, ch->sinceLook, ch->tunables, ch->wallSpeed, ch->aheadYaw, ch->aheadPitch);
        else
            std::printf("chase: not found: %s\n", f.chase.why.c_str());
        if (const auto& h = f.headHide.value)
            std::printf("pose: build RVA 0x%X, joint index RVA 0x%X, hash RVA 0x%X, component RVA 0x%X, pose name RVA 0x%X, handles RVA 0x%X (generation +0x%X), "
                        "pose in component +0x%X, skeleton +0x%X, scales +0x%X, dirty +0x%X, layout +0x%X, core +0x%X (count +0x%X), rest scales +0x%X, "
                        "parents +0x%X, Pose vtable RVA 0x%X, ~Pose RVA 0x%X\n",
                        h->rebuild, h->jointIndex, h->hash, h->component, h->poseName, h->handles, h->generation, h->poseInComponent, h->skeleton, h->scales,
                        h->dirty, h->layout, h->core, h->coreCount, h->restScales, h->parents, h->poseVtable, h->destroy);
        else
            std::printf("pose: not found: %s\n", f.headHide.why.c_str());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "titanium_scan: %s\n", e.what());
        return 1;
    }
}
