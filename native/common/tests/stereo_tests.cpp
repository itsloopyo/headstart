// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The 3D compositor, drawn on Windows' software renderer (WARP) and read back pixel by pixel, and
// the maths and the settings file under it.

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.h"
#include "stereo/stereo_d3d11.h"
#include "stereo/stereo_math.h"
#include "stereo/stereo_packing.h"
#include "stereo/stereo_pointer.h"
#include "stereo/stereo_settings.h"

using namespace uht::stereo;
using Microsoft::WRL::ComPtr;
using uht::test::Near;
using uht::test::Throws;

namespace {

struct Px {
    int r = 0, g = 0, b = 0, a = 255;
};
bool Same(Px a, Px b, int slack = 1) {
    return std::abs(a.r - b.r) <= slack && std::abs(a.g - b.g) <= slack && std::abs(a.b - b.b) <= slack;
}

struct Image {
    int w, h;
    std::vector<std::array<std::uint8_t, 4>> px;
    Image(int width, int height, Px fill = {}) : w(width), h(height), px(static_cast<std::size_t>(width * height), Bytes(fill)) {}
    static std::array<std::uint8_t, 4> Bytes(Px p) {
        return {static_cast<std::uint8_t>(p.r), static_cast<std::uint8_t>(p.g), static_cast<std::uint8_t>(p.b), static_cast<std::uint8_t>(p.a)};
    }
    void Set(int x, int y, Px p) { px[static_cast<std::size_t>(y * w + x)] = Bytes(p); }
    void Fill(int x0, int y0, int x1, int y1, Px p) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) Set(x, y, p);
    }
    Px At(int x, int y) const {
        const auto& p = px[static_cast<std::size_t>(y * w + x)];
        return {p[0], p[1], p[2], p[3]};
    }
};

struct Gpu {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    Gpu() {
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context)))
            throw std::runtime_error("no WARP device");
    }
    ComPtr<ID3D11Texture2D> Texture(const Image& i, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM, UINT samples = 1) {
        CD3D11_TEXTURE2D_DESC desc(format, static_cast<UINT>(i.w), static_cast<UINT>(i.h), 1, 1, D3D11_BIND_RENDER_TARGET);
        desc.SampleDesc.Count = samples;
        ComPtr<ID3D11Texture2D> t;
        const D3D11_SUBRESOURCE_DATA data{i.px.data(), static_cast<UINT>(i.w) * 4, 0};
        if (FAILED(device->CreateTexture2D(&desc, samples == 1 ? &data : nullptr, &t))) throw std::runtime_error("CreateTexture2D");
        return t;
    }
    Image Read(ID3D11Texture2D* t) {
        D3D11_TEXTURE2D_DESC desc;
        t->GetDesc(&desc);
        ComPtr<ID3D11Texture2D> single = nullptr;
        if (desc.SampleDesc.Count > 1) {
            desc.SampleDesc.Count = 1;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &single))) throw std::runtime_error("CreateTexture2D (resolve)");
            context->ResolveSubresource(single.Get(), 0, t, 0, desc.Format);
            t = single.Get();
        }
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> copy;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &copy))) throw std::runtime_error("CreateTexture2D (staging)");
        context->CopyResource(copy.Get(), t);
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m))) throw std::runtime_error("Map");
        Image i(static_cast<int>(desc.Width), static_cast<int>(desc.Height));
        for (int y = 0; y < i.h; ++y)
            std::memcpy(&i.px[static_cast<std::size_t>(y * i.w)], static_cast<const char*>(m.pData) + y * m.RowPitch, static_cast<std::size_t>(i.w) * 4);
        context->Unmap(copy.Get(), 0);
        return i;
    }
};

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

// Windows' own arrow and text pointers: an alpha or colour one, and one that inverts what is under it.
void TestPointerImage() {
    std::printf("-- the mouse pointer's picture\n");
    for (const LPCWSTR name : {IDC_ARROW, IDC_IBEAM, IDC_HAND}) {
        const HCURSOR cursor = LoadCursorW(nullptr, name);
        const PointerImage i = ImageOf(cursor);
        CHECK(i.width >= 16 && i.height >= 16 && i.bgra.size() == static_cast<std::size_t>(i.width) * static_cast<std::size_t>(i.height));
        CHECK(i.hotX >= 0 && i.hotX < i.width && i.hotY >= 0 && i.hotY < i.height);
        const auto solid = std::count_if(i.bgra.begin(), i.bgra.end(), [](std::uint32_t p) { return p >> 24 == 255; });
        const auto clear = std::count(i.bgra.begin(), i.bgra.end(), 0u);
        CHECK(solid > 10 && clear > solid);
    }
    CHECK(Throws([] { ImageOf(nullptr); }));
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

void TestSettings() {
    std::printf("-- stereo.settings\n");
    CHECK(Parse("") == Settings{} && !Parse("").enabled);
    const Settings s = Parse("; 3D\r\n[Stereo]\r\nEnabled=true\r\nOutput=top-bottom\r\nDepth=3.5\r\nPopOut=0.5\r\nHudDepth=-1\r\nSwapEyes=true\r\n");
    CHECK(s.enabled && s.output == Output::TopBottom && Near(s.depth, 3.5) && Near(s.popOut, 0.5) && Near(s.hudDepth, -1) && s.swapEyes);
    for (const Output o : {Output::HalfSideBySide, Output::FullSideBySide, Output::TopBottom, Output::RowInterleaved, Output::RedCyan, Output::SteamVr})
        CHECK(OutputNamed(OutputName(o)) == o);
    for (const char* bad : {"Enabled=yes", "Output=3dtv", "Depth=0", "Depth=nan", "Depth=2x", "PopOut=9", "Colour=red", "Enabled"})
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
    Run("TestMath", TestMath);
    Run("TestPackings", TestPackings);
    Run("TestRedCyan", TestRedCyan);
    Run("TestSceneShift", TestSceneShift);
    Run("TestHud", TestHud);
    Run("TestCrosshairDepth", TestCrosshairDepth);
    Run("TestPointer", TestPointer);
    Run("TestPointerImage", TestPointerImage);
    Run("TestMark", TestMark);
    Run("TestTargets", TestTargets);
    Run("TestStateKept", TestStateKept);
    Run("TestPackedPoints", TestPackedPoints);
    Run("TestSettings", TestSettings);
    return uht::test::Tally();
}
