// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>

#include "check.h"
#include "gpu12.h"
#include "hud_cover12.h"

namespace {

using namespace uht::test;
using uht::re::HudCover12;

constexpr D3D12_RESOURCE_STATES kCopied = D3D12_RESOURCE_STATE_COPY_DEST;

struct Drawn {
    Px colour;
    int cover;  // of 255
};

// `d` blended over `behind`, as a game's HUD is.
Px Over(const Drawn& d, int behind) {
    const auto mix = [&](int c) { return (c * d.cover + behind * (255 - d.cover) + 127) / 255; };
    return {mix(d.colour.r), mix(d.colour.g), mix(d.colour.b), 255};
}

int Encoded(int linear) {
    const double c = linear / 255.0;
    return static_cast<int>(std::lround(255 * (c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055)));
}

// Resident Evil 7 draws its HUD into R11G11B10, so its picture came opaque and black over both eyes (runs x9 and x11).
void TestCover() {
    constexpr Drawn kHud[] = {{{}, 0}, {{255, 255, 255}, 255}, {{0, 0, 0}, 255}, {{0, 0, 0}, 128}, {{200, 40, 10}, 255}, {{200, 40, 10}, 64}, {{255, 255, 255}, 26}};
    constexpr int kWide = static_cast<int>(std::size(kHud));
    Image black(kWide, 2), white(kWide, 2);
    for (int x = 0; x < kWide; ++x)
        for (int y = 0; y < 2; ++y) black.Set(x, y, Over(kHud[x], 0)), white.Set(x, y, Over(kHud[x], 255));
    Gpu12 gpu;
    HudCover12 cover;
    const auto b = gpu.Texture(black, kCopied), w = gpu.Texture(white, kCopied);
    for (int n = 0; n < 6; ++n) {
        const Image hud = gpu.Read(cover.Take(gpu.device.Get(), gpu.queue.Get(), {b.Get(), kCopied}, {w.Get(), kCopied}), HudCover12::kState);
        for (int x = 0; x < kWide; ++x) {
            const Px is = hud.At(x, 1), times = Over(kHud[x], 0);
            CHECK(Same(is, {Encoded(times.r), Encoded(times.g), Encoded(times.b)}, 1));
            CHECK(std::abs(is.a - kHud[x].cover) <= 2);
        }
    }
    CHECK(gpu.Complaints() == 0);
}

void TestNothing() {
    Gpu12 gpu;
    HudCover12 cover;
    for (const UINT wide : {8u, 32u}) {
        const Image hud = gpu.Read(cover.Nothing(gpu.device.Get(), gpu.queue.Get(), wide, 4), HudCover12::kState);
        int drawn = 0;
        for (const auto& p : hud.px) drawn += p != Image::Bytes({0, 0, 0, 0});
        CHECK(hud.w == static_cast<int>(wide) && hud.h == 4 && drawn == 0);
    }
    CHECK(gpu.Complaints() == 0);
}

}  // namespace

void RunHudCoverTests() {
    TestCover();
    TestNothing();
}
