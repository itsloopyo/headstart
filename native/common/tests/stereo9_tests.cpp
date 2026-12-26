// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// 3D on Direct3D 9: the compositor, held pixel by pixel to the one for Direct3D 11, and the presenter. stereo_tests has
// what the two share.

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>

#include "check.h"
#include "gpu9.h"
#include "stereo/d3d9_check.h"
#include "stereo/stereo_d3d11.h"
#include "stereo/stereo_d3d9.h"
#include "stereo/stereo_packing.h"
#include "stereo/stereo_presenter_d3d9.h"
#include "wine.h"

using namespace uht::stereo;
using uht::test::Gpu;
using uht::test::Gpu9;
using uht::test::Image;
using uht::test::LostDevice;
using uht::test::Px;
using uht::test::Same;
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

}  // namespace

int main() {
    if (uht::test::SkippedUnderWine("it has no Direct3D 9 on Direct3D 12")) return uht::test::Tally();
    cameraunlock::hooks::InitializeHooksOrThrow();
    using uht::test::Run;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Run("TestSamePictures", TestSamePictures);
    Run("TestMultisampled", TestMultisampled);
    Run("TestStateKept", TestStateKept);
    Run("TestReset", TestReset);
    Run("TestPresenter", TestPresenter);
    Run("TestPresenterReset", TestPresenterReset);
    Run("TestLostDevice", TestLostDevice);
    Run("TestNoAlpha", TestNoAlpha);
    Run("TestShared", TestShared);
    return uht::test::Tally();
}
