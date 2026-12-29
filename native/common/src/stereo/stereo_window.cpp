// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_window.h"

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <future>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

#include <cameraunlock/logging/file_log.h>

namespace uht::stereo {
namespace {

namespace log = ::cameraunlock::logging;
using Microsoft::WRL::ComPtr;

constexpr wchar_t kClass[] = L"HeadStart3D";
constexpr UINT kLookEveryMs = 50;

[[noreturn]] void Fail(const char* what, DWORD error) {
    char code[16];
    std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(error));
    throw std::runtime_error(std::string("3D: the full width window: ") + what + " failed with " + code);
}

double AspectOf(const RECT& r) { return static_cast<double>(r.right - r.left) / (r.bottom - r.top); }

BOOL CALLBACK AddScreen(HMONITOR monitor, HDC, LPRECT area, LPARAM to) {
    auto& [screens, game] = *reinterpret_cast<std::pair<std::vector<Screen>, HMONITOR>*>(to);
    screens.push_back({*area, monitor == game});
    return TRUE;
}

RECT AreaFor(HWND game, double aspect) {
    std::pair<std::vector<Screen>, HMONITOR> found{{}, MonitorFromWindow(game, MONITOR_DEFAULTTONEAREST)};
    if (!EnumDisplayMonitors(nullptr, nullptr, AddScreen, reinterpret_cast<LPARAM>(&found)) || found.first.empty())
        Fail("EnumDisplayMonitors", GetLastError());
    return ScreenFor(found.first, aspect).area;
}

BOOL CALLBACK KeepLargest(HWND window, LPARAM to) {
    auto& [largest, size] = *reinterpret_cast<std::pair<HWND, LONG>*>(to);
    DWORD pid = 0;
    RECT inside{};
    wchar_t name[16]{};
    GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(window) || !GetClientRect(window, &inside)) return TRUE;
    if (GetClassNameW(window, name, 16) && std::wstring_view(name) == kClass) return TRUE;
    if (inside.right * inside.bottom <= size) return TRUE;
    largest = window;
    size = inside.right * inside.bottom;
    return TRUE;
}

HMODULE ThisModule() {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, kClass, &module);
    return module;
}

}  // namespace

HWND GameWindow() {
    std::pair<HWND, LONG> found{nullptr, 0};
    EnumWindows(KeepLargest, reinterpret_cast<LPARAM>(&found));
    return found.first;
}

bool GameInFront() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

const Screen& ScreenFor(const std::vector<Screen>& screens, double aspect) {
    const auto fits = [aspect](const Screen& s) { return std::abs(AspectOf(s.area) / aspect - 1) < 0.1; };
    const Screen* game = &screens.front();
    const Screen* other = nullptr;
    for (const Screen& s : screens) {
        if (s.game) game = &s;
        else if (!other && fits(s)) other = &s;
    }
    return fits(*game) || !other ? *game : *other;
}

RECT Fitted(const RECT& area, double aspect) {
    const LONG w = area.right - area.left, h = area.bottom - area.top;
    const LONG fw = std::min(w, std::lround(h * aspect)), fh = std::min(h, std::lround(w / aspect));
    const LONG x = area.left + (w - fw) / 2, y = area.top + (h - fh) / 2;
    return {x, y, x + fw, y + fh};
}

// Alive for as long as the window's own thread is, which outlasts the OutputWindow that asked it to end.
struct OutputWindow::Shared {
    HWND back = nullptr, picture = nullptr;
    DWORD thread = 0;
    std::promise<void> made;

    void Run(HWND game, UINT width, UINT height, FrontFn front, bool behind) {
        try {
            WNDCLASSEXW wc{sizeof(wc)};
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = ThisModule();
            wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            wc.lpszClassName = kClass;
            if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) Fail("RegisterClassEx", GetLastError());
            const double aspect = static_cast<double>(width) / height;
            const RECT area = AreaFor(game, aspect), in = Fitted(area, aspect);
            // Layered and transparent together let the mouse through to the game.
            const DWORD style = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | (behind ? 0 : WS_EX_TOPMOST);
            back = CreateWindowExW(style, kClass, L"HeadStart 3D", WS_POPUP, area.left, area.top, area.right - area.left, area.bottom - area.top,
                                   nullptr, nullptr, wc.hInstance, nullptr);
            if (!back) Fail("CreateWindowEx", GetLastError());
            if (!SetLayeredWindowAttributes(back, 0, 255, LWA_ALPHA)) Fail("SetLayeredWindowAttributes", GetLastError());
            picture = CreateWindowExW(0, kClass, L"", WS_CHILD | WS_VISIBLE | WS_DISABLED, in.left - area.left, in.top - area.top, in.right - in.left,
                                      in.bottom - in.top, back, nullptr, wc.hInstance, nullptr);
            if (!picture) Fail("CreateWindowEx (the picture)", GetLastError());
            if (behind) SetWindowPos(back, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            if (!SetTimer(back, 1, kLookEveryMs, nullptr)) Fail("SetTimer", GetLastError());
            if (front()) ShowWindow(back, SW_SHOWNOACTIVATE);
        } catch (...) {
            if (back) DestroyWindow(back);
            made.set_exception(std::current_exception());
            return;
        }
        thread = GetCurrentThreadId();
        made.set_value();
        MSG m;
        while (GetMessageW(&m, nullptr, 0, 0) > 0) {
            // A game left for another program may stop presenting, so nothing but this thread can take the window away.
            if (m.message == WM_TIMER && m.hwnd == back) {
                const bool shown = IsWindowVisible(back) != FALSE;
                if (front() != shown) ShowWindow(back, shown ? SW_HIDE : SW_SHOWNOACTIVATE);
            } else {
                DispatchMessageW(&m);
            }
        }
        DestroyWindow(back);
    }
};

