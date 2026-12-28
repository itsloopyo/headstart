// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// A Vulkan game's pictures on their way to Direct3D 11 and back, on this PC's own graphics card.
//   uht_common_vk_tests                  the tests
//   uht_common_vk_tests scene <seconds>  a room of one picture for each eye, for headstart-headset's scripted_headset

#include <d3d11_4.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "vk.h"
#include "vr/headset.h"

using namespace uht::test;
using uht::stereo::BridgeVk;
using uht::stereo::NoVkPicture;
using uht::stereo::VkPicture;

namespace {

constexpr int kW = 80, kH = 60;

// Every pixel is another, so that nothing can move and look right.
Image Pattern(int w, int h, int blue, int alpha = 255) {
    Image i(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) i.Set(x, y, {x % 256, y % 256, blue, alpha});
    return i;
}

int Off(const Image& got, const Image& want, int left = 0) {
    int off = 0;
    for (int y = 0; y < want.h; ++y)
        for (int x = 0; x < want.w; ++x) {
            const Px a = got.At(x + left, y), b = want.At(x, y);
            off += !Same(a, b, 0) || a.a != b.a;
        }
    return off;
}

// The bridge's own Direct3D, to read what came.
struct Reader : Gpu {
    explicit Reader(const BridgeVk& bridge) {
        device = bridge.Device();
        context = bridge.Context();
    }
};

std::string Refusal(const std::function<void()>& f) {
    try {
        f();
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

struct Game {
    VulkanGame vulkan;
    VulkanGame::Picture left = vulkan.Make(kW, kH), right = vulkan.Make(kW, kH), hud = vulkan.Make(100, 50);
    void Draw(int n) {
        vulkan.Draw(left, Pattern(kW, kH, 10 + n));
        vulkan.Draw(right, Pattern(kW, kH, 100 + n));
        vulkan.Draw(hud, Pattern(100, 50, 200, n));
    }
    bool Take(BridgeVk& bridge) {
        const VkPicture eyes[2]{left, right};
        const auto work = bridge.Take(eyes, hud);
        if (!work) return false;
        vulkan.Submit(*work);
        bridge.Taken();
        return true;
    }
};

void EveryPixelComesOver(Game& game) {
    BridgeVk bridge(game.vulkan.Game());
    Reader reader(bridge);
    // More than there are frames in it, so that each is used again.
    for (int n = 0; n < 12; ++n) {
        game.Draw(n);
        CHECK(game.Take(bridge));
        const Image eyes = reader.Read(bridge.Eyes()), hud = reader.Read(bridge.Screen());
        bridge.Done();
        CHECK(eyes.w == kW * 2 && eyes.h == kH && hud.w == 100 && hud.h == 50);
        CHECK(Off(eyes, Pattern(kW, kH, 10 + n)) == 0);
        CHECK(Off(eyes, Pattern(kW, kH, 100 + n), kW) == 0);
        CHECK(Off(hud, Pattern(100, 50, 200, n)) == 0);
        // The game's own are as they were.
        CHECK(Off(game.vulkan.Read(game.left), Pattern(kW, kH, 10 + n)) == 0);
    }
}

void APictureComesBack(Game& game) {
    BridgeVk bridge(game.vulkan.Game());
    const VulkanGame::Picture screen = game.vulkan.Make(100, 50);
    ComPtr<ID3D11Texture2D> pattern;
    for (int n = 0; n < 12; ++n) {
        game.Draw(n);
        CHECK(game.Take(bridge));
        const Image want = Pattern(100, 50, 50 + n);
        const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, 100, 50, 1, 1);
        const D3D11_SUBRESOURCE_DATA data{want.px.data(), 400, 0};
        CHECK(SUCCEEDED(bridge.Device()->CreateTexture2D(&desc, &data, &pattern)));
        bridge.Context()->CopyResource(bridge.Packed(), pattern.Get());
        bridge.Done();
        game.vulkan.Submit(bridge.Back(screen));
        CHECK(Off(game.vulkan.Read(screen), want) == 0);
        bridge.Check();
    }
    CHECK(!Refusal([&] { bridge.Back(game.vulkan.Make(90, 50)); }).empty());
}

void TheWindowShowsAPartOfTheLeftEye(Game& game) {
    BridgeVk bridge(game.vulkan.Game());
    // As large as the part, so that no pixel is mixed from two.
    const VulkanGame::Picture window = game.vulkan.Make(40, 30);
    game.Draw(1);
    const VkPicture eyes[2]{game.left, game.right};
    const uht::stereo::VkWindow shows{window, {20, 10, 60, 40}};
    const auto work = bridge.Take(eyes, game.hud, &shows);
    CHECK(work.has_value());
    if (!work) return;
    game.vulkan.Submit(*work);
    bridge.Taken();
    const Image got = game.vulkan.Read(window);
    const Px first = got.At(0, 0), last = got.At(39, 29);
    CHECK(first.r == 20 && first.g == 10 && first.b == 11);
    CHECK(last.r == 59 && last.g == 39 && last.b == 11);
    bridge.Done();
    const uht::stereo::VkWindow outside{window, {20, 10, kW + 1, 40}};
    CHECK(!Refusal([&] { bridge.Take(eyes, game.hud, &outside); }).empty());
}

void WhatIsSeenInTheGlassComesWithTheEyes(Game& game) {
    BridgeVk bridge(game.vulkan.Game());
    Reader reader(bridge);
    const VulkanGame::Picture glass = game.vulkan.Make(32, 32);
    const VkPicture eyes[2]{game.left, game.right}, seen = glass;
    // It comes and goes, and the frames are used again.
    for (int n = 0; n < 12; ++n) {
        game.Draw(n);
        game.vulkan.Draw(glass, Pattern(32, 32, 60 + n));
        const bool through = n % 3 != 0;
        const auto work = bridge.Take(eyes, game.hud, nullptr, through ? &seen : nullptr);
        CHECK(work.has_value());
        if (!work) return;
        game.vulkan.Submit(*work);
        bridge.Taken();
        CHECK((bridge.Glass() != nullptr) == through);
        if (bridge.Glass()) CHECK(Off(reader.Read(bridge.Glass()), Pattern(32, 32, 60 + n)) == 0);
        CHECK(Off(reader.Read(bridge.Eyes()), Pattern(kW, kH, 100 + n), kW) == 0);
        bridge.Done();
    }
}

// Direct3D does nothing it is asked from here until GoOn.
class HeldUp {
public:
    explicit HeldUp(const BridgeVk& bridge) {
        ComPtr<ID3D11Device5> device;
        ComPtr<ID3D11DeviceContext4> context;
        CHECK(SUCCEEDED(bridge.Device()->QueryInterface(IID_PPV_ARGS(&device))) && SUCCEEDED(bridge.Context()->QueryInterface(IID_PPV_ARGS(&context))));
        CHECK(SUCCEEDED(device->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence_))));
        CHECK(SUCCEEDED(context->Wait(fence_.Get(), 1)));
        HANDLE shared = nullptr;
        CHECK(SUCCEEDED(fence_->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &shared)));
        ComPtr<ID3D11Device> other;
        ComPtr<ID3D11DeviceContext> otherContext;
        CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &other, nullptr, &otherContext)));
        ComPtr<ID3D11Device5> other5;
        CHECK(SUCCEEDED(other.As(&other5)) && SUCCEEDED(otherContext.As(&other_)) && SUCCEEDED(other5->OpenSharedFence(shared, IID_PPV_ARGS(&same_))));
        CloseHandle(shared);
    }

    void GoOn() {
        CHECK(SUCCEEDED(other_->Signal(same_.Get(), 1)));
        other_->Flush();
    }

