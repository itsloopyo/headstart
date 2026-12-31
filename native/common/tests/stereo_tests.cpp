// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The 3D compositor, drawn on Windows' software renderer (WARP) and read back pixel by pixel, and
// the maths and the settings file under it.

#include <Windows.h>
#include <MinHook.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <d3d11sdklayers.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dwmapi.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "gpu.h"
#include "gpu12.h"
#include "stereo/stereo_d3d11.h"
#include "stereo/stereo_d3d12.h"
#include "stereo/stereo_math.h"
#include "stereo/stereo_packing.h"
#include "stereo/stereo_pointer.h"
#include "stereo/stereo_presenter.h"
#include "stereo/stereo_settings.h"
#include "stereo/stereo_split_d3d11.h"
#include "stereo/stereo_split_d3d12.h"
#include "wine.h"

#pragma comment(lib, "dwmapi.lib")

using namespace uht::stereo;
using Microsoft::WRL::ComPtr;
using uht::test::Gpu;
using uht::test::Gpu12;
using uht::test::Image;
using uht::test::Must;
using uht::test::Near;
using uht::test::Px;
using uht::test::Same;
using uht::test::Throws;

namespace {

const Px kRed{200, 0, 0}, kBlue{0, 0, 200}, kWhite{255, 255, 255}, kBlack{0, 0, 0}, kGreen{0, 220, 0}, kGrey{100, 100, 100};
constexpr int kW = 80, kH = 40;

struct Scene {
    Gpu gpu;
    CompositorD3D11 c{gpu.device.Get(), gpu.context.Get()};
    Image left{kW, kH, kRed}, right{kW, kH, kBlue}, hud{kW, kH, {0, 0, 0, 0}};
    Image Pack(const ShaderConstants& k, int w = kW, int h = kH, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM, UINT samples = 1) {
        c.Take(CompositorD3D11::Layer::Left, gpu.Texture(left, format).Get());
        c.Take(CompositorD3D11::Layer::Right, gpu.Texture(right, format).Get());
        c.Take(CompositorD3D11::Layer::Hud, gpu.Texture(hud, format).Get());
        const auto to = gpu.Texture(Image(w, h, kGreen), format, samples);
        c.Compose(k, to.Get());
        return gpu.Read(to.Get());
    }
};

ShaderConstants Constants(Packing p) {
    ShaderConstants k;
    k.packing = static_cast<int>(p);
    k.size[0] = kW, k.size[1] = kH;
    return k;
}

struct Plans : FramePlans {
    using FramePlans::Constants;
    using FramePlans::Frame;
};

void TestMath() {
    std::printf("-- 3D maths\n");
    const Depth d{0.02, 1.5};
    // 60 vertical at 16:9.
    const double scaleX = 1 / (std::tan(30 * 3.14159265358979 / 180) * 16 / 9);
    const double between = Separation(d, scaleX);
    // A point straight ahead of the left eye at z is seen by the right eye `between` to its left.
    for (const double z : {0.4, 1.5, 3.0, 50.0, 1e9}) {
        const double raw = -between * scaleX / z / 2;
        const Shift scene = SceneShift(d);
        CHECK(Near(raw + scene.right - scene.left, Disparity(d, z), 1e-12));
        const Shift at = ShiftAt(d, z);
        CHECK(Near(at.left, scene.left) && Near(at.right, raw + scene.right, 1e-12));
        // A point ahead of an eye between the two is seen by the left one as far to the right as by the right one to
        // the left, and a crosshair drawn over that eye's picture goes with it.
        const Shift both = ShiftBetween(d, z);
        CHECK(Near(both.left, -raw / 2 + scene.left, 1e-12) && Near(both.right, raw / 2 + scene.right, 1e-12));
        Plans::Frame frame;
        frame.depth = d;
        frame.aimed = frame.aimBetween = true;
        frame.aimDistance = z;
        const ShaderConstants k = Plans::Constants(frame, true, 1000, 1000, {});
        CHECK(Near(k.aimShift[0], both.left, 0.0006) && Near(k.aimShift[1], both.right, 0.0006));
        frame.aimBetween = false;
        CHECK(Near(Plans::Constants(frame, true, 1000, 1000, {}).aimShift[0], scene.left, 0.0006));
    }
    CHECK(Near(Disparity(d, 1.5), 0) && Near(Disparity(d, 1e12), 0.02) && Disparity(d, 0.4) < 0);
    // A scope twice as narrow halves the distance between the eyes, so the depth on the screen stays.
    CHECK(Near(Separation(d, scaleX * 2), between / 2));
    CHECK(Near(WholePixels(0.0101, 1000), 0.010) && Near(WholePixels(-0.0099, 1000), -0.010));

    // Against a wall the eyes come closer together, until it stands out by half of the depth behind.
    CHECK(Near(Eased(d, 100).screen, 1.5) && Near(Eased(d, 1.0).screen, 1.5) && Near(Eased(d, 0.3).screen, 0.45));
    CHECK(Near(Disparity(Eased(d, 0.3), 0.3), -0.01) && Near(Disparity(Eased(d, 0.05), 0.05), -0.01));

    AimDistance a;
    CHECK(Near(a.Step(10, 0.016), 10, 1e-9));
    const double partway = a.Step(1, 0.016);
    CHECK(partway < 10 && partway > 1);
    for (int i = 0; i < 200; ++i) a.Step(1, 0.016);
    CHECK(Near(a.Step(1, 0.016), 1, 1e-6));
    // A sky the ray never meets is far, not a division by zero.
    a.Reset();
    CHECK(a.Step(1e30, 0.016) >= 1e5);
}

void TestPackings() {
    std::printf("-- packings\n");
    Scene s;
    s.left.Fill(0, 0, kW, 10, kWhite);

    const Image sbs = s.Pack(Constants(Packing::HalfSideBySide));
    CHECK(Same(sbs.At(10, 30), kRed) && Same(sbs.At(39, 30), kRed) && Same(sbs.At(40, 30), kBlue) && Same(sbs.At(79, 30), kBlue));
    CHECK(Same(sbs.At(10, 5), kWhite) && Same(sbs.At(50, 5), kBlue));

    const Image tb = s.Pack(Constants(Packing::TopBottom));
    CHECK(Same(tb.At(40, 2), kWhite) && Same(tb.At(40, 15), kRed) && Same(tb.At(40, 25), kBlue));

    const Image rows = s.Pack(Constants(Packing::RowInterleaved));
    CHECK(Same(rows.At(40, 20), kRed) && Same(rows.At(40, 21), kBlue) && Same(rows.At(40, 38), kRed) && Same(rows.At(40, 39), kBlue));

    const Image full = s.Pack(Constants(Packing::FullSideBySide), kW * 2, kH);
    CHECK(full.w == 160 && Same(full.At(79, 30), kRed) && Same(full.At(80, 30), kBlue) && Same(full.At(5, 5), kWhite));

    const Image mono = s.Pack(Constants(Packing::Mono));
    CHECK(Same(mono.At(5, 5), kWhite) && Same(mono.At(79, 30), kRed));

    // Swapped: the right eye's picture goes where the left one's was. Mono stays the left eye's.
    ShaderConstants k = Constants(Packing::HalfSideBySide);
    k.swapEyes = 1;
    const Image swapped = s.Pack(k);
    CHECK(Same(swapped.At(10, 30), kBlue) && Same(swapped.At(50, 30), kRed));
    k = Constants(Packing::Mono);
    k.swapEyes = 1;
    CHECK(Same(s.Pack(k).At(40, 30), kRed));
}

void TestRedCyan() {
    std::printf("-- red/cyan\n");
    Scene s;
    // Through the red filter only the left eye's picture shows, through the cyan one the right's.
    s.left = Image(kW, kH, kWhite);
    s.right = Image(kW, kH, kBlack);
    const Px onlyLeft = s.Pack(Constants(Packing::RedCyan)).At(40, 20);
    CHECK(onlyLeft.r > 240 && onlyLeft.g < 5 && onlyLeft.b < 5);
    s.left = Image(kW, kH, kBlack);
    s.right = Image(kW, kH, kWhite);
    const Px onlyRight = s.Pack(Constants(Packing::RedCyan)).At(40, 20);
    CHECK(onlyRight.r < 5 && onlyRight.g > 240 && onlyRight.b > 240);
    // The same grey to both stays that grey.
    s.left = s.right = Image(kW, kH, {128, 128, 128});
    CHECK(Same(s.Pack(Constants(Packing::RedCyan)).At(40, 20), {128, 128, 128}, 4));
}

void TestSceneShift() {
    std::printf("-- the pictures moved apart\n");
    Scene s;
    s.left = s.right = Image(kW, kH, kGrey);
    s.left.Fill(40, 0, 42, kH, kWhite);
    s.right.Fill(40, 0, 42, kH, kWhite);
    ShaderConstants k = Constants(Packing::FullSideBySide);
    // 8 pixels between the eyes: the left picture 4 to the left, the right 4 to the right.
    k.sceneShift[0] = -4.0f / kW;
    k.sceneShift[1] = 4.0f / kW;
    const Image i = s.Pack(k, kW * 2, kH);
    CHECK(Same(i.At(36, 20), kWhite) && Same(i.At(37, 20), kWhite) && Same(i.At(35, 20), kGrey) && Same(i.At(40, 20), kGrey));
    CHECK(Same(i.At(kW + 44, 20), kWhite) && Same(i.At(kW + 45, 20), kWhite) && Same(i.At(kW + 43, 20), kGrey));
    // The strip each eye has no picture for is black, not a smear of its last column.
    CHECK(Same(i.At(75, 20), kGrey) && Same(i.At(76, 20), kBlack) && Same(i.At(kW + 3, 20), kBlack) && Same(i.At(kW + 4, 20), kGrey));
}

void TestHud() {
    std::printf("-- the HUD\n");
    Scene s;
    s.hud.Fill(10, 10, 14, 14, {0, 220, 0, 255});
    ShaderConstants k = Constants(Packing::FullSideBySide);
    k.sceneShift[0] = -4.0f / kW, k.sceneShift[1] = 4.0f / kW;
    CHECK(Same(s.Pack(k, kW * 2, kH).At(12, 12), kRed));
    k.hud = 1;
    Image i = s.Pack(k, kW * 2, kH);
    // Flat on the screen in both eyes whatever the scene does.
    CHECK(Same(i.At(10, 12), kGreen) && Same(i.At(9, 12), kRed) && Same(i.At(kW + 10, 12), kGreen) && Same(i.At(kW + 9, 12), kBlue));
    k.hudShift[0] = 2.0f / kW, k.hudShift[1] = -2.0f / kW;
    i = s.Pack(k, kW * 2, kH);
    CHECK(Same(i.At(12, 12), kGreen) && Same(i.At(11, 12), kRed) && Same(i.At(kW + 8, 12), kGreen) && Same(i.At(kW + 12, 12), kBlue));

    // Half cover, as a blend of (source alpha, 1 - source alpha) leaves it over nothing: the colour
    // times 1/2, the alpha 1/2 squared. The scene shows through by half.
    s.hud = Image(kW, kH, {0, 0, 0, 0});
    s.hud.Fill(10, 10, 14, 14, {64, 64, 64, 64});
    k = Constants(Packing::Mono);
    k.hud = 1;
    k.hudAlphaSquared = 1;
    s.left = Image(kW, kH, {200, 200, 200});
    CHECK(Same(s.Pack(k).At(12, 12), {164, 164, 164}, 2));
    // The same cover written once.
    s.hud.Fill(10, 10, 14, 14, {64, 64, 64, 128});
    k.hudAlphaSquared = 0;
    CHECK(Same(s.Pack(k).At(12, 12), {164, 164, 164}, 2));
    // In linear light half of a scene at 200 is 146, not 100.
    s.hud.Fill(10, 10, 14, 14, {0, 0, 0, 128});
    k.linearBlend = 1;
    CHECK(Same(s.Pack(k).At(12, 12), {147, 147, 147}, 3));
}

void TestCrosshairDepth() {
    std::printf("-- the crosshair at its target's depth\n");
    Scene s;
    s.hud.Fill(39, 19, 41, 21, {0, 220, 0, 255});
    s.hud.Fill(4, 4, 8, 8, {255, 255, 255, 255});
    ShaderConstants k = Constants(Packing::FullSideBySide);
    k.hud = 1;
    k.sceneShift[0] = -4.0f / kW, k.sceneShift[1] = 4.0f / kW;
    k.aim[0] = 0.5f, k.aim[1] = 0.5f;
    k.aimReach[0] = 4.0f / kH, k.aimReach[1] = 14.0f / kH;
    // On the horizon, where the crosshair moves with the scene.
    k.aimShift[0] = -4.0f / kW, k.aimShift[1] = 4.0f / kW;
    const Image i = s.Pack(k, kW * 2, kH);
    CHECK(Same(i.At(35, 20), kGreen) && Same(i.At(36, 20), kGreen) && Same(i.At(kW + 43, 20), kGreen) && Same(i.At(kW + 44, 20), kGreen));
    // Not left behind where the HUD had it, which is the second crosshair a player would see.
    CHECK(Same(i.At(39, 20), kRed) && Same(i.At(40, 20), kRed) && Same(i.At(kW + 39, 20), kBlue) && Same(i.At(kW + 40, 20), kBlue));
    // The rest of the HUD stays on the screen.
    CHECK(Same(i.At(5, 5), kWhite) && Same(i.At(kW + 5, 5), kWhite));
    // A line of text from the crosshair outwards comes through whole: the first way of doing this cut
    // the C off "Close" in Painscreek.
    s.hud = Image(kW, kH, {0, 0, 0, 0});
    s.hud.Fill(38, 22, 72, 24, {0, 220, 0, 255});
    const Image line = s.Pack(k, kW * 2, kH);
    for (const int eye : {0, 1}) {
        int runs = 0, longest = 0, now = 0;
        for (int x = 0; x < kW; ++x) {
            const bool on = line.At(eye * kW + x, 23).g > 110;
            if (on && !now) ++runs;
            now = on ? now + 1 : 0;
            longest = std::max(longest, now);
        }
        CHECK(runs == 1 && longest >= 28 && longest <= 40);
    }
}

void TestPointer() {
    std::printf("-- the mouse pointer\n");
    Scene s;
    const std::vector<std::uint32_t> white(16, 0xFFFFFFFFu);
    s.c.SetPointer(white.data(), 4, 4);
    ShaderConstants k = Constants(Packing::HalfSideBySide);
    k.pointer[0] = 20.0f / kW, k.pointer[1] = 10.0f / kH, k.pointer[2] = 4.0f / kW, k.pointer[3] = 4.0f / kH;
    const Image i = s.Pack(k);
    // At 20 to 24 of each eye's 80, so 10 to 12 of its 40.
    CHECK(Same(i.At(10, 12), kWhite) && Same(i.At(11, 12), kWhite) && Same(i.At(13, 12), kRed));
    CHECK(Same(i.At(50, 12), kWhite) && Same(i.At(51, 12), kWhite) && Same(i.At(53, 12), kBlue) && Same(i.At(20, 12), kRed));
}

// Windows' own arrow, text and hand pointers (IDC_*, which are not wide in every backend's build): alpha or
// colour ones, and one that inverts what is under it.
void TestPointerImage() {
    std::printf("-- the mouse pointer's picture\n");
    for (const LPCWSTR name : {MAKEINTRESOURCEW(32512), MAKEINTRESOURCEW(32513), MAKEINTRESOURCEW(32649)}) {
        const HCURSOR cursor = LoadCursorW(nullptr, name);
        const PointerImage i = *ImageOf(cursor);
        CHECK(i.width >= 16 && i.height >= 16 && i.bgra.size() == static_cast<std::size_t>(i.width) * static_cast<std::size_t>(i.height));
        CHECK(i.hotX >= 0 && i.hotX < i.width && i.hotY >= 0 && i.hotY < i.height);
        const auto solid = std::count_if(i.bgra.begin(), i.bgra.end(), [](std::uint32_t p) { return p >> 24 == 255; });
        const auto clear = std::count(i.bgra.begin(), i.bgra.end(), 0u);
        CHECK(solid > 10 && clear > solid);
    }
    // One the game destroys while it is still the one shown.
    const std::vector<BYTE> none(32 * 32 / 8);
    const HCURSOR gone = CreateCursor(nullptr, 0, 0, 32, 32, none.data(), none.data());
    CHECK(ImageOf(gone));
    DestroyCursor(gone);
    CHECK(!ImageOf(gone));
}

// A linear game that draws multisampled into a back buffer of an sRGB format.
void TestMultisampledSource() {
    std::printf("-- layers taken from a multisampled screen\n");
    for (const DXGI_FORMAT f : {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB}) {
        Scene s;
        const auto screen = s.gpu.Texture(Image(kW, kH), f, 4);
        ComPtr<ID3D11RenderTargetView> view;
        s.gpu.device->CreateRenderTargetView(screen.Get(), nullptr, &view);
        constexpr float kPureGreen[4] = {0, 1, 0, 1};
        s.gpu.context->ClearRenderTargetView(view.Get(), kPureGreen);
        s.c.Take(CompositorD3D11::Layer::Left, screen.Get());
        s.c.Take(CompositorD3D11::Layer::Right, s.gpu.Texture(s.right, f).Get());
        const auto to = s.gpu.Texture(Image(kW, kH), f);
        s.c.Compose(Constants(Packing::HalfSideBySide), to.Get());
        const Image i = s.gpu.Read(to.Get());
        CHECK(Same(i.At(20, 20), {0, 255, 0}) && Same(i.At(60, 20), kBlue));
        CHECK(s.gpu.Complaints() == 0);
    }
}

std::atomic<bool> g_inFront{true};

// Under every other window, as someone may be at the machine.
void TestWindow() {
    std::printf("-- the full width window is there only with the game in front\n");
    const HWND game = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    const auto becomes = [](HWND w, bool shown) {
        for (int n = 0; n < 100 && (IsWindowVisible(w) != FALSE) != shown; ++n) Sleep(20);
        return (IsWindowVisible(w) != FALSE) == shown;
    };
    g_inFront = false;
    HWND window = nullptr;
    {
        const OutputWindow w(game, 64, 18, [](IDXGISwapChain* s) { return s->Present(0, 0); }, [] { return g_inFront.load(); }, true);
        window = w.Window();
        CHECK(IsWindow(window) && !IsWindowVisible(window));
        g_inFront = true;
        CHECK(becomes(window, true));
        g_inFront = false;
        CHECK(becomes(window, false));
    }
    // Wine takes 2 seconds over it on a screen with no window manager.
    for (int n = 0; n < 500 && IsWindow(window); ++n) Sleep(20);
    CHECK(!IsWindow(window));
    DestroyWindow(game);
}

// The colour in the middle of a window, whatever covers it.
COLORREF MiddleOf(HWND window) {
    RECT r{};
    GetClientRect(window, &r);
    const HDC screen = GetDC(nullptr), to = CreateCompatibleDC(screen);
    const HBITMAP bitmap = CreateCompatibleBitmap(screen, r.right, r.bottom);
    const HGDIOBJ was = SelectObject(to, bitmap);
    PrintWindow(window, to, PW_RENDERFULLCONTENT);
    const COLORREF middle = GetPixel(to, r.right / 2, r.bottom / 2);
    SelectObject(to, was);
    DeleteObject(bitmap);
    DeleteDC(to);
    ReleaseDC(nullptr, screen);
    return middle;
}

UINT64 DesktopFrames() {
    DWM_TIMING_INFO info{};
    info.cbSize = sizeof info;
    return SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &info)) ? info.cFrame : 0;
}

