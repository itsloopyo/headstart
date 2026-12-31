// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// 3D on Direct3D 9: the compositor, held pixel by pixel to the one for Direct3D 11, and the presenter. stereo_tests has
// what the two share.

#include <Windows.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "check.h"
#include "borderless_window.h"
#include "d3d9_borderless.h"
#include "d3d9_gamma.h"
#include "d3d9_reset.h"
#include "gpu9.h"
#include "stereo/d3d9_bridge.h"
#include "stereo/d3d9_check.h"
#include "stereo/stereo_d3d11.h"
#include "stereo/stereo_d3d9.h"
#include "stereo/stereo_packing.h"
#include "stereo/stereo_presenter_d3d9.h"
#include "stereo/stereo_split_d3d9.h"
#include "stereo/stereo_turns_d3d9.h"
#include "stereo/view_quad_d3d9.h"
#include "vr/vr_publisher_d3d9.h"
#include "wine.h"

using namespace uht::stereo;
using uht::test::Gpu;
using uht::test::Gpu9;
using uht::test::Image;
using uht::test::LostDevice;
using uht::test::Px;
using uht::test::Same;
using uht::test::Throws;
using Microsoft::WRL::ComPtr;

namespace {

constexpr int kW = 80, kH = 40;

// Each pixel its own colour, as a picture put half a pixel off is right in the middle of a plain one.
Image Noise(unsigned seed, bool covers) {
    Image i(kW, kH);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const auto next = [&] { return static_cast<int>((seed = seed * 1103515245u + 12345u) >> 16 & 255); };
            const int a = covers ? next() : 255;
            i.Set(x, y, {next() * a / 255, next() * a / 255, next() * a / 255, a});
        }
    return i;
}

int Apart(const Image& a, const Image& b) {
    int worst = 0;
    for (std::size_t n = 0; n < a.px.size(); ++n)
        for (int c = 0; c < 3; ++c) worst = std::max(worst, std::abs(a.px[n][static_cast<std::size_t>(c)] - b.px[n][static_cast<std::size_t>(c)]));
    return worst;
}

void TestSamePictures() {
    std::printf("-- the pictures Direct3D 11 packs\n");
    Gpu gpu;
    Gpu9 gpu9;
    CompositorD3D11 c(gpu.device.Get(), gpu.context.Get());
    CompositorD3D9 c9(gpu9.device.Get());
    const Image left = Noise(1, false), right = Noise(2, false), hud = Noise(3, true), black(kW * 2, kH);
    c.Take(CompositorD3D11::Layer::Left, gpu.Texture(left).Get());
    c.Take(CompositorD3D11::Layer::Right, gpu.Texture(right).Get());
    c.Take(CompositorD3D11::Layer::Hud, gpu.Texture(hud).Get());
    c9.Take(CompositorD3D9::Layer::Left, gpu9.Surface(left, D3DFMT_X8R8G8B8).Get());
    c9.Take(CompositorD3D9::Layer::Right, gpu9.Surface(right, D3DFMT_X8R8G8B8).Get());
    c9.Take(CompositorD3D9::Layer::Hud, gpu9.Surface(hud).Get());
    const std::vector<std::uint32_t> pointer(16, 0x80408020u);
    c.SetPointer(pointer.data(), 4, 4);
    c9.SetPointer(pointer.data(), 4, 4);

    std::vector<ShaderConstants> all;
    for (const Packing packing : {Packing::Mono, Packing::HalfSideBySide, Packing::TopBottom, Packing::RowInterleaved, Packing::RedCyan, Packing::FullSideBySide})
        for (const int kind : {0, 1, 2, 3, 4}) {
            ShaderConstants k;
            k.packing = static_cast<int>(packing);
            k.size[0] = kW, k.size[1] = kH;
            if (kind > 0) {
                k.hud = 1;
                k.swapEyes = kind == 2;
                k.hudAlphaSquared = kind == 2;
                k.linearBlend = kind == 3;
                k.eyesUpsideDown = kind == 4;
                k.sceneShift[0] = -4.0f / kW, k.sceneShift[1] = 4.0f / kW;
                k.hudShift[0] = 2.0f / kW, k.hudShift[1] = -2.0f / kW;
                k.aimShift[0] = -3.0f / kW, k.aimShift[1] = 3.0f / kW;
            }
            if (kind > 1) {
                k.aim[0] = 0.5f, k.aim[1] = 0.5f;
                k.aimReach[0] = 4.0f / kH, k.aimReach[1] = 14.0f / kH;
                // Off the pixels' own lines, where rounding would say which side of its edges they are.
                k.mark[0] = 0.253f, k.mark[1] = 0.507f, k.markOpacity = 0.75f;
                k.pointer[0] = 20.0f / kW, k.pointer[1] = 10.0f / kH, k.pointer[2] = 4.0f / kW, k.pointer[3] = 4.0f / kH;
            }
            all.push_back(k);
        }
    for (const ShaderConstants& k : all) {
        const int width = k.packing == static_cast<int>(Packing::FullSideBySide) ? kW * 2 : kW;
        const auto to = gpu.Texture(Image(width, kH));
        const auto to9 = gpu9.Target(width, kH, D3DFMT_X8R8G8B8);
        c.Compose(k, to.Get());
        c9.Compose(k, to9.Get());
        const int apart = Apart(gpu.Read(to.Get()), gpu9.Read(to9.Get()));
        if (apart > 2) std::printf("   packing %d, swap %d, linear %d: %d apart\n", k.packing, k.swapEyes, k.linearBlend, apart);
        CHECK(apart <= 2);
    }
}

void TestMultisampled() {
    std::printf("-- layers taken from a multisampled screen\n");
    Gpu9 gpu;
    CompositorD3D9 c(gpu.device.Get());
    const auto screen = gpu.Target(kW, kH, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_4_SAMPLES);
    gpu.device->SetRenderTarget(0, screen.Get());
    gpu.device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 255, 0), 1, 0);
    c.Take(CompositorD3D9::Layer::Left, screen.Get());
    c.Take(CompositorD3D9::Layer::Right, gpu.Surface(Image(kW, kH, {0, 0, 200}), D3DFMT_X8R8G8B8).Get());
    ShaderConstants k;
    k.packing = static_cast<int>(Packing::HalfSideBySide);
    const auto to = gpu.Target(kW, kH, D3DFMT_X8R8G8B8);
    c.Compose(k, to.Get());
    const Image i = gpu.Read(to.Get());
    CHECK(Same(i.At(20, 20), {0, 255, 0}) && Same(i.At(60, 20), {0, 0, 200}));
}

// The game's next draw finds all that it had set.
void TestStateKept() {
    std::printf("-- the game's own state after a pass\n");
    Gpu9 gpu;
    IDirect3DDevice9* const d = gpu.device.Get();
    CompositorD3D9 c(d);
    const Image grey(kW, kH, {90, 90, 90});
    const auto theirs = gpu.Surface(Image(kW, kH, {200, 0, 0})), second = gpu.Target(kW, kH), to = gpu.Target(kW, kH, D3DFMT_X8R8G8B8);
    ComPtr<IDirect3DSurface9> depth;
    d->CreateDepthStencilSurface(kW, kH, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &depth, nullptr);
    ComPtr<IDirect3DTexture9> texture;
    d->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr);
    d->SetRenderTarget(0, theirs.Get());
    d->SetRenderTarget(1, second.Get());
    d->SetDepthStencilSurface(depth.Get());
    const D3DVIEWPORT9 viewport{3, 4, 50, 20, 0.25f, 0.75f};
    const RECT scissor{1, 2, 30, 31};
    d->SetViewport(&viewport);
    d->SetScissorRect(&scissor);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, TRUE);
    d->SetTexture(0, texture.Get());
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, TRUE);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    const float constant[4] = {1, 2, 3, 4};
    d->SetPixelShaderConstantF(2, constant, 1);

    c.Take(CompositorD3D9::Layer::Left, gpu.Surface(grey).Get());
    c.Take(CompositorD3D9::Layer::Right, gpu.Surface(grey).Get());
    ShaderConstants k;
    k.packing = static_cast<int>(Packing::HalfSideBySide);
    c.Compose(k, to.Get());
    // Whatever the game had scissored, blended or converted.
    CHECK(Same(gpu.Read(to.Get()).At(70, 35), {90, 90, 90}));

    ComPtr<IDirect3DSurface9> now;
    d->GetRenderTarget(0, &now);
    CHECK(now == theirs);
    d->GetRenderTarget(1, now.ReleaseAndGetAddressOf());
    CHECK(now == second);
    d->GetDepthStencilSurface(now.ReleaseAndGetAddressOf());
    CHECK(now == depth);
    D3DVIEWPORT9 v{};
    d->GetViewport(&v);
    CHECK(v.X == 3 && v.Y == 4 && v.Width == 50 && v.Height == 20 && v.MinZ == 0.25f && v.MaxZ == 0.75f);
    RECT r{};
    d->GetScissorRect(&r);
    CHECK(r.left == 1 && r.top == 2 && r.right == 30 && r.bottom == 31);
    const auto state = [&](D3DRENDERSTATETYPE which) { DWORD is = 0; d->GetRenderState(which, &is); return is; };
    CHECK(state(D3DRS_SCISSORTESTENABLE) && state(D3DRS_ALPHABLENDENABLE) && state(D3DRS_SRGBWRITEENABLE));
    ComPtr<IDirect3DBaseTexture9> bound;
    d->GetTexture(0, &bound);
    CHECK(bound.Get() == texture.Get());
    DWORD filter = 0, srgb = 0, fvf = 0;
    d->GetSamplerState(0, D3DSAMP_MAGFILTER, &filter);
    d->GetSamplerState(0, D3DSAMP_SRGBTEXTURE, &srgb);
    d->GetFVF(&fvf);
    CHECK(filter == D3DTEXF_POINT && srgb && fvf == (D3DFVF_XYZRHW | D3DFVF_DIFFUSE));
    float kept[4] = {};
    d->GetPixelShaderConstantF(2, kept, 1);
    CHECK(std::equal(kept, kept + 4, constant));
    ComPtr<IDirect3DPixelShader9> shader;
    d->GetPixelShader(&shader);
    CHECK(!shader);
}

// What the game draws next, with the states it set before the pass and takes to be set still.
void TestNextDraw() {
    std::printf("-- the game's first draw after a pass\n");
    Gpu9 gpu;
    IDirect3DDevice9* const d = gpu.device.Get();
    CompositorD3D9 c(d);
    const auto screen = gpu.Target(kW, kH, D3DFMT_X8R8G8B8);
    ComPtr<IDirect3DTexture9> texture;
    CHECK(SUCCEEDED(d->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr)));
    D3DLOCKED_RECT at{};
    texture->LockRect(0, &at, nullptr, 0);
    for (int y = 0; y < 4; ++y) std::fill_n(reinterpret_cast<std::uint32_t*>(static_cast<char*>(at.pBits) + y * at.Pitch), 4, 0xFF969696u);
    texture->UnlockRect(0);
    d->SetRenderTarget(0, screen.Get());
    d->SetRenderState(D3DRS_LIGHTING, FALSE);
    d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetTexture(0, texture.Get());
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    const auto draw = [&] {
        struct V { float x, y, z, w, u, v; };
        const V v[] = {{0, 0, 0, 1, 0, 0}, {kW, 0, 0, 1, 1, 0}, {0, kH, 0, 1, 0, 1}, {kW, kH, 0, 1, 1, 1}};
        d->BeginScene();
        CHECK(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V))));
        d->EndScene();
    };
    for (const DWORD read : {0, 1})
        for (const DWORD write : {0, 1}) {
            d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, read);
            d->SetRenderState(D3DRS_SRGBWRITEENABLE, write);
            draw();
            const Px before = gpu.Read(screen.Get()).At(20, 20);
            for (int again = 0; again < 3; ++again) {
                c.Take(CompositorD3D9::Layer::Left, screen.Get());
                c.Take(CompositorD3D9::Layer::Right, screen.Get());
                ShaderConstants k;
                k.packing = static_cast<int>(Packing::HalfSideBySide);
                c.Compose(k, screen.Get());
                draw();
                const Px after = gpu.Read(screen.Get()).At(20, 20);
                CHECK(Same(after, before));
            }
        }
}

// A device that is reset refuses it while anything of ours is left.
void TestReset() {
    std::printf("-- the game resets its device\n");
    Gpu9 gpu;
    for (int again = 0; again < 2; ++again) {
        {
            CompositorD3D9 c(gpu.device.Get());
            c.Take(CompositorD3D9::Layer::Left, gpu.Target(kW, kH).Get());
            const std::vector<std::uint32_t> pointer(16);
            c.SetPointer(pointer.data(), 4, 4);
            c.Compose({}, gpu.Target(kW, kH).Get());
        }
        CHECK(SUCCEEDED(gpu.device->Reset(&gpu.present)));
    }
}

const Px kRed{200, 30, 30}, kBlue{30, 30, 200}, kWhite{255, 255, 255}, kGreen{0, 200, 0};

using Step = PresenterD3D9::Step;

struct Game {
    Gpu9 gpu;
    std::filesystem::path dir = std::filesystem::temp_directory_path() / (L"uht-presenter9-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::path file = dir / L"stereo.settings";
    ComPtr<IDirect3DSurface9> screen;
    std::unique_ptr<PresenterD3D9> presenter;

    explicit Game(const char* settings, D3DFORMAT format = D3DFMT_A8R8G8B8) : gpu(format) {
        std::filesystem::create_directories(dir);
        gpu.device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &screen);
        Set(settings);
        presenter = std::make_unique<PresenterD3D9>(file.wstring(), HudLayer{}, [](IDXGISwapChain* s) { return s->Present(0, 0); }, D3D_DRIVER_TYPE_WARP);
        CHECK(!presenter->Begin(1.0));
        Show();
    }
    ~Game() {
        if (const std::string why = presenter->Failure(); !why.empty()) std::printf("   %s\n", why.c_str());
        presenter->LetGo();
        std::filesystem::remove(file);
        std::filesystem::remove(dir);
    }
    void Set(const char* settings) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << settings;
        Sleep(300);
    }
    bool Show(const uht::view::Mark& mark = {}) { return presenter->Present(gpu.device.Get(), mark); }
    void Fill(const RECT& r, Px p) { gpu.device->ColorFill(screen.Get(), &r, D3DCOLOR_ARGB(p.a, p.r, p.g, p.b)); }
    void Paint(Px p) { Fill({0, 0, kW, kH}, p); }
    // Red for the left eye, a white HUD line across the top, blue for the right, as the steps given.
    void Draw(std::initializer_list<Step> steps, int slot) {
        for (const Step step : steps) {
            if (step == Step::Hud) Fill({0, 0, kW, 4}, kWhite);
            else Paint(step == Step::Left ? kRed : kBlue);
            presenter->Took(step, slot);
        }
    }
    Image Screen() { return gpu.Read(screen.Get()); }
};

void TestPresenter() {
    std::printf("-- a frame from the game's steps to the screen\n");
    Game g("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    const auto deep = [&] {
        const Image i = g.Screen();
        return Same(i.At(20, 20), kRed) && Same(i.At(60, 20), kBlue) && Same(i.At(20, 1), kWhite) && Same(i.At(60, 1), kWhite);
    };
    const auto flat = [&](Px p) {
        const Image i = g.Screen();
        return Same(i.At(20, 20), p) && Same(i.At(60, 20), p);
    };
    const std::optional<Plan> plan = g.presenter->Begin(1.0);
    CHECK(plan && std::abs(plan->depth.horizon - 0.025) < 1e-6);
    // The game may have left a part of the picture to draw in, which is no part of what is taken or cleared.
    const D3DVIEWPORT9 part{10, 10, 20, 10, 0, 1};
    const RECT scissor{12, 12, 20, 18};
    g.gpu.device->SetViewport(&part);
    g.gpu.device->SetScissorRect(&scissor);
    g.gpu.device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    g.Draw({Step::Left}, plan->slot);
    Image i = g.Screen();
    CHECK(Same(i.At(0, 0), {0, 0, 0, 0}) && Same(i.At(kW - 1, kH - 1), {0, 0, 0, 0}) && i.At(40, 20).a == 0);
    D3DVIEWPORT9 view{};
    RECT cut{};
    g.gpu.device->GetViewport(&view);
    g.gpu.device->GetScissorRect(&cut);
    CHECK(view.X == 10 && view.Width == 20 && cut.left == 12 && cut.right == 20);
    g.Draw({Step::Hud, Step::Right}, plan->slot);
    CHECK(g.Show());
    CHECK(deep());

    // The HUD may come first, over nothing.
    for (int again = 0; again < 2; ++again) {
        g.Paint({0, 0, 0, 0});
        g.Draw({Step::Hud, Step::Left, Step::Right}, g.presenter->Begin(1.0)->slot);
        g.Show();
        CHECK(deep());
    }

    // A frame that is missing a step, or that mixes two frames', is the flat picture on the screen in both halves.
    for (const std::initializer_list<Step> steps : {std::initializer_list<Step>{Step::Left, Step::Right}, {Step::Hud, Step::Right}, {Step::Left, Step::Hud}}) {
        g.Draw(steps, g.presenter->Begin(1.0)->slot);
        g.Paint(kGreen);
        g.Show();
        CHECK(flat(kGreen));
    }
    const int one = g.presenter->Begin(1.0)->slot, two = g.presenter->Begin(1.0)->slot;
    g.Draw({Step::Left}, one);
    g.Draw({Step::Hud, Step::Right}, two);
    g.Paint(kWhite);
    g.Show();
    CHECK(flat(kWhite));

    // 3D off leaves the game's picture alone, and what the marker is drawn by.
    g.Set("Enabled=false\n");
    CHECK(!g.presenter->Begin(1.0));
    g.Paint(kRed);
    g.Fill({0, 0, kW / 2, kH}, kBlue);
    const Image own = g.Screen();
    CHECK(!g.Show({true, 0.5f, 0.5f, 1}));
    CHECK(g.Screen().px == own.px);
    CHECK(g.presenter->Failure().empty());
}

// The game's Reset fails while anything of ours is left in video memory, and the 3D comes back after it.
void TestPresenterReset() {
    std::printf("-- the game resets its device with 3D on\n");
    Game g("Enabled=true\nHeadset=true\nOutput=half-side-by-side\nDepth=2.5\n");
    for (int again = 0; again < 2; ++again) {
        g.Draw({Step::Left, Step::Hud, Step::Right}, g.presenter->Begin(1.0)->slot);
        CHECK(g.Show());
        g.Draw({Step::Left}, g.presenter->Begin(1.0)->slot);
        g.screen.Reset();
        CHECK(SUCCEEDED(g.gpu.device->Reset(&g.gpu.present)));
        g.gpu.device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &g.screen);
        CHECK(!g.presenter->Begin(1.0));
        g.Show();
    }
    CHECK(g.presenter->Failure().empty());
}

// A player switches away from a game in exclusive full screen and comes back.
void TestLostDevice() {
    std::printf("-- the game loses its device for a while\n");
    Game g("Enabled=true\nHeadset=true\nOutput=half-side-by-side\nDepth=2.5\n");
    IDirect3DDevice9* const device = g.gpu.device.Get();
    const auto draws = [&] {
        g.Draw({Step::Left, Step::Hud, Step::Right}, g.presenter->Begin(1.0)->slot);
        return g.Show();
    };
    CHECK(draws() && !d3d9::Lost(device));
    {
        const LostDevice lost(device);
        CHECK(d3d9::Lost(device));
        CHECK(!draws() && !draws());
    }
    CHECK(draws());
    // It can go in the middle of a frame: as a layer is taken, and as the finished picture is carried to the headset.
    for (const LostDevice::From from : {LostDevice::From::Copy, LostDevice::From::Read}) {
        {
            const LostDevice lost(device, from);
            CHECK(!d3d9::Lost(device) && !draws() && d3d9::Lost(device));
        }
        CHECK(draws() && g.presenter->Failure().empty());
    }
    CHECK(g.presenter->Failure().empty());
    // A game may draw with a thread that did not make the device.
    HRESULT elsewhere = E_FAIL;
    std::thread([&] { elsewhere = device->TestCooperativeLevel(); }).join();
    CHECK(elsewhere == D3D_OK);
}