private:
    ComPtr<ID3D11Fence> fence_, same_;
    ComPtr<ID3D11DeviceContext4> other_;
};

void NothingWaitsForAFrame(Game& game) {
    BridgeVk bridge(game.vulkan.Game());
    game.Draw(1);
    int taken = 0;
    // Direct3D was not told to do anything with them, so each is free as soon as it has come.
    for (; taken < 20 && game.Take(bridge); ++taken) game.vulkan.Finish();
    CHECK(taken == 20);
    HeldUp held(bridge);
    taken = 0;
    const auto start = std::chrono::steady_clock::now();
    while (taken < 20 && game.Take(bridge)) {
        ++taken;
        bridge.Done();
    }
    CHECK(taken == 4);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(200));

    // The game waits for a picture that never comes, and is let go.
    const VulkanGame::Picture screen = game.vulkan.Make(100, 50);
    CHECK(Refusal([&] { bridge.Check(); }).empty());
    bridge.Packed();
    game.vulkan.Submit(bridge.Back(screen));
    game.vulkan.Finish();
    const auto took = std::chrono::steady_clock::now() - start;
    CHECK(took > std::chrono::milliseconds(200) && took < std::chrono::milliseconds(1500));
    CHECK(!Refusal([&] { bridge.Check(); }).empty());

    // It is Direct3D's to go on after all, or letting go of the bridge would wait for it.
    held.GoOn();
}