// Both kinds of swap chain show on the window that lets the mouse through. Windows takes a copied picture up as it
// composes the desktop, which it hardly does with the screen asleep, so that kind is judged only while it does.
void TestWindowShows() {
    std::printf("-- the full width window shows the picture it is given\n");
    if (uht::test::SkippedUnderWine("its PrintWindow does not read a swap chain's picture")) return;
    const HWND game = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    for (const OutputWindow::Chain chain : {OutputWindow::Chain::Copied, OutputWindow::Chain::Flipped}) {
        Gpu gpu;
        const auto picture = gpu.Texture(Image(64, 18));
        ComPtr<ID3D11RenderTargetView> view;
        gpu.device->CreateRenderTargetView(picture.Get(), nullptr, &view);
        constexpr float kPureGreen[4] = {0, 1, 0, 1};
        gpu.context->ClearRenderTargetView(view.Get(), kPureGreen);
        OutputWindow w(game, 64, 18, [](IDXGISwapChain* s) { return s->Present(0, 0); }, [] { return true; }, true, chain);
        COLORREF shown = 0;
        const UINT64 before = DesktopFrames();
        for (int n = 0; n < 100 && shown != RGB(0, 255, 0); ++n) {
            w.Show(gpu.device.Get(), gpu.context.Get(), picture.Get());
            Sleep(20);
            shown = MiddleOf(w.Window());
        }
        const UINT64 composed = DesktopFrames() - before;
        if (chain == OutputWindow::Chain::Copied && shown != RGB(0, 255, 0) && composed < 20) {
            std::printf("   the desktop was composed %llu times in 2 s, so the copied kind is not judged\n", composed);
            continue;
        }
        CHECK(shown == RGB(0, 255, 0));
        CHECK(gpu.Complaints() == 0);
    }
    DestroyWindow(game);
}

void TestMark() {
    std::printf("-- the free look marker\n");
    Scene s;
    ShaderConstants k = Constants(Packing::FullSideBySide);
    k.mark[0] = 0.5f, k.mark[1] = 0.5f, k.markOpacity = 1;
    k.aimShift[0] = -8.0f / kW, k.aimShift[1] = 8.0f / kW;
    const Image i = s.Pack(k, kW * 2, kH);
    // Its middle is at 32 and 48: the arms are bright, the middle is the scene, and nothing is left at 40.
    CHECK(i.At(32, 26).g > 220 && i.At(32, 14).g > 220 && i.At(38, 20).g > 220 && i.At(kW + 48, 26).g > 220);
    CHECK(Same(i.At(32, 20), kRed) && Same(i.At(kW + 48, 20), kBlue) && Same(i.At(40, 26), kRed));
}

void TestTargets() {
    std::printf("-- the game's screen formats\n");
    Scene s;
    const ShaderConstants k = Constants(Packing::HalfSideBySide);
    // An sRGB screen keeps the stored values as they are.
    for (const DXGI_FORMAT f : {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB}) {
        for (const UINT samples : {1u, 4u}) {
            const Image i = s.Pack(k, kW, kH, f, samples);
            CHECK(Same(i.At(10, 20), kRed) && Same(i.At(60, 20), kBlue));
        }
    }
    CHECK(Throws([&] { s.c.Take(CompositorD3D11::Layer::Left, s.gpu.Texture(Image(4, 4), DXGI_FORMAT_R8G8B8A8_UINT).Get()); }));
}

// What the pass binds is put back: a game caches its own state and would draw its next frame with ours.
void TestStateKept() {
    std::printf("-- the game's state kept\n");
    Scene s;
    const auto screen = s.gpu.Texture(Image(kW, kH));
    ComPtr<ID3D11RenderTargetView> target;
    s.gpu.device->CreateRenderTargetView(screen.Get(), nullptr, &target);
    s.gpu.context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    const D3D11_VIEWPORT was{3, 4, 50, 20, 0, 1};
    s.gpu.context->RSSetViewports(1, &was);
    s.gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
    s.Pack(Constants(Packing::HalfSideBySide));
    ComPtr<ID3D11RenderTargetView> now;
    s.gpu.context->OMGetRenderTargets(1, &now, nullptr);
    D3D11_VIEWPORT view{};
    UINT count = 1;
    s.gpu.context->RSGetViewports(&count, &view);
    D3D11_PRIMITIVE_TOPOLOGY topology;
    s.gpu.context->IAGetPrimitiveTopology(&topology);
    ComPtr<ID3D11PixelShader> ps;
    s.gpu.context->PSGetShader(&ps, nullptr, nullptr);
    CHECK(now == target && count == 1 && view.TopLeftX == 3 && view.Width == 50);
    CHECK(topology == D3D11_PRIMITIVE_TOPOLOGY_LINELIST && !ps);
}

void TestPackedPoints() {
    std::printf("-- a point of one eye in the packed picture\n");
    const Point l = Packed(Packing::HalfSideBySide, false, {0.5, 0.25}), r = Packed(Packing::HalfSideBySide, true, {0.5, 0.25});
    CHECK(Near(l.x, 0.25) && Near(l.y, 0.25) && Near(r.x, 0.75) && Near(r.y, 0.25));
    const Point t = Packed(Packing::TopBottom, true, {0.5, 0.5});
    CHECK(Near(t.x, 0.5) && Near(t.y, 0.75));
    CHECK(SplitsPicture(Packing::TopBottom) && !SplitsPicture(Packing::RowInterleaved) && !SplitsPicture(Packing::RedCyan));
}

// A game's screen, a settings file of its own and the calls a backend makes each frame.
struct Game {
    Gpu gpu;
    std::filesystem::path dir = std::filesystem::temp_directory_path() / (L"uht-presenter-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::path file = dir / L"stereo.settings";
    ComPtr<ID3D11Texture2D> screen = gpu.Texture(Image(kW, kH));
    ComPtr<ID3D11RenderTargetView> target;
    std::unique_ptr<PresenterD3D11> presenter;

    explicit Game(const char* settings) {
        std::filesystem::create_directories(dir);
        gpu.device->CreateRenderTargetView(screen.Get(), nullptr, &target);
        Set(settings);
        presenter = std::make_unique<PresenterD3D11>(file.wstring(), HudLayer{}, [](IDXGISwapChain* s) { return s->Present(0, 0); });
        // The first Present is what tells the presenter which device the game draws with, and that anyone shows its frames.
        CHECK(!presenter->Begin(1.0));
        Show();
    }
    ~Game() {
        presenter.reset();
        std::filesystem::remove(file);
        std::filesystem::remove(dir);
    }
    void Set(const char* settings) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << settings;
        Sleep(300);
    }
    void Paint(Px p) {
        const Image i(kW, kH, p);
        gpu.context->UpdateSubresource(screen.Get(), 0, nullptr, i.px.data(), kW * 4, 0);
        gpu.context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    }
    bool Show(const uht::view::Mark& mark = {}) { return presenter->Present(gpu.device.Get(), gpu.context.Get(), screen.Get(), mark); }
    // Red for the left eye, a white HUD line across the top, blue for the right, as the steps given.
    void Draw(std::initializer_list<PresenterD3D11::Step> steps, int slot) {
        for (const PresenterD3D11::Step step : steps) {
            if (step == PresenterD3D11::Step::Hud) {
                Image hud = gpu.Read(screen.Get());
                hud.Fill(0, 0, kW, 4, kWhite);
                gpu.context->UpdateSubresource(screen.Get(), 0, nullptr, hud.px.data(), kW * 4, 0);
                gpu.context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
            } else {
                Paint(step == PresenterD3D11::Step::Left ? kRed : kBlue);
            }
            presenter->Took(step, slot);
        }
    }
};

using Step = PresenterD3D11::Step;