OutputWindow::OutputWindow(HWND game, UINT width, UINT height, PresentFn present, FrontFn front, bool behind, Chain chain)
    : shared_(std::make_shared<Shared>()), width_(width), height_(height), present_(present), chain_(chain) {
    std::future<void> made = shared_->made.get_future();
    std::thread([s = shared_, game, width, height, front, behind] { s->Run(game, width, height, front, behind); }).detach();
    made.get();
}

HWND OutputWindow::Window() const { return shared_->back; }

OutputWindow::~OutputWindow() {
    swap_.Reset();
    PostThreadMessageW(shared_->thread, WM_QUIT, 0, 0);
}

void OutputWindow::Show(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* picture) {
    if (!swap_ || device_.Get() != device) {
        swap_.Reset();
        device_ = device;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory> factory;
        HRESULT hr = device_.As(&dxgi);
        if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
        if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
        if (FAILED(hr)) Fail("the graphics card's factory", static_cast<DWORD>(hr));
        D3D11_TEXTURE2D_DESC desc;
        picture->GetDesc(&desc);
        DXGI_SWAP_CHAIN_DESC chain{};
        chain.BufferDesc.Width = desc.Width;
        chain.BufferDesc.Height = desc.Height;
        chain.BufferDesc.Format = desc.Format;
        chain.SampleDesc.Count = 1;
        chain.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        chain.OutputWindow = shared_->picture;
        chain.Windowed = TRUE;
        // With two to flip between, the game could be held to the screen's refresh rate.
        chain.BufferCount = chain_ == Chain::Flipped ? 3 : 1;
        chain.SwapEffect = chain_ == Chain::Flipped ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_DISCARD;
        hr = factory->CreateSwapChain(device, &chain, &swap_);
        if (FAILED(hr)) Fail("CreateSwapChain", static_cast<DWORD>(hr));
        factory->MakeWindowAssociation(shared_->picture, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
    }
    ComPtr<ID3D11Texture2D> buffer;
    HRESULT hr = swap_->GetBuffer(0, IID_PPV_ARGS(&buffer));
    if (FAILED(hr)) Fail("GetBuffer", static_cast<DWORD>(hr));
    context->CopyResource(buffer.Get(), picture);
    hr = present_(swap_.Get());
    if (FAILED(hr)) Fail("Present", static_cast<DWORD>(hr));
}

namespace {
#ifdef UHT_DEV_INPUT
// A test runs while someone is at the machine, and must not cover what they are doing.
constexpr bool kWindowBehind = true;
bool InFront() { return true; }
#else
constexpr bool kWindowBehind = false;
bool InFront() { return GameInFront(); }
#endif
}  // namespace

void WideWindow::Show(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* picture, UINT width, UINT height) {
    if (window_ && !window_->Is(width, height)) window_.reset();
    if (!window_) {
        const ULONGLONG now = GetTickCount64();
        if (now < lookAgain_) return;
        lookAgain_ = now + 1000;
        QUERY_USER_NOTIFICATION_STATE state{};
        if (SUCCEEDED(SHQueryUserNotificationState(&state)) && state == QUNS_RUNNING_D3D_FULL_SCREEN) {
            if (!saidFullScreen_) log::Line("3d: the game has the screen to itself, and the full width picture needs it in a window or borderless");
            saidFullScreen_ = true;
            return;
        }
        const HWND game = GameWindow();
        if (!game) return;
        window_ = std::make_unique<OutputWindow>(game, width, height, present_, &InFront, kWindowBehind, chain_);
    }
    window_->Show(device, context, picture);
}

}  // namespace uht::stereo
