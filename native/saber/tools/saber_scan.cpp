// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Runs Saber discovery over an exe as it lies on disk, its sections mapped
// here, so a build can be checked without launching it.
// Usage: saber_scan <exe> [image base, hex; default the header's ImageBase]
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

#include "combine/discovery.h"
#include "combine/eyes_discovery.h"
#include "gs/discovery.h"

namespace {

template <class T>
T At(const std::vector<std::uint8_t>& b, std::size_t at) {
    T v{};
    std::memcpy(&v, b.data() + at, sizeof v);
    return v;
}

// The image as the loader lays it out, from the PE on disk.
std::vector<std::uint8_t> Mapped(const std::vector<std::uint8_t>& file) {
    const auto nt = At<std::uint32_t>(file, 0x3c);
    const auto size = At<std::uint32_t>(file, nt + 24 + 56);
    std::vector<std::uint8_t> image(size);
    const auto headers = At<std::uint32_t>(file, nt + 24 + 60);
    std::memcpy(image.data(), file.data(), std::min<std::size_t>(headers, file.size()));
    const auto count = At<std::uint16_t>(file, nt + 6), optional = At<std::uint16_t>(file, nt + 20);
    for (unsigned k = 0; k < count; ++k) {
        const std::size_t s = nt + 24 + optional + k * 40ull;
        const auto virtualSize = At<std::uint32_t>(file, s + 8), rva = At<std::uint32_t>(file, s + 12);
        const auto rawSize = At<std::uint32_t>(file, s + 16), raw = At<std::uint32_t>(file, s + 20);
        const std::size_t n = std::min<std::size_t>(std::min(rawSize, virtualSize), image.size() - rva);
        std::memcpy(image.data() + rva, file.data() + raw, n);
    }
    return image;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: saber_scan <exe> [image base, hex]\n");
        return 2;
    }
    std::ifstream in(argv[1], std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "cannot open %s\n", argv[1]);
        return 2;
    }
    const std::vector<std::uint8_t> image = Mapped({std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    const std::uint64_t base =
        argc > 2 ? std::strtoull(argv[2], nullptr, 16) : At<std::uint64_t>(image, At<std::uint32_t>(image, 0x3c) + 24 + 24);
    const uht::saber::x64::ImageView view{image.data(), image.size(), base};
    const auto start = std::chrono::steady_clock::now();
    const auto ms = [&] {
        return static_cast<long long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    };
    if (uht::saber::combine::IsCombineImage(view)) {
        uht::saber::combine::Discovery r;
        if (!uht::saber::combine::Discover(view, r)) {
            std::printf("combine: rejected after %lld ms: %s\n", ms(), r.error.c_str());
            return 1;
        }
        std::printf("combine discovery in %lld ms\n", ms());
        std::printf("camera LookAt returns:");
        for (unsigned a : r.lookAtReturns) std::printf(" 0x%X", a);
        std::printf("\nlook-at setter 0x%X, perspective setter 0x%X, vertical FOV +0x%X", r.setLookAt, r.setPerspective,
                    r.verticalFov);
        std::printf("\ninverse view +0x%X, GUI_SYSTEM slot 0x%X (SINGLETON_OBJECT base +%d), GUI_DIALOG td 0x%X, "
                    "DRIVE_LOGIC slot 0x%X, SPIN_TIRES slot 0x%X\n",
                    r.inverseView, r.guiSystemSlot, r.guiSystemBase, r.guiDialog, r.driveLogicSlot, r.spinTiresSlot);
        std::printf("projection +0x%X", r.projection);
        if (r.setLookAt) {
            uht::saber::combine::EyesCode e;
            std::string why;
            if (!uht::saber::combine::FindEyesCode(view, e, why)) std::printf("\neyes: rejected: %s", why.c_str());
            else
                std::printf("\neyes: scene 0x%X, history 0x%X, kept +0x%X, its depth +0x%X %s", e.scene, e.history, e.kept, e.keptDepth, e.noHistory.c_str());
            uht::saber::combine::EffectsCode f;
            if (!uht::saber::combine::FindEffectsCode(view, e, f, why)) std::printf("\neffects: rejected: %s", why.c_str());
            else
                std::printf("\neffects: settings at 0x%X, motion blur +0x%X, post +0x%X, depth of field +0x%X, film grain +0x%X; vignette +0x%X of the renderer",
                            f.quality, f.motionBlur, f.post, f.depthOfField, f.filmGrain, f.vignette);
            const unsigned hud = uht::saber::combine::FindHudCamera(view, why);
            std::printf("\nthe HUD's camera: 0x%X %s", hud, hud ? "" : why.c_str());
            uht::saber::combine::SizeCode z;
            if (!uht::saber::combine::FindSizeCode(view, z, why)) std::printf("\nsize: rejected: %s", why.c_str());
            else
                std::printf("\nsize: apply 0x%X, remake 0x%X, settings at 0x%X, mode +0x%X, width +0x%X", z.apply, z.remake, z.settings, z.mode, z.width);
        }
        if (r.aspect)
            std::printf(", aspect +0x%X, near clip +0x%X, far clip +0x%X", r.aspect, r.nearClip, r.farClip);
        std::printf("\n");
        if (!r.lookAtReturns.empty()) {
            const auto& t = r.truck;
            if (!r.truckError.empty())
                std::printf("truck: rejected: %s\n", r.truckError.c_str());
            else
                std::printf("truck: model bones +0x%X, bone stride 0x%X, bone world +0x%X, mesh palette size +0x%X, "
                            "inverse binds +0x%X, palette +0x%X, TRUCK td 0x%X, MODEL td 0x%X\n",
                            t.modelBones, t.boneStride, t.boneWorld, t.meshPaletteSize, t.meshInverseBinds,
                            t.meshPalette, t.truckType, t.modelType);
        }
        return 0;
    }
    uht::saber::gs::DiscoveryResult r;
    if (!uht::saber::gs::DiscoverRuntime(view, r)) {
        std::printf("gs: rejected after %lld ms: %s\n", ms(), r.error.c_str());
        return 1;
    }
    const auto& o = r.offsets;
    std::printf("gs discovery in %lld ms\n", ms());
    std::printf("set_transform 0x%X returns 0x%X 0x%X fov +0x%X +0x%X aspect +0x%X camera 0x%X bytes\n",
                o.camera_set_transform_rva, o.camera_system_return_a_rva, o.camera_system_return_b_rva,
                o.camera_horizontal_fov, o.camera_vertical_fov, r.camera_aspect, r.camera_size);
    std::printf("loading screen global 0x%X\n", o.loading_screen_global_rva);
    return 0;
}