void TestNoAlpha() {
    std::printf("-- a game whose picture has no alpha to speak of\n");
    for (const D3DFORMAT format : {D3DFMT_X8R8G8B8, D3DFMT_A2R10G10B10}) {
        Game g("Enabled=true\nOutput=half-side-by-side\n", format);
        g.Draw({Step::Left, Step::Hud, Step::Right}, g.presenter->Begin(1.0)->slot);
        CHECK(g.presenter->Failure().find("without an alpha") != std::string::npos);
        if (format != D3DFMT_X8R8G8B8) continue;
        g.Paint(kGreen);
        CHECK(!g.Show());
        CHECK(Same(g.Screen().At(20, 20), kGreen));
    }
}

// What HeadStart shows in a headset: the picture by its handle, both eyes at full width, a frame late.
void TestShared() {
    std::printf("-- the picture shared with HeadStart\n");
    Game g("Enabled=false\nHeadset=true\nDepth=2.5\n");
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, (L"Local\\HeadStart.Stereo." + std::to_wstring(GetCurrentProcessId())).c_str());
    CHECK(mapping == nullptr);
    g.Draw({Step::Left, Step::Hud, Step::Right}, g.presenter->Begin(1.0)->slot);
    CHECK(g.Show());
    // The game's own window has the left eye, right to its edges.
    const Image own = g.Screen();
    CHECK(Same(own.At(0, 20), kRed) && Same(own.At(kW - 1, 20), kRed) && Same(own.At(40, 1), kWhite));
    g.Paint(kGreen);
    CHECK(!g.Show());
    const HANDLE opened = OpenFileMappingW(FILE_MAP_READ, FALSE, (L"Local\\HeadStart.Stereo." + std::to_wstring(GetCurrentProcessId())).c_str());
    CHECK(opened != nullptr);
    const auto* shared = static_cast<const SharedPicture*>(MapViewOfFile(opened, FILE_MAP_READ, 0, 0, sizeof(SharedPicture)));
    CHECK(shared->version == 1 && shared->width == kW * 2 && shared->height == kH && shared->handle != 0);
    Gpu app;
    ComPtr<ID3D11Texture2D> picture;
    CHECK(SUCCEEDED(app.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(shared->handle)), IID_PPV_ARGS(&picture))));
    // The two devices are not in step: it is there soon after the call.
    const auto there = [&](Px left, Px right, Px top) {
        for (int tries = 0; tries < 100; ++tries, Sleep(10)) {
            const Image i = app.Read(picture.Get());
            if (i.w == kW * 2 && Same(i.At(40, 20), left) && Same(i.At(kW + 40, 20), right) && Same(i.At(40, 1), top)) return true;
        }
        return false;
    };
    // The app takes this one and no other.
    D3D11_TEXTURE2D_DESC desc;
    picture->GetDesc(&desc);
    CHECK(desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM);
    CHECK(there(kRed, kBlue, kWhite));
    g.Show();
    CHECK(there(kGreen, kGreen, kGreen));
    CHECK(g.presenter->Failure().empty());
    UnmapViewOfFile(shared);
    CloseHandle(opened);
}

void TestLayerBlend() {
    std::printf("-- how a HUD's layer is blended\n");
    const auto cover = [](DWORD source, DWORD target) {
        Blend9 b;
        b.v[Blend9::kOn] = TRUE, b.v[Blend9::kSource] = source, b.v[Blend9::kTarget] = target, b.v[Blend9::kWrite] = 7;
        const Blend9 l = b.ForLayer();
        // The colours are as they were.
        CHECK(l.v[Blend9::kSource] == source && l.v[Blend9::kTarget] == target && l.v[Blend9::kOn] && l.v[Blend9::kSeparate] && l.v[Blend9::kWrite] == 0xF);
        return std::pair{l.v[Blend9::kSourceAlpha], l.v[Blend9::kTargetAlpha]};
    };
    const std::pair<DWORD, DWORD> over{D3DBLEND_ONE, D3DBLEND_INVSRCALPHA}, nothing{D3DBLEND_ZERO, D3DBLEND_ONE};
    CHECK(cover(D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA) == over && cover(D3DBLEND_ONE, D3DBLEND_INVSRCALPHA) == over && cover(D3DBLEND_ZERO, D3DBLEND_INVSRCALPHA) == over);
    CHECK(cover(D3DBLEND_ONE, D3DBLEND_ONE) == nothing && cover(D3DBLEND_SRCALPHA, D3DBLEND_ONE) == nothing && cover(D3DBLEND_DESTCOLOR, D3DBLEND_ZERO) == nothing);
    // Without blending it is the alpha that is drawn, and a draw that writes no colours goes by itself.
    Blend9 opaque;
    opaque.v[Blend9::kWrite] = 7;
    CHECK(!opaque.ForLayer().v[Blend9::kOn] && opaque.ForLayer().v[Blend9::kWrite] == 0xF);
    Blend9 none;
    none.v[Blend9::kWrite] = 0;
    CHECK(none.ForLayer() == none);
}

// An engine that draws both eyes into a picture of ours and its HUD into its back buffer.
struct SplitGame {
    Gpu9 gpu;
    ComPtr<IDirect3DSurface9> screen, eyes;
    SplitD3D9 split;
    SplitGame() {
        gpu.device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &screen);
        eyes = gpu.Target(kW * 2, kH, D3DFMT_A8R8G8B8);
        // As a game leaves its device between two frames, with a blend that keeps out of the alpha.
        gpu.device->SetRenderTarget(0, screen.Get());
        gpu.device->SetRenderState(D3DRS_LIGHTING, FALSE);
        gpu.device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        gpu.device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        gpu.device->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
        gpu.device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
        gpu.device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ZERO);
        gpu.device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ONE);
    }
    void Quad(int x, int y, int w, int h, D3DCOLOR colour, bool blend) {
        struct V { float x, y, z, rhw; D3DCOLOR c; };
        const float l = float(x) - 0.5f, t = float(y) - 0.5f, r = l + float(w), b = t + float(h);
        const V v[] = {{l, t, 0, 1, colour}, {r, t, 0, 1, colour}, {l, b, 0, 1, colour}, {r, b, 0, 1, colour}};
        IDirect3DDevice9* const d = gpu.device.Get();
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, blend);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        d->BeginScene();
        CHECK(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V))));
        d->EndScene();
    }
    void Scene(D3DCOLOR left, D3DCOLOR right) {
        gpu.device->SetRenderTarget(0, eyes.Get());
        const D3DRECT l{0, 0, kW, kH}, r{kW, 0, kW * 2, kH};
        gpu.device->Clear(1, &l, D3DCLEAR_TARGET, left, 1, 0);
        gpu.device->Clear(1, &r, D3DCLEAR_TARGET, right, 1, 0);
    }
    void Hud() {
        gpu.device->SetRenderTarget(0, screen.Get());
        Quad(10, 10, 20, 10, 0x80FFFFFF, true);
        Quad(40, 10, 20, 10, 0xFF00FF00, false);
    }
    std::optional<SplitD3D9::Pictures> Presenting() { return split.Presenting(gpu.device.Get(), screen.Get()); }
    ComPtr<IDirect3DSurface9> Bound() {
        ComPtr<IDirect3DSurface9> t;
        gpu.device->GetRenderTarget(0, &t);
        return t;
    }
    DWORD State(D3DRENDERSTATETYPE state) {
        DWORD v = 0;
        gpu.device->GetRenderState(state, &v);
        return v;
    }
};

void TestSurfaceTables() {
    std::printf("-- which objects are surfaces\n");
    const Gpu9 g;
    const auto tables = uht::stereo::SurfaceTables(g.device.Get());
    const auto known = [&](IUnknown* object) { return std::ranges::count(tables, *reinterpret_cast<const std::uintptr_t*>(object)) > 0; };
    ComPtr<IDirect3DSurface9> alone, level;
    ComPtr<IDirect3DTexture9> texture;
    CHECK(SUCCEEDED(g.device->CreateRenderTarget(160, 40, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, TRUE, &alone, nullptr)));
    CHECK(SUCCEEDED(g.device->CreateTexture(160, 40, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture, nullptr)));
    CHECK(SUCCEEDED(texture->GetSurfaceLevel(0, &level)));
    CHECK(known(alone.Get()) && known(level.Get()) && !known(texture.Get()) && !known(g.device.Get()));
    // An engine's scene, and a picture in memory, are not what two eyes are drawn into.
    ComPtr<IDirect3DSurface9> scene, memory;
    CHECK(SUCCEEDED(g.device->CreateRenderTarget(160, 40, D3DFMT_A16B16G16R16F, D3DMULTISAMPLE_NONE, 0, FALSE, &scene, nullptr)));
    CHECK(SUCCEEDED(g.device->CreateOffscreenPlainSurface(160, 40, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &memory, nullptr)));
    using uht::stereo::HoldsEyes;
    CHECK(HoldsEyes(alone.Get(), 160, 40) && HoldsEyes(level.Get(), 160, 40) && !HoldsEyes(alone.Get(), 160, 80));
    CHECK(!HoldsEyes(scene.Get(), 160, 40) && !HoldsEyes(memory.Get(), 160, 40));
}

void TestSplit() {
    std::printf("-- a HUD taken by itself\n");
    SplitGame g;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    // Nothing is watched: the game's own way.
    d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF0000FF, 1, 0);
    CHECK(!g.Presenting() && !g.split.Ready());
    g.split.Presented();
    g.split.Watch(g.eyes.Get(), 2 * kW, kH);
    CHECK(!g.Presenting() && g.split.Ready());
    g.split.Presented();

    for (int again = 0; again < 3; ++again) {
        g.Scene(0xFFFF0000, 0xFF00FFFF);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        g.Hud();
        // What the game asks for of its colours it has, and the alpha is the layer's.
        CHECK(g.State(D3DRS_COLORWRITEENABLE) == 0xF && g.State(D3DRS_SRCBLENDALPHA) == static_cast<DWORD>(D3DBLEND_ZERO) && !g.State(D3DRS_ALPHABLENDENABLE));
        const auto frame = g.Presenting();
        CHECK(frame && frame->eyes == g.eyes.Get() && frame->hud);
        if (!frame) return;
        const Image hud = g.gpu.Read(frame->hud), eyes = g.gpu.Read(frame->eyes), own = g.gpu.Read(g.screen.Get());
        CHECK(Same(hud.At(0, 0), {0, 0, 0, 0}) && hud.At(0, 0).a == 0 && hud.At(70, 35).a == 0);
        CHECK(std::abs(hud.At(15, 15).r - 128) <= 1 && std::abs(hud.At(15, 15).a - 128) <= 1);
        CHECK(Same(hud.At(45, 15), {0, 255, 0, 255}) && hud.At(45, 15).a == 255);
        CHECK(Same(eyes.At(5, 5), {255, 0, 0, 255}) && Same(eyes.At(kW + 5, 5), {0, 255, 255, 255}));
        // The game's own picture has none of it.
        CHECK(Same(own.At(15, 15), {0, 0, 255, 255}) && Same(own.At(45, 15), {0, 0, 255, 255}));
        g.split.Presented();
        // The game goes on as though its back buffer had been bound all along.
        CHECK(g.Bound() == g.screen && g.State(D3DRS_COLORWRITEENABLE) == 7 && g.State(D3DRS_SRCBLENDALPHA) == static_cast<DWORD>(D3DBLEND_ZERO) && g.State(D3DRS_DESTBLENDALPHA) == static_cast<DWORD>(D3DBLEND_ONE));
    }

    // A frame with no scene is the game's own again.
    d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1, 0);
    g.Hud();
    CHECK(!g.Presenting());
    CHECK(g.gpu.Read(g.screen.Get()).At(45, 15).g == 255);
    g.split.Presented();

    // A HUD that copies the back buffer finds the scene there, and what is copied into it is HUD.
    g.Scene(0xFFFF0000, 0xFF00FFFF);
    g.Hud();
    const auto copy = g.gpu.Target(kW, kH, D3DFMT_X8R8G8B8);
    CHECK(SUCCEEDED(d->StretchRect(g.screen.Get(), nullptr, copy.Get(), nullptr, D3DTEXF_NONE)));
    CHECK(Same(g.gpu.Read(copy.Get()).At(70, 35), {255, 0, 0, 255}));
    const auto picture = g.gpu.Surface(Noise(4, true));
    CHECK(SUCCEEDED(d->StretchRect(picture.Get(), nullptr, g.screen.Get(), nullptr, D3DTEXF_NONE)));
    if (const auto frame = g.Presenting()) CHECK(g.gpu.Read(frame->hud).px == Noise(4, true).px);
    else
        CHECK(!"a frame");
    g.split.Presented();

    // Frames on their way still count, and then nothing is held.
    g.split.Unwatch();
    CHECK(!g.split.Ready());
    g.Presenting();
    g.split.Presented();
    g.Scene(0xFFFF0000, 0xFF00FFFF);
    g.Hud();
    CHECK(g.Presenting().has_value());
    g.split.Presented();
    for (int i = 0; i < 12; ++i) g.Presenting(), g.split.Presented();
    g.Scene(0xFFFF0000, 0xFF00FFFF);
    g.Hud();
    CHECK(!g.Presenting());
    g.split.Presented();
}

// An engine that draws one more view beside both eyes, which is no part of theirs.
void SplitBeside(int larger) {
    SplitGame g;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    constexpr int kGlass = 24, kAll = 2 * kW + kGlass;
    g.eyes = g.gpu.Target(kAll + larger, kH + larger, D3DFMT_A8R8G8B8);
    g.split.Watch(g.eyes.Get(), kAll, kH, kGlass);
    g.Presenting();
    g.split.Presented();
    g.Scene(0xFFFF0000, 0xFF00FFFF);
    // The engine draws in shares of all of it.
    D3DVIEWPORT9 all;
    d->GetViewport(&all);
    CHECK(all.Width == kAll && all.Height == kH);
    const D3DRECT there{2 * kW, 0, kAll, kH};
    d->Clear(1, &there, D3DCLEAR_TARGET, 0xFFFFFF00, 1, 0);
    g.Hud();
    // What is behind the HUD is the left eye, and nothing of the right one.
    const auto copy = g.gpu.Target(kW, kH, D3DFMT_X8R8G8B8);
    CHECK(SUCCEEDED(d->StretchRect(g.screen.Get(), nullptr, copy.Get(), nullptr, D3DTEXF_NONE)));
    CHECK(Same(g.gpu.Read(copy.Get()).At(kW - 1, kH - 1), {255, 0, 0, 255}));
    const auto frame = g.Presenting();
    CHECK(frame.has_value() && frame->all == g.eyes.Get());
    if (!frame) return;
    const Image eyes = g.gpu.Read(frame->eyes), whole = g.gpu.Read(frame->all);
    CHECK(eyes.w == 2 * kW && eyes.h == kH && whole.w == kAll + larger);
    CHECK(Same(eyes.At(kW - 1, 5), {255, 0, 0, 255}) && Same(eyes.At(kW, 5), {0, 255, 255, 255}) && Same(eyes.At(2 * kW - 1, 5), {0, 255, 255, 255}));
    CHECK(Same(whole.At(2 * kW, 5), {255, 255, 0, 255}));
    g.split.Presented();
}

// The same view in an engine whose scene ends in the back buffer, as Outlast's does, by a draw for each view or by a copy.
// `steps` are drawn before each view's last one, and `rightSteps` before the right eye's, into two surfaces by turns.
void BesideInScreen(int steps, int rightSteps, bool copies) {
    SplitGame g;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    constexpr int kGlass = 24, kAll = 2 * kW + kGlass;
    constexpr D3DCOLOR kColours[] = {0xFFFF0000, 0xFF00FFFF, 0xFFFFFF00};
    const Px left{255, 0, 0, 255}, right{0, 255, 255, 255}, glass{255, 255, 0, 255};
    const std::array<ComPtr<IDirect3DSurface9>, 2> pair{g.gpu.Target(kAll, kH, D3DFMT_A8R8G8B8), g.gpu.Target(kAll, kH, D3DFMT_A8R8G8B8)};
    const auto drawn = g.gpu.Target(kAll, kH, D3DFMT_A8R8G8B8);
    g.eyes = g.gpu.Target(kAll, kH, D3DFMT_A8R8G8B8);
    g.split.Watch(g.eyes.Get(), kAll, kH, kGlass);
    g.split.ScreenAsked();
    g.Presenting();
    g.split.Presented();
    for (int again = 0; again < 2; ++again) {
        for (const auto& one : pair) d->ColorFill(one.Get(), nullptr, 0xFF00FF00);
        g.split.ScreenAsked();
        d->SetRenderTarget(0, drawn.Get());
        const auto viewport = [&](int view) {
            const D3DVIEWPORT9 v{static_cast<DWORD>(view * kW), 0, view == 2 ? DWORD{kGlass} : DWORD{kW}, kH, 0, 1};
            CHECK(SUCCEEDED(d->SetViewport(&v)));
        };
        for (int view = 0; view < 3; ++view) {
            viewport(view);
            d->Clear(0, nullptr, D3DCLEAR_TARGET, kColours[view], 1, 0);
        }
        CHECK(SUCCEEDED(d->StretchRect(drawn.Get(), nullptr, pair[0].Get(), nullptr, D3DTEXF_NONE)));
        int at = 0;
        const auto last = [&](int view) {
            const RECT from{view * kW, 0, view == 2 ? kAll : (view + 1) * kW, kH};
            Px has = left;
            // Not of the first, whose picture would be read by a copy that looks like the engine's own.
            if (view) {
                const Image reads = g.gpu.Read(pair[at].Get());
                has = reads.At(from.left + 5, 5);
                CHECK(Same(has, view == 1 ? right : glass));
                // Where its steps look by the place in the view alone.
                if (steps) CHECK(Same(reads.At(5, 5), has));
            }
            d->SetRenderTarget(0, g.screen.Get());
            const D3DVIEWPORT9 all{0, 0, kW, kH, 0, 1};
            CHECK(SUCCEEDED(d->SetViewport(&all)));
            viewport(view);
            d->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, has.r, has.g, has.b), 1, 0);
            // An engine may bind it again for the same view.
            d->SetRenderTarget(0, g.screen.Get());
        };
        if (copies) {
            CHECK(SUCCEEDED(d->StretchRect(drawn.Get(), nullptr, g.screen.Get(), nullptr, D3DTEXF_NONE)));
        } else {
            for (int view = 0; view < 3; ++view) {
                for (int i = 0; i < (view == 1 ? rightSteps : steps); ++i) {
                    // Each reads the one before it.
                    const Px was = view ? g.gpu.Read(pair[at].Get()).At(view * kW + 5, 5) : left;
                    at = 1 - at;
                    d->SetRenderTarget(0, pair[at].Get());
                    viewport(view);
                    d->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, was.r, was.g, was.b), 1, 0);
                }
                last(view);
            }
        }
        g.split.ScreenAsked();
        g.Hud();
        const auto frame = g.Presenting();
        CHECK(frame.has_value() && frame->all);
        if (!frame || !frame->all) return;
        const Image eyes = g.gpu.Read(frame->eyes), whole = g.gpu.Read(frame->all);
        CHECK(eyes.w == 2 * kW && Same(eyes.At(kW - 1, 5), left) && Same(eyes.At(kW, 5), right) && Same(eyes.At(2 * kW - 1, 5), right));
        CHECK(whole.w == kAll && Same(whole.At(2 * kW, 0), glass) && Same(whole.At(kAll - 1, kH - 1), glass));
        CHECK(g.gpu.Read(frame->hud).At(0, 0).a == 0);
        g.split.Presented();
    }
}

void TestSplitBeside() {
    std::printf("-- a view beside both eyes\n");
    SplitBeside(0);
    SplitBeside(6);  // in a picture the engine made larger than it was asked to
    for (const int steps : {0, 2, 3}) BesideInScreen(steps, steps, false);
    BesideInScreen(3, 2, false);
    BesideInScreen(0, 0, true);
}