void TestPresenter() {
    std::printf("-- a frame from the game's steps to the screen\n");
    Game g("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    const std::optional<Plan> plan = g.presenter->Begin(1.0);
    CHECK(plan && Near(plan->depth.horizon, 0.025) && Near(plan->depth.screen, 1));
    g.Draw({Step::Left, Step::Hud, Step::Right}, plan->slot);
    g.Show();
    Image i = g.gpu.Read(g.screen.Get());
    CHECK(Same(i.At(20, 20), kRed) && Same(i.At(60, 20), kBlue));
    CHECK(Same(i.At(20, 1), kWhite) && Same(i.At(60, 1), kWhite));

    // The HUD may come first, over nothing.
    for (int again = 0; again < 2; ++again) {
        g.Paint({0, 0, 0, 0});
        g.Draw({Step::Hud, Step::Left, Step::Right}, g.presenter->Begin(1.0)->slot);
        g.Show();
        i = g.gpu.Read(g.screen.Get());
        CHECK(Same(i.At(20, 20), kRed) && Same(i.At(60, 20), kBlue));
        CHECK(Same(i.At(20, 1), kWhite) && Same(i.At(60, 1), kWhite));
    }

    // A frame that is missing a step, or that mixes two frames', is the flat picture on the screen in both halves.
    for (const std::initializer_list<Step> steps : {std::initializer_list<Step>{Step::Left, Step::Right}, {Step::Hud, Step::Right}, {Step::Left, Step::Hud}, {Step::Hud, Step::Left}}) {
        g.Draw(steps, g.presenter->Begin(1.0)->slot);
        g.Paint({0, 200, 0});
        g.Show();
        i = g.gpu.Read(g.screen.Get());
        CHECK(Same(i.At(20, 20), {0, 200, 0}) && Same(i.At(60, 20), {0, 200, 0}));
    }
    const int one = g.presenter->Begin(1.0)->slot, two = g.presenter->Begin(1.0)->slot;
    CHECK(one != two);
    g.Draw({Step::Left}, one);
    g.Draw({Step::Hud, Step::Right}, two);
    g.Paint(kWhite);
    g.Show();
    i = g.gpu.Read(g.screen.Get());
    CHECK(Same(i.At(20, 20), kWhite) && Same(i.At(60, 20), kWhite));

    // How the UI writes its cover may be learnt once the game draws: a quarter in alpha is then half of the picture.
    g.presenter->HudWrites({false, true});
    const int slot = g.presenter->Begin(1.0)->slot;
    g.Draw({Step::Left}, slot);
    g.Paint({100, 100, 100, 64});
    g.presenter->Took(Step::Hud, slot);
    g.Draw({Step::Right}, slot);
    g.Show();
    i = g.gpu.Read(g.screen.Get());
    CHECK(Same(i.At(20, 20), {100 + kRed.r / 2, 100 + kRed.g / 2, 100 + kRed.b / 2}, 2));

    // With no Present after them, frames are planned for nobody, until the next one.
    int planned = 0;
    while (planned < 100 && g.presenter->Begin(1.0)) ++planned;
    CHECK(planned == 30);
    g.Show();
    CHECK(g.presenter->Begin(1.0));

    // 3D off leaves the game's picture alone.
    g.Set("Enabled=false\n");
    CHECK(!g.presenter->Begin(1.0));
    Image own(kW, kH, kRed);
    own.Fill(0, 0, kW / 2, kH, kBlue);
    g.gpu.context->UpdateSubresource(g.screen.Get(), 0, nullptr, own.px.data(), kW * 4, 0);
    const auto held = [&] {
        g.gpu.device->AddRef();
        return g.gpu.device->Release();
    };
    const ULONG before = held();
    CHECK(!g.Show({true, 0.5f, 0.5f, 1}));
    CHECK(g.gpu.Read(g.screen.Get()).px == own.px);
    // Nor does it keep the memory of three.
    CHECK(held() < before);
    // On again, the first Present is flat and the next frame has its depth.
    g.Set("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    // Nothing could take the pictures of a frame before that Present.
    CHECK(!g.presenter->Begin(1.0));
    g.Show();
    g.Draw({Step::Left, Step::Hud, Step::Right}, g.presenter->Begin(1.0)->slot);
    g.Show();
    i = g.gpu.Read(g.screen.Get());
    CHECK(Same(i.At(20, 20), kRed) && Same(i.At(60, 20), kBlue));
    CHECK(g.presenter->Failure().empty());
}

// What HeadStart shows in a headset (crates/headstart-headset): the picture by its handle, both eyes at full width.
void TestShared() {
    std::printf("-- the picture shared with HeadStart\n");
    if (uht::test::SkippedUnderWine("its DXGI has no GetSharedHandle")) return;
    Game g("Enabled=false\nHeadset=true\nDepth=2.5\n");
    const std::optional<Plan> plan = g.presenter->Begin(1.0);
    g.Draw({Step::Left, Step::Hud, Step::Right}, plan->slot);
    CHECK(g.Show());
    // The game's own window has the left eye, right to its edges.
    const Image i = g.gpu.Read(g.screen.Get());
    CHECK(Same(i.At(0, 20), kRed) && Same(i.At(kW - 1, 20), kRed) && Same(i.At(40, 1), kWhite));

    const std::wstring name = L"Local\\HeadStart.Stereo." + std::to_wstring(GetCurrentProcessId());
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
    CHECK(mapping != nullptr);
    const auto* shared = static_cast<const SharedPicture*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(SharedPicture)));
    CHECK(shared->magic == 0x33545348 && shared->version == 1 && shared->sequence % 2 == 0);
    CHECK(shared->width == kW * 2 && shared->height == kH && shared->handle != 0);
    ComPtr<ID3D11Texture2D> picture;
    CHECK(SUCCEEDED(g.gpu.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(shared->handle)), IID_PPV_ARGS(&picture))));
    const Image both = g.gpu.Read(picture.Get());
    CHECK(both.w == kW * 2 && Same(both.At(40, 20), kRed) && Same(both.At(kW + 40, 20), kBlue));

    // A menu has no depth and is still in the headset, once for each eye; the game's window is left alone.
    const std::uint64_t frames = shared->frames, handle = shared->handle;
    g.Paint({0, 200, 0});
    CHECK(!g.Show());
    CHECK(shared->frames == frames + 1 && shared->handle == handle);
    const Image menu = g.gpu.Read(picture.Get());
    CHECK(Same(menu.At(40, 20), {0, 200, 0}) && Same(menu.At(kW + 40, 20), {0, 200, 0}));

    // A 3D display beside the headset: each has the picture it takes, and only the display's eyes are swapped.
    struct Beside {
        const char* output;
        Px at20, at60;
        bool flatDrawn;
    };
    for (const Beside& b : {Beside{"half-side-by-side", kBlue, kRed, true}, Beside{"row-interleaved", kBlue, kBlue, false}}) {
        g.Set((std::string("Enabled=true\nHeadset=true\nSwapEyes=true\nDepth=2.5\nOutput=") + b.output + "\n").c_str());
        g.Draw({Step::Left, Step::Hud, Step::Right}, g.presenter->Begin(1.0)->slot);
        CHECK(g.Show());
        const Image window = g.gpu.Read(g.screen.Get()), worn = g.gpu.Read(picture.Get());
        CHECK(Same(window.At(20, 20), b.at20) && Same(window.At(60, 20), b.at60));
        CHECK(Same(worn.At(40, 20), kRed) && Same(worn.At(kW + 40, 20), kBlue));
        g.Paint({0, 200, 0});
        CHECK(g.Show() == b.flatDrawn);
        CHECK(Same(g.gpu.Read(picture.Get()).At(kW + 40, 20), {0, 200, 0}));
    }

    // Full width puts both eyes together a second time, swapped, for a window of its own.
    g.Set("Enabled=true\nHeadset=true\nSwapEyes=true\nDepth=2.5\nOutput=full-side-by-side\n");
    g.Draw({Step::Left, Step::Hud, Step::Right}, g.presenter->Begin(1.0)->slot);
    g.Show();
    const Image worn = g.gpu.Read(picture.Get());
    CHECK(Same(worn.At(40, 20), kRed) && Same(worn.At(kW + 40, 20), kBlue));

    const std::uint64_t last = shared->frames;
    g.Set("Enabled=true\nOutput=red-cyan\n");
    g.Show();
    CHECK(shared->handle == 0 && shared->frames == last);
    // Neither is wanted any more.
    g.Set("Enabled=true\nHeadset=true\n");
    g.Show();
    CHECK(shared->handle != 0 && g.presenter->Wanted());
    g.Set("Enabled=false\n");
    CHECK(!g.Show() && shared->handle == 0 && !g.presenter->Wanted());
    UnmapViewOfFile(shared);
    CloseHandle(mapping);
    CHECK(g.presenter->Failure().empty());
}

// Says when what it was hung on is destroyed. A texture's own count leaves out what the views of it keep.
struct Gone : IUnknown {
    bool gone = false;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++count; }
    ULONG STDMETHODCALLTYPE Release() override {
        gone = --count == 0;
        return count;
    }
    void HangOn(ID3D11DeviceChild* what) {
        constexpr GUID kHere{0x5a0e8f31, 0x9f0d, 0x4e55, {0x8c, 0x41, 0x61, 0x7a, 0x2b, 0x90, 0x3d, 0x17}};
        CHECK(SUCCEEDED(what->SetPrivateDataInterface(kHere, this)));
    }
    ULONG count = 0;
};

// An engine that draws both eyes into a picture of ours and its HUD into the back buffer.
void TestSplit() {
    std::printf("-- the HUD kept apart from the back buffer\n");
    Game g("Enabled=true\nOutput=half-side-by-side\n");
    const auto eyes = g.gpu.Texture(Image(kW * 2, kH));
    ComPtr<ID3D11RenderTargetView> eyesView;
    g.gpu.device->CreateRenderTargetView(eyes.Get(), nullptr, &eyesView);
    const auto held = [&] {
        eyes.Get()->AddRef();
        return eyes.Get()->Release();
    };
    const ULONG before = held();
    ID3D11DeviceContext* const c = g.gpu.context.Get();
    const auto clear = [&](ID3D11RenderTargetView* v, float r, float gr, float b, float a) {
        const float color[4] = {r, gr, b, a};
        c->ClearRenderTargetView(v, color);
    };
    {
        SplitD3D11 split;
        const auto present = [&] {
            const std::optional<SplitD3D11::Pictures> p = split.Presenting(g.gpu.device.Get(), c, g.screen.Get());
            const auto hud = p ? std::optional<Image>(g.gpu.Read(p->hud)) : std::nullopt;
            CHECK(!p || p->eyes == eyes.Get());
            split.Presented();
            return hud;
        };
        clear(g.target.Get(), 0, 0.5f, 0, 1);
        CHECK(!present() && !split.Ready());

        split.Watch(eyes.Get());
        CHECK(!split.Ready());
        // The Present that takes it in is of a frame drawn before.
        CHECK(!present() && split.Ready());

        // A frame with the scene: the HUD is by itself, and the back buffer has the left eye for a HUD
        // that blurs what is behind it.
        const D3D11_BOX rightHalf{kW, 0, 0, kW * 2, kH, 1};
        c->UpdateSubresource(eyes.Get(), 0, &rightHalf, Image(kW, kH, kBlue).px.data(), kW * 4, 0);
        const D3D11_BOX leftHalf{0, 0, 0, kW, kH, 1};
        c->UpdateSubresource(eyes.Get(), 0, &leftHalf, Image(kW, kH, kRed).px.data(), kW * 4, 0);
        c->OMSetRenderTargets(1, eyesView.GetAddressOf(), nullptr);
        c->OMSetRenderTargets(1, g.target.GetAddressOf(), nullptr);
        ComPtr<ID3D11RenderTargetView> bound;
        c->OMGetRenderTargets(1, &bound, nullptr);
        CHECK(bound && bound != g.target);
        clear(g.target.Get(), 1, 0, 0, 0.5f);
        const std::optional<Image> hud = present();
        CHECK(hud && Same(hud->At(5, 5), {255, 0, 0}) && std::abs(hud->At(5, 5).a - 128) <= 1);
        CHECK(Same(g.gpu.Read(g.screen.Get()).At(5, 5), kRed) && Same(g.gpu.Read(g.screen.Get()).At(kW - 5, 5), kRed));

        // The next one starts from nothing, and one without the scene goes to the back buffer.
        clear(eyesView.Get(), 0, 0, 0, 1);
        const std::optional<Image> empty = present();
        CHECK(empty && Same(empty->At(5, 5), kBlack) && empty->At(5, 5).a == 0);
        clear(g.target.Get(), 0, 0, 1, 1);
        CHECK(!present() && Same(g.gpu.Read(g.screen.Get()).At(5, 5), {0, 0, 255}));

        // A back buffer of another size is known from its first Present on.
        g.screen = g.gpu.Texture(Image(kW + 8, kH));
        g.gpu.device->CreateRenderTargetView(g.screen.Get(), nullptr, g.target.ReleaseAndGetAddressOf());
        clear(eyesView.Get(), 0, 0, 0, 1);
        CHECK(!present());
        clear(eyesView.Get(), 0, 0, 0, 1);
        const std::optional<Image> wider = present();
        CHECK(wider && wider->w == kW + 8 && wider->At(5, 5).a == 0);

        // Frames on their way when the engine is told to stop still count, and then it is let go.
        split.Unwatch();
        CHECK(!split.Ready());
        clear(eyesView.Get(), 0, 0, 0, 1);
        CHECK(present().has_value());
        clear(eyesView.Get(), 0, 0, 0, 1);
        Gone layer;
        {
            const std::optional<SplitD3D11::Pictures> last = split.Presenting(g.gpu.device.Get(), c, g.screen.Get());
            CHECK(last.has_value());
            if (last) layer.HangOn(last->hud);
            split.Presented();
        }
        // Direct3D destroys what nothing uses once it is flushed.
        for (int i = 0; i < 8; ++i) CHECK(!present());
        c->Flush();
        CHECK(!layer.gone);
        for (int i = 0; i < 4; ++i) CHECK(!present());
        c->Flush();
        CHECK(layer.gone);
        clear(eyesView.Get(), 0, 0, 0, 1);
        CHECK(!present());
    }
    CHECK(held() == before);
    CHECK(g.gpu.Complaints() == 0);
}