void TheGamesOwnSlowFrameIsNotDirect3DsFault(Game& game) {
    BridgeVk bridge(game.vulkan.Game());
    const VulkanGame::Picture screen = game.vulkan.Make(100, 50);
    game.Draw(3);
    const auto take = bridge.Take(nullptr, game.hud);
    CHECK(take.has_value());
    if (!take) return;
    bridge.Taken();
    bridge.Context()->CopyResource(bridge.Packed(), bridge.Screen());
    bridge.Done();
    const auto back = bridge.Back(screen);
    // The game's queue comes to it long after the time Direct3D has.
    std::this_thread::sleep_for(std::chrono::milliseconds(BridgeVk::kMostMs * 2));
    game.vulkan.Submit(*take);
    game.vulkan.Submit(back);
    CHECK(Off(game.vulkan.Read(screen), Pattern(100, 50, 200, 3)) == 0);
    CHECK(Refusal([&] { bridge.Check(); }).empty());
}

void AFrameBehindASlowOneHasItsWholeTime(Game& game) {
    const auto wait = [](double share) { std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(BridgeVk::kMostMs * share))); };
    BridgeVk bridge(game.vulkan.Game());
    const VulkanGame::Picture screen = game.vulkan.Make(100, 50);
    game.Draw(3);
    std::vector<BridgeVk::Work> asked;
    std::optional<HeldUp> held;
    for (int frame = 0; frame < 2; ++frame) {
        const auto take = bridge.Take(nullptr, game.hud);
        CHECK(take.has_value());
        if (!take) return;
        asked.push_back(*take);
        bridge.Taken();
        if (frame == 1) held.emplace(bridge);
        bridge.Context()->CopyResource(bridge.Packed(), bridge.Screen());
        bridge.Done();
        asked.push_back(bridge.Back(screen));
    }
    // The game comes to the first late, and to the second just before the time of the first is over. Direct3D is
    // busy with the second for less than the time it has.
    wait(2);
    game.vulkan.Submit(asked[0]);
    game.vulkan.Submit(asked[1]);
    wait(0.8);
    game.vulkan.Submit(asked[2]);
    game.vulkan.Submit(asked[3]);
    wait(0.6);
    CHECK(Refusal([&] { bridge.Check(); }).empty());
    held->GoOn();
    CHECK(Off(game.vulkan.Read(screen), Pattern(100, 50, 200, 3)) == 0);
    CHECK(Refusal([&] { bridge.Check(); }).empty());
}

void WhatIsNoPictureIsSaid(Game& game) {
    BridgeVk bridge(game.vulkan.Game());
    VkPicture odd = game.hud;
    odd.format = 97;
    CHECK(Refusal([&] { bridge.Take(nullptr, odd); }).find("format 97") != std::string::npos);
    CHECK(Refusal([&] { bridge.Take(nullptr, {}); }).find("no picture") != std::string::npos);
    const VkPicture eyes[2]{game.left, game.hud};
    CHECK(Refusal([&] { bridge.Take(eyes, game.hud); }).find("one size") != std::string::npos);
    // And the next one that is good goes over.
    game.Draw(3);
    CHECK(game.Take(bridge));
    CHECK(Off(Reader(bridge).Read(bridge.Eyes()), Pattern(kW, kH, 13)) == 0);
}

void ADeviceWithoutTheExtensionsIsRefused() {
    VulkanGame bare({});
    CHECK(Refusal([&] { BridgeVk bridge(bare.Game()); }).find("has no vk") != std::string::npos);
}

