// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// asobo_scan <APlagueTaleInnocence_x64.exe>: maps a copy of the exe as the loader lays it out
// and prints what the backend's discovery finds, or why a part was not found.
// Offline proof that discovery reads a build.

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <stdexcept>

#include "discover.h"
#include <cameraunlock/memory/msvc_rtti.h>
#include <cameraunlock/memory/exe_mapper.h>

using namespace uht::asobo;

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: asobo_scan <APlagueTaleInnocence_x64.exe>\n");
        return 2;
    }
    try {
        const cameraunlock::memory::MappedExe m = cameraunlock::memory::MapExe(argv[1], cameraunlock::memory::PointersAt::HeaderImageBase);
        if (!m.Is64()) throw std::runtime_error("not a 64-bit PE file");
        const cameraunlock::memory::pe::Image image(m.At(), m.PreferredBase());
        const DWORD started = GetTickCount();
        const cameraunlock::memory::pe::Rtti rtti(image);
        const found::Found f = found::Discover(image, rtti);
        std::printf("%zu classes with RTTI; found in %lu ms\n", rtti.Count(), GetTickCount() - started);
        const found::View& v = f.view;
        std::printf("renderer: vtable +0x%X, viewports at +0x%X, 0x%X bytes each\n", v.renderer, v.viewports, v.viewportSize);
        std::printf("view: draw setup +0x%X, view-from-world stub +0x%X, inverse +0x%X\n", v.setup, v.viewFromWorld, v.inverse);
        std::printf("  camera: world +0x%X, view +0x%X, fov +0x%X, near +0x%X, far +0x%X; in its node +0x%X, node matrix +0x%X\n",
                    v.camera.world, v.camera.view, v.camera.fov, v.camera.nearPlane, v.camera.farPlane, v.cameraInNode, v.nodeMatrix);
        std::printf("  viewport: context +0x%X, its eye +0x%X, width +0x%X, height +0x%X\n", v.context, v.contextEye, v.width, v.height);
        if (f.gui) {
            const found::Gui& g = *f.gui;
            std::printf("gui: window x +0x%X (setter +0x%X), y +0x%X (setter +0x%X), first child +0x%X, next sibling +0x%X; "
                        "HUD vtable +0x%X, reticle vtable +0x%X\n",
                        g.posX, g.setPosX, g.posY, g.setPosY, g.firstChild, g.nextSibling, g.hud, g.reticle);
        } else {
            std::printf("gui: not found: %s\n", f.guiMissing.c_str());
        }
        if (f.skeleton) {
            const found::Skeleton& s = *f.skeleton;
            std::printf("bones: node flags +0x%X bit %u, lod +0x%X kind +0x%X == %u, lod data +0x%X (count +0x%X, handles +0x%X, serial +0x%X == object +0x%X, skeleton +0x%X); "
                        "skeleton count +0x%X, slots +0x%X; bone key +0x%X, model +0x%X, parent +0x%X; node world +0x%X\n",
                        s.nodeFlags, s.lodBit, s.lod, s.lodKind, s.lodKindSkinned, s.lodData, s.handleCount, s.handles, s.handleSerial,
                        s.objectSerial, s.objectSkeleton, s.boneCount, s.bones,
                        s.boneKey, s.boneModel, s.boneParent, s.nodeWorld);
        } else {
            std::printf("bones: not found: %s\n", f.skeletonMissing.c_str());
        }
        if (f.palette) {
            const found::Palette& p = *f.palette;
            std::printf("skin matrices: frame counter +0x%X; %u frame buffers at +0x%X, 0x%X apart; %u lists at +0x%X (entry element +0x%X, bone +0x%X, next +0x%X); "
                        "0x%X-byte elements (current matrix +0x%X, previous +0x%X); a buffer's CPU copy +0x%X, size +0x%X, GPU buffer +0x%X\n",
                        p.counter, p.bufferCount, p.buffers, p.bufferStride, p.listCount, p.lists, p.entryElement, p.entryBone, p.entryNext, p.elementSize, p.current, p.previous, p.cpu,
                        p.cpuSize, p.gpu);
        } else {
            std::printf("skin matrices: not found: %s\n", f.paletteMissing.c_str());
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "asobo_scan: %s\n", e.what());
        return 1;
    }
}