// Direct3D sends a context's calls to other functions after a Flush, with multithread protection on and in another
// context state. The debug layer has one table of its own for all of them, so these devices are without it.
void TestSplitForms() {
    std::printf("-- the HUD kept apart whichever of Direct3D's functions a call goes to\n");
    constexpr float kHalfRed[4] = {1, 0, 0, 0.5f}, kBlackColor[4] = {0, 0, 0, 1};
    const auto protect = [](Gpu& gpu, bool on) {
        ComPtr<ID3D11Multithread> threads;
        CHECK(SUCCEEDED(gpu.context.As(&threads)));
        threads->SetMultithreadProtected(on);
    };
    const auto near2 = [](Px p, int r, int gr, int b) { return std::abs(p.r - r) <= 2 && std::abs(p.g - gr) <= 2 && std::abs(p.b - b) <= 2; };
    const auto anotherState = [](Gpu& gpu) {
        ComPtr<ID3D11Device1> device;
        ComPtr<ID3DDeviceContextState> state;
        const D3D_FEATURE_LEVEL level = gpu.device->GetFeatureLevel();
        CHECK(SUCCEEDED(gpu.device.As(&device)));
        CHECK(SUCCEEDED(device->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &state)));
        return state;
    };
    const auto swapTo = [](Gpu& gpu, ID3DDeviceContextState* to, ID3DDeviceContextState** old) {
        ComPtr<ID3D11DeviceContext1> context;
        CHECK(SUCCEEDED(gpu.context.As(&context)));
        context->SwapDeviceContextState(to, old);
    };
    // The first bytes of every function the four calls are known to lead to.
    std::array<std::set<const void*>, 4> forms;
    const auto code = [&] {
        std::map<const void*, std::array<std::uint8_t, 16>> at;
        for (const bool isProtected : {false, true}) {
            Gpu gpu(false);
            protect(gpu, isProtected);
            ID3D11DeviceContext* const c = gpu.context.Get();
            const auto look = [&] {
                constexpr int kSlots[] = {33, 46, 47, 50};
                for (std::size_t i = 0; i < forms.size(); ++i) {
                    const void* const function = (*reinterpret_cast<void***>(c))[kSlots[i]];
                    forms[i].insert(function);
                    std::memcpy(at[function].data(), function, 16);
                }
            };
            look();
            ComPtr<ID3D11RenderTargetView> view;
            gpu.device->CreateRenderTargetView(gpu.Texture(Image(1, 1)).Get(), nullptr, &view);
            const auto both = [&] {
                c->ClearRenderTargetView(view.Get(), kBlackColor);
                look();
                c->Flush();
                look();
            };
            both();
            ComPtr<ID3DDeviceContextState> old;
            const ComPtr<ID3DDeviceContextState> other = anotherState(gpu);
            swapTo(gpu, other.Get(), &old);
            look();
            both();
            swapTo(gpu, old.Get(), nullptr);
        }
        return at;
    };
    const auto untouched = code();
    // Another Windows may have fewer, or one.
    std::printf("   the four calls have %zu, %zu, %zu and %zu functions here\n", forms[0].size(), forms[1].size(), forms[2].size(), forms[3].size());
    for (const auto& of : forms) CHECK(of.size() <= 8);
    const auto play = [&](SplitD3D11& split, bool isProtected) {
        std::printf("   protection %s\n", isProtected ? "on" : "off");
        Gpu gpu(false);
        protect(gpu, isProtected);
        ID3D11DeviceContext* const c = gpu.context.Get();
        const auto screen = gpu.Texture(Image(kW, kH, kGreen)), eyes = gpu.Texture(Image(kW * 2, kH, kBlue)), other = gpu.Texture(Image(kW, kH));
        ComPtr<ID3D11RenderTargetView> target, eyesView;
        gpu.device->CreateRenderTargetView(screen.Get(), nullptr, &target);
        gpu.device->CreateRenderTargetView(eyes.Get(), nullptr, &eyesView);
        const auto present = [&] {
            const std::optional<SplitD3D11::Pictures> p = split.Presenting(gpu.device.Get(), c, screen.Get());
            const auto hud = p ? std::optional<Image>(gpu.Read(p->hud)) : std::nullopt;
            split.Presented();
            return hud;
        };
        const auto apart = [&](const std::optional<Image>& hud) {
            return hud && Same(hud->At(5, 5), {255, 0, 0}) && std::abs(hud->At(5, 5).a - 128) <= 1 && Same(gpu.Read(screen.Get()).At(5, 5), kBlue);
        };
        enum { kNoFlush, kFlushEyes, kFlushHud };
        const auto frame = [&](int flush) {
            c->ClearState();
            c->UpdateSubresource(screen.Get(), 0, nullptr, Image(kW, kH, kGreen).px.data(), kW * 4, 0);
            if (flush == kFlushEyes) {
                c->Flush();
                const float blue[4] = {0, 0, 200 / 255.0f, 1};
                c->ClearRenderTargetView(eyesView.Get(), blue);
            }
            c->OMSetRenderTargets(1, eyesView.GetAddressOf(), nullptr);
            c->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
            if (flush == kFlushHud) c->Flush();
            c->ClearRenderTargetView(target.Get(), kHalfRed);
        };
        // A frame that binds no target tells its picture by its clear alone.
        const auto clearsOnly = [&] {
            c->Flush();
            c->ClearRenderTargetView(eyesView.Get(), kBlackColor);
            return present().has_value();
        };
        // What a HUD reads of the screen has the HUD so far over it.
        const auto reads = [&](bool part) {
            frame(kNoFlush);
            c->Flush();
            if (part) c->CopySubresourceRegion(other.Get(), 0, 0, 0, 0, screen.Get(), 0, nullptr);
            else c->CopyResource(other.Get(), screen.Get());
            const Px p = gpu.Read(other.Get()).At(5, 5);
            present();
            return near2(p, 255, 0, kBlue.b / 2);
        };
        const auto all = [&] {
            for (const int flush : {kNoFlush, kFlushEyes, kFlushHud}) {
                frame(flush);
                CHECK(apart(present()));
            }
            CHECK(reads(false));
            CHECK(reads(true));
            CHECK(clearsOnly());
            c->UpdateSubresource(eyes.Get(), 0, nullptr, Image(kW * 2, kH, kBlue).px.data(), kW * 8, 0);
        };
        split.Watch(eyes.Get());
        CHECK(!present() && split.Ready());
        all();
        CHECK(code() != untouched);

        // A video player in the game may change it. The Present after that is the first to see it.
        std::printf("   and changed\n");
        protect(gpu, !isProtected);
        frame(kNoFlush);
        // The hooks are taken with a batch just ended, as a game's Flush leaves it.
        c->Flush();
        present();
        all();
        protect(gpu, isProtected);
        present();
        all();

        std::printf("   and in another context state\n");
        ComPtr<ID3DDeviceContextState> old;
        const ComPtr<ID3DDeviceContextState> state = anotherState(gpu);
        swapTo(gpu, state.Get(), &old);
        frame(kNoFlush);
        present();
        all();
        swapTo(gpu, old.Get(), nullptr);

        if (isProtected) {
            std::printf("   and another thread's copy held up in the middle\n");
            ComPtr<ID3D11Multithread> threads;
            CHECK(SUCCEEDED(gpu.context.As(&threads)));
            const auto apartFrom = gpu.Texture(Image(kW, kH));
            threads->Enter();
            std::atomic<bool> begun = false;
            std::thread video([&] {
                begun = true;
                c->CopyResource(other.Get(), apartFrom.Get());
            });
            while (!begun) Sleep(1);
            Sleep(100);
            frame(kNoFlush);
            const std::optional<Image> hud = present();
            threads->Leave();
            video.join();
            CHECK(apart(hud));
        }

        split.Unwatch();
        for (int i = 0; i < 12; ++i) present();
    };
    for (const bool first : {false, true}) {
        std::printf("   the first device is %s\n", first ? "protected" : "not protected");
        {
            SplitD3D11 split;
            // The hooks outlive a device, and the next one may be of the other kind.
            for (const bool isProtected : {first, !first, first}) play(split, isProtected);
            CHECK(code() == untouched);
        }
        CHECK(code() == untouched);
    }
}

// The eyes have 10 bits a colour. A back buffer with 8, or one of another size than an eye, has the left eye drawn
// into it for a HUD that blurs what is behind it, as one with 10 has it copied.
void TestSplitBehind() {
    std::printf("-- the scene behind the HUD in a back buffer of another kind\n");
    Game g("Enabled=true\nOutput=half-side-by-side\n");
    const auto ten = [](Px p) {
        const auto bits = [](int v) { return static_cast<std::uint32_t>(std::lround(v * 1023 / 255.0)); };
        const std::uint32_t v = bits(p.r) | bits(p.g) << 10 | bits(p.b) << 20 | 3u << 30;
        return Px{static_cast<int>(v & 255), static_cast<int>(v >> 8 & 255), static_cast<int>(v >> 16 & 255), static_cast<int>(v >> 24)};
    };
    Image both(kW * 2, kH, ten(kBlue));
    both.Fill(0, 0, kW, kH, ten(kRed));
    both.Fill(0, 0, kW, 8, ten(kGrey));
    const auto eyes = g.gpu.Texture(both, DXGI_FORMAT_R10G10B10A2_UNORM);
    ComPtr<ID3D11RenderTargetView> eyesView;
    g.gpu.device->CreateRenderTargetView(eyes.Get(), nullptr, &eyesView);
    ID3D11DeviceContext* const c = g.gpu.context.Get();
    SplitD3D11 split;
    const auto present = [&] {
        const std::optional<SplitD3D11::Pictures> p = split.Presenting(g.gpu.device.Get(), c, g.screen.Get());
        const auto hud = p ? std::optional<Image>(g.gpu.Read(p->hud)) : std::nullopt;
        split.Presented();
        return hud;
    };
    split.Watch(eyes.Get());
    CHECK(!present());
    for (const int scale : {1, 2}) {
        g.screen = g.gpu.Texture(Image(kW * scale, kH * scale, kGreen));
        g.gpu.device->CreateRenderTargetView(g.screen.Get(), nullptr, g.target.ReleaseAndGetAddressOf());
        present();
        c->OMSetRenderTargets(1, eyesView.GetAddressOf(), nullptr);
        c->OMSetRenderTargets(1, g.target.GetAddressOf(), nullptr);
        // What the game has bound is its own still, and the layer in place of the back buffer.
        ComPtr<ID3D11RenderTargetView> bound;
        c->OMGetRenderTargets(1, &bound, nullptr);
        CHECK(bound && bound != g.target && bound != eyesView);
        const Image behind = g.gpu.Read(g.screen.Get());
        CHECK(Same(behind.At(kW * scale / 2, kH * scale / 2), kRed) && Same(behind.At(kW * scale - 3, kH * scale / 2), kRed));
        CHECK(Same(behind.At(kW * scale / 2, 3 * scale), kGrey));
        const float half[4] = {1, 0, 0, 0.5f};
        c->ClearRenderTargetView(g.target.Get(), half);
        const std::optional<Image> hud = present();
        CHECK(hud && Same(hud->At(5, 5), {255, 0, 0}) && std::abs(hud->At(5, 5).a - 128) <= 1);

        // With no HUD pass the game never binds its back buffer again.
        c->ClearRenderTargetView(g.target.Get(), half);
        c->OMSetRenderTargets(1, eyesView.GetAddressOf(), nullptr);
        CHECK(split.Presenting(g.gpu.device.Get(), c, g.screen.Get(), true).has_value());
        split.Presented();
        CHECK(Same(g.gpu.Read(g.screen.Get()).At(5, kH / 2), kRed));
    }
    split.Unwatch();
    for (int i = 0; i < 12; ++i) present();
    CHECK(g.gpu.Complaints() == 0);
}

// A menu that darkens the scene and then blurs what is on the screen: it reads the back buffer with half of its HUD
// drawn, and that half is in the layer.
void TestSplitRead() {
    std::printf("-- a HUD that reads the back buffer half way\n");
    Game g("Enabled=true\nOutput=half-side-by-side\n");
    Image both(kW * 2, kH, kBlue);
    both.Fill(0, 0, kW, kH, kRed);
    const auto eyes = g.gpu.Texture(both), other = g.gpu.Texture(Image(kW, kH));
    ComPtr<ID3D11RenderTargetView> eyesView, otherView;
    g.gpu.device->CreateRenderTargetView(eyes.Get(), nullptr, &eyesView);
    g.gpu.device->CreateRenderTargetView(other.Get(), nullptr, &otherView);
    ID3D11DeviceContext* const c = g.gpu.context.Get();
    SplitD3D11 split;
    const auto present = [&] {
        const std::optional<SplitD3D11::Pictures> p = split.Presenting(g.gpu.device.Get(), c, g.screen.Get());
        const auto hud = p ? std::optional<Image>(g.gpu.Read(p->hud)) : std::nullopt;
        split.Presented();
        return hud;
    };
    const auto hud = [&](const float (&color)[4]) {
        c->OMSetRenderTargets(1, g.target.GetAddressOf(), nullptr);
        c->ClearRenderTargetView(g.target.Get(), color);
    };
    constexpr float kHalfBlack[4] = {0, 0, 0, 0.5f}, kHalfGreen[4] = {0, 0.5f, 0, 0.5f};
    const auto near2 = [](Px p, int r, int gr, int b) { return std::abs(p.r - r) <= 2 && std::abs(p.g - gr) <= 2 && std::abs(p.b - b) <= 2; };
    const int dark = (kRed.r + 1) / 2;
    split.Watch(eyes.Get());
    CHECK(!present());

    enum { kDrawsElsewhere, kCopies, kCopiesPart };
    for (const int way : {kDrawsElsewhere, kCopies, kCopiesPart}) {
        c->OMSetRenderTargets(1, eyesView.GetAddressOf(), nullptr);
        hud(kHalfBlack);
        const auto read = [&] {
            if (way == kDrawsElsewhere) {
                c->OMSetRenderTargets(1, otherView.GetAddressOf(), nullptr);
                return g.gpu.Read(g.screen.Get());
            }
            if (way == kCopies) c->CopyResource(other.Get(), g.screen.Get());
            else c->CopySubresourceRegion(other.Get(), 0, 0, 0, 0, g.screen.Get(), 0, nullptr);
            // The game goes on drawing its HUD, and into the layer.
            ComPtr<ID3D11RenderTargetView> bound;
            c->OMGetRenderTargets(1, &bound, nullptr);
            CHECK(bound && bound != g.target && bound != otherView);
            return g.gpu.Read(other.Get());
        };
        CHECK(near2(read().At(5, 5), dark, kRed.g / 2, kRed.b / 2));
        // What it draws after that is over the first half the next time it looks.
        hud(kHalfGreen);
        CHECK(near2(read().At(5, 5), dark, 128 + kRed.g / 2, kRed.b / 2));
        const std::optional<Image> layer = present();
        CHECK(layer && near2(layer->At(5, 5), 0, 128, 0) && std::abs(layer->At(5, 5).a - 128) <= 1);
    }

    // Binding nothing, as Unreal does before every Present, draws nothing over the scene.
    c->OMSetRenderTargets(1, eyesView.GetAddressOf(), nullptr);
    hud(kHalfBlack);
    c->OMSetRenderTargets(0, nullptr, nullptr);
    CHECK(present() && Same(g.gpu.Read(g.screen.Get()).At(5, 5), kRed));

    // The swap chain made anew in the middle of a frame: nothing of the old back buffer's is kept, or drawn into.
    c->OMSetRenderTargets(1, eyesView.GetAddressOf(), nullptr);
    hud(kHalfBlack);
    Gone screen;
    screen.HangOn(g.screen.Get());
    g.target.Reset();
    g.screen.Reset();
    c->Flush();
    CHECK(screen.gone);
    c->OMSetRenderTargets(1, otherView.GetAddressOf(), nullptr);
    g.screen = g.gpu.Texture(Image(kW, kH, kGreen));
    g.gpu.device->CreateRenderTargetView(g.screen.Get(), nullptr, &g.target);
    present();
    c->OMSetRenderTargets(1, eyesView.GetAddressOf(), nullptr);
    hud(kHalfBlack);
    c->OMSetRenderTargets(1, otherView.GetAddressOf(), nullptr);
    CHECK(near2(g.gpu.Read(g.screen.Get()).At(5, 5), dark, kRed.g / 2, kRed.b / 2));
    CHECK(present().has_value());

    split.Unwatch();
    for (int i = 0; i < 12; ++i) present();
    c->OMSetRenderTargets(1, g.target.GetAddressOf(), nullptr);
    CHECK(g.gpu.Complaints() == 0);
}