// Eyes of a headset's size, narrower than the screen and higher: what the game copies from behind its HUD is the middle of
// the left one.
void TestSplitForLenses() {
    std::printf("-- a HUD over what a headset's lenses show\n");
    const auto cut = [](LONG w, LONG h, UINT across, UINT down) {
        const RECT r = uht::stereo::CutToShape(w, h, across, down);
        return std::array{r.left, r.top, r.right, r.bottom};
    };
    CHECK((cut(1280, 720, 1280, 720) == std::array<LONG, 4>{0, 0, 1280, 720}));
    CHECK((cut(2064, 2208, 1920, 1080) == std::array<LONG, 4>{0, 523, 2064, 1684}));
    CHECK((cut(2000, 500, 1000, 1000) == std::array<LONG, 4>{750, 0, 1250, 500}));

    SplitGame g;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    constexpr int kEye = 60, kHigh = 100;
    g.eyes = g.gpu.Target(kEye * 2, kHigh, D3DFMT_A8R8G8B8);
    g.split.Watch(g.eyes.Get(), kEye * 2, kHigh);
    g.Presenting();
    g.split.Presented();
    d->SetRenderTarget(0, g.eyes.Get());
    d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF00FF00, 1, 0);
    const D3DRECT middle{0, 35, kEye, 65};
    d->Clear(1, &middle, D3DCLEAR_TARGET, 0xFFFF0000, 1, 0);
    g.Hud();
    const auto copy = g.gpu.Target(kW, kH, D3DFMT_X8R8G8B8);
    CHECK(SUCCEEDED(d->StretchRect(g.screen.Get(), nullptr, copy.Get(), nullptr, D3DTEXF_NONE)));
    const Image behind = g.gpu.Read(copy.Get());
    CHECK(Same(behind.At(5, 5), {255, 0, 0, 255}) && Same(behind.At(kW - 5, kH - 5), {255, 0, 0, 255}));
    CHECK(g.Presenting().has_value());
    g.split.Presented();
}

// The game's screen has become smaller and its back buffer has not.
void TestSplitSmallerScreen() {
    std::printf("-- a screen that is a part of the back buffer\n");
    SplitGame g;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    constexpr int kAcross = 60, kDown = 30;
    const auto scene = g.gpu.Target(kW * 2, kH, D3DFMT_A8R8G8B8);
    const D3DVIEWPORT9 right{kW, 0, kW, kH, 0, 1};
    const auto finish = [&](bool copies, int across, int down) {
        d->SetRenderTarget(0, scene.Get());
        const D3DRECT l{0, 0, kW, kH}, r{kW, 0, kW * 2, kH};
        d->Clear(1, &l, D3DCLEAR_TARGET, 0xFFFF0000, 1, 0);
        d->Clear(1, &r, D3DCLEAR_TARGET, 0xFF00FFFF, 1, 0);
        d->SetViewport(&right);
        const RECT screen{0, 0, across, down};
        if (copies) {
            CHECK(SUCCEEDED(d->StretchRect(scene.Get(), nullptr, g.screen.Get(), &screen, D3DTEXF_NONE)));
            return;
        }
        d->SetRenderTarget(0, g.screen.Get());
        const D3DVIEWPORT9 all{0, 0, static_cast<DWORD>(across), static_cast<DWORD>(down), 0, 1};
        CHECK(SUCCEEDED(d->SetViewport(&all)));
        D3DVIEWPORT9 now{};
        d->GetViewport(&now);
        CHECK(now.Width == 2 * kW && now.Height == kH);
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFFFFFF, 1, 0);
    };
    g.split.Watch(g.eyes.Get(), 2 * kW, kH);
    g.split.ScreenIs(kAcross, kDown);
    g.Presenting();
    g.split.Presented();
    const auto frame = [&](bool copies, int across, int down) {
        d->SetRenderTarget(0, g.screen.Get());
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF0000FF, 1, 0);
        g.split.ScreenAsked();
        finish(copies, across, down);
        g.split.ScreenAsked();
        g.Hud();
        // The game may take all of its back buffer to be there still.
        const D3DVIEWPORT9 whole{0, 0, kW, kH, 0, 1};
        CHECK(SUCCEEDED(d->SetViewport(&whole)));
        const auto behind = g.gpu.Target(kW, kH, D3DFMT_X8R8G8B8);
        CHECK(SUCCEEDED(d->StretchRect(g.screen.Get(), nullptr, behind.Get(), nullptr, D3DTEXF_NONE)));
        const Image own = g.gpu.Read(behind.Get());
        const Px left = copies ? Px{255, 0, 0, 255} : Px{255, 255, 255, 255};
        CHECK(Same(own.At(0, 0), left) && Same(own.At(across - 1, down - 1), left));
        if (across < kW) CHECK(Same(own.At(across, 5), {0, 0, 255, 255}) && Same(own.At(5, down), {0, 0, 255, 255}));
        const auto shown = g.Presenting();
        CHECK(shown.has_value());
        if (shown) {
            const Image eyes = g.gpu.Read(shown->eyes), hud = g.gpu.Read(shown->hud);
            CHECK(eyes.w == 2 * kW && Same(eyes.At(0, 0), left) && Same(eyes.At(kW - 1, kH - 1), left));
            CHECK(Same(eyes.At(2 * kW - 1, kH - 1), copies ? Px{0, 255, 255, 255} : left));
            CHECK(hud.w == across && hud.h == down && Same(hud.At(45, 15), {0, 255, 0, 255}) && hud.At(0, 0).a == 0);
        }
        g.split.Presented();
    };
    for (const bool copies : {false, true, false}) frame(copies, kAcross, kDown);
    // It grows again, and is never larger than the back buffer.
    for (const UINT across : {UINT{kW}, UINT{kW * 2}, UINT{0}}) {
        g.split.ScreenIs(across, kH);
        g.Presenting();
        g.split.Presented();
        frame(false, kW, kH);
        frame(true, kW, kH);
    }
    g.split.ScreenIs(kAcross, kDown);
    g.Presenting();
    g.split.Presented();
    frame(false, kAcross, kDown);
}

// An engine that makes the picture larger than it was asked to, and draws at its top left.
void TestSplitLarger() {
    std::printf("-- a picture that is larger than both eyes\n");
    SplitGame g;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    g.eyes = g.gpu.Target(256, 64, D3DFMT_A8R8G8B8);
    g.split.Watch(g.eyes.Get(), 2 * kW, kH);
    g.Presenting();
    g.split.Presented();
    for (int again = 0; again < 2; ++again) {
        d->SetRenderTarget(0, g.eyes.Get());
        // What is bound is that part of it to the engine, which draws in shares of it.
        D3DVIEWPORT9 all;
        d->GetViewport(&all);
        CHECK(!all.X && !all.Y && all.Width == 2 * kW && all.Height == kH);
        const D3DVIEWPORT9 whole{0, 0, 256, 64, 0, 1}, right{kW, 4, kW, 9, 0, 1};
        d->SetViewport(&whole);
        d->GetViewport(&all);
        CHECK(all.Width == 2 * kW && all.Height == kH);
        d->SetViewport(&right);
        d->GetViewport(&all);
        CHECK(all.X == kW && all.Y == 4 && all.Width == kW && all.Height == 9);
        d->SetViewport(&whole);
        // Nothing of the frame before is left where this one draws nothing.
        const D3DRECT left{0, again ? 4 : 0, kW, kH}, there{kW, again ? 4 : 0, 2 * kW, kH};
        d->Clear(1, &left, D3DCLEAR_TARGET, 0xFFFF0000, 1, 0);
        d->Clear(1, &there, D3DCLEAR_TARGET, 0xFF00FFFF, 1, 0);
        g.Hud();
        d->GetViewport(&all);
        CHECK(all.Width == kW && all.Height == kH);
        const auto copy = g.gpu.Target(kW, kH, D3DFMT_X8R8G8B8);
        CHECK(SUCCEEDED(d->StretchRect(g.screen.Get(), nullptr, copy.Get(), nullptr, D3DTEXF_NONE)));
        CHECK(Same(g.gpu.Read(copy.Get()).At(kW - 3, kH - 3), {255, 0, 0, 255}));
        const auto frame = g.Presenting();
        CHECK(frame.has_value());
        if (!frame) return;
        const Image eyes = g.gpu.Read(frame->eyes);
        CHECK(eyes.w == 2 * kW && eyes.h == kH);
        CHECK(Same(eyes.At(kW - 1, kH - 1), {255, 0, 0, 255}) && Same(eyes.At(kW, kH - 1), {0, 255, 255, 255}));
        CHECK(Same(eyes.At(5, 1), again ? Px{0, 0, 0, 255} : Px{255, 0, 0, 255}));
        g.split.Presented();
    }
}

// An engine that draws the eyes as two scenes one after the other, each as if it were all of the screen.
void TestSplitApart() {
    std::printf("-- the eyes as two scenes one after the other\n");
    SplitGame g;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    // Larger eyes than the screen, as a headset has, in a picture that is larger yet.
    constexpr DWORD kWide = kW + 20, kTall = kH + 10;
    g.eyes = g.gpu.Target(256, 64, D3DFMT_A8R8G8B8);
    const auto drawn = g.gpu.Target(kWide, kTall, D3DFMT_A8R8G8B8);
    g.split.Watch(g.eyes.Get(), 2 * kWide, kTall);
    g.Presenting();
    g.split.Presented();
    const D3DVIEWPORT9 screen{0, 0, kW, kH, 0, 1}, own{0, 0, kWide, kTall, 0, 1};
    const auto last = [&](const D3DVIEWPORT9& view, D3DCOLOR colour) {
        d->SetRenderTarget(0, g.screen.Get());
        // The engine's own layer sets all of the back buffer first.
        d->SetViewport(&screen);
        if (view.Width != screen.Width) d->SetViewport(&view);
        d->Clear(0, nullptr, D3DCLEAR_TARGET, colour, 1, 0);
    };
    const auto scene = [&](D3DCOLOR colour) {
        // It flushes what it has for the screen before each, and may ask for the picture's size more than once.
        g.split.ScreenAsked();
        d->SetRenderTarget(0, g.screen.Get());
        g.split.SceneBegins();
        g.split.SceneBegins();
        d->SetRenderTarget(0, drawn.Get());
        d->SetViewport(&own);
        last(own, 0xFF0000FF);
        d->SetRenderTarget(0, drawn.Get());
        // One more, over all there is. Then a part of that.
        last(screen, colour);
        const D3DVIEWPORT9 corner{4, 6, 8, 5, 0, 1};
        d->SetViewport(&corner);
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF00FF00, 1, 0);
        // What asks the device for its viewport sets what it was told.
        D3DVIEWPORT9 was{}, now{};
        d->GetViewport(&was);
        SetViewportAsIs(d, was);
        d->GetViewport(&now);
        CHECK(now.X == was.X && now.X % kWide == corner.X && now.Width == corner.Width);
        d->SetViewport(&screen);
        const RECT cut{20, 8, 26, 12};
        d->SetScissorRect(&cut);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFFFFFF, 1, 0);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    };
    for (int again = 0; again < 2; ++again) {
        scene(0xFFFF0000);
        scene(0xFF00FFFF);
        g.split.ScreenAsked();
        g.Hud();
        const auto frame = g.Presenting();
        CHECK(frame.has_value());
        if (!frame) return;
        const Image eyes = g.gpu.Read(frame->eyes), hud = g.gpu.Read(frame->hud);
        CHECK(eyes.w == 2 * int(kWide) && eyes.h == int(kTall) && !frame->leftOnly && !frame->all);
        for (int eye = 0; eye < 2; ++eye) {
            const Px all = eye ? Px{0, 255, 255, 255} : Px{255, 0, 0, 255};
            const int x = eye * int(kWide);
            CHECK(Same(eyes.At(x, 0), all) && Same(eyes.At(x + int(kWide) - 1, int(kTall) - 1), all));
            CHECK(Same(eyes.At(x + 4, 6), {0, 255, 0, 255}) && Same(eyes.At(x + 11, 10), {0, 255, 0, 255}) && Same(eyes.At(x + 12, 11), all));
            CHECK(Same(eyes.At(x + 20, 8), {255, 255, 255, 255}) && Same(eyes.At(x + 25, 11), {255, 255, 255, 255}) && Same(eyes.At(x + 26, 12), all) && Same(eyes.At(x + 19, 7), all));
        }
        CHECK(Same(hud.At(kW - 3, kH - 3), {0, 0, 0, 0}));
        g.split.Presented();
        // A frame whose scene is not for the eyes.
        g.split.ScreenAsked();
        d->SetRenderTarget(0, drawn.Get());
        d->SetViewport(&own);
        last(screen, 0xFFFF0000);
        g.split.ScreenAsked();
        CHECK(Same(g.gpu.Read(g.screen.Get()).At(kW - 3, kH - 3), {255, 0, 0, 255}));
        CHECK(!g.Presenting());
        g.split.Presented();
    }

    // Scenes that end with a copy, of all there is and then of a part.
    const RECT part{4, 6, 12, 11};
    for (int eye = 0; eye < 2; ++eye) {
        g.split.ScreenAsked();
        g.split.SceneBegins();
        for (const RECT* const of : {static_cast<const RECT*>(nullptr), &part}) {
            d->SetRenderTarget(0, drawn.Get());
            d->SetViewport(&own);
            d->Clear(0, nullptr, D3DCLEAR_TARGET, of ? 0xFF00FF00 : eye ? 0xFF00FFFF : 0xFFFF0000, 1, 0);
            CHECK(SUCCEEDED(d->StretchRect(drawn.Get(), of, g.screen.Get(), of, D3DTEXF_NONE)));
        }
    }
    if (const auto frame = g.Presenting()) {
        const Image eyes = g.gpu.Read(frame->eyes);
        for (int eye = 0; eye < 2; ++eye) {
            const Px all = eye ? Px{0, 255, 255, 255} : Px{255, 0, 0, 255};
            const int x = eye * int(kWide);
            CHECK(Same(eyes.At(x, 0), all) && Same(eyes.At(x + int(kWide) - 1, int(kTall) - 1), all));
            CHECK(Same(eyes.At(x + 4, 6), {0, 255, 0, 255}) && Same(eyes.At(x + 11, 10), {0, 255, 0, 255}) && Same(eyes.At(x + 12, 11), all));
        }
    } else
        CHECK(!"a frame that ends with a copy");
    g.split.Presented();

    // A scene for the left eye and none for the right one. The game binds what it found bound, which is its screen to it.
    scene(0xFFFF0000);
    CHECK(g.Bound() == g.eyes);
    const ComPtr<IDirect3DSurface9> found = g.Bound();
    d->SetRenderTarget(0, drawn.Get());
    d->SetRenderTarget(0, found.Get());
    CHECK(g.Bound() == g.eyes);
    g.split.ScreenAsked();
    d->SetRenderTarget(0, found.Get());
    CHECK(g.Bound() != g.eyes && g.Bound() != g.screen);
    const auto left = g.Presenting();
    CHECK(left && left->leftOnly);
    g.split.Presented();
    CHECK(g.Bound() == g.screen);
}

// An overlay sets the device's states between two frames and has a state block put them back.
void TestSplitStateBlock() {
    std::printf("-- states that a state block has put back\n");
    SplitGame g;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    g.split.Watch(g.eyes.Get(), 2 * kW, kH);
    g.Presenting();
    g.split.Presented();
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    ComPtr<IDirect3DStateBlock9> block;
    CHECK(SUCCEEDED(d->CreateStateBlock(D3DSBT_ALL, &block)));
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
    CHECK(SUCCEEDED(block->Apply()));
    g.Scene(0xFFFF0000, 0xFF00FFFF);
    d->SetRenderTarget(0, g.screen.Get());
    CHECK(g.State(D3DRS_COLORWRITEENABLE) == 15);
    CHECK(g.Presenting().has_value());
    g.split.Presented();
    CHECK(g.State(D3DRS_DESTBLEND) == D3DBLEND_INVSRCALPHA && g.State(D3DRS_COLORWRITEENABLE) == 7);
}

// An engine whose last steps draw from one surface into another and back, each within its view.
void TestSplitSwaps() {
    std::printf("-- last steps that go from one surface to another and back\n");
    SplitGame g;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    const auto target = [&] { return g.gpu.Target(2 * kW, 2 * kH, D3DFMT_A8R8G8B8); };
    const auto drawn = target();
    const std::array<ComPtr<IDirect3DSurface9>, 2> pair{target(), target()};
    const auto quarter = g.gpu.Target(kW / 2, kH / 2, D3DFMT_A8R8G8B8);
    g.split.Watch(g.eyes.Get(), 2 * kW, kH);
    g.Presenting();
    g.split.Presented();
    constexpr D3DCOLOR kLeft = 0xFFFF0000, kRight = 0xFF00FFFF, kOld = 0xFF00FF00;
    const Px fresh{0, 255, 255, 255}, old{0, 255, 0, 255};
    std::string said;
    g.split.Between([&] { said += "left "; }, [&] { said += "frame "; });
    // `steps` drawn into the two surfaces by turns before the left eye's last one. What the right eye then reads first.
    const auto frame = [&](int steps, bool copies, bool hud = true) {
        for (const auto& one : pair) d->ColorFill(one.Get(), nullptr, kOld);
        d->SetRenderTarget(0, drawn.Get());
        for (int eye = 0; eye < 2; ++eye) {
            const D3DVIEWPORT9 view{static_cast<DWORD>(eye * kW), 0, kW, kH, 0, 1};
            d->SetViewport(&view);
            d->Clear(0, nullptr, D3DCLEAR_TARGET, eye ? kRight : kLeft, 1, 0);
        }
        const RECT both{0, 0, 2 * kW, kH};
        CHECK(SUCCEEDED(d->StretchRect(drawn.Get(), &both, pair[0].Get(), &both, D3DTEXF_NONE)));
        int at = 0;
        said.clear();
        for (int i = 0; i < steps; ++i) {
            d->SetRenderTarget(0, quarter.Get());
            at = copies ? 1 : 1 - at;
            d->SetRenderTarget(0, pair[at].Get());
            const D3DRECT left{0, 0, kW, kH};
            d->Clear(1, &left, D3DCLEAR_TARGET, 0xFF0000FF, 1, 0);
        }
        d->SetRenderTarget(0, g.eyes.Get());
        CHECK(said.empty());
        d->SetRenderTarget(0, quarter.Get());
        CHECK(said == "left ");
        const Image reads = g.gpu.Read(pair[at].Get());
        CHECK(Same(reads.At(kW, kH - 1), reads.At(kW + 5, 5)));
        CHECK(Same(reads.At(kW - 1, 5), steps ? Px{0, 0, 255, 255} : Px{255, 0, 0, 255}));
        // What a step of the right eye's draws is at the top left as well for the next one, in an engine that goes by turns.
        d->SetRenderTarget(0, pair[1 - at].Get());
        const D3DRECT right{kW, 0, 2 * kW, kH};
        d->Clear(1, &right, D3DCLEAR_TARGET, 0xFFFFFF00, 1, 0);
        d->ColorFill(pair[at].Get(), nullptr, kOld);
        d->SetRenderTarget(0, g.eyes.Get());
        const Image next = g.gpu.Read(pair[1 - at].Get());
        CHECK(Same(next.At(kW + 5, 5), {255, 255, 0, 255}));
        CHECK(Same(next.At(5, 5), {255, 255, 0, 255}) == (steps > 1 && !copies));
        CHECK(Same(next.At(kW - 1, kH - 1), next.At(5, 5)));
        d->SetRenderTarget(0, quarter.Get());
        // The first copy is made once, and the right eye's part is left as its steps have it.
        CHECK(Same(g.gpu.Read(pair[at].Get()).At(kW + 5, 5), old));
        if (hud) g.Hud();
        else d->SetRenderTarget(0, g.eyes.Get());
        CHECK(g.Presenting().has_value() && said == "left ");
        g.split.Presented();
        CHECK(said == "left frame ");
        return reads.At(kW + 5, 5);
    };
    CHECK(Same(frame(3, false), fresh));
    CHECK(Same(frame(2, false), fresh));
    CHECK(Same(frame(5, false), fresh));
    // Our picture is bound still as the next frame begins.
    CHECK(Same(frame(3, false, false), fresh));
    CHECK(Same(frame(3, false, false), fresh));
    CHECK(Same(frame(0, false), fresh));
    // An engine that copies each step's part back has the right eye's scene where it looks for it, and gets no copy of ours.
    CHECK(Same(frame(2, true), old));
}

