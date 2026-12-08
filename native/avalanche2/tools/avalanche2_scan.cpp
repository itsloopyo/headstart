// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// avalanche2_scan <JustCause2.exe>: lays the exe's sections out as the loader
// does and prints what the backend's discovery finds in it, or why it was not
// found. Offline proof that discovery reads a build from its exe file.

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <vector>

#include "discover.h"
#include <cameraunlock/memory/msvc_rtti.h>
#include "laid_out.h"

using namespace uht::avalanche2;

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: avalanche2_scan <JustCause2.exe>\n");
        return 2;
    }
    try {
        const std::vector<std::uint8_t> bytes = tools::LaidOut(tools::ReadAll(argv[1]));
        const cameraunlock::memory::pe::Image image(bytes.data(), tools::Headers(bytes)->OptionalHeader.ImageBase);
        const DWORD started = GetTickCount();
        const cameraunlock::memory::pe::Rtti rtti(image);
        const found::Found f = found::Discover(image, rtti);
        std::printf("%zu classes with RTTI; found in %lu ms\n", rtti.Count(), GetTickCount() - started);
        const found::Camera& c = f.camera;
        std::printf("camera: update +0x%X, transform +0x%X, view +0x%X, their copies +0x%X and +0x%X\n", c.update, c.transform, c.view,
                    c.transformCopy, c.viewCopy);
        std::printf("camera: fov +0x%X, near +0x%X, aspect +0x%X, rebuild flag +0x%X\n", c.fov, c.nearPlane, c.aspect, c.rebuild);
        std::printf("manager: instance +0x%X, main camera +0x%X\n", f.manager.instance, f.manager.main);
        if (f.player.value)
            std::printf("player: globals +0x%X, player +0x%X, avatar +0x%X, character +0x%X\n", f.player.value->globals, f.player.value->player,
                        f.player.value->avatar, f.player.value->character);
        else
            std::printf("player: not found: %s\n", f.player.why.c_str());
        if (f.head.value) std::printf("head: bone world +0x%X, bone %u, skeleton +0x%X\n", f.head.value->boneWorld, f.head.value->bone, f.head.value->skeleton);
        else std::printf("head: not found: %s\n", f.head.why.c_str());
        if (f.ray.value) {
            std::printf("ray: system +0x%X, cast +0x%X, filter +0x%X (%u bytes)\n", f.ray.value->system, f.ray.value->cast, f.ray.value->filter,
                        f.ray.value->filterSize);
            std::printf("ray: fraction at +0x%X in the hit", f.ray.value->fraction);
            if (f.ray.value->normal) std::printf(", normal at +0x%X\n", *f.ray.value->normal);
            else std::printf(", normal: none: %s\n", f.ray.value->normalWhy.c_str());
        } else
            std::printf("ray: not found: %s\n", f.ray.why.c_str());
        if (f.gates.value)
            std::printf("gates: cutscenes +0x%X playing +0x%X, health +0x%X\n", f.gates.value->cutscenes, f.gates.value->playing, f.gates.value->health);
        else
            std::printf("gates: not found: %s\n", f.gates.why.c_str());
        if (f.lookAt.value)
            std::printf("look-at: transform +0x%X, look-at +0x%X (vtable +0x%X), implementation +0x%X, target +0x%X, weight +0x%X, solve slot +0x%X\n",
                        f.lookAt.value->transform, f.lookAt.value->lookAt, f.lookAt.value->vtable, f.lookAt.value->impl, f.lookAt.value->target,
                        f.lookAt.value->weight, f.lookAt.value->solveSlot);
        else
            std::printf("look-at: not found: %s\n", f.lookAt.why.c_str());
        if (const auto& x = f.body.value) {
            std::printf("body: on-foot update +0x%X (slot +0x%X), bone compute +0x%X, models +0x%X, flags +0x%X, count +0x%X, parents +0x%X, look-at bone +0x%X\n",
                        x->onFootUpdate, x->onFootSlot, x->compute, x->models, x->flags, x->count, x->parents, x->lookBone);
            std::printf("body: CCharacterBase at +0x%X in CCharacter, a bone's entry 0x%X bytes with its translation at +0x%X, rotation at +0x%X and "
                        "scale at +0x%X, stale bit 0x%X, root parent 0x%X\n",
                        x->characterBase, x->stride, x->translation, x->quaternion, x->scale, x->stale, x->root);
        } else
            std::printf("body: not found: %s\n", f.body.why.c_str());
        if (const auto& x = f.crosshair.value)
            std::printf("crosshair: depth read +0x%X, aim control +0x%X (flag +0x%X, point +0x%X), target place +0x%X, projection +0x%X, "
                        "position attribute %u, INotify +0x%X in %zu vtables\n",
                        x->depthRead, x->aimControl, x->aimFlag, x->aimPoint, x->target, x->project, x->position, x->notify, x->notifySlots.size());
        else
            std::printf("crosshair: not found: %s\n", f.crosshair.why.c_str());
        if (f.sights.value)
            std::printf("sights: the player's aim state +0x%X\n", f.sights.value->state);
        else
            std::printf("sights: not found: %s\n", f.sights.why.c_str());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "avalanche2_scan: %s\n", e.what());
        return 1;
    }
}