// Both eyes in one picture and the HUD in another, handed over just before Present.
void TestTookAll() {
    std::printf("-- both eyes from one picture\n");
    Game g("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    CHECK(g.presenter->Wanted());
    Image both(kW * 2, kH, kRed), hud(kW, kH, {0, 0, 0, 0});
    both.Fill(kW, 0, kW * 2, kH, kBlue);
    hud.Fill(0, 0, kW, 4, kWhite);
    const int slot = g.presenter->Begin(1.0)->slot;
    g.presenter->TookAll(g.gpu.device.Get(), g.gpu.context.Get(), g.gpu.Texture(both).Get(), g.gpu.Texture(hud).Get(), slot);
    CHECK(g.Show());
    const Image i = g.gpu.Read(g.screen.Get());
    CHECK(Same(i.At(20, 20), kRed) && Same(i.At(60, 20), kBlue) && Same(i.At(20, 1), kWhite) && Same(i.At(60, 1), kWhite));
    g.Set("Enabled=false\n");
    CHECK(!g.presenter->Wanted() && g.presenter->Failure().empty());
}

struct Game12 : Game {
    Gpu12 gpu12;
    PresenterD3D12 presenter12{*presenter};
    const Image blank{kW, kH, {0, 0, 0, 0}};
    ComPtr<ID3D12Resource> back = gpu12.Texture(blank);

    using Game::Game;
    // The presenter's last frame may still be on its way into the back buffer.
    ~Game12() { gpu12.Finish(); }
    bool Show12(const uht::view::Mark& mark = {}) { return presenter12.Present(gpu12.device.Get(), gpu12.queue.Get(), back.Get(), mark); }
    // Both eyes in one picture: the left red, the right blue, white across the top of each.
    static Image Eyes(bool upsideDown) {
        Image both(kW * 2, kH, kRed);
        both.Fill(kW, 0, kW * 2, kH, kBlue);
        const int top = upsideDown ? kH - 8 : 0;
        both.Fill(0, top, kW * 2, top + 8, kGrey);
        return both;
    }
    // The HUD as it is in the back buffer: a line across the bottom, and nothing else.
    static Image Hud() {
        Image hud(kW, kH, {0, 0, 0, 0});
        hud.Fill(0, kH - 4, kW, kH, kWhite);
        return hud;
    }
};

void Look(const Image& i) {
    CHECK(Same(i.At(20, 20), kRed) && Same(i.At(60, 20), kBlue));
    CHECK(Same(i.At(20, 2), kGrey) && Same(i.At(60, 2), kGrey));
    CHECK(Same(i.At(20, kH - 2), kWhite) && Same(i.At(60, kH - 2), kWhite));
}

// A HUD in an engine's back buffer of 10 bits a colour and 2 for its cover.
void TestCoarseHud() {
    std::printf("-- a HUD with 2 bits of cover\n");
    Game g("Enabled=true\nOutput=half-side-by-side\n");
    const auto eyes = g.gpu.Texture(Image(kW * 2, kH, {100, 100, 100, 255}));
    const auto behind = g.gpu.Texture(Image(kW, kH, {200, 200, 200, 0}));
    const auto shows = [&](double light, int thirds, bool over = false) {
        const auto bits = static_cast<std::uint32_t>(std::lround(light * 1023));
        const std::uint32_t v = bits | bits << 10 | bits << 20 | static_cast<std::uint32_t>(thirds) << 30;
        const auto byte = [&](int n) { return static_cast<int>(v >> (8 * n) & 255); };
        const auto hud = g.gpu.Texture(Image(kW, kH, {byte(0), byte(1), byte(2), byte(3)}), DXGI_FORMAT_R10G10B10A2_UNORM);
        g.presenter->TookAll(g.gpu.device.Get(), g.gpu.context.Get(), eyes.Get(), hud.Get(), g.presenter->Begin(1.0)->slot, false,
                             over ? behind.Get() : nullptr);
        CHECK(g.Show());
        return static_cast<int>(g.gpu.Read(g.screen.Get()).At(20, 20).r);
    };
    const auto about = [](int a, double b) { return std::abs(a - b) <= 2; };
    // White text and its soft edges: as much of the scene is left as the text's own light leaves.
    CHECK(about(shows(1, 3), 255) && about(shows(0.55, 2), 0.55 * 255 + 0.45 * 100) && about(shows(0.4, 1), 0.4 * 255 + 0.6 * 100));
    CHECK(about(shows(0.1, 0), 0.1 * 255 + 0.9 * 100));
    // A dark panel has its cover alone, and one that covers all shows nothing of the scene.
    CHECK(about(shows(0, 2), 100 / 3.0) && about(shows(0, 1), 200 / 3.0) && about(shows(0, 0), 100));
    CHECK(about(shows(0.8, 3), 0.8 * 255) && about(shows(0, 3), 0));
    // Drawn over a picture, a dark panel tells its cover as well as white text does, whichever way its half
    // was rounded, and the picture is out of what is shown.
    const double under = 200 / 255.0;
    for (const int thirds : {1, 2}) {
        CHECK(about(shows(0.5 * under, thirds, true), 0.5 * 100));
        CHECK(about(shows(0.5 + 0.5 * under, thirds, true), 0.5 * 255 + 0.5 * 100));
    }
    CHECK(about(shows(under, 0, true), 100) && about(shows(0.3, 3, true), 0.3 * 255) && about(shows(0, 3, true), 0));
}

void TestDirect3D12() {
    std::printf("-- a Direct3D 12 game\n");
    if (uht::test::NoGpu12()) return;
    Game12 g("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    Gpu12& gpu = g.gpu12;

    // Unity's: a picture of ours, upside down, and the HUD in the back buffer itself.
    const auto ours = MakeEyes(gpu.device.Get(), kW * 2, kH, DXGI_FORMAT_R8G8B8A8_UNORM);
    CHECK(ours->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS);
    gpu.Paint(ours.Get(), Game12::Eyes(true));
    gpu.Paint(g.back.Get(), Game12::Hud());
    Pictures12 p;
    p.eyes = ours.Get();
    p.eyesUpsideDown = true;
    p.slot = g.presenter->Begin(1.0)->slot;
    g.presenter12.Drew(p);
    CHECK(g.Show12());
    Look(gpu.Read(g.back.Get()));

    // An engine's own: the right way up, in the states it left them in, and the HUD in a picture by itself.
    constexpr D3D12_RESOURCE_STATES kDrawn = D3D12_RESOURCE_STATE_RENDER_TARGET, kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_COPY_SOURCE;
    const auto eyes = gpu.Texture(Game12::Eyes(false), kDrawn), hud = gpu.Texture(Game12::Hud(), kRead);
    gpu.Paint(g.back.Get(), Image(kW, kH, kGreen));
    p = {eyes.Get(), kDrawn, false, hud.Get(), kRead, g.presenter->Begin(1.0)->slot};
    g.presenter12.Drew(p);
    CHECK(g.Show12());
    Look(gpu.Read(g.back.Get()));

    // A loading screen is flat, in both halves, whether the engine says so or not.
    for (const bool said : {true, false}) {
        gpu.Paint(g.back.Get(), Image(kW, kH, kGreen));
        if (said) g.presenter12.Drew({});
        CHECK(g.Show12());
        const Image i = gpu.Read(g.back.Get());
        CHECK(Same(i.At(20, 20), kGreen) && Same(i.At(60, 20), kGreen));
    }
    CHECK(gpu.Complaints() == 0);
    CHECK(g.presenter->Failure().empty());

    // Off, the picture is the game's own and nothing of its is held.
    const auto refs = [](ID3D12Resource* r) {
        r->AddRef();
        return r->Release();
    };
    const auto fresh = MakeEyes(gpu.device.Get(), kW * 2, kH, DXGI_FORMAT_R8G8B8A8_UNORM);
    const ULONG before = refs(fresh.Get());
    p = {};
    p.eyes = fresh.Get();
    p.slot = g.presenter->Begin(1.0)->slot;
    g.presenter12.Drew(p);
    CHECK(refs(fresh.Get()) > before);
    CHECK(g.Show12());
    // Switched off, a frame on its way still has its scene in the other picture.
    gpu.Paint(eyes.Get(), Game12::Eyes(false), kDrawn);
    gpu.Paint(g.back.Get(), Game12::Hud());
    p = {};
    p.eyes = eyes.Get();
    p.eyesState = kDrawn;
    p.slot = g.presenter->Begin(1.0)->slot;
    g.presenter12.Drew(p);
    g.Set("Enabled=false\n");
    CHECK(g.Show12());
    Look(gpu.Read(g.back.Get()));
    gpu.Paint(g.back.Get(), Image(kW, kH, kGreen));
    CHECK(!g.Show12({true, 0.5f, 0.5f, 1}));
    CHECK(refs(fresh.Get()) == before);
    CHECK(gpu.Read(g.back.Get()).px == Image(kW, kH, kGreen).px);
    // And on again.
    g.Set("Enabled=true\nOutput=half-side-by-side\n");
    gpu.Paint(g.back.Get(), Image(kW, kH, kRed));
    CHECK(g.Show12());
    CHECK(Same(gpu.Read(g.back.Get()).At(60, 20), kRed));
    CHECK(gpu.Complaints() == 0);
    CHECK(g.presenter->Failure().empty());
}

// The queue waits for something of the game's own, longer than a frame may take, as 3D goes off. What
// the GPU has still to read must be there when it goes on, and the game must not be kept waiting for it.
void TestStoodStill() {
    std::printf("-- a Direct3D 12 queue that stands still as 3D goes off\n");
    if (uht::test::NoGpu12()) return;
    Game12 g("Enabled=true\nOutput=half-side-by-side\n");
    Gpu12& gpu = g.gpu12;
    const auto eyes = gpu.Texture(Game12::Eyes(false));
    const auto draw = [&] {
        Pictures12 p;
        p.eyes = eyes.Get();
        p.slot = g.presenter->Begin(1.0)->slot;
        g.presenter12.Drew(p);
        return g.Show12();
    };
    CHECK(draw());
    ComPtr<ID3D12Fence> held;
    Must(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&held)), "CreateFence");
    Must(gpu.queue->Wait(held.Get(), 1), "Wait");
    CHECK(draw());
    g.Set("Enabled=false\n");
    const ULONGLONG from = GetTickCount64();
    CHECK(!g.Show12());
    CHECK(GetTickCount64() - from < 8000);
    Must(held->Signal(1), "Signal");
    gpu.Paint(g.back.Get(), Image(kW, kH, kGreen));
    CHECK(gpu.Read(g.back.Get()).px == Image(kW, kH, kGreen).px);
    CHECK(SUCCEEDED(gpu.device->GetDeviceRemovedReason()) && gpu.Complaints() == 0);
    g.Set("Enabled=true\nOutput=half-side-by-side\n");
    CHECK(g.Show12());
    gpu.Paint(g.back.Get(), Game12::Hud());
    CHECK(draw());
    Look(gpu.Read(g.back.Get()));
    CHECK(gpu.Complaints() == 0 && g.presenter->Failure().empty());
}

// `hud` drawn over what is there already, as an engine blends it.
Image Over(Image under, const Image& hud) {
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const Px u = under.At(x, y), top = hud.At(x, y);
            const auto blend = [&](int t, int b) { return t + b * (255 - top.a) / 255; };
            under.Set(x, y, {blend(top.r, u.r), blend(top.g, u.g), blend(top.b, u.b), blend(top.a, u.a)});
        }
    return under;
}

// Game12::Eyes as an engine draws them, into a render target it may never name.
void DrawEyes(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE view) {
    const float red[4] = {kRed.r / 255.f, kRed.g / 255.f, kRed.b / 255.f, 1}, blue[4] = {kBlue.r / 255.f, kBlue.g / 255.f, kBlue.b / 255.f, 1},
                grey[4] = {kGrey.r / 255.f, kGrey.g / 255.f, kGrey.b / 255.f, 1};
    const D3D12_RECT right{kW, 0, kW * 2, kH}, top{0, 0, kW * 2, 8};
    list->ClearRenderTargetView(view, red, 0, nullptr);
    list->ClearRenderTargetView(view, blue, 1, &right);
    list->ClearRenderTargetView(view, grey, 1, &top);
}