// A step over one view of a picture with room for two, whose shader takes a corner for the place in the view.
void TestQuadsByTheirViews() {
    std::printf("-- a step that looks by the position it is given\n");
    // The colour is where in the view the shader takes the pixel to be, by a matrix that changes nothing.
    constexpr const char* kLooks = R"(
        float4x4 Back : register(c5);
        void VSMain(float4 at : POSITION, float2 uv : TEXCOORD0, out float4 pos : POSITION, out float2 say : TEXCOORD0, out float2 its : TEXCOORD1) {
            const float4 seen = mul(at, Back);
            say = seen.xy / seen.w * 0.5 + 0.5; its = uv; pos = at;
        })";
    constexpr const char* kPlain = R"(
        float4 Half : register(c5);
        void VSMain(float4 at : POSITION, float2 uv : TEXCOORD0, out float4 pos : POSITION, out float2 say : TEXCOORD0, out float2 its : TEXCOORD1) {
            say = at.xy * Half.xx + Half.xx; its = uv; pos = at;
        })";
    constexpr const char* kMoves = R"(
        float4x4 Back : register(c5);
        void VSMain(float4 at : POSITION, float2 uv : TEXCOORD0, out float4 pos : POSITION, out float2 say : TEXCOORD0, out float2 its : TEXCOORD1) {
            pos = mul(at, Back); say = at.xy * 0.5 + 0.5; its = uv;
        })";
    constexpr const char* kSay = "float4 PSMain(float2 say : TEXCOORD0, float2 its : TEXCOORD1) : COLOR0 { return float4(say.x, say.y, its.x, 1); }";
    const auto compile = [](const char* code, const char* entry, const char* target) {
        ComPtr<ID3DBlob> made, errors;
        if (FAILED(D3DCompile(code, std::strlen(code), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_PACK_MATRIX_ROW_MAJOR, 0, &made, &errors)))
            throw std::runtime_error(errors ? static_cast<const char*>(errors->GetBufferPointer()) : "a shader does not compile");
        return made;
    };
    const auto words = [](const ComPtr<ID3DBlob>& code) { return std::span(static_cast<const DWORD*>(code->GetBufferPointer()), code->GetBufferSize() / sizeof(DWORD)); };
    const auto looks = compile(kLooks, "VSMain", "vs_3_0"), plain = compile(kPlain, "VSMain", "vs_3_0"), moves = compile(kMoves, "VSMain", "vs_3_0"), say = compile(kSay, "PSMain", "ps_3_0");
    CHECK(LooksByPosition(words(looks)));
    CHECK(LooksByPosition(words(compile(kLooks, "VSMain", "vs_2_0"))));
    CHECK(!LooksByPosition(words(plain)));
    CHECK(!LooksByPosition(words(moves)));
    CHECK(!LooksByPosition(words(say)));
    CHECK(!LooksByPosition(words(looks).first(30)));
    CHECK(!LooksByPosition({}));

    Gpu9 gpu;
    IDirect3DDevice9* const d = gpu.device.Get();
    DrawQuadsByTheirViews(d);
    DrawQuadsByTheirViews(d);
    struct Vertex {
        float x, y, z, w, u, v;
    };
    // As an engine makes it: `part` of a picture `width` x `height`, half a pixel to the top left.
    const auto quad = [](const RECT& part, float width, float height) {
        std::array<Vertex, 4> q;
        for (int i = 0; i < 4; ++i) {
            const float x = static_cast<float>(i & 1 ? part.right : part.left), y = static_cast<float>(i & 2 ? part.bottom : part.top);
            // Two corners on one side seldom come out as the same number.
            const float off = i > 1 ? 6e-8f : 0;
            q[i] = {(x - 0.5f) / width * 2 - 1 - off, 1 - (y - 0.5f) / height * 2 + off, 0, 1, i & 1 ? 1.0f : 0.0f, i & 2 ? 1.0f : 0.0f};
        }
        return q;
    };
    constexpr std::array<WORD, 4> kStrip{0, 1, 2, 3};
    const auto target = gpu.Target(2 * kW, 2 * kH);
    ComPtr<IDirect3DVertexDeclaration9> layout;
    const D3DVERTEXELEMENT9 elements[] = {{0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, {0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0}, D3DDECL_END()};
    CHECK(SUCCEEDED(d->CreateVertexDeclaration(elements, &layout)));
    ComPtr<IDirect3DPixelShader9> ps;
    CHECK(SUCCEEDED(d->CreatePixelShader(words(say).data(), &ps)));
    constexpr float kSame[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, kHalf[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    const auto draw = [&](const ComPtr<ID3DBlob>& code, const RECT& part, const D3DVIEWPORT9& viewport) {
        ComPtr<IDirect3DVertexShader9> vs;
        CHECK(SUCCEEDED(d->CreateVertexShader(words(code).data(), &vs)));
        d->SetRenderTarget(0, target.Get());
        d->SetDepthStencilSurface(nullptr);
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1, 0);
        d->SetViewport(&viewport);
        d->SetVertexDeclaration(layout.Get());
        d->SetVertexShader(vs.Get());
        d->SetPixelShader(ps.Get());
        d->SetVertexShaderConstantF(5, code == plain ? kHalf : kSame, code == plain ? 1 : 4);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_ZENABLE, FALSE);
        const auto q = quad(part, static_cast<float>(viewport.Width), static_cast<float>(viewport.Height));
        CHECK(SUCCEEDED(d->BeginScene()));
        CHECK(SUCCEEDED(d->DrawIndexedPrimitiveUP(D3DPT_TRIANGLESTRIP, 0, 4, 2, kStrip.data(), D3DFMT_INDEX16, q.data(), sizeof(Vertex))));
        CHECK(SUCCEEDED(d->EndScene()));
        D3DVIEWPORT9 after{};
        d->GetViewport(&after);
        CHECK(std::memcmp(&after, &viewport, sizeof after) == 0);
        return gpu.Read(target.Get());
    };
    const auto about = [](int v, double want) { return std::abs(v - want * 255) <= 4; };
    const D3DVIEWPORT9 all{0, 0, 2 * kW, 2 * kH, 0, 1};
    // Each view's own left to right and bottom to top, wherever it lies in the picture, and not a pixel outside it.
    for (const LONG x : {0L, static_cast<LONG>(kW)}) {
        const Image got = draw(looks, {x, 0, x + kW, kH}, all);
        CHECK(about(got.At(x + 1, 1).r, 0) && about(got.At(x + kW - 1, 1).r, 1) && about(got.At(x + kW / 2, 5).r, 0.5));
        CHECK(about(got.At(x + 1, 0).g, 1) && about(got.At(x + 1, kH - 1).g, 0.02) && about(got.At(x + 1, kH / 2).g, 0.5));
        CHECK(about(got.At(x + kW / 4, 5).b, 0.25) && got.At(x, 0).a == 255 && got.At(x + kW - 1, kH - 1).a == 255);
        CHECK(got.At(x + 5, kH).a == 0 && got.At(x ? x - 1 : x + kW, 5).a == 0);
    }
    // In a viewport that starts further in as well.
    const Image within = draw(looks, {10, 5, 50, 25}, {20, 10, 100, 50, 0, 1});
    CHECK(about(within.At(31, 20).r, 0.02) && about(within.At(69, 20).r, 0.975) && within.At(29, 20).a == 0 && within.At(70, 20).a == 0 && within.At(35, 14).a == 0 && within.At(35, 15).a == 255);
    // One that has all of what is bound to itself, one whose shader takes the position for the place in the picture, and
    // one that is moved by its matrix are drawn as they are.
    CHECK(about(draw(looks, {0, 0, 2 * kW, 2 * kH}, all).At(kW, kH).r, 0.5));
    CHECK(about(draw(plain, {kW, 0, 2 * kW, kH}, all).At(kW + 1, 5).r, 0.5));
    CHECK(about(draw(moves, {kW, 0, 2 * kW, kH}, all).At(kW + 1, 5).r, 0.5));

    // Rectangles only, on whole pixels.
    const auto view = [&](const std::array<Vertex, 4>& q) { return ViewOfQuad(q.data(), sizeof(Vertex), all); };
    auto q = quad({kW, 0, 2 * kW, kH}, 2 * kW, 2 * kH);
    const auto right = view(q);
    CHECK(right && right->X == kW && right->Y == 0 && right->Width == kW && right->Height == kH && right->MaxZ == 1);
    q[3].x -= 0.1f;
    CHECK(!view(q));
    q = quad({kW, 0, 2 * kW, kH}, 2 * kW, 2 * kH);
    q[2].w = 2;
    CHECK(!view(q));
    q[2] = q[0];
    CHECK(!view(q));
    q = quad({kW, 0, 2 * kW, kH}, 2 * kW, 2 * kH);
    for (Vertex& at : q) at.x += 0.3f / kW;
    CHECK(!view(q));
    CHECK(!view(quad({-10, 0, kW, kH}, 2 * kW, 2 * kH)));
    CHECK(!view({}));
}

// An engine whose scene ends in the back buffer it keeps, whatever the frame is to be drawn into.
void TestSplitScreenKept() {
    std::printf("-- a scene that ends in the back buffer\n");
    SplitGame g;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    const auto scene = g.gpu.Target(kW * 2, kH, D3DFMT_A8R8G8B8);
    const auto draw = [&](bool both) {
        d->SetRenderTarget(0, scene.Get());
        for (int eye = 0; eye < (both ? 2 : 1); ++eye) {
            const D3DVIEWPORT9 view{static_cast<DWORD>(eye * kW), 0, kW, kH, 0, 1};
            d->SetViewport(&view);
        }
        for (int eye = 0; eye < (both ? 2 : 1); ++eye) {
            d->SetRenderTarget(0, g.screen.Get());
            // Unreal Engine 3 sets all of what it takes to be bound, and its last step may count on that.
            const D3DVIEWPORT9 all{0, 0, kW, kH, 0, 1};
            CHECK(SUCCEEDED(d->SetViewport(&all)));
            d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFFFFFF, 1, 0);
            const D3DVIEWPORT9 view{static_cast<DWORD>(eye * kW), 0, kW, kH, 0, 1};
            CHECK(SUCCEEDED(d->SetViewport(&view)));
            const D3DRECT part{eye * kW, 0, (eye + 1) * kW, kH - 4};
            d->Clear(1, &part, D3DCLEAR_TARGET, eye ? 0xFF00FFFF : 0xFFFF0000, 1, 0);
        }
    };
    g.split.Watch(g.eyes.Get(), 2 * kW, kH);
    g.Presenting();
    g.split.Presented();
    // Where nothing has asked for the screen, what is drawn into it may be the HUD.
    d->SetRenderTarget(0, scene.Get());
    const D3DVIEWPORT9 right{kW, 0, kW, kH, 0, 1};
    d->SetViewport(&right);
    d->SetRenderTarget(0, g.screen.Get());
    CHECK(g.Bound() == g.screen);
    g.Presenting();
    g.split.Presented();
    for (int again = 0; again < 2; ++again) {
        g.split.ScreenAsked();
        g.Hud();
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF0000FF, 1, 0);
        draw(true);
        // Another thread's question is about a frame to come.
        std::thread([&] { g.split.ScreenAsked(); }).join();
        CHECK(g.Bound() == g.eyes);
        g.split.ScreenAsked();
        g.Hud();
        const auto frame = g.Presenting();
        CHECK(frame && frame->eyes == g.eyes.Get() && frame->all == g.eyes.Get());
        if (!frame) return;
        const Image hud = g.gpu.Read(frame->hud), eyes = g.gpu.Read(frame->eyes), own = g.gpu.Read(g.screen.Get());
        // The second one's clear went over the first eye.
        CHECK(Same(eyes.At(kW + 5, 5), {0, 255, 255, 255}) && Same(eyes.At(5, 5), {255, 255, 255, 255}) && Same(eyes.At(5, kH - 2), {255, 255, 255, 255}) && Same(eyes.At(kW + 5, kH - 2), {255, 255, 255, 255}));
        CHECK(Same(hud.At(45, 15), {0, 255, 0, 255}) && hud.At(0, 0).a == 0);
        CHECK(Same(own.At(5, 5), {0, 0, 255, 255}) && Same(own.At(45, 15), {0, 0, 255, 255}));
        g.split.Presented();
        CHECK(g.Bound() == g.screen);
    }

    // The same, ended with a copy.
    const RECT l{0, 0, kW, kH}, r{kW, 0, kW * 2, kH};
    d->ColorFill(scene.Get(), &l, 0xFFFFFF00);
    d->ColorFill(scene.Get(), &r, 0xFFFF00FF);
    d->SetRenderTarget(0, scene.Get());
    d->SetViewport(&right);
    CHECK(SUCCEEDED(d->StretchRect(scene.Get(), nullptr, g.screen.Get(), nullptr, D3DTEXF_NONE)));
    if (const auto frame = g.Presenting()) {
        const Image eyes = g.gpu.Read(frame->eyes);
        CHECK(Same(eyes.At(5, 5), {255, 255, 0, 255}) && Same(eyes.At(kW + 5, 5), {255, 0, 255, 255}));
    } else
        CHECK(!"a frame");
    g.split.Presented();

    // A frame of one view is the game's own, however large the pictures are that the engine works in.
    draw(false);
    CHECK(g.Bound() == g.screen);
    CHECK(!g.Presenting());
    g.split.Presented();
    // The engine's pictures may be larger than what it draws in them, and a view may be letterboxed. Shadow maps are drawn
    // into one of that size as well.
    const auto larger = g.gpu.Target(kW * 2 + 2, kH + 5, D3DFMT_A8R8G8B8);
    const auto known = [&](const D3DVIEWPORT9& v) {
        d->SetRenderTarget(0, larger.Get());
        d->SetViewport(&v);
        d->SetRenderTarget(0, g.screen.Get());
        const bool eyes = g.Bound() == g.eyes;
        CHECK(g.Presenting().has_value() == eyes);
        g.split.Presented();
        // The game takes its back buffer to be bound, whether or not it drew a HUD into it.
        CHECK(g.Bound() == g.screen);
        return eyes;
    };
    CHECK(known(right) && known({kW, 5, kW, kH - 10, 0, 1}) && known({kW + 8, 0, kW - 16, kH, 0, 1}) && known({kW, 5, kW, kH - 11, 0, 1}));
    CHECK(!known({kW, 0, kW / 2, kH / 2, 0, 1}) && !known({kW + 8, 0, kW - 8, kH, 0, 1}) && !known({kW, 0, kW + 2, kH, 0, 1}) && !known({kW + 38, 18, 4, 4, 0, 1}));
    // Bars round each eye's view, and a scene that is drawn from the corner without them.
    const D3DVIEWPORT9 packed{kW, 0, kW - 32, kH - 20, 0, 1}, there{kW + 16, 10, kW - 32, kH - 20, 0, 1};
    CHECK(!known(packed));
    g.split.ViewsAt({kW + 16, 10, kW * 2 - 16, kH - 10}, {16, 10});
    g.Presenting();
    g.split.Presented();
    CHECK(known(packed) && known(there) && !known({kW, 0, kW - 31, kH - 20, 0, 1}) && !known({kW - 1, 0, kW - 32, kH - 20, 0, 1}));
    // So is one that comes long after the engine was told to draw no more into ours.
    g.split.Unwatch();
    for (int i = 0; i < 12; ++i) g.Presenting(), g.split.Presented();
    d->SetRenderTarget(0, scene.Get());
    d->SetViewport(&right);
    d->SetRenderTarget(0, g.screen.Get());
    CHECK(g.Bound() == g.screen);
    CHECK(!g.Presenting());
    g.split.Presented();
}

// The game's Reset fails while a surface is held.
void TestSplitReset() {
    std::printf("-- the game resets its device with its HUD apart\n");
    SplitGame g;
    for (int again = 0; again < 2; ++again) {
        g.split.Watch(g.eyes.Get(), 2 * kW, kH);
        g.Presenting();
        g.split.Presented();
        g.Scene(0xFFFF0000, 0xFF00FFFF);
        g.Hud();
        CHECK(g.Bound() != g.screen);
        g.split.LetGo();
        CHECK(g.Bound() == g.screen && g.State(D3DRS_COLORWRITEENABLE) == 7 && !g.split.Ready());
        g.screen.Reset(), g.eyes.Reset();
        CHECK(SUCCEEDED(g.gpu.device->Reset(&g.gpu.present)));
        g.gpu.device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &g.screen);
        g.eyes = g.gpu.Target(kW * 2, kH, D3DFMT_A8R8G8B8);
        g.gpu.device->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
        g.gpu.device->SetRenderState(D3DRS_LIGHTING, FALSE);
        g.gpu.device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        g.gpu.device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    }
    // With our picture bound where the scene ends in the back buffer.
    auto scene = g.gpu.Target(kW * 2, kH, D3DFMT_A8R8G8B8);
    g.split.Watch(g.eyes.Get(), 2 * kW, kH);
    g.Presenting();
    g.split.Presented();
    g.split.ScreenAsked();
    g.gpu.device->SetRenderTarget(0, scene.Get());
    const D3DVIEWPORT9 right{kW, 0, kW, kH, 0, 1};
    g.gpu.device->SetViewport(&right);
    g.gpu.device->SetRenderTarget(0, g.screen.Get());
    CHECK(g.Bound() == g.eyes);
    g.split.LetGo();
    CHECK(g.Bound() == g.screen);
    scene.Reset(), g.screen.Reset(), g.eyes.Reset();
    CHECK(SUCCEEDED(g.gpu.device->Reset(&g.gpu.present)));
}

