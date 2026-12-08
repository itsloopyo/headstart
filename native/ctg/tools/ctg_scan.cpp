// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// ctg_scan <SaintsRow.exe>: maps a copy of the exe as the loader lays it out
// and prints what the backend's discovery finds, or why a part was not found.
// Offline proof that discovery reads a build.

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <stdexcept>

#include "discover.h"
#include <cameraunlock/memory/exe_mapper.h>
#include <cameraunlock/memory/msvc_rtti.h>

using namespace uht::ctg;

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: ctg_scan <SaintsRow.exe>\n");
        return 2;
    }
    try {
        const cameraunlock::memory::MappedExe m = cameraunlock::memory::MapExe(argv[1], cameraunlock::memory::PointersAt::HeaderImageBase);
        if (!m.Is64()) throw std::runtime_error("not a 64-bit PE file");
        const cameraunlock::memory::pe::Image image(m.At(), m.PreferredBase());
        const DWORD started = GetTickCount();
        const found::Found f = found::Discover(image);
        std::printf("found in %lu ms\n", GetTickCount() - started);
        const found::RenderCamera& c = f.camera;
        std::printf("rl_camera: vtable +0x%X, made by +0x%X, kept in", c.vtable, c.make);
        for (const std::uint32_t g : c.globals) std::printf(" +0x%X", g);
        std::printf("; sync +0x%X, copy +0x%X (marks +0x%X with 0x%X); camera block +0x%X, rows +0x%X, fov +0x%X, "
                    "fov override +0x%X, fov clamp +0x%X\n",
                    c.sync, c.copy, c.dirty, c.dirtyBits, c.block, c.rows, c.fov, c.fovOverride, c.fovClamp);
        const found::Gates& g = f.gates;
        std::printf("gates: gml_is_game_paused +0x%X (count +0x%X), cinematic_is_playing +0x%X (player +0x%X), "
                    "cell_photo_mode_is_active +0x%X (flag +0x%X)\n",
                    g.pausedFn, g.paused, g.cinematicFn, g.cinematic, g.photoFn, g.photo);
        std::printf("hud: camera filled by +0x%X, position scale %g\n", f.hud.fill, f.hud.scale);
        const found::Player p = found::DiscoverPlayer(image);
        std::printf("first person: local player's entry +0x%X (record +0x%X), bone world position +0x%X, 'head' at +0x%X\n", p.player, p.record, p.bone,
                    p.headName);
        const found::Strafe s = found::DiscoverStrafe(image);
        std::printf("strafe: update_weapon_ready +0x%X, avatar lookup +0x%X\n", s.weaponReady, s.avatarOf);
        const found::MultiMesh mm = found::DiscoverMultiMesh(image);
        std::printf("multi-mesh: submit +0x%X, scene +0x%X, mask index +0x%X, renderer +0x%X, mask owner +0x%X, mask array +0x%X, "
                    "bits +0x%X +0x%X, position +0x%X, meshes +0x%X, mesh data +0x%X\n",
                    mm.submit, mm.scene, mm.maskIndex, mm.renderer, mm.maskOwner, mm.maskArray, mm.mainBit, mm.secondBit, mm.position, mm.lods, mm.meshData);
        const found::Reticle r = found::DiscoverReticle(image, f.camera);
        std::printf("crosshair: offset sent by +0x%X, placed by +0x%X, called from the game state's frame +0x%X; screen +0x%X x +0x%X; canvas %gx%g, "
                    "narrower below %g, wider above %g, y by %g\n",
                    r.send, r.compute, r.frame, r.screenWidth, r.screenHeight, r.canvasWidth, r.canvasHeight, r.narrowBelow, r.wideAbove, r.yScale);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ctg_scan: %s\n", e.what());
        return 1;
    }
}