// An engine that draws its scene into a picture it is given and its HUD into the back buffer.
void TestSplit12() {
    std::printf("-- the HUD kept apart in a Direct3D 12 back buffer\n");
    constexpr D3D12_RESOURCE_STATES kDrawn = D3D12_RESOURCE_STATE_RENDER_TARGET, kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (uht::test::NoGpu12()) return;
    // The engine leaves its picture ready to be read, or a render target for good.
    for (const bool named : {true, false}) {
        Game12 g("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
        Gpu12& gpu = g.gpu12;
        const auto split = std::make_unique<SplitD3D12>(g.presenter12);
        const D3D12_RESOURCE_STATES rest = named ? kRead : kDrawn;
        const auto eyes = gpu.Texture(Image(kW * 2, kH, kWhite), rest, named ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R10G10B10A2_UNORM);
        const auto refs = [&] {
            eyes.Get()->AddRef();
            return eyes.Get()->Release();
        };
        const ULONG before = refs();
        ComPtr<ID3D12DescriptorHeap> heap;
        const D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        Must(gpu.device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
        const D3D12_CPU_DESCRIPTOR_HANDLE view = heap->GetCPUDescriptorHandleForHeapStart();
        gpu.device->CreateRenderTargetView(eyes.Get(), nullptr, view);
        const auto scene = [&](bool wipes = false) {
            gpu.Run([&](ID3D12GraphicsCommandList* list) {
                Gpu12::Move(list, eyes.Get(), rest, kDrawn);
                DrawEyes(list, view);
                Gpu12::Move(list, eyes.Get(), kDrawn, rest);
            });
            split->Submitted(gpu.queue.Get(), 1, &gpu.last);
            split->Drew(g.presenter->Begin(1.0)->slot, wipes);
        };
        const auto present = [&](const Image& hud) {
            gpu.Paint(g.back.Get(), Over(gpu.Read(g.back.Get()), hud), D3D12_RESOURCE_STATE_COMMON, false);
            const std::optional<Pictures12> frame = split->Presenting(gpu.device.Get(), gpu.queue.Get(), g.back.Get());
            CHECK(g.presenter12.Present(gpu.device.Get(), gpu.queue.Get(), g.back.Get(), {}, frame));
            const Image shown = gpu.Read(g.back.Get());
            split->Presented(g.back.Get(), gpu.queue.Get());
            return std::pair(frame.has_value(), shown);
        };
        // Nothing to watch yet, and the back buffer is the game's.
        CHECK(!present(Image(kW, kH, kGreen)).first && !split->Ready() && !split->Watches());
        CHECK(Same(gpu.Read(g.back.Get()).At(20, 20), kGreen));

        split->Watch(eyes.Get());
        CHECK(!split->Ready());
        // What the engine draws its HUD into shows in the first frame watched from its start.
        CHECK(!present(Image(kW, kH, kGreen)).first && !split->Ready());
        CHECK(!present(Image(kW, kH, kGreen)).first && split->Ready());
        CHECK(gpu.Read(g.back.Get()).px == g.blank.px);

        // The first frames of an engine that never names the picture are not yet known to be whole.
        for (int n = 0; n < (named ? 0 : 3); ++n) {
            scene();
            CHECK(!present(Game12::Hud()).first);
        }
        for (int n = 0; n < 3; ++n) {
            scene();
            const auto [whole, shown] = present(Game12::Hud());
            CHECK(whole);
            Look(shown);
            // The next HUD is drawn over the left eye, which covers nothing.
            const Image under = gpu.Read(g.back.Get());
            CHECK(Same(under.At(20, 30), kRed) && Same(under.At(kW - 5, 30), kRed) && Same(under.At(20, 4), kGrey) && under.At(20, 30).a == 0);
        }
        // Under a camera with bars beside its picture the engine wipes its back buffer before its HUD. The first
        // of those frames had the left eye under it, and the next ones start at nothing.
        const Image panel = [] {
            Image i = Game12::Hud();
            i.Fill(0, 26, kW, 32, {0, 0, 0, 128});
            return i;
        }();
        for (int n = 0; n < 3; ++n) {
            scene(true);
            gpu.Paint(g.back.Get(), g.blank, D3D12_RESOURCE_STATE_COMMON, false);
            const auto [barred, shown] = present(n == 0 ? Game12::Hud() : panel);
            CHECK(barred);
            Look(shown);
            if (n > 0) CHECK(Same(shown.At(20, 28), {kRed.r / 2, kRed.g / 2, kRed.b / 2}, 2));
            CHECK(gpu.Read(g.back.Get()).px == g.blank.px);
        }
        scene();
        Look(present(Game12::Hud()).second);
        CHECK(Same(gpu.Read(g.back.Get()).At(20, 30), kRed));
        // A dark panel over the scene, with the left eye under it.
        scene();
        CHECK(Same(present(panel).second.At(20, 28), {kRed.r / 2, kRed.g / 2, kRed.b / 2}, 2));
        // Black that says it covers nothing, as Unreal's canvas draws a text's shadow.
        scene();
        Image shadow = gpu.Read(g.back.Get());
        shadow.Fill(0, 26, kW, 32, {0, 0, 0, 0});
        gpu.Paint(g.back.Get(), shadow, D3D12_RESOURCE_STATE_COMMON, false);
        CHECK(Same(present(Game12::Hud()).second.At(20, 28), kBlack));

        // Drawn without its scene, a frame is its back buffer, whoever knew of it. An engine's own scene there
        // may say that it covers nothing.
        gpu.Paint(g.back.Get(), Image(kW, kH, {kGreen.r, kGreen.g, kGreen.b, 0}), D3D12_RESOURCE_STATE_COMMON, false);
        const auto [whole, menu] = present(g.blank);
        CHECK(whole && Same(menu.At(20, 20), kGreen) && Same(menu.At(60, 20), kGreen));
        CHECK(Same(present(g.blank).second.At(20, 20), kBlack));
        // And once no scene has come for a while it is a flat one.
        for (int n = 0; n < 3; ++n) present(Image(kW, kH, kGreen));
        CHECK(!present(Image(kW, kH, kGreen)).first);
        scene();
        CHECK(present(Game12::Hud()).first);

        // The swap chain has another back buffer than the one that was started. The frame goes by flat, and its
        // scene is not taken for the next one's.
        const auto other = gpu.Texture(Image(kW, kH, kGreen));
        scene();
        const std::optional<Pictures12> lost = split->Presenting(gpu.device.Get(), gpu.queue.Get(), other.Get());
        CHECK(!lost && g.presenter12.Present(gpu.device.Get(), gpu.queue.Get(), other.Get(), {}, lost));
        split->Presented(g.back.Get(), gpu.queue.Get());
        CHECK(!present(Image(kW, kH, kGreen)).first);
        CHECK(Same(present(Game12::Hud()).second.At(20, 20), kBlack));
        scene();
        CHECK(present(Game12::Hud()).first);

        // The swap chain was made anew, and which queue it presents through is not known at once.
        for (int n = 0; n < 2; ++n) {
            gpu.Paint(g.back.Get(), Image(kW, kH, kGreen), D3D12_RESOURCE_STATE_COMMON, false);
            split->Presented(g.back.Get(), nullptr);
            CHECK(!split->Ready() && gpu.Read(g.back.Get()).px == Image(kW, kH, kGreen).px);
        }
        CHECK(!present(Image(kW, kH, kGreen)).first && split->Ready());
        CHECK(gpu.Read(g.back.Get()).At(20, 20).a == 0);
        scene();
        CHECK(present(Game12::Hud()).first);

        // Told to stop, the frame on its way still counts, and then the picture is let go.
        scene();
        split->Unwatch();
        CHECK(!split->Ready());
        const auto [last, lastShown] = present(Game12::Hud());
        CHECK(last);
        Look(lastShown);
        for (int n = 0; n < 4; ++n) present(Image(kW, kH, kGreen));
        CHECK(!split->Watches() && !split->Ready());
        // On again, whether the engine names the picture is known, and no frame goes by without its scene.
        split->Watch(eyes.Get());
        for (int n = 0; n < 2; ++n) CHECK(!present(Image(kW, kH, kGreen)).first);
        CHECK(split->Ready());
        scene();
        const auto [again, againShown] = present(Game12::Hud());
        CHECK(again);
        Look(againShown);
        // Told so in every frame, as by a caller that cannot give up something else yet, it is let go of all the same.
        for (int n = 0; n < 5; ++n) split->Unwatch(), present(Image(kW, kH, kGreen));
        CHECK(!split->Watches());
        g.Set("Enabled=false\n");
        gpu.Paint(g.back.Get(), Image(kW, kH, kGreen));
        CHECK(!g.presenter12.Present(gpu.device.Get(), gpu.queue.Get(), g.back.Get(), {}, split->Presenting(gpu.device.Get(), gpu.queue.Get(), g.back.Get())));
        split->Presented(g.back.Get(), gpu.queue.Get());
        CHECK(gpu.Read(g.back.Get()).px == Image(kW, kH, kGreen).px);
        CHECK(refs() == before);
        CHECK(gpu.Complaints() == 0 && g.presenter->Failure().empty());
    }
}

// Another picture that the engine draws in the same frames, whose state is known apart from the eyes'.
void TestSplitAlso12() {
    std::printf("-- the state of another picture\n");
    constexpr D3D12_RESOURCE_STATES kDrawn = D3D12_RESOURCE_STATE_RENDER_TARGET, kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (uht::test::NoGpu12()) return;
    Game12 g("Enabled=true\nOutput=half-side-by-side\n");
    Gpu12& gpu = g.gpu12;
    const auto split = std::make_unique<SplitD3D12>(g.presenter12);
    const auto eyes = gpu.Texture(Image(kW * 2, kH, kWhite), kRead), also = gpu.Texture(Image(kW, kH, kWhite), kRead);
    CHECK(!split->StateOfAlso());
    split->Watch(eyes.Get());
    split->WatchAlso(also.Get());
    CHECK(!split->Presenting(gpu.device.Get(), gpu.queue.Get(), g.back.Get()));  // what is recorded is seen from here on
    CHECK(!split->StateOfAlso());
    const auto move = [&](D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        gpu.Run([&](ID3D12GraphicsCommandList* list) { Gpu12::Move(list, also.Get(), from, to); });
    };
    move(kRead, kDrawn);
    CHECK(!split->StateOfAlso());  // recorded, and not known to be handed to the queue
    split->Submitted(gpu.queue.Get(), 1, &gpu.last);
    CHECK(split->StateOfAlso() == kDrawn);
    move(kDrawn, kRead);
    split->Submitted(gpu.queue.Get(), 1, &gpu.last);
    CHECK(split->StateOfAlso() == kRead);
    // Another one, which the engine never names: a render target for good.
    const auto next = gpu.Texture(Image(kW, kH, kWhite), kDrawn);
    split->WatchAlso(next.Get());
    CHECK(!split->StateOfAlso());
    int asked = 1;
    while (!split->StateOfAlso() && asked < 20) ++asked;
    CHECK(asked < 20 && split->StateOfAlso() == kDrawn);
    // A second beside it, with a state of its own, which outlasts the first's change.
    split->WatchAlso(also.Get(), 1);
    CHECK(!split->StateOfAlso(1) && split->StateOfAlso() == kDrawn);
    move(kRead, kDrawn);
    move(kDrawn, kRead);
    split->Submitted(gpu.queue.Get(), 1, &gpu.last);
    CHECK(split->StateOfAlso(1) == kRead && split->StateOfAlso() == kDrawn);
    split->WatchAlso(nullptr);
    CHECK(split->StateOfAlso(1) == kRead);
    CHECK(!split->StateOfAlso() && gpu.Complaints() == 0);
}

// Lists are recorded in any order, and some never reach the queue. What counts is the order they are handed to it in.
void TestListOrder() {
    std::printf("-- command lists recorded out of order\n");
    constexpr D3D12_RESOURCE_STATES kDrawn = D3D12_RESOURCE_STATE_RENDER_TARGET, kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (uht::test::NoGpu12()) return;
    Game12 g("Enabled=true\nOutput=half-side-by-side\n");
    Gpu12& gpu = g.gpu12;
    const auto split = std::make_unique<SplitD3D12>(g.presenter12);
    const auto eyes = gpu.Texture(Image(kW * 2, kH, kWhite), kRead);
    const auto present = [&] {
        const std::optional<Pictures12> frame = split->Presenting(gpu.device.Get(), gpu.queue.Get(), g.back.Get());
        // Only what the split makes of them counts here, so what it hands out is not taken.
        g.presenter12.Present(gpu.device.Get(), gpu.queue.Get(), g.back.Get(), {}, std::nullopt);
        split->Presented(g.back.Get(), gpu.queue.Get());
        return frame;
    };
    split->Watch(eyes.Get());
    for (int n = 0; n < 2; ++n) CHECK(!present());
    CHECK(split->Ready());
    struct Recorded {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
    };
    const auto record = [&](D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        Recorded r;
        Must(gpu.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&r.allocator)), "CreateCommandAllocator");
        Must(gpu.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, r.allocator.Get(), nullptr, IID_PPV_ARGS(&r.list)), "CreateCommandList");
        Gpu12::Move(r.list.Get(), eyes.Get(), from, to);
        Must(r.list->Close(), "Close");
        return r;
    };
    const Recorded second = record(kDrawn, kRead), first = record(kRead, kDrawn), never = record(kRead, D3D12_RESOURCE_STATE_COPY_DEST);
    split->Drew(0);
    CHECK(!present());
    ID3D12CommandList* const drawn[1] = {first.list.Get()};
    split->Submitted(gpu.queue.Get(), 1, drawn);
    std::optional<Pictures12> frame = present();
    CHECK(frame && frame->eyesState == kDrawn);
    ID3D12CommandList* const both[2] = {first.list.Get(), second.list.Get()};
    split->Submitted(gpu.queue.Get(), 2, both);
    frame = present();
    CHECK(frame && frame->eyesState == kRead);
}