// An engine that draws its whole frame into its back buffer once for each eye.
void TestTurns(D3DMULTISAMPLE_TYPE samples) {
    std::printf("-- each eye drawn into the back buffer, %d samples\n", static_cast<int>(samples));
    Gpu9 gpu;
    IDirect3DDevice9* const d = gpu.device.Get();
    if (samples != D3DMULTISAMPLE_NONE) {
        gpu.present.MultiSampleType = samples;
        gpu.present.SwapEffect = D3DSWAPEFFECT_DISCARD;
        CHECK(SUCCEEDED(d->Reset(&gpu.present)));
    }
    TurnsD3D9 turns;
    const auto screen = [&] {
        ComPtr<IDirect3DSurface9> s;
        d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &s);
        return s;
    };
    const auto bound = [&] {
        ComPtr<IDirect3DSurface9> s;
        d->GetRenderTarget(0, &s);
        return s;
    };
    const auto state = [&](D3DRENDERSTATETYPE type) {
        DWORD v = 0;
        d->GetRenderState(type, &v);
        return v;
    };
    const auto set = [&] {
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
    };
    const auto quad = [&](int x, D3DCOLOR colour, bool blend) {
        struct V { float x, y, z, rhw; D3DCOLOR c; };
        const float l = float(x) - 0.5f, r = l + 20;
        const V v[] = {{l, 9.5f, 0, 1, colour}, {r, 9.5f, 0, 1, colour}, {l, 19.5f, 0, 1, colour}, {r, 19.5f, 0, 1, colour}};
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, blend);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        d->BeginScene();
        CHECK(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V))));
        d->EndScene();
    };
    set();
    const auto scenes = [&] {
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF0000, 1, 0);
        turns.LeftDone(d);
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF00FFFF, 1, 0);
        const D3DVIEWPORT9 part{4, 4, 40, 30, 0, 1};
        d->SetViewport(&part);
        turns.RightDone(d);
        D3DVIEWPORT9 kept;
        d->GetViewport(&kept);
        CHECK(kept.X == 4 && kept.Width == 40);
        const D3DVIEWPORT9 all{0, 0, kW, kH, 0, 1};
        d->SetViewport(&all);
    };
    // A frame of the game's own has nothing of ours.
    d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF0000FF, 1, 0);
    CHECK(!turns.Presenting(d));
    for (int again = 0; again < 3; ++again) {
        scenes();
        CHECK(bound() != screen() && state(D3DRS_COLORWRITEENABLE) == 0xF);
        quad(10, 0x80FFFFFF, true);
        // A picture of the game's own drawn on the way keeps the game's blend, and its screen is the layer again after.
        const auto other = gpu.Target(kW, kH, D3DFMT_A8R8G8B8, samples);
        d->SetRenderTarget(0, other.Get());
        CHECK(bound() == other && state(D3DRS_COLORWRITEENABLE) == 7);
        d->SetRenderTarget(0, screen().Get());
        CHECK(bound() != screen() && state(D3DRS_COLORWRITEENABLE) == 0xF);
        quad(40, 0xFF00FF00, false);
        const auto frame = turns.Presenting(d);
        CHECK(frame.has_value());
        if (!frame) return;
        const Image eyes = gpu.Read(frame->eyes), hud = gpu.Read(frame->hud);
        CHECK(eyes.w == 2 * kW && Same(eyes.At(5, 5), {255, 0, 0, 255}) && Same(eyes.At(kW - 1, 39), {255, 0, 0, 255}));
        CHECK(Same(eyes.At(kW, 5), {0, 255, 255, 255}) && Same(eyes.At(2 * kW - 1, 39), {0, 255, 255, 255}));
        CHECK(hud.At(0, 0).a == 0 && std::abs(hud.At(15, 15).a - 128) <= 1 && std::abs(hud.At(15, 15).r - 128) <= 1);
        CHECK(Same(hud.At(45, 15), {0, 255, 0, 255}));
        D3DSURFACE_DESC desc;
        screen()->GetDesc(&desc);
        turns.ShowLeft({10, 8, kW - 10, kH - 8});
        const auto window = gpu.Target(kW, kH, desc.Format);
        CHECK(SUCCEEDED(d->StretchRect(screen().Get(), nullptr, window.Get(), nullptr, D3DTEXF_NONE)));
        CHECK(Same(gpu.Read(window.Get()).At(20, 20), {255, 0, 0, 255}));
        // The game goes on as though its back buffer had been bound all along.
        CHECK(bound() == screen() && state(D3DRS_COLORWRITEENABLE) == 7);
    }
    // The game's reticle, drawn in two goes, goes into its own picture and leaves the HUD's as it was.
    const auto depthBound = [&] {
        ComPtr<IDirect3DSurface9> s;
        d->GetDepthStencilSurface(&s);
        return s;
    };
    ComPtr<IDirect3DSurface9> depth;
    CHECK(SUCCEEDED(d->CreateDepthStencilSurface(kW, kH, D3DFMT_D24S8, samples, 0, FALSE, &depth, nullptr)));
    for (int again = 0; again < 2; ++again) {
        scenes();
        d->SetDepthStencilSurface(depth.Get());
        quad(0, 0xFFFFFFFF, false);
        const auto layer = bound();
        const auto drawn = [&](int x, D3DCOLOR colour, bool blend) {
            struct V { float x, y, z, rhw; D3DCOLOR c; };
            const float l = float(kW / 2 + x) - 0.5f, r = l + 2, t = float(kH / 2 - 1) - 0.5f, b = t + 2;
            const V v[] = {{l, t, 0, 1, colour}, {r, t, 0, 1, colour}, {l, b, 0, 1, colour}, {r, b, 0, 1, colour}};
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, blend);
            d->BeginScene();
            CHECK(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V))));
            d->EndScene();
        };
        turns.ReticleBegins(d);
        CHECK(bound() != layer && bound() != screen() && !depthBound());
        // What the game takes for its screen is the reticle's picture meanwhile.
        d->SetRenderTarget(0, screen().Get());
        drawn(-3, 0xFF0000FF, false);
        turns.ReticleDone(d);
        CHECK(bound() == layer && depthBound() == depth);
        turns.ReticleBegins(d);
        drawn(1, 0x80FFFFFF, true);
        turns.ReticleDone(d);
        const auto frame = turns.Presenting(d);
        CHECK(frame && frame->reticle && bound() == screen() && depthBound() == depth && state(D3DRS_COLORWRITEENABLE) == 7);
        if (!frame || !frame->reticle) return;
        const Image reticle = gpu.Read(frame->reticle), hud = gpu.Read(frame->hud);
        const int middle = reticle.w / 2;
        CHECK(reticle.w == reticle.h && reticle.w == kH / 4 / 2 * 2);
        CHECK(Same(reticle.At(middle - 3, middle), {0, 0, 255, 255}) && std::abs(reticle.At(middle + 1, middle).a - 128) <= 1 && reticle.At(middle, middle).a == 0);
        CHECK(hud.At(kW / 2 - 3, kH / 2).a == 0 && Same(hud.At(5, 15), {255, 255, 255, 255}));
        d->SetDepthStencilSurface(nullptr);
    }
    // Without the HUD there is no reticle, and a frame that ends within one is put right.
    turns.ReticleBegins(d);
    CHECK(bound() == screen());
    turns.ReticleDone(d);
    scenes();
    CHECK(turns.Presenting(d)->reticle == nullptr);
    scenes();
    turns.ReticleBegins(d);
    CHECK(turns.Presenting(d) && bound() == screen() && state(D3DRS_COLORWRITEENABLE) == 7);
    scenes();
    d->SetDepthStencilSurface(depth.Get());
    turns.ReticleBegins(d);
    turns.LetGo();
    CHECK(bound() == screen() && depthBound() == depth && state(D3DRS_COLORWRITEENABLE) == 7);
    d->SetDepthStencilSurface(nullptr);
    depth.Reset();
    CHECK(SUCCEEDED(d->Reset(&gpu.present)));
    set();
    // The right eye's scene without a left one, and a left one alone, are no frame.
    turns.RightDone(d);
    CHECK(bound() == screen() && !turns.Presenting(d));
    turns.LeftDone(d);
    CHECK(!turns.Presenting(d));
    // Nothing of ours stands in the way of a reset, in the middle of a HUD either.
    scenes();
    turns.LetGo();
    CHECK(state(D3DRS_COLORWRITEENABLE) == 7);
    CHECK(SUCCEEDED(d->Reset(&gpu.present)));
    set();
    scenes();
    CHECK(turns.Presenting(d).has_value());
}

// A game that draws two scenes and a HUD into its back buffer, with a depth buffer, and the scenes drawn at another size.
struct LargerGame {
    static constexpr UINT kEyeW = 100, kEyeH = 60;
    static constexpr std::array<std::size_t, 12> kSlots{30, 31, 34, 35, 39, 43, 47, 48, 64, 65, 75, 76};
    using Code = std::array<unsigned char, 8>;

    Gpu9 gpu;
    IDirect3DDevice9* const d = gpu.device.Get();
    std::vector<Code> untouched;
    TurnsD3D9 turns;

    explicit LargerGame(D3DMULTISAMPLE_TYPE samples) {
        gpu.present.MultiSampleType = samples;
        gpu.present.EnableAutoDepthStencil = TRUE;
        gpu.present.AutoDepthStencilFormat = D3DFMT_D24S8;
        Reset();
        untouched = Codes();
    }
    void Reset() {
        CHECK(SUCCEEDED(d->Reset(&gpu.present)));
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        d->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
    }
    std::vector<Code> Codes() const {
        std::vector<Code> all;
        for (const std::size_t slot : kSlots) std::memcpy(all.emplace_back().data(), (*reinterpret_cast<void***>(d))[slot], sizeof(Code));
        return all;
    }
    bool Hooked() const { return Codes() != untouched; }
    ComPtr<IDirect3DSurface9> Screen() const {
        ComPtr<IDirect3DSurface9> s;
        d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &s);
        return s;
    }
    ComPtr<IDirect3DSurface9> Bound() const {
        ComPtr<IDirect3DSurface9> s;
        d->GetRenderTarget(0, &s);
        return s;
    }
    ComPtr<IDirect3DSurface9> Depth() const {
        ComPtr<IDirect3DSurface9> s;
        d->GetDepthStencilSurface(&s);
        return s;
    }
    void View(DWORD x, DWORD y, DWORD w, DWORD h) {
        const D3DVIEWPORT9 v{x, y, w, h, 0, 1};
        CHECK(SUCCEEDED(d->SetViewport(&v)));
    }
    // Over all of the viewport.
    void Fill(D3DCOLOR colour, float z) {
        struct V { float x, y, z; D3DCOLOR c; };
        const V v[] = {{-1, 1, z, colour}, {1, 1, z, colour}, {-1, -1, z, colour}, {1, -1, z, colour}};
        d->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
        d->BeginScene();
        CHECK(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V))));
        d->EndScene();
    }
    Image Read(IDirect3DSurface9* s) {
        D3DSURFACE_DESC desc;
        s->GetDesc(&desc);
        const auto plain = gpu.Target(static_cast<int>(desc.Width), static_cast<int>(desc.Height), desc.Format);
        CHECK(SUCCEEDED(d->StretchRect(s, nullptr, plain.Get(), nullptr, D3DTEXF_NONE)));
        return gpu.Read(plain.Get());
    }
    void Scene(D3DCOLOR ground) { CHECK(SUCCEEDED(d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, ground, 1, 0))); }
    std::optional<TurnsD3D9::Pictures> Frame(const std::function<void()>& meanwhile = [] {}) {
        View(0, 0, kW, kH);
        turns.LeftBegins(d, kEyeW, kEyeH);
        Scene(0xFFFF0000);
        meanwhile();
        turns.LeftDone(d);
        Scene(0xFF00FFFF);
        turns.RightDone(d);
        return turns.Presenting(d);
    }
};

constexpr Px kLeftScene{255, 0, 0, 255}, kRightScene{0, 255, 255, 255}, kNear{0, 255, 0, 255}, kFar{255, 255, 255, 255};

void TestLargerScene(D3DMULTISAMPLE_TYPE samples) {
    std::printf("-- each eye drawn larger than the back buffer, %d samples\n", static_cast<int>(samples));
    LargerGame g(samples);
    IDirect3DDevice9* const d = g.d;
    const auto screen = g.Screen(), depth = g.Depth();
    for (int again = 0; again < 2; ++again) {
        const D3DVIEWPORT9 before{4, 4, 40, 30, 0, 1};
        d->SetViewport(&before);
        g.turns.LeftBegins(d, LargerGame::kEyeW, LargerGame::kEyeH);
        CHECK(g.Hooked() && g.Bound() != screen && g.Depth() != depth);
        D3DSURFACE_DESC desc, asked;
        g.Bound()->GetDesc(&desc), screen->GetDesc(&asked);
        CHECK(desc.Width == 100 && desc.Height == 60 && desc.MultiSampleType == asked.MultiSampleType && desc.Format == asked.Format);
        D3DVIEWPORT9 v;
        d->GetViewport(&v);
        CHECK(v.X == 4 && v.Y == 4 && v.Width == 40 && v.Height == 30);
        g.View(0, 0, kW, kH);
        g.Scene(0xFFFF0000);
        // A part of the picture, and behind it one that its depth hides.
        g.View(8, 8, 16, 8);
        g.Fill(0xFF00FF00, 0.4f);
        g.View(8, 8, 32, 8);
        g.Fill(0xFFFFFFFF, 0.6f);
        g.View(0, 0, kW, kH);
        const D3DRECT cleared{40, 20, 80, 40};
        d->Clear(1, &cleared, D3DCLEAR_TARGET, 0xFF0000FF, 1, 0);
        const RECT scissor{0, 20, 8, 40};
        d->SetScissorRect(&scissor);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        g.Fill(0xFF00FF00, 0.1f);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        RECT said{};
        d->GetScissorRect(&said);
        CHECK(said.top == 20 && said.right == 8);

        // What the game copies out of its screen, and draws with it elsewhere on the way.
        const auto copy = g.gpu.Target(16, 8);
        const RECT part{8, 8, 24, 16};
        CHECK(SUCCEEDED(d->StretchRect(screen.Get(), &part, copy.Get(), nullptr, D3DTEXF_LINEAR)));
        const Image copied = g.gpu.Read(copy.Get());
        CHECK(Same(copied.At(2, 2), kNear) && Same(copied.At(13, 5), kNear));
        const RECT where{64, 4, 72, 12};
        CHECK(SUCCEEDED(d->ColorFill(copy.Get(), nullptr, 0xFFFFFF00)) && SUCCEEDED(d->StretchRect(copy.Get(), nullptr, screen.Get(), &where, D3DTEXF_LINEAR)));
        const auto other = g.gpu.Target(kW, kH, D3DFMT_A8R8G8B8, samples);
        d->SetRenderTarget(0, other.Get());
        CHECK(g.Bound() == other && g.Depth() == depth);
        d->GetViewport(&v);
        CHECK(v.Width == kW && v.Height == kH);
        g.View(2, 2, 10, 10);
        D3DVIEWPORT9 real;
        d->GetViewport(&real);
        CHECK(real.X == 2 && real.Width == 10);
        d->SetRenderTarget(0, screen.Get());
        d->SetDepthStencilSurface(depth.Get());
        CHECK(g.Bound() != screen && g.Depth() != depth);
        d->GetViewport(&v);
        CHECK(v.X == 0 && v.Width == kW && v.Height == kH);
        g.turns.LeftDone(d);

        g.Scene(0xFF00FFFF);
        g.View(4, 4, 40, 30);
        const RECT cut{2, 4, 6, 8};
        d->SetScissorRect(&cut);
        g.turns.RightDone(d);
        d->GetScissorRect(&said);
        CHECK(said.left == 2 && said.top == 4 && said.right == 6 && said.bottom == 8);
        d->GetViewport(&v);
        CHECK(v.X == 4 && v.Width == 40 && v.Height == 30 && g.Depth() == depth);
        // The HUD, whose depth test meets nothing of the scene's.
        g.View(16, 8, 16, 8);
        g.Fill(0xFFFFFFFF, 0.9f);
        const auto frame = g.turns.Presenting(d);
        CHECK(frame.has_value() && g.Bound() == screen && g.Depth() == depth);
        if (!frame) return;
        const Image eyes = g.gpu.Read(frame->eyes), hud = g.gpu.Read(frame->hud);
        CHECK(eyes.w == 200 && eyes.h == 60 && hud.w == kW && hud.h == kH);
        CHECK(Same(eyes.At(2, 2), kLeftScene) && Same(eyes.At(98, 2), kLeftScene) && Same(eyes.At(101, 2), kRightScene) && Same(eyes.At(198, 58), kRightScene));
        // 8 to 24 across and 8 to 16 down are 10 to 30 and 12 to 24 in ours.
        CHECK(Same(eyes.At(11, 13), kNear) && Same(eyes.At(28, 22), kNear) && Same(eyes.At(8, 13), kLeftScene) && Same(eyes.At(11, 10), kLeftScene) && Same(eyes.At(11, 25), kLeftScene));
        CHECK(Same(eyes.At(32, 13), kFar) && Same(eyes.At(48, 22), kFar) && Same(eyes.At(52, 13), kLeftScene));
        CHECK(Same(eyes.At(52, 32), {0, 0, 255, 255}) && Same(eyes.At(98, 58), {0, 0, 255, 255}) && Same(eyes.At(48, 32), kLeftScene) && Same(eyes.At(52, 28), kLeftScene));
        CHECK(Same(eyes.At(8, 58), kNear) && Same(eyes.At(11, 58), kLeftScene) && Same(eyes.At(8, 28), kLeftScene));
        CHECK(Same(eyes.At(82, 8), {255, 255, 0, 255}) && Same(eyes.At(88, 16), {255, 255, 0, 255}) && Same(eyes.At(78, 8), kLeftScene) && Same(eyes.At(82, 20), kLeftScene));
        CHECK(Same(hud.At(20, 12), kFar) && hud.At(40, 12).a == 0);
        // What a HUD that blurs what is behind it reads, and then the window.
        CHECK(Same(g.Read(screen.Get()).At(40, 30), kRightScene));
        g.turns.ShowLeft({0, 0, kW, kH});
        const Image window = g.Read(screen.Get());
        CHECK(Same(window.At(12, 12), kNear) && Same(window.At(28, 12), kFar) && Same(window.At(60, 30), {0, 0, 255, 255}));
        g.turns.ShowLeft({40, 20, 80, 40});
        CHECK(Same(g.Read(screen.Get()).At(5, 5), {0, 0, 255, 255}));
    }
    // With VR off, or for 3D alone, nothing of it is on the device.
    g.turns.ScreenSized();
    CHECK(!g.Hooked());
    g.Scene(0xFFFF0000);
    g.turns.LeftDone(d);
    CHECK(g.Bound() == screen && !g.Hooked());
    g.turns.RightDone(d);
    const auto flat = g.turns.Presenting(d);
    CHECK(flat && g.gpu.Read(flat->eyes).w == 2 * kW && !g.Hooked());
}

void TestMagnified(D3DMULTISAMPLE_TYPE samples) {
    std::printf("-- what is seen through a scope, drawn into the back buffer first, %d samples\n", static_cast<int>(samples));
    LargerGame g(samples);
    IDirect3DDevice9* const d = g.d;
    auto screen = g.Screen();
    const auto scope = [&](UINT size) {
        g.turns.MagnifiedBegins(d);
        CHECK(g.Bound() == screen);
        g.Scene(0xFF0000FF);
        g.View(0, 0, kW / 2, kH);
        g.Fill(0xFF00FF00, 0.4f);
        g.View(0, 0, kW, kH);
        g.turns.MagnifiedDone(d, size);
    };
    for (const UINT size : {64u, 64u, 32u}) {
        scope(size);
        const auto frame = g.Frame();
        CHECK(frame && frame->magnified);
        if (!frame || !frame->magnified) return;
        const Image seen = g.gpu.Read(frame->magnified), eyes = g.gpu.Read(frame->eyes);
        const int s = static_cast<int>(size);
        CHECK(seen.w == s && seen.h == s && Same(seen.At(2, 2), kNear) && Same(seen.At(s / 2 - 3, s - 2), kNear));
        CHECK(Same(seen.At(s / 2 + 3, 2), {0, 0, 255, 255}) && Same(seen.At(s - 2, s - 2), {0, 0, 255, 255}));
        // Nothing of it is in the eyes.
        CHECK(Same(eyes.At(2, 2), kLeftScene) && Same(eyes.At(50, 30), kLeftScene) && Same(eyes.At(101, 2), kRightScene));
    }
    // Lines a pixel wide in a picture that is made five times as narrow are evenly grey, and not some of them.
    g.turns.MagnifiedBegins(d);
    g.Scene(0xFF000000);
    for (LONG x = 0; x < kW; x += 2) {
        const D3DRECT line{x, 0, x + 1, kH};
        d->Clear(1, &line, D3DCLEAR_TARGET, 0xFFFFFFFF, 1, 0);
    }
    g.turns.MagnifiedDone(d, kW / 5);
    const auto lines = g.Frame();
    CHECK(lines && lines->magnified);
    if (!lines || !lines->magnified) return;
    const Image grey = g.gpu.Read(lines->magnified);
    for (int x = 0; x < grey.w; ++x) CHECK(std::abs(grey.At(x, 4).r - 128) <= 2);
    // Without one the next frame has none, and nor has one after a frame that was left half way.
    CHECK(!g.Frame()->magnified);
    scope(64);
    CHECK(!g.turns.Presenting(d) && !g.Frame()->magnified);
    // The last frame was never presented: its HUD's layer is still bound where the scope's scene is to go.
    g.View(0, 0, kW, kH);
    g.turns.LeftBegins(d, LargerGame::kEyeW, LargerGame::kEyeH);
    g.turns.LeftDone(d);
    g.turns.RightDone(d);
    CHECK(g.Bound() != screen);
    scope(64);
    const auto after = g.Frame();
    CHECK(after && after->magnified && Same(g.gpu.Read(after->magnified).At(2, 2), kNear));
    // Nothing of it, nor of the steps down to it, stands in the way of a reset.
    scope(16);
    g.turns.LetGo();
    screen.Reset();
    CHECK(SUCCEEDED(d->Reset(&g.gpu.present)));
}