// Four corners of their own colours, and a bar on the side of the eye it is for.
Image Room(int w, int h, bool right) {
    Image i(w, h, {60, 60, 60});
    i.Fill(0, 0, w / 4, h / 4, {220, 0, 0});
    i.Fill(w * 3 / 4, 0, w, h / 4, {0, 220, 0});
    i.Fill(0, h * 3 / 4, w / 4, h, {0, 0, 220});
    i.Fill(w * 3 / 4, h * 3 / 4, w, h, {220, 220, 0});
    const int at = right ? w * 5 / 8 : w * 3 / 8;
    i.Fill(at - w / 40, h * 3 / 8, at + w / 40, h * 5 / 8, {255, 255, 255});
    return i;
}

int Scene(int seconds) {
    VulkanGame vulkan;
    BridgeVk bridge(vulkan.Game());
    uht::headset::Headset headset;
    VulkanGame::Picture eyes[2], hud = vulkan.Make(640, 360), flat = vulkan.Make(640, 360);
    Image panel(640, 360, {0, 0, 0, 0});
    panel.Fill(0, 0, 160, 90, {200, 0, 200, 255});
    panel.Fill(480, 270, 640, 360, {0, 200, 200, 255});
    vulkan.Draw(hud, panel);
    vulkan.Draw(flat, Room(640, 360, false));
    std::printf("process %lu\n", GetCurrentProcessId());
    std::fflush(stdout);
    long long shown = 0, left = 0;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (std::chrono::steady_clock::now() < until) {
        const bool up = headset.Begin(true);
        const uht::vr::View* const view = headset.Now();
        std::optional<BridgeVk::Work> work;
        int slot = 0;
        if (view) {
            if (eyes[0].width != static_cast<int>(view->width) || eyes[0].height != static_cast<int>(view->height))
                for (int e = 0; e < 2; ++e) {
                    eyes[e] = vulkan.Make(static_cast<int>(view->width), static_cast<int>(view->height));
                    vulkan.Draw(eyes[e], Room(eyes[e].width, eyes[e].height, e == 1));
                }
            slot = headset.DrawWithHud();
            const VkPicture both[2]{eyes[0], eyes[1]};
            work = bridge.Take(both, hud);
        } else {
            work = bridge.Take(nullptr, flat);
        }
        if (!work) {
            ++left;
            Sleep(1);
            continue;
        }
        vulkan.Submit(*work);
        bridge.Taken();
        const uht::stereo::SplitD3D11::Pictures drawn{bridge.Eyes(), bridge.Screen()};
        headset.Show(bridge.Device(), bridge.Screen(), view ? std::optional(drawn) : std::nullopt, slot);
        bridge.Done();
        ++shown;
        if (!up) Sleep(10);
    }
    headset.Down();
    std::printf("%lld shown, %lld left out, %s\n", shown, left, headset.Cannot().c_str());
    return headset.Cannot().empty() ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 2 && std::string(argv[1]) == "scene") return Scene(std::atoi(argv[2]));
        Game game;
        Run("every pixel comes over", [&] { EveryPixelComesOver(game); });
        Run("a picture comes back", [&] { APictureComesBack(game); });
        Run("the window shows a part of the left eye", [&] { TheWindowShowsAPartOfTheLeftEye(game); });
        Run("what is seen in the glass comes with the eyes", [&] { WhatIsSeenInTheGlassComesWithTheEyes(game); });
        Run("nothing waits for a frame", [&] { NothingWaitsForAFrame(game); });
        Run("the game's own slow frame is not Direct3D's fault", [&] { TheGamesOwnSlowFrameIsNotDirect3DsFault(game); });
        Run("a frame behind a slow one has its whole time", [&] { AFrameBehindASlowOneHasItsWholeTime(game); });
        Run("what is no picture is said", [&] { WhatIsNoPictureIsSaid(game); });
        Run("a device without the extensions is refused", ADeviceWithoutTheExtensionsIsRefused);
    } catch (const NoVulkan& e) {
        std::printf("skipped: %s\n", e.what());
        return 77;
    }
    return Tally();
}