// An engine with one queue that copies its scene into the back buffer and draws its HUD over that.
// A game whose back buffers come in no turn that can be told gets no 3D, and the player is told why once it has
// lasted. It is back as soon as they can be told, however long that took.
void TestNeverForetold() {
    std::printf("-- a Direct3D 12 back buffer that is never the one foretold\n");
    if (uht::test::NoGpu12()) return;
    Game12 g("Enabled=true\nOutput=half-side-by-side\n");
    Gpu12& gpu = g.gpu12;
    const auto patience = std::chrono::milliseconds(300);
    const auto split = std::make_unique<SplitD3D12>(g.presenter12, patience);
    const auto eyes = gpu.Texture(Game12::Eyes(false), D3D12_RESOURCE_STATE_RENDER_TARGET), other = gpu.Texture(g.blank);
    const auto present = [&](ID3D12Resource* next) {
        const std::optional<Pictures12> frame = split->Presenting(gpu.device.Get(), gpu.queue.Get(), g.back.Get());
        CHECK(!frame && g.presenter12.Present(gpu.device.Get(), gpu.queue.Get(), g.back.Get(), {}, frame));
        split->Presented(next, gpu.queue.Get());
        return split->Ready();
    };
    split->Watch(eyes.Get());
    for (int n = 0; n < 2; ++n) present(g.back.Get());
    CHECK(split->Ready());
    // For longer than the patience, and in fewer than 60 frames; and in more frames, and not for as long.
    for (int n = 0; n < 40; ++n) present(other.Get());
    std::this_thread::sleep_for(patience);
    for (int n = 0; n < 15; ++n) present(other.Get());
    for (int n = 0; n < 2; ++n) present(g.back.Get());
    CHECK(present(g.back.Get()) && !split->Lost());
    for (int time = 0; time < 2; ++time) {
        const auto from = std::chrono::steady_clock::now();
        for (int n = 0; n < 61; ++n) present(other.Get());
        // On a busy machine the frames themselves can take longer than the patience.
        const bool lost = split->Lost() != nullptr;
        CHECK(!lost || std::chrono::steady_clock::now() - from >= patience);
        std::this_thread::sleep_for(patience);
        for (int n = 0; n < 2; ++n) present(other.Get());
        CHECK(!split->Ready() && split->Lost() && std::string(split->Lost()).find("which back buffer the game shows next") != std::string::npos);
        for (int n = 0; n < 2; ++n) present(g.back.Get());
        CHECK(present(g.back.Get()) && !split->Lost());
    }
    // A picture made anew has nothing said of it yet.
    for (int n = 0; n < 61; ++n) present(other.Get());
    std::this_thread::sleep_for(patience);
    for (int n = 0; n < 2; ++n) present(other.Get());
    CHECK(split->Lost());
    split->Watch(eyes.Get());
    present(g.back.Get());
    CHECK(!split->Lost());
    CHECK(gpu.Complaints() == 0);
}

void TestCopiedUnder() {
    std::printf("-- a back buffer copied into and drawn over on one queue\n");
    if (uht::test::NoGpu12()) return;
    Game12 g("Enabled=true\nOutput=half-side-by-side\n");
    Gpu12& gpu = g.gpu12;
    const auto split = std::make_unique<SplitD3D12>(g.presenter12);
    const auto eyes = gpu.Texture(Game12::Eyes(false), D3D12_RESOURCE_STATE_RENDER_TARGET);
    ComPtr<ID3D12Resource> scene = gpu.Texture(g.blank);
    std::vector<ComPtr<ID3D12Resource>> before;
    split->Watch(eyes.Get());
    int shown = 0;
    // Whole, from a picture that is another each time once it is known what is done with it; whole in a way that
    // names no picture; and into a corner alone, in every other frame.
    enum { kWhole, kRegion, kCorner };
    for (const int way : {kWhole, kRegion, kCorner}) {
        for (int n = 0; n < 12; ++n) {
            if (way == kWhole && n > 6) before.push_back(scene), scene = gpu.Texture(g.blank);
            const bool drawn = split->Ready();
            if (drawn) {
                gpu.Paint(eyes.Get(), Game12::Eyes(false), D3D12_RESOURCE_STATE_RENDER_TARGET);
                split->Submitted(gpu.queue.Get(), 1, &gpu.last);
                split->Drew(g.presenter->Begin(1.0)->slot);
            }
            gpu.Run([&](ID3D12GraphicsCommandList* list) {
                Gpu12::Move(list, scene.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
                Gpu12::Move(list, scene.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
                D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
                if (way != kCorner || n % 2) {
                    Gpu12::Move(list, g.back.Get(), state, D3D12_RESOURCE_STATE_COPY_DEST);
                    state = D3D12_RESOURCE_STATE_COPY_DEST;
                    const D3D12_TEXTURE_COPY_LOCATION from{scene.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}},
                        to{g.back.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
                    const D3D12_BOX corner{0, 0, 0, 4, 4, 1};
                    if (way == kWhole) list->CopyResource(g.back.Get(), scene.Get());
                    else list->CopyTextureRegion(&to, 0, 0, 0, &from, way == kCorner ? &corner : nullptr);
                }
                Gpu12::Move(list, g.back.Get(), state, D3D12_RESOURCE_STATE_RENDER_TARGET);
                Gpu12::Move(list, g.back.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
            });
            split->Submitted(gpu.queue.Get(), 1, &gpu.last);
            const std::optional<Pictures12> frame = split->Presenting(gpu.device.Get(), gpu.queue.Get(), g.back.Get());
            CHECK(!frame || !frame->hud);
            CHECK(frame.has_value() == drawn);
            shown += frame.has_value();
            CHECK(g.presenter12.Present(gpu.device.Get(), gpu.queue.Get(), g.back.Get(), {}, frame));
            if (frame) {
                const Image i = gpu.Read(g.back.Get());
                CHECK(Same(i.At(20, 20), kRed) && Same(i.At(60, 20), kBlue) && Same(i.At(1, 2), kGrey));
            }
            split->Presented(g.back.Get(), gpu.queue.Get());
        }
        CHECK(split->Ready());
        CHECK(gpu.Read(scene.Get()).px == g.blank.px);
    }
    CHECK(shown >= 32);
    CHECK(gpu.Complaints() == 0 && g.presenter->Failure().empty());
}

// Frame generation gives the engine three pictures of its own for back buffers, and copies each over the real
// one on a queue of its own. RoboCop: Rogue City does so with it switched off, and never names the state of the eyes.
void TestCopiedOver(bool named) {
    std::printf("-- a back buffer that is only ever copied into, on a second queue%s\n", named ? "" : ", from eyes that are never named");
    constexpr D3D12_RESOURCE_STATES kCommon = D3D12_RESOURCE_STATE_COMMON, kDrawn = D3D12_RESOURCE_STATE_RENDER_TARGET, kFilled = D3D12_RESOURCE_STATE_COPY_DEST;
    if (uht::test::NoGpu12()) return;
    Game12 g("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    Gpu12& gpu = g.gpu12;
    ComPtr<ID3D12CommandQueue> shows;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    Must(gpu.device->CreateCommandQueue(&desc, IID_PPV_ARGS(&shows)), "CreateCommandQueue");
    // TestNeverForetold covers elapsed time. A fast GPU can draw all the frames here in under 200 ms.
    const auto split = std::make_unique<SplitD3D12>(g.presenter12, std::chrono::milliseconds::zero());
    const auto eyes = gpu.Texture(Game12::Eyes(false), kDrawn);
    const ComPtr<ID3D12Resource> back[2] = {gpu.Texture(g.blank), gpu.Texture(g.blank)};
    std::vector<ComPtr<ID3D12Resource>> own, between;  // in the order they are shown, and those of them the engine never draws into
    const auto make = [&] {
        own.clear();
        for (int n = 0; n < 3; ++n) own.push_back(gpu.Texture(Image(kW, kH, kGreen)));
    };
    make();
    bool says = true;     // the engine names its picture as it makes it a render target
    bool follows = true;  // the copy is one that can be followed
    bool drawsOver = false;  // the queue that copies draws over the copy as well
    bool paints = true;
    bool wipes = false;  // the engine copies an empty picture over its own before it draws its HUD
    const auto empty = gpu.Texture(g.blank);
    std::size_t frame = 0;
    const auto run = [&](ID3D12CommandQueue* on, const auto& record) {
        ComPtr<ID3D12CommandQueue> other = on;
        gpu.queue.Swap(other);
        gpu.Run(record);
        gpu.queue.Swap(other);
        split->Submitted(on, 1, &gpu.last);
    };
    const ComPtr<ID3D12CommandQueue> draws = gpu.queue;
    const auto drawnHud = [&] {
        ID3D12Resource* const picture = own[frame % own.size()].Get();
        const bool drawn = std::ranges::find(between, own[frame % own.size()]) == between.end();
        if (wipes)
            run(draws.Get(), [&](ID3D12GraphicsCommandList* list) {
                Gpu12::Move(list, picture, kCommon, kFilled);
                list->CopyResource(picture, empty.Get());
                Gpu12::Move(list, picture, kFilled, kCommon);
            });
        if (says && drawn)
            run(draws.Get(), [&](ID3D12GraphicsCommandList* list) {
                Gpu12::Move(list, picture, kCommon, kDrawn);
                Gpu12::Move(list, picture, kDrawn, kCommon);
            });
        if (paints && drawn) gpu.Paint(picture, Over(gpu.Read(picture), Game12::Hud()), kCommon, false);
        run(shows.Get(), [&](ID3D12GraphicsCommandList* list) {
            ID3D12Resource* const to = back[frame % 2].Get();
            Gpu12::Move(list, to, kCommon, kFilled);
            if (follows) list->CopyResource(to, picture);
            Gpu12::Move(list, to, kFilled, drawsOver ? kDrawn : kCommon);
            if (drawsOver) Gpu12::Move(list, to, kDrawn, kCommon);
        });
    };
    ComPtr<ID3D12DescriptorHeap> heap;
    const D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    Must(gpu.device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
    const D3D12_CPU_DESCRIPTOR_HANDLE view = heap->GetCPUDescriptorHandleForHeapStart();
    gpu.device->CreateRenderTargetView(eyes.Get(), nullptr, view);
    const auto scene = [&] {
        run(draws.Get(), [&](ID3D12GraphicsCommandList* list) { DrawEyes(list, view); });
        if (named)
            run(draws.Get(), [&](ID3D12GraphicsCommandList* list) {
                Gpu12::Move(list, eyes.Get(), kDrawn, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                Gpu12::Move(list, eyes.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kDrawn);
            });
        split->Drew(g.presenter->Begin(1.0)->slot);
    };
    const auto present = [&] {
        const std::optional<Pictures12> taken = split->Presenting(gpu.device.Get(), shows.Get(), back[frame % 2].Get());
        CHECK(g.presenter12.Present(gpu.device.Get(), shows.Get(), back[frame % 2].Get(), {}, taken));
        split->Presented(back[++frame % 2].Get(), shows.Get());
        return taken.has_value();
    };
    const auto shown = [&] { return gpu.Read(back[(frame - 1) % 2].Get()); };

    split->Watch(eyes.Get());
    // Each is known once it has been shown, their turn once the first of them is back again after that, and it
    // is trusted when it came right three times.
    const auto starts = [&](int frames) {
        for (int n = 0; n < frames; ++n) {
            drawnHud();
            CHECK(!present());
            CHECK(split->Ready() == (n + 1 == frames));
        }
    };
    starts(11);
    // Whether the engine names its eyes is not yet known.
    for (int n = 0; n < (named ? 0 : 3); ++n) {
        scene();
        drawnHud();
        CHECK(!present() && split->Ready());
    }
    for (int n = 0; n < 7; ++n) {
        scene();
        drawnHud();
        CHECK(present() && split->Ready());
        Look(shown());
        const Image under = gpu.Read(own[frame % own.size()].Get());
        CHECK(Same(under.At(20, 30), kRed) && Same(under.At(20, 4), kGrey) && under.At(20, 30).a == 0 && under.At(20, kH - 2).a == 0);
    }

    // The queue that shows falls behind, and the engine draws its next scene meanwhile.
    ComPtr<ID3D12Fence> late;
    Must(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&late)), "CreateFence");
    scene();
    drawnHud();
    Must(shows->Wait(late.Get(), 1), "Wait");
    CHECK(present());
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> next;
    Must(gpu.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
    Must(gpu.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&next)), "CreateCommandList");
    const float kLater[4] = {kGreen.r / 255.f, kGreen.g / 255.f, kGreen.b / 255.f, 1};
    next->ClearRenderTargetView(view, kLater, 0, nullptr);
    Must(next->Close(), "Close");
    ID3D12CommandList* const lists[1] = {next.Get()};
    draws->ExecuteCommandLists(1, lists);
    Must(late->Signal(1), "Signal");
    run(shows.Get(), [](ID3D12GraphicsCommandList*) {});
    Look(shown());
    CHECK(Same(gpu.Read(eyes.Get(), kDrawn).At(20, 30), kGreen));

    // New ones, as after a resize, with another program's overlay over what is copied: what was not cleared is not
    // taken for a HUD, and none is written to. A scene that so goes by is not left in the eyes.
    make();
    frame = frame % 2;
    drawsOver = true;
    for (int n = 0; n < 10; ++n) {
        scene();
        drawnHud();
        CHECK(!present());
        CHECK(split->Ready() == (n == 9));
        CHECK(Same(gpu.Read(eyes.Get(), kDrawn).At(20, 30), {0, 1, 0}, 0));
    }
    drawsOver = false;
    scene();
    drawnHud();
    CHECK(present());
    Look(shown());

    // Whatever the HUD was going to be drawn over is gone from the first such frame on.
    wipes = true;
    for (int n = 0; n < 5; ++n) {
        scene();
        drawnHud();
        CHECK(present());
        if (n > 0) Look(shown());
        CHECK(Same(shown().At(20, 20), kRed) && Same(shown().At(60, 20), kBlue));
    }
    wipes = false;
    CHECK(gpu.Complaints() == 0 && g.presenter->Failure().empty());
    if (!named) return;

    // Switched on, pictures made up in between are shown as well: one after each of the engine's from as many of
    // them or fewer, or four in a row. Whatever turn they come in, the engine is told to draw its frames whole,
    // and nothing is written to them.
    const std::vector<ComPtr<ID3D12Resource>> three = own;
    struct { std::size_t of, after; } const generations[] = {{2, 1}, {3, 1}, {4, 4}};
    for (const auto& [of, after] : generations) {
        between.clear();
        while (between.size() < of) between.push_back(gpu.Texture(Image(kW, kH, kGreen)));
        own.clear();
        for (std::size_t n = 0, made = 0; n < 12; ++n) {
            for (std::size_t m = 0; m < after; ++m) own.push_back(between[made++ % of]);
            own.push_back(three[n % 3]);
        }
        frame = frame % 2;
        for (int n = 0; n < 30; ++n) {
            drawnHud();
            const bool taken = present();
            CHECK(n == 0 || (!taken && !split->Ready()));
        }
        for (const ComPtr<ID3D12Resource>& r : between) CHECK(gpu.Read(r.Get()).px == Image(kW, kH, kGreen).px);
        // Off again.
        between.clear();
        own = three;
        frame = frame % 2;
        for (int n = 0; n < 12; ++n) drawnHud(), present();
        CHECK(split->Ready());
        scene();
        drawnHud();
        CHECK(present());
        Look(shown());
    }

    // Nothing of the engine's is held on to once 3D is off.
    split->Unwatch();
    for (int n = 0; n < 5; ++n) drawnHud(), present();
    CHECK(!split->Watches());
    g.presenter12.Release();
    own.clear();
    for (const ComPtr<ID3D12Resource>& r : three) {
        r.Get()->AddRef();
        CHECK(r.Get()->Release() == 1);
    }
    own = three;
    CHECK(gpu.Complaints() == 0 && g.presenter->Failure().empty());

    // What is not followed to the screen gives a reason, not a wrong picture.
    const auto reason = [&]() -> std::string {
        split->Watch(eyes.Get());
        // Hooked in the first Present, and the first frame seen whole is the second.
        if (split->Presenting(gpu.device.Get(), shows.Get(), back[frame % 2].Get())) return "a frame at once";
        split->Presented(back[++frame % 2].Get(), shows.Get());
        for (int n = 0; n < 2000; ++n) {
            if (drawsOver) scene();
            drawnHud();
            if (split->Presenting(gpu.device.Get(), shows.Get(), back[frame % 2].Get())) return "a frame";
            split->Presented(back[++frame % 2].Get(), shows.Get());
            if (split->Ready()) return "ready";
            if (const char* const why = split->Lost()) return why;
        }
        return "nothing";
    };
    paints = false;
    between = {three[1]};
    CHECK(reason() == "3D on Direct3D 12: the game shows pictures it did not draw, as with frame generation on; turn that off in the game's settings");
    // Turned off, it is all as it was.
    between.clear();
    for (int n = 0; n < 12; ++n) drawnHud(), present();
    CHECK(split->Ready() && !split->Lost());
    says = false;
    CHECK(reason() == "3D on Direct3D 12: the queue the game draws its picture on is not known");
    follows = false;
    CHECK(reason() == "3D on Direct3D 12: the game's picture is copied to the screen in a way that is not followed");
    drawsOver = true;
    CHECK(reason() == "3D on Direct3D 12: the game's picture is drawn to the screen on another queue than its scene");
}

// The thread that draws may be frames ahead of the one that presents.
void TestDrawnInTurn() {
    std::printf("-- Direct3D 12 frames, each drawn and then presented\n");
    if (uht::test::NoGpu12()) return;
    Game12 g("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    // A quarter in alpha is half the picture to a HUD whose cover is squared, which the last frame's is.
    const auto hud = g.gpu12.Texture(Image(kW, kH, {40, 40, 40, 64}));
    const auto red = g.gpu12.Texture(Image(kW * 2, kH, kRed)), grey = g.gpu12.Texture(Image(kW * 2, kH, kGrey));
    const auto draw = [&](ID3D12Resource* eyes, ID3D12Resource* over) {
        Pictures12 p;
        p.eyes = eyes;
        p.hud = over;
        g.presenter->HudWrites({false, over != nullptr});
        p.slot = g.presenter->Begin(1.0)->slot;
        g.presenter12.Drew(p);
    };
    const auto shows = [&](const Px& c) {
        g.gpu12.Paint(g.back.Get(), Same(c, kGreen) ? Image(kW, kH, kGreen) : g.blank);
        CHECK(g.Show12());
        CHECK(Same(g.gpu12.Read(g.back.Get()).At(20, 20), c, 2));
    };
    std::thread([&] { draw(red.Get(), nullptr); }).join();
    shows(kRed);
    // One with no depth is shown as the game drew it.
    draw(nullptr, nullptr);
    shows(kGreen);
    draw(grey.Get(), hud.Get());
    shows({40 + kGrey.r / 2, 40 + kGrey.g / 2, 40 + kGrey.b / 2});
    // Frames that are never presented do not hold up those that are: the newest is shown, and once.
    for (int n = 0; n < 2; ++n) draw(grey.Get(), nullptr);
    draw(red.Get(), nullptr);
    shows(kRed);
    shows(kGreen);
    CHECK(g.gpu12.Complaints() == 0 && g.presenter->Failure().empty());
}

// A swap chain cannot be resized while anything holds one of its buffers.
void TestResized12() {
    std::printf("-- a Direct3D 12 swap chain resized under 3D\n");
    if (uht::test::NoGpu12()) return;
    Game12 g("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    Gpu12& gpu = g.gpu12;
    const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, kW, kH, nullptr, nullptr, nullptr, nullptr);
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = kW;
    desc.Height = kH;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> made;
    ComPtr<IDXGISwapChain3> swap;
    Must(gpu.factory->CreateSwapChainForHwnd(gpu.queue.Get(), window, &desc, nullptr, nullptr, &made), "CreateSwapChainForHwnd");
    Must(made.As(&swap), "IDXGISwapChain3");
    for (const int scale : {1, 2, 1}) {
        const int w = kW * scale, h = kH * scale;
        // The game's own part of it: the GPU done with the old buffers.
        gpu.Run([](ID3D12GraphicsCommandList*) {});
        CHECK(SUCCEEDED(swap->ResizeBuffers(2, static_cast<UINT>(w), static_cast<UINT>(h), DXGI_FORMAT_UNKNOWN, 0)));
        Image both(w * 2, h, kRed);
        both.Fill(w, 0, w * 2, h, kBlue);
        const auto eyes = gpu.Texture(both);
        for (int n = 0; n < 8; ++n) {
            ComPtr<ID3D12Resource> back;
            Must(swap->GetBuffer(swap->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&back)), "GetBuffer");
            gpu.Paint(back.Get(), Image(w, h, {0, 0, 0, 0}));
            Pictures12 p;
            p.eyes = eyes.Get();
            p.slot = g.presenter->Begin(1.0)->slot;
            g.presenter12.Drew(p);
            CHECK(g.presenter12.Present(gpu.device.Get(), gpu.queue.Get(), back.Get(), {}));
            const Image i = gpu.Read(back.Get());
            CHECK(i.w == w && Same(i.At(w / 4, h / 2), kRed) && Same(i.At(w * 3 / 4, h / 2), kBlue));
            back.Reset();
            Must(swap->Present(0, 0), "Present");
        }
    }
    CHECK(gpu.Complaints() == 0 && g.presenter->Failure().empty());
    // The last Present done with, as a game waits for before it ends.
    gpu.Run([](ID3D12GraphicsCommandList*) {});
    swap.Reset();
    made.Reset();
    DestroyWindow(window);
}

// HeadStart opens the headset's picture on a Direct3D 11 device of its own, whatever the game draws with.
void TestShared12() {
    std::printf("-- a Direct3D 12 game's picture shared with HeadStart\n");
    if (uht::test::NoGpu12()) return;
    Game12 g("Headset=true\nDepth=2.5\n");
    const auto eyes = g.gpu12.Texture(Game12::Eyes(false));
    Pictures12 p;
    p.eyes = eyes.Get();
    p.slot = g.presenter->Begin(1.0)->slot;
    g.presenter12.Drew(p);
    CHECK(g.Show12());
    CHECK(Same(g.gpu12.Read(g.back.Get()).At(60, 20), kRed));
    const std::wstring name = L"Local\\HeadStart.Stereo." + std::to_wstring(GetCurrentProcessId());
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
    const auto* shared = static_cast<const SharedPicture*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(SharedPicture)));
    CHECK(shared->width == kW * 2 && shared->height == kH && shared->handle != 0);
    ComPtr<ID3D11Texture2D> picture;
    Must(g.gpu.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(shared->handle)), IID_PPV_ARGS(&picture)), "OpenSharedResource");
    const Image both = g.gpu.Read(picture.Get());
    CHECK(both.w == kW * 2 && Same(both.At(40, 20), kRed) && Same(both.At(kW + 40, 20), kBlue));
    CHECK(g.gpu12.Complaints() == 0);

    // Something went wrong for good: HeadStart is told there is no picture, and the game's own is left alone.
    g.presenter->Fail("3D: a test of the end");
    g.gpu12.Paint(g.back.Get(), Image(kW, kH, kGreen));
    CHECK(!g.Show12());
    CHECK(shared->handle == 0 && !g.presenter->Wanted());
    CHECK(Same(g.gpu12.Read(g.back.Get()).At(20, 20), kGreen));
    UnmapViewOfFile(shared);
    CloseHandle(mapping);
}