// What a game's full-screen effects read: a texture the back buffer's size that the scene is copied into.
void TestLargerCopies(D3DMULTISAMPLE_TYPE samples) {
    std::printf("-- the game's copies of a larger scene, %d samples\n", static_cast<int>(samples));
    LargerGame g(samples);
    IDirect3DDevice9* const d = g.d;
    const auto screen = g.Screen();
    const auto texture = [&](UINT w, UINT h) {
        ComPtr<IDirect3DTexture9> t;
        CHECK(SUCCEEDED(d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &t, nullptr)));
        return t;
    };
    const auto level = [](const ComPtr<IDirect3DTexture9>& t) {
        ComPtr<IDirect3DSurface9> s;
        t->GetSurfaceLevel(0, &s);
        return s;
    };
    const auto full = texture(kW, kH), second = texture(kW, kH), half = texture(kW / 2, kH / 2);
    const auto fullTop = level(full), secondTop = level(second), halfTop = level(half);
    // Lines a pixel wide in ours, which a copy the window's size cannot hold. Drawn where the game cannot ask for them.
    const auto lines = [&] {
        const auto ours = g.Bound();
        const auto fine = g.gpu.Target(LargerGame::kEyeW, LargerGame::kEyeH);
        for (LONG x = 0; x < static_cast<LONG>(LargerGame::kEyeW); ++x) {
            const RECT line{x, 0, x + 1, static_cast<LONG>(LargerGame::kEyeH)};
            d->ColorFill(fine.Get(), &line, x % 2 ? 0xFFFFFFFF : 0xFF000000);
        }
        CHECK(SUCCEEDED(d->StretchRect(fine.Get(), nullptr, screen.Get(), nullptr, D3DTEXF_LINEAR)));
        CHECK(g.Bound() == ours);
    };
    // Over all of the picture that is bound, a pixel for a pixel.
    const auto draw = [&](UINT w, UINT h) {
        struct V { float x, y, z, u, v; };
        const float dx = 1.0f / static_cast<float>(w), dy = 1.0f / static_cast<float>(h);
        const V v[] = {{-1 - dx, 1 + dy, 0, 0, 0}, {1 - dx, 1 + dy, 0, 1, 0}, {-1 - dx, -1 + dy, 0, 0, 1}, {1 - dx, -1 + dy, 0, 1, 1}};
        d->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        d->BeginScene();
        CHECK(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V))));
        d->EndScene();
    };
    const auto bound = [&] {
        ComPtr<IDirect3DBaseTexture9> t;
        d->GetTexture(0, &t);
        return t;
    };
    const auto sharp = [&](const std::optional<TurnsD3D9::Pictures>& frame) {
        if (!frame) return false;
        const Image eyes = g.gpu.Read(frame->eyes);
        bool all = true;
        for (int x = 2; x < 98; ++x) all = all && Same(eyes.At(x, 30), x % 2 ? Px{255, 255, 255, 255} : Px{0, 0, 0, 255});
        return all;
    };
    const RECT whole{0, 0, kW, kH};
    for (const bool boundBefore : {false, true, false}) {
        // The game may have it bound from the last time, and not say so again.
        if (boundBefore) d->SetTexture(0, full.Get());
        CHECK(sharp(g.Frame([&] {
            lines();
            CHECK(SUCCEEDED(d->StretchRect(screen.Get(), &whole, fullTop.Get(), boundBefore ? &whole : nullptr, D3DTEXF_NONE)));
            if (!boundBefore) d->SetTexture(0, full.Get());
            CHECK(bound() == full);
            g.Scene(0xFFFF0000);
            draw(LargerGame::kEyeW, LargerGame::kEyeH);
        })));
        // The game's own is bound after the scene, with the scene in it, and lets go of ours.
        CHECK(bound() == full);
        const Px grey = g.gpu.Read(fullTop.Get()).At(20, 20);
        CHECK(!Same(grey, kLeftScene) && grey.r == grey.g);
        d->SetTexture(0, nullptr);
    }
    // Copied back into the scene without being drawn.
    CHECK(sharp(g.Frame([&] {
        lines();
        d->StretchRect(screen.Get(), nullptr, fullTop.Get(), nullptr, D3DTEXF_NONE);
        g.Scene(0xFFFF0000);
        CHECK(SUCCEEDED(d->StretchRect(fullTop.Get(), &whole, screen.Get(), &whole, D3DTEXF_NONE)));
    })));
    // Two at a time, and what the game writes in one of them after.
    const auto other = g.gpu.Target(8, 8);
    d->ColorFill(other.Get(), nullptr, 0xFF00FF00);
    const auto system = [&](IDirect3DTexture9** t) { CHECK(SUCCEEDED(d->CreateTexture(kW, kH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, t, nullptr))); };
    ComPtr<IDirect3DTexture9> memory;
    ComPtr<IDirect3DSurface9> memoryTop;
    system(&memory);
    memory->GetSurfaceLevel(0, &memoryTop);
    D3DLOCKED_RECT rows{};
    CHECK(SUCCEEDED(memoryTop->LockRect(&rows, nullptr, 0)));
    for (int y = 0; y < static_cast<int>(kH); ++y)
        std::fill_n(reinterpret_cast<DWORD*>(static_cast<char*>(rows.pBits) + y * rows.Pitch), kW, 0xFF00FF00);
    memoryTop->UnlockRect();
    enum class Writes { Copy, Target, Bound, Surface, Texture, Fill };
    for (const Writes how : {Writes::Copy, Writes::Target, Writes::Bound, Writes::Surface, Writes::Texture, Writes::Fill}) {
        const auto frame = g.Frame([&] {
            lines();
            d->StretchRect(screen.Get(), nullptr, fullTop.Get(), nullptr, D3DTEXF_NONE);
            d->StretchRect(screen.Get(), nullptr, secondTop.Get(), nullptr, D3DTEXF_NONE);
            d->SetTexture(0, full.Get());
            if (how == Writes::Surface) {
                CHECK(SUCCEEDED(d->UpdateSurface(memoryTop.Get(), nullptr, fullTop.Get(), nullptr)));
            } else if (how == Writes::Texture) {
                CHECK(SUCCEEDED(memory->AddDirtyRect(nullptr)));
                CHECK(SUCCEEDED(d->UpdateTexture(memory.Get(), full.Get())));
            } else if (how == Writes::Fill) {
                CHECK(SUCCEEDED(d->ColorFill(fullTop.Get(), nullptr, 0xFF00FF00)));
            } else if (how == Writes::Bound) {
                // The scene goes in while it is the target already, and more is drawn over it.
                d->SetTexture(0, nullptr);
                d->SetRenderTarget(0, fullTop.Get());
                d->StretchRect(screen.Get(), nullptr, fullTop.Get(), nullptr, D3DTEXF_NONE);
                d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF00FF00, 1, 0);
                d->SetRenderTarget(0, screen.Get());
                d->SetTexture(0, full.Get());
            } else if (how == Writes::Target) {
                d->SetTexture(0, nullptr);
                d->SetRenderTarget(0, fullTop.Get());
                d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF00FF00, 1, 0);
                d->SetRenderTarget(0, screen.Get());
                d->SetTexture(0, full.Get());
            } else {
                d->StretchRect(other.Get(), nullptr, fullTop.Get(), nullptr, D3DTEXF_NONE);
            }
            draw(LargerGame::kEyeW, LargerGame::kEyeH);
            CHECK(bound() == full);
        });
        CHECK(frame && Same(g.gpu.Read(frame->eyes).At(50, 30), kNear));
        d->SetTexture(0, nullptr);
    }
    // A part of the scene goes into the part of the twin that it has in the game's own.
    const auto parts = g.Frame([&] {
        g.Scene(0xFFFF0000);
        d->StretchRect(screen.Get(), nullptr, fullTop.Get(), nullptr, D3DTEXF_NONE);
        g.Scene(0xFF00FF00);
        const RECT middle{40, 20, 80, 40};
        d->StretchRect(screen.Get(), &middle, fullTop.Get(), &middle, D3DTEXF_NONE);
        d->SetTexture(0, full.Get());
        draw(LargerGame::kEyeW, LargerGame::kEyeH);
    });
    CHECK(parts.has_value());
    if (parts) {
        const Image eyes = g.gpu.Read(parts->eyes);
        CHECK(Same(eyes.At(48, 40), kLeftScene) && Same(eyes.At(52, 28), kLeftScene) && Same(eyes.At(53, 33), kNear) && Same(eyes.At(98, 58), kNear));
    }
    d->SetTexture(0, nullptr);
    // The game lets go of it while it is bound.
    {
        auto brief = texture(kW, kH);
        auto briefTop = level(brief);
        CHECK(sharp(g.Frame([&] {
            lines();
            d->StretchRect(screen.Get(), nullptr, briefTop.Get(), nullptr, D3DTEXF_NONE);
            d->SetTexture(0, brief.Get());
            IDirect3DTexture9* const was = brief.Get();
            brief.Reset(), briefTop.Reset();
            CHECK(bound().Get() == was);
            draw(LargerGame::kEyeW, LargerGame::kEyeH);
        })));
        d->SetTexture(0, nullptr);
    }
    // Smaller levels that the card makes are read too, so such a one stays the game's own.
    ComPtr<IDirect3DTexture9> levels;
    if (SUCCEEDED(d->CreateTexture(kW, kH, 0, D3DUSAGE_RENDERTARGET | D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &levels, nullptr))) {
        const auto levelsTop = level(levels);
        CHECK(!sharp(g.Frame([&] {
            lines();
            d->StretchRect(screen.Get(), nullptr, levelsTop.Get(), nullptr, D3DTEXF_NONE);
            d->SetTexture(0, levels.Get());
            draw(LargerGame::kEyeW, LargerGame::kEyeH);
        })));
        d->SetTexture(0, nullptr);
    }
    // One of another size is the game's own all along.
    CHECK(g.Frame([&] {
        d->StretchRect(screen.Get(), nullptr, halfTop.Get(), nullptr, D3DTEXF_LINEAR);
        d->SetTexture(0, half.Get());
        CHECK(bound() == half);
    }).has_value());
    CHECK(Same(g.gpu.Read(halfTop.Get()).At(10, 10), kLeftScene));
    d->SetTexture(0, nullptr);
}

struct TargetFailure {
    static inline UINT rejectWidth, rejected;
    static HRESULT __stdcall Create(IDirect3DDevice9* device, UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE samples,
                                    DWORD quality, BOOL lockable, IDirect3DSurface9** surface, HANDLE* shared) {
        if (width == rejectWidth) {
            ++rejected;
            *surface = nullptr;
            return D3DERR_OUTOFVIDEOMEMORY;
        }
        return original(device, width, height, format, samples, quality, lockable, surface, shared);
    }
    static inline decltype(&Create) original;
    void* const at;

    explicit TargetFailure(IDirect3DDevice9* device) : at((*reinterpret_cast<void***>(device))[28]) {
        rejected = 0;
        CHECK(MH_CreateHook(at, reinterpret_cast<void*>(&Create), reinterpret_cast<void**>(&original)) == MH_OK);
        CHECK(MH_EnableHook(at) == MH_OK);
    }
    ~TargetFailure() { CHECK(MH_RemoveHook(at) == MH_OK); }
};

void TestLargerSceneGoes() {
    std::printf("-- what ends a larger scene\n");
    LargerGame g(D3DMULTISAMPLE_NONE);
    IDirect3DDevice9* const d = g.d;
    const auto width = [&](const std::optional<TurnsD3D9::Pictures>& frame) { return frame ? g.gpu.Read(frame->eyes).w : 0; };
    CHECK(width(g.Frame()) == 200);
    // A frame the game gives up on, and the one after.
    g.turns.LeftBegins(d, 100, 60);
    g.Scene(0xFF00FF00);
    CHECK(!g.turns.Presenting(d) && g.Bound() == g.Screen() && Same(g.Read(g.Screen().Get()).At(40, 20), kNear));
    // One that begins with another picture bound.
    {
        const auto other = g.gpu.Target(kW, kH);
        d->SetRenderTarget(0, other.Get());
        g.turns.LeftBegins(d, 100, 60);
        CHECK(g.Bound() == other);
        d->SetRenderTarget(0, g.Screen().Get());
    }
    CHECK(width(g.Frame()) == 200);
    // The device is lost, is reset to another size, and the scene is larger again after.
    {
        const LostDevice lost(d);
        CHECK(!g.Frame());
    }
    CHECK(width(g.Frame()) == 200);
    g.turns.LeftBegins(d, 100, 60);
    g.turns.LetGo();
    CHECK(!g.Hooked());
    g.gpu.present.BackBufferWidth = 64, g.gpu.present.BackBufferHeight = 48;
    g.Reset();
    CHECK(width(g.Frame()) == 200 && g.gpu.Read(g.Screen().Get()).w == 64);
    g.gpu.present.BackBufferWidth = kW, g.gpu.present.BackBufferHeight = kH;
    g.turns.LetGo();
    g.Reset();
    // The size of the window needs none of it.
    g.turns.LeftBegins(d, kW, kH);
    CHECK(!g.Hooked() && g.Bound() == g.Screen());
    CHECK(width(g.Frame()) == 200);

    // What it cannot follow. The frame is whole all the same, and the next are the window's size until it starts afresh.
    ComPtr<IDirect3DSurface9> second;
    CHECK(SUCCEEDED(d->CreateDepthStencilSurface(kW, kH, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &second, nullptr)));
    const auto depth = g.Depth();
    const auto copied = g.gpu.Target(kW, kH), another = g.gpu.Target(kW, kH);
    const std::function<void()> strange[] = {
        [&] {
            d->SetDepthStencilSurface(second.Get());
            CHECK(g.Bound() == g.Screen() && g.Depth() == second);
            d->SetDepthStencilSurface(depth.Get());
        },
        [&] {
            d->SetRenderTarget(1, copied.Get());
            CHECK(g.Bound() == g.Screen() && g.Depth() == depth);
            d->SetRenderTarget(1, nullptr);
        },
        // A deferred renderer, with a depth buffer of its own for its own pictures.
        [&] {
            d->SetRenderTarget(0, copied.Get());
            d->SetDepthStencilSurface(second.Get());
            d->SetRenderTarget(1, another.Get());
            CHECK(g.Bound() == copied && g.Depth() == second);
            d->SetRenderTarget(1, nullptr);
            d->SetRenderTarget(0, g.Screen().Get());
            d->SetDepthStencilSurface(depth.Get());
            CHECK(g.Bound() == g.Screen() && g.Depth() == depth);
        },
        [&] {
            d->StretchRect(depth.Get(), nullptr, second.Get(), nullptr, D3DTEXF_NONE);
            CHECK(g.Bound() == g.Screen() && g.Depth() == depth);
        },
    };
    for (const auto& does : strange) {
        const auto broken = g.Frame(does);
        CHECK(width(broken) == 200);
        if (broken) {
            const Image eyes = g.gpu.Read(broken->eyes);
            CHECK(Same(eyes.At(50, 30), kLeftScene) && Same(eyes.At(150, 30), kRightScene));
        }
        CHECK(width(g.Frame()) == 2 * kW && width(g.Frame()) == 2 * kW);
        g.turns.ScreenSized();
        CHECK(width(g.Frame()) == 200);
    }
    // Several smaller pictures of the game's own are no scene.
    const auto half1 = g.gpu.Target(kW / 2, kH / 2), half2 = g.gpu.Target(kW / 2, kH / 2);
    CHECK(width(g.Frame([&] {
        d->SetRenderTarget(0, half1.Get());
        d->SetRenderTarget(1, half2.Get());
        d->SetRenderTarget(1, nullptr);
        d->SetRenderTarget(0, g.Screen().Get());
        d->SetDepthStencilSurface(depth.Get());
    })) == 200);
    // A scene that can be drawn, with no room for both eyes side by side.
    TargetFailure failure(d);
    TargetFailure::rejectWidth = 240;
    g.turns.LeftBegins(d, 120, 64);
    CHECK(TargetFailure::rejected == 1);
    CHECK(g.Bound() == g.Screen() && g.Depth() == depth);
    CHECK(width(g.Frame()) == 2 * kW);
    g.turns.ScreenSized();
    // One that no picture can be made for.
    TargetFailure::rejectWidth = 128;
    g.turns.LeftBegins(d, 128, 64);
    CHECK(TargetFailure::rejected == 2);
    CHECK(g.Bound() == g.Screen() && g.Depth() == depth);
    CHECK(width(g.Frame()) == 2 * kW);
}

// Both eyes in one picture and the HUD in another, from the engine to the screen.
void TestTookAll() {
    std::printf("-- both eyes in one picture\n");
    Game g("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    const auto eyes = g.gpu.Target(kW * 2, kH);
    const RECT l{0, 0, kW, kH}, r{kW, 0, kW * 2, kH};
    g.gpu.device->ColorFill(eyes.Get(), &l, D3DCOLOR_XRGB(kRed.r, kRed.g, kRed.b));
    g.gpu.device->ColorFill(eyes.Get(), &r, D3DCOLOR_XRGB(kBlue.r, kBlue.g, kBlue.b));
    Image hud(kW, kH);
    for (int x = 0; x < kW; ++x)
        for (int y = 0; y < kH; ++y) hud.Set(x, y, y < 4 ? kWhite : Px{0, 0, 0, 0});
    const std::optional<Plan> plan = g.presenter->Begin(1.0);
    CHECK(plan.has_value());
    if (!plan) return;
    g.presenter->TookAll(g.gpu.device.Get(), eyes.Get(), g.gpu.Surface(hud).Get(), plan->slot);
    CHECK(g.Show());
    const Image i = g.Screen();
    CHECK(Same(i.At(20, 20), kRed) && Same(i.At(60, 20), kBlue) && Same(i.At(20, 1), kWhite) && Same(i.At(60, 1), kWhite));
    CHECK(g.presenter->Failure().empty());
}

// The game draws in the top left of its back buffer alone, and shows that.
void TestPresentPart() {
    std::printf("-- both eyes into a part of the back buffer\n");
    Game g("Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    constexpr LONG kAcross = 40, kDown = 20;
    IDirect3DDevice9* const d = g.gpu.device.Get();
    const auto eyes = g.gpu.Target(kAcross * 2, kDown);
    const RECT l{0, 0, kAcross, kDown}, r{kAcross, 0, kAcross * 2, kDown};
    d->ColorFill(eyes.Get(), &l, D3DCOLOR_XRGB(kRed.r, kRed.g, kRed.b));
    d->ColorFill(eyes.Get(), &r, D3DCOLOR_XRGB(kBlue.r, kBlue.g, kBlue.b));
    const auto outside = [](const Image& i) { return Same(i.At(kAcross, 10), kGreen) && Same(i.At(10, kDown), kGreen) && Same(i.At(kW - 1, kH - 1), kGreen); };
    const std::optional<Plan> plan = g.presenter->Begin(1.0);
    CHECK(plan.has_value());
    if (!plan) return;
    g.Paint(kGreen);
    g.presenter->TookAll(d, eyes.Get(), g.gpu.Surface(Image(kAcross, kDown, {0, 0, 0, 0})).Get(), plan->slot);
    CHECK(g.presenter->Present(d, {}, SIZE{kAcross, kDown}));
    Image i = g.Screen();
    CHECK(Same(i.At(1, 1), kRed) && Same(i.At(18, 18), kRed) && Same(i.At(22, 1), kBlue) && Same(i.At(38, 18), kBlue) && outside(i));
    // A flat frame is that part of the picture twice.
    g.Paint(kGreen);
    g.Fill({0, 0, kAcross / 2, kDown}, kRed);
    g.Fill({kAcross / 2, 0, kAcross, kDown}, kBlue);
    CHECK(g.presenter->Present(d, {}, SIZE{kAcross, kDown}));
    i = g.Screen();
    CHECK(Same(i.At(4, 10), kRed) && Same(i.At(15, 10), kBlue) && Same(i.At(24, 10), kRed) && Same(i.At(35, 10), kBlue) && outside(i));
    CHECK(g.presenter->Failure().empty());
}

// A Direct3D 9Ex game on this machine's own graphics card, as the software renderer shares nothing with Direct3D 11.
struct GameEx {
    ComPtr<IDirect3D9Ex> d3d;
    ComPtr<IDirect3DDevice9Ex> device;

    bool Made() {
        ComPtr<ID3D11Device> card;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &card, nullptr, nullptr))) return false;
        if (FAILED(Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d))) return false;
        // Microsoft's own is the software renderer again.
        D3DADAPTER_IDENTIFIER9 adapter{};
        if (FAILED(d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &adapter)) || adapter.VendorId == 0x1414) return false;
        D3DPRESENT_PARAMETERS present{};
        present.Windowed = TRUE;
        present.SwapEffect = D3DSWAPEFFECT_DISCARD;
        present.BackBufferWidth = kW, present.BackBufferHeight = kH;
        present.hDeviceWindow = GetDesktopWindow();
        return SUCCEEDED(d3d->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, present.hDeviceWindow,
                                             D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE | D3DCREATE_NOWINDOWCHANGES, &present, nullptr, &device));
    }
};

