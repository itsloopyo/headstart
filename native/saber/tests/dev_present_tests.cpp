// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Dev builds only: 3D and VR reach the game's frames through the shared overlay, and the dev shots' hook on Present
// must not keep it out. A Direct3D 11 window of the test's own stands in for the game.
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>

#include <cameraunlock/hooks/hook_manager.h>

#include "aim_marker_overlay.h"
#include "combine/dev_shot_dxgi.h"

namespace {

std::atomic<int> g_composed{0};

bool Compose(ID3D11Device*, ID3D11DeviceContext*, ID3D11Texture2D* screen, const uht::view::Mark&) {
    if (screen) ++g_composed;
    return false;
}

}  // namespace

int main() {
    using Microsoft::WRL::ComPtr;
    if (cameraunlock::hooks::HookManager::Instance().Initialize() != cameraunlock::hooks::HookStatus::Ok) return std::puts("no hooks"), 1;
    const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 320, 180, nullptr, nullptr, nullptr, nullptr);
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc = {320, 180, {}, DXGI_FORMAT_R8G8B8A8_UNORM};
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11Device> device;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swap, &device, nullptr, nullptr)))
        return std::puts("no swap chain"), 1;
    uht::saber::combine::dev::StartDxgiShots();
    uht::view::ComposeD3D11Frames(&Compose);
    const ULONGLONG until = GetTickCount64() + 20000;
    while (g_composed < 10 && GetTickCount64() < until) {
        swap->Present(0, 0);
        Sleep(10);
    }
    std::printf("%d frames came to the overlay\n%s\n", g_composed.load(), g_composed >= 10 ? "ok" : "FAILED: the overlay is kept off Present");
    // The hooks stay in, so nothing is torn down under them.
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), g_composed >= 10 ? 0 : 1);
}
