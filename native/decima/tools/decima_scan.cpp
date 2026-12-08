// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// decima_scan <ds.exe>: maps a copy of the exe as the loader lays it out
// and prints what the backend's discovery finds, or why a part was not found.
// Offline proof that discovery reads a build.

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <stdexcept>

#include "discover.h"
#include <cameraunlock/memory/pe_image.h>
#include <cameraunlock/memory/exe_mapper.h>

using namespace uht::decima;

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: decima_scan <ds.exe>\n");
        return 2;
    }
    try {
        const cameraunlock::memory::MappedExe m = cameraunlock::memory::MapExe(argv[1], cameraunlock::memory::PointersAt::HeaderImageBase);
        if (!m.Is64()) throw std::runtime_error("not a 64-bit PE file");
        const cameraunlock::memory::pe::Image image(m.At(), m.PreferredBase());
        const DWORD started = GetTickCount();
        const found::Found f = found::Discover(image);
        std::printf("found in %lu ms (%zu class records read)\n", GetTickCount() - started, f.recordsRead);
        const found::Classes& c = f.classes;
        std::printf("classes: CameraEntity +0x%X, SequenceCameraEntity +0x%X, DeathCameraEntity +0x%X, FlyoverCameraEntity +0x%X, "
                    "DSThirdPersonPlayerCameraComponent +0x%X, ThirdPersonPlayerCameraComponent +0x%X, Humanoid +0x%X\n",
                    c.cameraEntity, c.sequenceCamera, c.deathCamera, c.flyoverCamera, c.thirdPersonCamera, c.engineThirdPersonCamera,
                    c.humanoid);
        std::printf("entity: Orientation +0x%X (WorldTransform layout checked), components +0x%X (count +0x%X, items +0x%X)\n", f.entityTransform,
                    f.entityComponents, f.componentArray.count, f.componentArray.items);
        std::printf("render copy: vtable +0x%X, sync +0x%X, update +0x%X (frame +0x%X); entity +0x%X, transform +0x%X, fov +0x%X, zoom +0x%X\n", f.rep.vtable,
                    f.rep.sync, f.rep.update, f.rep.frame, f.rep.entity, f.rep.transform, f.rep.fov, f.rep.zoom);
        const found::Script& s = f.script;
        std::printf("script: GetLocalPlayer +0x%X, IsAiming +0x%X; GetLastActivatedCamera +0x%X (stack count +0x%X, entries +0x%X, 0x%X apart, the top camera at +0x%X less 0x%X), "
                    "GetEntity +0x%X (+0x%X), IsDead +0x%X (flags +0x%X bit %u)\n",
                    s.getLocalPlayer, s.isAiming, s.lastActivatedCamera, s.stackCount, s.stackEntries, s.stackStride, s.stackField, s.stackCamera, s.getEntity, s.playerEntity, s.isDead,
                    s.deadFlags, s.deadBit);
        const found::Subjective& j = f.subjective;
        std::printf("subjective camera: interface global +0x%X, force flag +0x%X mask 0x%X, seconds +0x%X\n", j.interface, j.flags, static_cast<unsigned>(j.mask), j.seconds);
        const found::Photo& p = f.photo;
        std::printf("photo mode: DSCameraMode +0x%X (DSThirdPersonPlayerCameraComponent 0x%X bytes), open +0x%X, bar +0x%X, the subjective camera's bar 0x%X\n",
                    c.cameraMode, c.thirdPersonCameraSize, p.open, p.bar, p.subjectiveId);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "decima_scan: %s\n", e.what());
        return 1;
    }
}