void NoCard() {
    ++uht::test::g_skips;
    std::printf("skipped: this machine has no graphics card to share pictures on\n");
}

ComPtr<IDirect3DSurface9> Plain(IDirect3DDevice9* device, int w, int h, Px p, D3DMULTISAMPLE_TYPE samples = D3DMULTISAMPLE_NONE) {
    ComPtr<IDirect3DSurface9> t;
    uht::test::Must(device->CreateRenderTarget(static_cast<UINT>(w), static_cast<UINT>(h), D3DFMT_A8R8G8B8, samples, 0, FALSE, &t, nullptr), "CreateRenderTarget");
    const D3DCOLOR c = D3DCOLOR_ARGB(p.a, p.r, p.g, p.b);
    if (samples == D3DMULTISAMPLE_NONE) {
        // Two colours, so that a picture on its head or beside its place is seen.
        const RECT top{0, 0, w, h / 4};
        device->ColorFill(t.Get(), nullptr, c);
        device->ColorFill(t.Get(), &top, D3DCOLOR_ARGB(77, 10, 20, 30));
    } else {
        ComPtr<IDirect3DSurface9> had;
        device->GetRenderTarget(0, &had);
        device->SetRenderTarget(0, t.Get());
        device->Clear(0, nullptr, D3DCLEAR_TARGET, c, 0, 0);
        device->SetRenderTarget(0, had.Get());
    }
    return t;
}

// What the bridge brings out, as Read would have it: its bytes are blue first.
Image Brought(const BridgeD3D9& bridge, std::size_t which) {
    Gpu ours;
    ours.device = bridge.Device11();
    ours.context = bridge.Context11();
    Image i = ours.Read(bridge.Picture(which));
    for (auto& p : i.px) std::swap(p[0], p[2]);
    return i;
}

void CheckCarried(BridgeD3D9& bridge, IDirect3DDevice9* device) {
    CHECK(!bridge.Picture(0));
    std::optional<Px> before;
    int beforeW = 0, beforeH = 0;
    for (int frame = 0; frame < 9; ++frame) {
        const Px p{20 + frame * 25, 240 - frame * 25, frame * 7, 200};
        // It grows in the middle, as with a new size of window or eye.
        const int w = frame < 5 ? 64 : 96, h = frame < 3 ? 32 : 40;
        const auto screen = Plain(device, w, h, p), eyes = Plain(device, w * 2, 48, {p.g, p.r, p.b, 255});
        const auto glass = Plain(device, w, 16, {p.b, p.g, p.r, 255}, D3DMULTISAMPLE_4_SAMPLES);
        // Every other frame has no glass, as SharedD3D9 takes turns with its textures.
        bridge.Carry({screen.Get(), eyes.Get(), nullptr, frame % 2 ? glass.Get() : nullptr});
        CHECK((bridge.Picture(0) != nullptr) == before.has_value());
        if (before) {
            const Px b = *before;
            const Image one = Brought(bridge, 0), two = Brought(bridge, 1);
            CHECK(one.w == beforeW && one.h == beforeH && two.w == beforeW * 2 && two.h == 48);
            CHECK(Same(one.At(beforeW / 2, 20), b) && one.At(3, 20).a == 200 && Same(one.At(beforeW / 2, 2), {10, 20, 30}) && one.At(3, 2).a == 77);
            CHECK(Same(two.At(beforeW, 40), {b.g, b.r, b.b}));
            CHECK(!bridge.Picture(2) && (bridge.Picture(3) != nullptr) == (frame % 2 == 0));
            if (bridge.Picture(3)) CHECK(Same(Brought(bridge, 3).At(5, 5), {b.b, b.g, b.r}));
        }
        before = p, beforeW = w, beforeH = h;
    }
}

void TestBridge() {
    std::printf("-- a game's pictures on their way to Direct3D 11\n");
    {
        // The software renderer, whose device is no Ex one.
        Gpu9 gpu;
        BridgeD3D9 bridge(gpu.device.Get(), D3D_DRIVER_TYPE_WARP, BridgeD3D9::Order::Theirs, BridgeD3D9::Way::Shared);
        CHECK(!bridge.Shares());
        CheckCarried(bridge, gpu.device.Get());
    }
    {
        // A screen with no alpha, whatever is in its place: Direct3D 11 reads it as 1.
        Gpu9 gpu;
        BridgeD3D9 bridge(gpu.device.Get(), D3D_DRIVER_TYPE_WARP, BridgeD3D9::Order::Theirs, BridgeD3D9::Way::Shared);
        Image seen(16, 8);
        for (int y = 0; y < seen.h; ++y)
            for (int x = 0; x < seen.w; ++x) seen.Set(x, y, {10, 120, 230, 0});
        const auto screen = gpu.Surface(seen, D3DFMT_X8R8G8B8);
        for (int frame = 0; frame < 2; ++frame) bridge.Carry({screen.Get()});
        CHECK(Same(Brought(bridge, 0).At(5, 5), {10, 120, 230}));
        D3D11_TEXTURE2D_DESC desc;
        bridge.Picture(0)->GetDesc(&desc);
        CHECK(desc.Format == DXGI_FORMAT_B8G8R8X8_UNORM && RawFormat(desc.Format) == DXGI_FORMAT_B8G8R8X8_UNORM);
    }
    GameEx game;
    if (!game.Made()) return NoCard();
    {
        BridgeD3D9 bridge(game.device.Get(), D3D_DRIVER_TYPE_HARDWARE, BridgeD3D9::Order::Theirs);
        CHECK(!bridge.Shares());
        CheckCarried(bridge, game.device.Get());
    }
    {
        // Not on the card that the game draws on.
        BridgeD3D9 bridge(game.device.Get(), D3D_DRIVER_TYPE_WARP, BridgeD3D9::Order::Theirs, BridgeD3D9::Way::Shared);
        CHECK(!bridge.Shares());
        CheckCarried(bridge, game.device.Get());
    }
    BridgeD3D9 bridge(game.device.Get(), D3D_DRIVER_TYPE_HARDWARE, BridgeD3D9::Order::Theirs, BridgeD3D9::Way::Shared);
    CHECK(bridge.Shares());
    CheckCarried(bridge, game.device.Get());
    CHECK(bridge.Shares());
    CHECK(Throws([&] { BridgeD3D9(game.device.Get(), D3D_DRIVER_TYPE_HARDWARE, BridgeD3D9::Order::RedLast, BridgeD3D9::Way::Shared); }));
}

// Answers for a graphics card that is behind, and notes what was done meanwhile.
struct Slow {
    using Get9 = HRESULT(__stdcall*)(IDirect3DQuery9*, void*, DWORD, DWORD);
    using Get11 = HRESULT(__stdcall*)(ID3D11DeviceContext*, ID3D11Asynchronous*, void*, UINT, UINT);
    using Copy = HRESULT(__stdcall*)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE);
    static inline Get9 get9 = nullptr;
    static inline Get11 get11 = nullptr;
    static inline Copy copy = nullptr;
    static inline int left9 = 0, left11 = 0, copiesWhileRead = 0;
    static HRESULT __stdcall Slow9(IDirect3DQuery9* q, void* to, DWORD size, DWORD flags) { return left9 > 0 ? --left9, S_FALSE : get9(q, to, size, flags); }
    static HRESULT __stdcall Slow11(ID3D11DeviceContext* c, ID3D11Asynchronous* q, void* to, UINT size, UINT flags) {
        return left11 > 0 ? --left11, S_FALSE : get11(c, q, to, size, flags);
    }
    static HRESULT __stdcall Copied(IDirect3DDevice9* d, IDirect3DSurface9* a, const RECT* r, IDirect3DSurface9* b, const RECT* s, D3DTEXTUREFILTERTYPE f) {
        copiesWhileRead += left11 > 0;
        return copy(d, a, r, b, s, f);
    }
};

void TestBridgeWaits() {
    std::printf("-- a graphics card that is behind with a shared picture\n");
    GameEx game;
    if (!game.Made()) return NoCard();
    IDirect3DDevice9* const device = game.device.Get();
    BridgeD3D9 bridge(device, D3D_DRIVER_TYPE_HARDWARE, BridgeD3D9::Order::Theirs, BridgeD3D9::Way::Shared);
    const auto picture = Plain(device, 64, 32, kRed);
    for (int i = 0; i < 4; ++i) bridge.Carry({picture.Get()});
    ComPtr<IDirect3DQuery9> query;
    CHECK(SUCCEEDED(device->CreateQuery(D3DQUERYTYPE_EVENT, &query)));
    void* const at[] = {(*reinterpret_cast<void***>(query.Get()))[7], (*reinterpret_cast<void***>(bridge.Context11()))[29], (*reinterpret_cast<void***>(device))[34]};
    CHECK(MH_CreateHook(at[0], reinterpret_cast<void*>(&Slow::Slow9), reinterpret_cast<void**>(&Slow::get9)) == MH_OK);
    CHECK(MH_CreateHook(at[1], reinterpret_cast<void*>(&Slow::Slow11), reinterpret_cast<void**>(&Slow::get11)) == MH_OK);
    CHECK(MH_CreateHook(at[2], reinterpret_cast<void*>(&Slow::Copied), reinterpret_cast<void**>(&Slow::copy)) == MH_OK);
    for (void* const a : at) CHECK(MH_EnableHook(a) == MH_OK);
    Slow::left9 = 50, Slow::left11 = 0;
    bridge.Carry({picture.Get()});
    CHECK(Slow::left9 == 0 && bridge.Picture(0));
    Slow::left11 = 50;
    bridge.Carry({picture.Get()});
    CHECK(Slow::left11 == 0 && Slow::copiesWhileRead == 0 && bridge.Picture(0));
    CHECK(bridge.Shares());

    // One that never finishes does not hold the game, and the pictures go on by way of memory.
    for (int* const left : {&Slow::left9, &Slow::left11}) {
        BridgeD3D9 stuck(device, D3D_DRIVER_TYPE_HARDWARE, BridgeD3D9::Order::Theirs, BridgeD3D9::Way::Shared);
        for (int i = 0; i < 4; ++i) stuck.Carry({picture.Get()});
        CHECK(stuck.Shares());
        const ULONGLONG began = GetTickCount64();
        *left = INT_MAX;
        stuck.Carry({picture.Get()});
        *left = 0;
        CHECK(GetTickCount64() - began < 10000 && !stuck.Shares());
        stuck.Carry({picture.Get()});
        CHECK(stuck.Picture(0) && Same(Brought(stuck, 0).At(5, 20), kRed));
    }
    for (void* const a : at) MH_RemoveHook(a);
}

HRESULT __stdcall Gone(ID3D11Device*) { return DXGI_ERROR_DEVICE_REMOVED; }
HRESULT __stdcall NoAnswer(ID3D11DeviceContext*, ID3D11Asynchronous*, void*, UINT, UINT) { return DXGI_ERROR_DEVICE_REMOVED; }

void TestBridgeDeviceGone() {
    std::printf("-- the Direct3D 11 device goes while pictures are shared with it\n");
    GameEx game;
    if (!game.Made()) return NoCard();
    IDirect3DDevice9* const device = game.device.Get();
    BridgeD3D9 bridge(device, D3D_DRIVER_TYPE_HARDWARE, BridgeD3D9::Order::Theirs, BridgeD3D9::Way::Shared);
    const auto picture = Plain(device, 64, 32, kRed);
    for (int i = 0; i < 4; ++i) bridge.Carry({picture.Get()});
    ComPtr<ID3D11Device> device11;
    bridge.Context11()->GetDevice(&device11);
    void* const at[] = {(*reinterpret_cast<void***>(bridge.Context11()))[29], (*reinterpret_cast<void***>(device11.Get()))[39]};
    CHECK(MH_CreateHook(at[0], reinterpret_cast<void*>(&NoAnswer), nullptr) == MH_OK && MH_CreateHook(at[1], reinterpret_cast<void*>(&Gone), nullptr) == MH_OK);
    for (void* const a : at) CHECK(MH_EnableHook(a) == MH_OK);
    CHECK(device11->GetDeviceRemovedReason() == DXGI_ERROR_DEVICE_REMOVED);
    CHECK(Throws([&] { bridge.Carry({picture.Get()}); }));
    for (void* const a : at) MH_RemoveHook(a);
    CHECK(bridge.Shares());
}

HRESULT g_state = D3D_OK;
HRESULT __stdcall State(IDirect3DDevice9Ex*, HWND) { return g_state; }

void TestLostEx() {
    std::printf("-- what has become of a Direct3D 9Ex device\n");
    GameEx game;
    if (!game.Made()) return NoCard();
    IDirect3DDevice9* const device = game.device.Get();
    CHECK(!d3d9::Lost(device));
    void* const at = (*reinterpret_cast<void***>(device))[128];
    CHECK(MH_CreateHook(at, reinterpret_cast<void*>(&State), nullptr) == MH_OK && MH_EnableHook(at) == MH_OK);
    for (const HRESULT lost : {D3DERR_DEVICELOST, D3DERR_DEVICEHUNG}) {
        g_state = lost;
        CHECK(d3d9::Lost(device) && device->TestCooperativeLevel() == D3D_OK);
    }
    // One that is covered, or whose card is gone for good, does not come back by a reset.
    for (const HRESULT not_ : {S_PRESENT_OCCLUDED, S_PRESENT_MODE_CHANGED, D3DERR_DEVICEREMOVED, D3D_OK}) {
        g_state = not_;
        CHECK(!d3d9::Lost(device));
    }
    MH_RemoveHook(at);
}

HRESULT __stdcall NoTexture(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*) { return D3DERR_OUTOFVIDEOMEMORY; }

void TestBridgeStopsSharing() {
    std::printf("-- a picture that can be shared no more goes by way of memory\n");
    GameEx game;
    if (!game.Made()) return NoCard();
    IDirect3DDevice9* const device = game.device.Get();
    BridgeD3D9 bridge(device, D3D_DRIVER_TYPE_HARDWARE, BridgeD3D9::Order::Theirs, BridgeD3D9::Way::Shared);
    const auto narrow = Plain(device, 64, 32, kRed), wide = Plain(device, 128, 32, kBlue);
    bridge.Carry({narrow.Get()});
    bridge.Carry({narrow.Get()});
    CHECK(bridge.Shares() && bridge.Picture(0));
    void* const create = (*reinterpret_cast<void***>(device))[23];
    CHECK(MH_CreateHook(create, reinterpret_cast<void*>(&NoTexture), nullptr) == MH_OK && MH_EnableHook(create) == MH_OK);
    bridge.Carry({wide.Get()});
    MH_RemoveHook(create);
    CHECK(!bridge.Shares() && !bridge.Picture(0));
    bridge.Carry({wide.Get()});
    CHECK(bridge.Picture(0) && Same(Brought(bridge, 0).At(100, 20), kBlue));

    // The publisher leaves out the frame that was on its way.
    const uht::vr::ViewReader view;
    uht::vr::PublisherD3D9 publisher(device, D3D_DRIVER_TYPE_HARDWARE, view, BridgeD3D9::Way::Shared);
    publisher.Show({}, {narrow.Get()});
    publisher.Show({}, {narrow.Get()});
    CHECK(MH_CreateHook(create, reinterpret_cast<void*>(&NoTexture), nullptr) == MH_OK && MH_EnableHook(create) == MH_OK);
    publisher.Show({}, {wide.Get()});
    MH_RemoveHook(create);
    publisher.Show({}, {wide.Get()});
}

volatile HRESULT g_resetReturns = D3D_OK;
int g_heardResets = 0;

__declspec(noinline) HRESULT STDMETHODCALLTYPE GameReset(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*) { return g_resetReturns; }

void TestResetFailureIsLogged() {
    std::printf("-- a Direct3D 9 Reset that fails is written down once, and so is the one that works after it\n");
    void* methods[uht::d3d9_reset::kResetSlot + 1]{};
    methods[uht::d3d9_reset::kResetSlot] = reinterpret_cast<void*>(&GameReset);
    void** object = methods;
    auto* const device = reinterpret_cast<IDirect3DDevice9*>(&object);
    const std::filesystem::path file = std::filesystem::temp_directory_path() / ("uht_reset_" + std::to_string(GetCurrentProcessId()) + ".log");
    cameraunlock::logging::Open(file.wstring());
    uht::d3d9_reset::Listen(device, [](IDirect3DDevice9*, D3DPRESENT_PARAMETERS*) { ++g_heardResets; });
    const auto reset = [&](HRESULT returns) {
        g_resetReturns = returns;
        CHECK((*reinterpret_cast<HRESULT(STDMETHODCALLTYPE* volatile*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*)>(&methods[uht::d3d9_reset::kResetSlot]))(device, nullptr) == returns);
    };
    for (const HRESULT returns : {D3D_OK, D3DERR_INVALIDCALL, D3DERR_INVALIDCALL, D3DERR_DEVICELOST, D3D_OK, D3D_OK, D3DERR_INVALIDCALL}) reset(returns);
    cameraunlock::logging::Close();
    CHECK(g_heardResets == 7);
    std::ifstream in(file);
    std::vector<std::string> said;
    for (std::string line; std::getline(in, line);)
        if (const auto at = line.find("d3d9: "); at != std::string::npos) said.push_back(line.substr(at, line.find_last_not_of("\r\n") + 1 - at));
    in.close();
    std::filesystem::remove(file);
    CHECK((said == std::vector<std::string>{"d3d9: Reset returned 0x8876086C", "d3d9: Reset returned 0x88760868", "d3d9: Reset works again",
                                            "d3d9: Reset returned 0x8876086C"}));
}

// A game that has the screen to itself. Its window is a real one, on a desktop where no one sees it, and nothing can be
// presented there: of its device there is what is asked about how it presents, and each Reset is written down.
struct FullscreenGame {
    void* chainMethods[10]{};
    void* deviceMethods[23]{};
    void** chain = chainMethods;
    void** object = deviceMethods;
    D3DPRESENT_PARAMETERS own{};      // the copy it resets with
    D3DPRESENT_PARAMETERS current{};  // what the last Reset that worked was given
    HRESULT windowed = D3D_OK;        // what a Reset into a window comes to
    int resets = 0;
    bool noMonitor = false;
    bool noRamp = false;
    HWND window = nullptr;
    ComPtr<IDirect3D9> d3d;

