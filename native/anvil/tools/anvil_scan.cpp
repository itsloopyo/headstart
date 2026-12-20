// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// anvil_scan <image>: prints what the backend's discovery finds in an image
// of ACU.exe copied out of a running game's memory, or why a part was not
// found. The exe on disk is packed and cannot be read. Offline proof that
// discovery reads a build.

#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <vector>

#include <cameraunlock/memory/pe_image.h>

#include "discover.h"

using namespace uht::anvil;

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: anvil_scan <image of ACU.exe copied out of a running game>\n");
        return 2;
    }
    try {
        std::ifstream in(argv[1], std::ios::binary | std::ios::ate);
        if (!in) throw std::runtime_error("cannot open the image");
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(in.tellg()));
        in.seekg(0);
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!in) throw std::runtime_error("cannot read the image");
        // The pointer base only names where the image's own pointers point; discovery follows none.
        const cameraunlock::memory::pe::Image image(bytes.data(), bytes.size(), 0x140000000ull);
        const found::Found f = found::Discover(image);
        const found::Camera& c = f.camera;
        std::printf("camera manager: global +0x%X, cameras +0x%X, count +0x%X; a camera's entity +0x%X\n", c.manager, c.cameras, c.count, c.entity);
        std::printf("publish: +0x%X, calls the camera's vtable +0x%X on copies of position +0x%X, rotation +0x%X, field of view +0x%X\n", c.publish, c.fx,
                    c.position, c.rotation, c.fov);
        std::printf("menu test: %u places; manager global +0x%X, stack +0x%X, counts +0x%X +0x%X +0x%X +0x%X +0x%X, byte +0x%X\n", f.menu.sites,
                    f.menu.manager, f.menu.stack, f.menu.counts[0], f.menu.counts[1], f.menu.counts[2], f.menu.counts[3], f.menu.counts[4], f.menu.flag);
        if (f.frustum.value) std::printf("frustum builder: after its planes +0x%X, the planes 0x%X below rcx\n", f.frustum.value->afterPlanes, f.frustum.value->planesBelowRcx);
        else std::printf("frustum builder: not found: %s\n", f.frustum.why.c_str());
        if (f.ray.value) {
            const found::Ray& r = *f.ray.value;
            std::printf("ray cast: +0x%X, query made at +0x%X, flags +0x%X = 0x%llX, hits +0x%X (count +0x%X, 0x%X bytes each) freed at +0x%X, world +0x%X of the entity at +0x%X\n",
                        r.cast, r.construct, r.flags, static_cast<unsigned long long>(r.shotFlags), r.results, r.resultCount, r.resultStride, r.destroy, r.world, r.entity);
        } else {
            std::printf("ray cast: not found: %s\n", f.ray.why.c_str());
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "anvil_scan: %s\n", e.what());
        return 1;
    }
}