void TestScreens() {
    std::printf("-- which screen the full width picture goes on\n");
    const Screen tv{{0, 0, 3840, 2160}, true}, glasses{{3840, 0, 7680, 1080}, false}, wide{{0, 0, 5120, 1440}, true};
    constexpr double aspect = 32.0 / 9;
    CHECK(ScreenFor({tv, glasses}, aspect).area.left == 3840);
    CHECK(ScreenFor({glasses, tv}, aspect).area.left == 3840);
    CHECK(ScreenFor({wide, {{5120, 0, 8960, 1080}, false}}, aspect).area.right == 5120);
    CHECK(ScreenFor({tv, {{3840, 0, 5760, 1080}, false}}, aspect).area.right == 3840);
    const RECT whole = Fitted(wide.area, aspect), bars = Fitted(tv.area, aspect), tall = Fitted({100, 50, 3940, 1130}, 1);
    CHECK(whole.left == 0 && whole.right == 5120 && whole.top == 0 && whole.bottom == 1440);
    CHECK(bars.left == 0 && bars.right == 3840 && bars.top == 540 && bars.bottom == 1620);
    CHECK(tall.left == 1480 && tall.right == 2560 && tall.top == 50 && tall.bottom == 1130);
}

void TestSettings() {
    std::printf("-- stereo.settings\n");
    CHECK(Parse("") == Settings{} && !Parse("").On());
    CHECK(Parse("Headset=true\n").On() && !Parse("Headset=true\n").enabled && Parse("Enabled=true\n").On() && !Parse("Enabled=true\n").headset);
    const Settings s = Parse("; 3D\r\n[Stereo]\r\nEnabled=true\r\nOutput=top-bottom\r\nDepth=3.5\r\nPopOut=0.5\r\nHudDepth=-1\r\nSwapEyes=true\r\n");
    CHECK(s.enabled && s.output == Output::TopBottom && Near(s.depth, 3.5) && Near(s.popOut, 0.5) && Near(s.hudDepth, -1) && s.swapEyes);
    for (const Output o : {Output::HalfSideBySide, Output::FullSideBySide, Output::TopBottom, Output::RowInterleaved, Output::RedCyan})
        CHECK(OutputNamed(OutputName(o)) == o);
    for (const char* bad : {"Enabled=yes", "Output=3dtv", "Output=headset", "Headset=1", "Depth=0", "Depth=nan", "Depth=2x", "PopOut=9", "Colour=red", "Enabled"})
        CHECK(Throws([&] { Parse(bad); }));

    const std::filesystem::path dir = std::filesystem::temp_directory_path() / (L"uht-stereo-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(dir);
    const std::filesystem::path file = dir / L"stereo.settings";
    const auto write = [&](const char* text) { std::ofstream(file, std::ios::binary | std::ios::trunc) << text; };
    SettingsWatch watch(file.wstring());
    CHECK(!watch.Now().enabled);
    write("Enabled=true\n");
    Sleep(300);
    CHECK(watch.Now().enabled);
    // A broken file leaves what was read before it.
    write("Enabled=perhaps\n");
    Sleep(300);
    CHECK(watch.Now().enabled);
    std::filesystem::remove(file);
    Sleep(300);
    CHECK(!watch.Now().enabled);
    std::filesystem::remove(dir);

    uht::paths::Place place;
    place.known = {L"C:\\Users\\a\\AppData\\Roaming", L"C:\\Users\\a\\AppData\\Local"};
    CHECK(SettingsFile(place) == L"C:\\Users\\a\\AppData\\Roaming\\com.cameraunlock.desktop\\games\\stereo.settings");
    place.dataDir = true;
    place.folder = L"D:\\rig";
    CHECK(SettingsFile(place) == L"D:\\rig\\stereo.settings");
}

}  // namespace

int main() {
    using uht::test::Run;
    // A test that brings the process down leaves its name behind.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (MH_Initialize() != MH_OK) return 1;
    Run("TestMath", TestMath);
    Run("TestPackings", TestPackings);
    Run("TestRedCyan", TestRedCyan);
    Run("TestSceneShift", TestSceneShift);
    Run("TestHud", TestHud);
    Run("TestCrosshairDepth", TestCrosshairDepth);
    Run("TestPointer", TestPointer);
    Run("TestPointerImage", TestPointerImage);
    Run("TestMultisampledSource", TestMultisampledSource);
    Run("TestWindow", TestWindow);
    Run("TestWindowShows", TestWindowShows);
    Run("TestMark", TestMark);
    Run("TestTargets", TestTargets);
    Run("TestStateKept", TestStateKept);
    Run("TestPackedPoints", TestPackedPoints);
    Run("TestPresenter", TestPresenter);
    Run("TestShared", TestShared);
    Run("TestSplit", TestSplit);
    Run("TestSplitBehind", TestSplitBehind);
    Run("TestSplitRead", TestSplitRead);
    Run("TestSplitForms", TestSplitForms);
    Run("TestTookAll", TestTookAll);
    Run("TestDirect3D12", TestDirect3D12);
    Run("TestCoarseHud", TestCoarseHud);
    Run("TestSplit12", TestSplit12);
    Run("TestSplitAlso12", TestSplitAlso12);
    Run("TestListOrder", TestListOrder);
    Run("TestCopiedOver", [] { TestCopiedOver(true); });
    Run("TestCopiedOver, never named", [] { TestCopiedOver(false); });
    Run("TestCopiedUnder", TestCopiedUnder);
    Run("TestStoodStill", TestStoodStill);
    Run("TestNeverForetold", TestNeverForetold);
    Run("TestDrawnInTurn", TestDrawnInTurn);
    Run("TestResized12", TestResized12);
    Run("TestShared12", TestShared12);
    Run("TestScreens", TestScreens);
    Run("TestSettings", TestSettings);
    return uht::test::Tally();
}