    FullscreenGame(UINT width, UINT height);
    ~FullscreenGame();
    IDirect3DDevice9* Device() { return reinterpret_cast<IDirect3DDevice9*>(&object); }
    // As a game calls them: through the table.
    HRESULT Test() { return Method<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*)>(3)(Device()); }
    HRESULT Reset() { return Method<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*)>(uht::d3d9_reset::kResetSlot)(Device(), &own); }
    template <class Fn>
    Fn Method(std::size_t slot) {
        return reinterpret_cast<Fn>(*const_cast<void* volatile*>(&deviceMethods[slot]));
    }
    RECT Client() const {
        RECT r{};
        GetClientRect(window, &r);
        return r;
    }
}* g_fullscreenGame = nullptr;

__declspec(noinline) HRESULT STDMETHODCALLTYPE TestIt(IDirect3DDevice9*) { return g_fullscreenGame->window ? D3D_OK : E_FAIL; }
__declspec(noinline) HRESULT STDMETHODCALLTYPE ResetIt(IDirect3DDevice9*, D3DPRESENT_PARAMETERS* p) {
    ++g_fullscreenGame->resets;
    if (p->Windowed && FAILED(g_fullscreenGame->windowed)) return g_fullscreenGame->windowed;
    g_fullscreenGame->current = *p;
    return D3D_OK;
}
HRESULT STDMETHODCALLTYPE GiveDirect3D(IDirect3DDevice9*, IDirect3D9** d3d) { return g_fullscreenGame->d3d.CopyTo(d3d); }
HRESULT STDMETHODCALLTYPE GiveCreation(IDirect3DDevice9*, D3DDEVICE_CREATION_PARAMETERS* p) {
    if (g_fullscreenGame->noMonitor) return D3DERR_INVALIDCALL;
    *p = {D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, g_fullscreenGame->window, 0};
    return D3D_OK;
}
HRESULT STDMETHODCALLTYPE GiveChain(IDirect3DDevice9*, UINT, IDirect3DSwapChain9** chain) {
    *chain = reinterpret_cast<IDirect3DSwapChain9*>(&g_fullscreenGame->chain);
    return D3D_OK;
}
__declspec(noinline) void STDMETHODCALLTYPE SetRamp(IDirect3DDevice9*, UINT, DWORD, const D3DGAMMARAMP*) { ++g_fullscreenGame->resets, --g_fullscreenGame->resets; }
void STDMETHODCALLTYPE GiveRamp(IDirect3DDevice9*, UINT, D3DGAMMARAMP* ramp) {
    for (WORD(&channel)[256] : {std::ref(ramp->red), std::ref(ramp->green), std::ref(ramp->blue)})
        for (int i = 0; i < 256; ++i) channel[i] = static_cast<WORD>(g_fullscreenGame->noRamp ? i : i * 257);
}
ULONG STDMETHODCALLTYPE ReleaseChain(IUnknown*) { return 1; }
HRESULT STDMETHODCALLTYPE GivePresent(IDirect3DSwapChain9*, D3DPRESENT_PARAMETERS* p) {
    *p = g_fullscreenGame->current;
    return D3D_OK;
}

FullscreenGame::FullscreenGame(UINT width, UINT height) {
    d3d.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    if (!d3d) throw std::runtime_error("no Direct3D 9");
    deviceMethods[3] = reinterpret_cast<void*>(&TestIt);
    deviceMethods[6] = reinterpret_cast<void*>(&GiveDirect3D);
    deviceMethods[9] = reinterpret_cast<void*>(&GiveCreation);
    deviceMethods[14] = reinterpret_cast<void*>(&GiveChain);
    deviceMethods[uht::d3d9_reset::kResetSlot] = reinterpret_cast<void*>(&ResetIt);
    deviceMethods[21] = reinterpret_cast<void*>(&SetRamp);
    deviceMethods[22] = reinterpret_cast<void*>(&GiveRamp);
    chainMethods[2] = reinterpret_cast<void*>(&ReleaseChain);
    chainMethods[9] = reinterpret_cast<void*>(&GivePresent);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"uht-fullscreen-game";
    RegisterClassExW(&wc);
    window = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 10, 10, 200, 150, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) throw std::runtime_error("no window for the game");
    own.SwapEffect = D3DSWAPEFFECT_DISCARD;
    own.BackBufferFormat = D3DFMT_X8R8G8B8;
    own.BackBufferCount = 1;
    own.BackBufferWidth = width;
    own.BackBufferHeight = height;
    own.hDeviceWindow = window;
    own.MultiSampleType = D3DMULTISAMPLE_4_SAMPLES;
    own.FullScreen_RefreshRateInHz = 144;
    own.PresentationInterval = D3DPRESENT_INTERVAL_TWO;
    current = own;
    g_fullscreenGame = this;
}
FullscreenGame::~FullscreenGame() {
    DestroyWindow(window);
    g_fullscreenGame = nullptr;
}

template <class F>
void OnAnotherDesktop(F&& f) {
    const HDESK desktop = CreateDesktopW((L"uht-test-" + std::to_wstring(GetCurrentProcessId())).c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) throw std::runtime_error("no desktop for the test");
    std::exception_ptr failed;
    std::thread([&] {
        try {
            if (!SetThreadDesktop(desktop)) throw std::runtime_error("the test's desktop could not be used");
            f();
        } catch (...) {
            failed = std::current_exception();
        }
    }).join();
    CloseDesktop(desktop);
    if (failed) std::rethrow_exception(failed);
}

void TestFullscreenBecomesAWindow() {
    std::printf("-- a game that has the screen to itself is put in a borderless window over it by a Reset of its own\n");
    namespace borderless = uht::d3d9_borderless;
    OnAnotherDesktop([] {
        const LONG across = GetSystemMetrics(SM_CXSCREEN), high = GetSystemMetrics(SM_CYSCREEN);
        // Square, so that there is black beside it on any screen that is not.
        FullscreenGame game(256, 256);
        IDirect3DDevice9* const d = game.Device();
        const HWND other = reinterpret_cast<HWND>(0x1234);
        CHECK(game.Test() == D3D_OK && borderless::Target(d, nullptr) == nullptr);
        borderless::Start(d);
        // It is asked for until the game does it, and frames shown till then go where they went.
        // Lost first, as a device is: that is when a game lets go of what a Reset cannot keep.
        CHECK(game.Test() == D3DERR_DEVICELOST && borderless::Target(d, nullptr) == nullptr && game.Test() == D3DERR_DEVICELOST);
        Sleep(300);
        CHECK(game.Test() == D3DERR_DEVICENOTRESET && game.Test() == D3DERR_DEVICENOTRESET);
        CHECK(game.Reset() == D3D_OK && game.Test() == D3D_OK);
        CHECK(game.current.Windowed && game.current.FullScreen_RefreshRateInHz == 0 && game.current.PresentationInterval == D3DPRESENT_INTERVAL_ONE);
        CHECK(game.current.BackBufferWidth == 256 && game.current.BackBufferHeight == 256 && game.current.BackBufferFormat == D3DFMT_X8R8G8B8);
        CHECK(game.current.MultiSampleType == D3DMULTISAMPLE_4_SAMPLES && game.current.SwapEffect == D3DSWAPEFFECT_DISCARD);

        const HWND picture = borderless::Target(d, nullptr);
        CHECK(picture && GetParent(picture) == game.window && !IsWindowEnabled(picture));
        const LONG_PTR style = GetWindowLongPtrW(game.window, GWL_STYLE);
        CHECK((style & WS_CAPTION) == 0 && (style & WS_POPUP) && !(GetWindowLongPtrW(game.window, GWL_EXSTYLE) & WS_EX_TOPMOST));
        CHECK(game.Client().right == across && game.Client().bottom == high);
        RECT inside{};
        GetClientRect(picture, &inside);
        CHECK(inside.right == (std::min)(across, high) && inside.bottom == inside.right);
        // A window the game names itself is the game's business.
        CHECK(borderless::Target(d, other) == other && borderless::Target(d, nullptr) == picture);

        // A mode picked in its options, of the screen's shape: nothing is beside the picture.
        game.own.Windowed = FALSE;
        game.own.BackBufferWidth = static_cast<UINT>(across);
        game.own.BackBufferHeight = static_cast<UINT>(high);
        CHECK(game.Reset() == D3D_OK && game.current.Windowed);
        CHECK(borderless::Target(d, nullptr) == nullptr && !IsWindow(picture) && game.Client().right == across);
    });
}

void TestFullscreenGivenBack() {
    std::printf("-- a game whose device does not reset into a window has its fullscreen back in the same Reset\n");
    namespace borderless = uht::d3d9_borderless;
    OnAnotherDesktop([] {
        FullscreenGame game(256, 256);
        const D3DPRESENT_PARAMETERS asked = game.own;
        borderless::Start(game.Device());
        game.windowed = D3DERR_INVALIDCALL;
        // Fallout 3 does not try a second time.
        CHECK(game.Reset() == D3D_OK && game.resets == 2);
        CHECK(std::memcmp(&game.current, &asked, sizeof asked) == 0 && std::memcmp(&game.own, &asked, sizeof asked) == 0);
        CHECK(game.Test() == D3D_OK && borderless::Target(game.Device(), nullptr) == nullptr);
        CHECK(game.Client().right < GetSystemMetrics(SM_CXSCREEN));
        // Nor is it asked for again.
        CHECK(game.Reset() == D3D_OK && game.resets == 3 && !game.current.Windowed);
    });
}

void TestFullscreenAskedForAWhile() {
    std::printf("-- a game that does not ask after its device is let be\n");
    OnAnotherDesktop([] {
        FullscreenGame game(256, 256);
        uht::d3d9_borderless::Start(game.Device(), game.own, 50);
        Sleep(100);
        CHECK(game.Test() == D3D_OK && game.Reset() == D3D_OK && !game.current.Windowed);
    });
    std::printf("-- one that has heard that its device is lost is told to reset it, however late\n");
    OnAnotherDesktop([] {
        FullscreenGame game(256, 256);
        uht::d3d9_borderless::Start(game.Device(), game.own, 50);
        CHECK(game.Test() == D3DERR_DEVICELOST);
        Sleep(400);
        CHECK(game.Test() == D3DERR_DEVICENOTRESET && game.Reset() == D3D_OK && game.current.Windowed && game.Test() == D3D_OK);
    });
}

void TestFullscreenPlacedLater() {
    std::printf("-- resets with no frame between them stay in the window, and a minimised one is placed once it is back\n");
    namespace borderless = uht::d3d9_borderless;
    OnAnotherDesktop([] {
        FullscreenGame game(256, 256);
        IDirect3DDevice9* const d = game.Device();
        borderless::Start(d);
        CHECK(game.Reset() == D3D_OK && game.Reset() == D3D_OK && game.current.Windowed);
        ShowWindow(game.window, SW_SHOWMINNOACTIVE);
        CHECK(borderless::Target(d, nullptr) == nullptr);
        ShowWindow(game.window, SW_SHOWNOACTIVATE);
        CHECK(borderless::Target(d, nullptr) != nullptr && game.Client().right == GetSystemMetrics(SM_CXSCREEN));
        // A monitor that cannot be found leaves the picture in its window.
        const HWND picture = borderless::Target(d, nullptr);
        game.noMonitor = true;
        CHECK(game.Reset() == D3D_OK && borderless::Target(d, nullptr) == picture && borderless::Target(d, nullptr) == picture);
        game.noMonitor = false;
        CHECK(borderless::Target(d, nullptr) == picture && IsWindow(picture));
        // Once in it, a Reset that fails is the game's to do again, in the window.
        game.windowed = D3DERR_DEVICELOST;
        CHECK(game.Reset() == D3DERR_DEVICELOST && game.own.Windowed);
        game.windowed = D3D_OK;
        CHECK(game.Reset() == D3D_OK && game.current.Windowed && borderless::Target(d, nullptr) != nullptr);
    });
}

void TestNoBrightness() {
    std::printf("-- a device that was never given a brightness, and answers one from 0 to 255, is not drawn black\n");
    OnAnotherDesktop([] {
        FullscreenGame game(256, 256);
        game.noRamp = true;
        D3DGAMMARAMP answered{}, dim{};
        GiveRamp(nullptr, 0, &answered);
        CHECK(answered.red[255] == 255 && uht::d3d9_gamma::Plain(uht::d3d9_gamma::Meant(answered)) && uht::d3d9_gamma::Plain(uht::d3d9_gamma::Meant(dim)));
        dim.red[255] = 0x4000;
        CHECK(!uht::d3d9_gamma::Plain(uht::d3d9_gamma::Meant(dim)));
        uht::d3d9_borderless::Start(game.Device());
        CHECK(game.Reset() == D3D_OK && uht::d3d9_borderless::Target(game.Device(), nullptr) != nullptr);
        // It would be drawn with calls that this device does not have.
        uht::d3d9_borderless::Brighten(game.Device());
    });
}

void TestBrightness() {
    std::printf("-- the brightness of a game in a window is drawn, and the device is as it was\n");
    D3DGAMMARAMP plain, twice;
    for (int i = 0; i < 256; ++i) {
        plain.red[i] = plain.green[i] = plain.blue[i] = static_cast<WORD>(i * 256);
        twice.red[i] = static_cast<WORD>((std::min)(i * 2, 255) * 257);
        twice.green[i] = static_cast<WORD>(i * 257);
        twice.blue[i] = static_cast<WORD>((255 - i) * 257);
    }
    CHECK(uht::d3d9_gamma::Plain(plain) && !uht::d3d9_gamma::Plain(twice));
    Gpu9 gpu;
    IDirect3DDevice9* const d = gpu.device.Get();
    ComPtr<IDirect3DSurface9> screen, bound;
    d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &screen);
    d->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 50, 60, 70), 1, 0);
    const D3DRECT corner{0, 0, 1, 1};
    d->Clear(1, &corner, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 200, 0, 255), 1, 0);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    uht::d3d9_gamma::Pass pass(d);
    pass.Draw(twice);
    const Image i = gpu.Read(screen.Get());
    const auto is = [&i](int x, int y, int r, int g, int b) {
        const Px p = i.At(x, y);
        return std::abs(p.r - r) <= 1 && std::abs(p.g - g) <= 1 && std::abs(p.b - b) <= 1;
    };
    CHECK(is(0, 0, 255, 0, 0) && is(1, 0, 100, 60, 185) && is(Gpu9::kWidth - 1, Gpu9::kHeight - 1, 100, 60, 185));
    DWORD blends = FALSE;
    d->GetRenderState(D3DRS_ALPHABLENDENABLE, &blends);
    d->GetRenderTarget(0, &bound);
    CHECK(blends == TRUE && bound == screen);
}

decltype(&SetWindowLongPtrW) g_setWindowLong = nullptr;
template <class R, class V>
R WINAPI SetWindowLongAfterAnError(HWND w, int index, V value) {
    SetLastError(ERROR_INVALID_HANDLE);
    return g_setWindowLong(w, index, value);
}

void TestStyleSetPastAHook() {
    std::printf("-- a hook on SetWindowLong that leaves an error behind does not keep a window from the monitor\n");
    decltype(&SetWindowLongPtrW) const hook = &SetWindowLongAfterAnError;
    void* const target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), sizeof(void*) == 8 ? "SetWindowLongPtrW" : "SetWindowLongW"));
    cameraunlock::hooks::InitializeHooksOrThrow();
    cameraunlock::hooks::CreateHookOrThrow(target, reinterpret_cast<void*>(hook), &g_setWindowLong, "SetWindowLong");
    cameraunlock::hooks::EnableHookOrThrow(target, "SetWindowLong");
    OnAnotherDesktop([] {
        FullscreenGame game(256, 256);
        SetWindowLongPtrW(game.window, GWL_STYLE, WS_POPUP);
        // One without any extended style: the old value is 0 then, as after a failure.
        SetWindowPos(game.window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetWindowLongPtrW(game.window, GWL_EXSTYLE, 0);
        CHECK(GetWindowLongPtrW(game.window, GWL_EXSTYLE) == 0);
        uht::borderless::Cover(game.window, MonitorFromWindow(game.window, MONITOR_DEFAULTTOPRIMARY));
        CHECK(game.Client().right == GetSystemMetrics(SM_CXSCREEN) && game.Client().bottom == GetSystemMetrics(SM_CYSCREEN));
    });
    MH_DisableHook(target);
}

void TestWindowLeftAlone() {
    std::printf("-- a game that is in a window already is left in it\n");
    Gpu9 gpu;
    uht::d3d9_borderless::Start(gpu.device.Get());
    CHECK(gpu.device->TestCooperativeLevel() == D3D_OK && uht::d3d9_borderless::Target(gpu.device.Get(), nullptr) == nullptr);
}

}  // namespace

int main() {
    if (uht::test::SkippedUnderWine("it has no Direct3D 9 on Direct3D 12")) return uht::test::Tally();
    cameraunlock::hooks::InitializeHooksOrThrow();
    using uht::test::Run;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Run("TestSamePictures", TestSamePictures);
    Run("TestMultisampled", TestMultisampled);
    Run("TestStateKept", TestStateKept);
    Run("TestNextDraw", TestNextDraw);
    Run("TestReset", TestReset);
    Run("TestResetFailureIsLogged", TestResetFailureIsLogged);
    Run("TestPresenter", TestPresenter);
    Run("TestPresenterReset", TestPresenterReset);
    Run("TestLostDevice", TestLostDevice);
    Run("TestNoAlpha", TestNoAlpha);
    Run("TestShared", TestShared);
    Run("TestLayerBlend", TestLayerBlend);
    Run("TestSurfaceTables", TestSurfaceTables);
    Run("TestSplit", TestSplit);
    Run("TestSplitForLenses", TestSplitForLenses);
    Run("TestSplitSmallerScreen", TestSplitSmallerScreen);
    Run("TestSplitBeside", TestSplitBeside);
    Run("TestSplitLarger", TestSplitLarger);
    Run("TestSplitApart", TestSplitApart);
    Run("TestSplitStateBlock", TestSplitStateBlock);
    Run("TestSplitSwaps", TestSplitSwaps);
    Run("TestQuadsByTheirViews", TestQuadsByTheirViews);
    Run("TestSplitScreenKept", TestSplitScreenKept);
    Run("TestSplitReset", TestSplitReset);
    Run("TestTurns", [] { TestTurns(D3DMULTISAMPLE_NONE); });
    Run("TestTurns, multisampled", [] { TestTurns(D3DMULTISAMPLE_4_SAMPLES); });
    Run("TestLargerScene", [] { TestLargerScene(D3DMULTISAMPLE_NONE); });
    Run("TestLargerScene, multisampled", [] { TestLargerScene(D3DMULTISAMPLE_4_SAMPLES); });
    Run("TestMagnified", [] { TestMagnified(D3DMULTISAMPLE_NONE); });
    Run("TestMagnified, multisampled", [] { TestMagnified(D3DMULTISAMPLE_4_SAMPLES); });
    Run("TestLargerCopies", [] { TestLargerCopies(D3DMULTISAMPLE_NONE); });
    Run("TestLargerCopies, multisampled", [] { TestLargerCopies(D3DMULTISAMPLE_4_SAMPLES); });
    Run("TestLargerSceneGoes", TestLargerSceneGoes);
    Run("TestTookAll", TestTookAll);
    Run("TestPresentPart", TestPresentPart);
    Run("TestBridge", TestBridge);
    Run("TestBridgeStopsSharing", TestBridgeStopsSharing);
    Run("TestBridgeWaits", TestBridgeWaits);
    Run("TestBridgeDeviceGone", TestBridgeDeviceGone);
    Run("TestLostEx", TestLostEx);
    Run("TestWindowLeftAlone", TestWindowLeftAlone);
    Run("TestFullscreenBecomesAWindow", TestFullscreenBecomesAWindow);
    Run("TestFullscreenGivenBack", TestFullscreenGivenBack);
    Run("TestFullscreenAskedForAWhile", TestFullscreenAskedForAWhile);
    Run("TestFullscreenPlacedLater", TestFullscreenPlacedLater);
    Run("TestNoBrightness", TestNoBrightness);
    Run("TestBrightness", TestBrightness);
    Run("TestStyleSetPastAHook", TestStyleSetPastAHook);
    return uht::test::Tally();
}
