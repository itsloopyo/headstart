// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <vector>

#include "check.h"
#include "encoded.h"
#include "eye_pair12.h"
#include "gpu12.h"
#include "stereo/stereo_shader.h"

namespace {

using namespace uht::test;
using uht::re::EyePair12;

constexpr D3D12_RESOURCE_STATES kDrawn = D3D12_RESOURCE_STATE_RENDER_TARGET, kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

// A picture whose every pixel says where it is, and which eye's.
Image Marked(int w, int h, int eye) {
    Image i(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) i.Set(x, y, {x, y, 100 + eye, 255});
    return i;
}

bool HoldsNoScene(const Image& i) {
    for (const auto& p : i.px)
        if (p != Image::Bytes({0, 1, 0, 0})) return false;
    return true;
}

// Run x9 in Resident Evil 7: both eyes in one texture, each over all of it, showed the last one stretched over both halves.
void TestSideBySide() {
    Gpu12 gpu;
    EyePair12 pair;
    const auto left = gpu.Texture(Marked(40, 6, 0), kDrawn), right = gpu.Texture(Marked(40, 6, 1), kRead);
    for (int frame = 0; frame < 9; ++frame) {
        if (frame) gpu.Paint(left.Get(), Marked(40, 6, 0), kDrawn), gpu.Paint(right.Get(), Marked(40, 6, 1), kRead);
        const Image both = gpu.Read(pair.Join(gpu.device.Get(), gpu.queue.Get(), {left.Get(), kDrawn}, {right.Get(), kRead}), EyePair12::kState);
        CHECK(both.w == 80 && both.h == 6);
        int wrong = 0;
        for (int y = 0; y < 6; ++y)
            for (int x = 0; x < 80; ++x) wrong += !Same(both.At(x, y), {Encoded(x % 40), Encoded(y), Encoded(100 + x / 40)}, 1) || both.At(x, y).a != 255;
        CHECK(wrong == 0);
        // Found empty by the next frame that draws nothing into them, in the states they came in.
        CHECK(HoldsNoScene(gpu.Read(left.Get(), kDrawn)) && HoldsNoScene(gpu.Read(right.Get(), kRead)));
    }
    CHECK(HoldsNoScene(gpu.Read(pair.Join(gpu.device.Get(), gpu.queue.Get(), {left.Get(), kDrawn}, {right.Get(), kRead}), EyePair12::kState)));
    CHECK(gpu.Complaints() == 0);
}

void TestNewSize() {
    Gpu12 gpu;
    EyePair12 pair;
    for (const int w : {16, 64, 24}) {
        const auto left = gpu.Texture(Marked(w, 4, 0), kDrawn), right = gpu.Texture(Marked(w, 4, 1), kDrawn);
        const Image both = gpu.Read(pair.Join(gpu.device.Get(), gpu.queue.Get(), {left.Get(), kDrawn}, {right.Get(), kDrawn}), EyePair12::kState);
        CHECK(both.w == 2 * w && Same(both.At(0, 0), {0, 0, Encoded(100)}, 1) && Same(both.At(w, 0), {0, 0, Encoded(101)}, 1));
    }
    const auto narrow = gpu.Texture(Marked(16, 4, 0), kDrawn), wide = gpu.Texture(Marked(32, 4, 1), kDrawn);
    bool refused = false;
    try {
        pair.Join(gpu.device.Get(), gpu.queue.Get(), {narrow.Get(), kDrawn}, {wide.Get(), kDrawn});
    } catch (const std::runtime_error&) {
        refused = true;
    }
    CHECK(refused);
    CHECK(gpu.Complaints() == 0);
}

// The eyes were darker than the game's own picture, which has the player's brightness on its way to the screen (runs x14 to
// x18 in Resident Evil 7). It is not given to an eye that nothing was drawn into.
void TestLevels() {
    constexpr uht::re::ScreenLevels kLevels = {0.9f, 0.01f, 0.97f};
    Gpu12 gpu;
    EyePair12 pair;
    const auto left = gpu.Texture(Marked(40, 6, 0), kDrawn), right = gpu.Texture(Marked(40, 6, 1), kDrawn);
    const auto join = [&] { return gpu.Read(pair.Join(gpu.device.Get(), gpu.queue.Get(), {left.Get(), kDrawn}, {right.Get(), kDrawn}, kLevels), EyePair12::kState); };
    const Image both = join();
    for (const int x : {0, 1, 5, 39, 45})
        CHECK(Same(both.At(x, 3), {Encoded(x % 40, kLevels), Encoded(3, kLevels), Encoded(100 + x / 40, kLevels)}, 1));
    CHECK(HoldsNoScene(join()));
    CHECK(gpu.Complaints() == 0);
}

}  // namespace

void RunEyePairTests() {
    TestSideBySide();
    TestNewSize();
    TestLevels();
}
