// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "marks9.h"

#include <wrl/client.h>

#include <utility>
#include <vector>

#include "check.h"

namespace {

using Microsoft::WRL::ComPtr;

std::vector<std::pair<char, int>> g_called;

void __stdcall One(int id) { g_called.emplace_back('1', id); }
void __stdcall Two(int id) { g_called.emplace_back('2', id); }

using ClearFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
ClearFn g_direct3D = nullptr;
int g_cleared = 0;

HRESULT STDMETHODCALLTYPE Counted(IDirect3DDevice9* device, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR colour, float depth, DWORD stencil) {
    ++g_cleared;
    return g_direct3D(device, count, rects, flags, colour, depth, stencil);
}

// Has the device's own Clear, which the hook goes on, count what reaches Direct3D.
void Count(IDirect3DDevice9* device) {
    void** const slot = *reinterpret_cast<void***>(device) + 43;
    g_direct3D = reinterpret_cast<ClearFn>(*slot);
    DWORD was = 0;
    CHECK(VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &was));
    *slot = reinterpret_cast<void*>(&Counted);
    CHECK(VirtualProtect(slot, sizeof *slot, was, &was));
}

// It draws nothing and needs no graphics card.
ComPtr<IDirect3DDevice9> Device() {
    const ComPtr<IDirect3D9> d3d = [] {
        ComPtr<IDirect3D9> made;
        made.Attach(Direct3DCreate9(D3D_SDK_VERSION));
        return made;
    }();
    // Wine has none without a display.
    if (!d3d) return nullptr;
    D3DPRESENT_PARAMETERS as{};
    as.Windowed = TRUE;
    as.SwapEffect = D3DSWAPEFFECT_DISCARD;
    as.BackBufferWidth = as.BackBufferHeight = 64;
    as.EnableAutoDepthStencil = TRUE;
    as.AutoDepthStencilFormat = D3DFMT_D24S8;
    as.hDeviceWindow = GetDesktopWindow();
    ComPtr<IDirect3DDevice9> device;
    d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, as.hDeviceWindow, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &as, &device);
    return device;
}

}  // namespace

int main() {
    namespace marks9 = uht::unity::marks9;
    const ComPtr<IDirect3DDevice9> device = Device();
    CHECK(device);
    if (!device) return uht::test::Tally();
    ComPtr<IDirect3DTexture9> texture;
    CHECK(SUCCEEDED(device->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr)));

    Count(device.Get());

    // What this device answers to clears of the game's own, some of them an error.
    const auto games = [&] {
        return std::vector<HRESULT>{device->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_TARGET, 0, 1.0f, 0), device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 0.0f, 0),
                                    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0, -4096.0f, 0)};
    };
    const std::vector<HRESULT> before = games();

    bool threw = false;
    try {
        marks9::Watch(device.Get());
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
    marks9::Watch(texture.Get());
    marks9::Watch(texture.Get());

    // Two on their way at once, each called with its own number and in the order they are drawn, not the order they were made.
    const float first = marks9::Mark(&One, 7), second = marks9::Mark(&Two, 11);
    CHECK(first != second);
    CHECK(device->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, second, 0) == D3D_OK);
    CHECK(device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, first, 0) == D3D_OK);
    CHECK((g_called == std::vector<std::pair<char, int>>{{'2', 11}, {'1', 7}}));
    // The game's depth is still as it was.
    CHECK(g_cleared == 3);

    // The game's own clears are none of ours, whatever they clear.
    g_called.clear();
    CHECK(games() == before);
    CHECK(g_called.empty());
    CHECK(g_cleared == 6);

    // More of them than are kept, one after another as a game that runs for hours has them.
    bool each = true;
    for (int i = 0; i < 1000; ++i) {
        const float depth = marks9::Mark(&One, i);
        device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, depth, 0);
        each = each && g_called.size() == static_cast<std::size_t>(i) + 1 && g_called.back() == std::pair<char, int>{'1', i};
    }
    CHECK(each);
    CHECK(g_cleared == 6);
    return uht::test::Tally();
}
