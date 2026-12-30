// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim_marker_overlay.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <stdexcept>
#include <thread>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "aim_marker_d3d9.h"

#define CAMERAUNLOCK_DX11_OVERLAY_IMPLEMENTATION
#define CAMERAUNLOCK_DX12_OVERLAY_IMPLEMENTATION
#include <cameraunlock/rendering/aim_marker.h>
#include <cameraunlock/rendering/dx11_overlay.h>
#include <cameraunlock/rendering/dx12_overlay.h>

namespace uht::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace cr = ::cameraunlock::rendering;

// A published aim older than this is not drawn: Present runs on through
// loading screens and menus, where the view is not built and a marker left
// standing points at nothing.
constexpr ULONGLONG kStaleMs = 200;

enum Choice : int { kUnchosen, kNone, kD3D9, kD3D11, kD3D12 };
std::atomic<int> g_choice{kUnchosen};
std::atomic<bool> g_installStarted{false};
std::atomic<bool> g_installed{false};
std::atomic<bool> g_settled{false};
std::atomic<bool> g_ownPresents9{false};

// Written by the thread that builds the view, read in Present. With `g_slope`
// the aim is a marker::Slope seen through a marker::Lens, else NDC.
std::atomic<bool> g_visible{false};
std::atomic<bool> g_slope{false};
std::atomic<double> g_x{0}, g_y{0}, g_tan{0};
std::atomic<bool> g_vertical{true};
std::atomic<float> g_opacity{0};
std::atomic<ULONGLONG> g_stamp{0};

// Present's thread only.
bool g_loggedDraw = false;
// The publishing thread only.
bool g_loggedPoint = false;

std::atomic<void (*)()> g_watch{nullptr};

std::atomic<ComposeD3D9> g_compose9{nullptr};
std::atomic<ComposeD3D11> g_compose{nullptr};
std::atomic<ComposeD3D12> g_compose12{nullptr};

Mark MarkNow(double width, double height) {
    if (!g_visible.load(std::memory_order_acquire)) return {};
    if (GetTickCount64() - g_stamp.load(std::memory_order_acquire) > kStaleMs) return {};
    const double x = g_x.load(std::memory_order_relaxed), y = g_y.load(std::memory_order_relaxed);
    const marker::Pixel at =
        g_slope.load(std::memory_order_relaxed)
            ? marker::OnScreen({x, y}, {g_tan.load(std::memory_order_relaxed), g_vertical.load(std::memory_order_relaxed)}, width, height)
            : marker::Pixel{(x * 0.5 + 0.5) * width, (0.5 - y * 0.5) * height};
    return {true, static_cast<float>(at.x / width), static_cast<float>(at.y / height), g_opacity.load(std::memory_order_relaxed)};
}

// The picture the overlay is about to draw over. Not held past the call: a swap chain with a
// reference to its buffer out refuses to be resized.
bool Compose(ComposeD3D11 compose, const Mark& mark) {
    const cr::detail::OverlayState& s = cr::detail::State();
    ID3D11Resource* resource = nullptr;
    s.rtv->GetResource(&resource);
    ID3D11Texture2D* screen = nullptr;
    const HRESULT hr = resource->QueryInterface(IID_PPV_ARGS(&screen));
    resource->Release();
    if (FAILED(hr)) return false;
    const bool drewMark = compose(s.device, s.context, screen, mark);
    screen->Release();
    return drewMark;
}

bool Compose(ComposeD3D12 compose, const Mark& mark) {
    const cr::detail12::OverlayState& s = cr::detail12::State();
    IDXGISwapChain3* swap = nullptr;
    if (FAILED(s.swap->QueryInterface(IID_PPV_ARGS(&swap)))) return false;
    const UINT index = swap->GetCurrentBackBufferIndex();
    swap->Release();
    return index < s.frames.size() && compose(s.device, s.queue.load(std::memory_order_acquire), s.frames[index].backBuffer, mark);
}

// What FollowD3D12 puts under the overlay's hooks, in place of the calls they go on to.
std::atomic<const Follow12*> g_follow12{nullptr};
cr::detail12::ExecuteCommandLists_t g_execute = nullptr;
cr::detail12::Present_t g_present = nullptr;
cr::detail12::Present1_t g_present1 = nullptr;
// One Present of DXGI's may be made of the other.
thread_local bool t_presenting = false;

void __stdcall FollowExecute(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
    if (const Follow12* const f = g_follow12.load(std::memory_order_acquire)) f->submitted(queue, count, lists);
    g_execute(queue, count, lists);
}

template <class Call>
HRESULT FollowPresent(IDXGISwapChain* swap, const Call& call) {
    if (t_presenting) return call();
    t_presenting = true;
    const HRESULT hr = call();
    t_presenting = false;
    const Follow12* const f = g_follow12.load(std::memory_order_acquire);
    const cr::detail12::OverlayState& s = cr::detail12::State();
    IDXGISwapChain3* swap3 = nullptr;
    if (!f || FAILED(hr) || !s.initialized || swap != s.swap || FAILED(swap->QueryInterface(IID_PPV_ARGS(&swap3)))) return hr;
    const UINT index = swap3->GetCurrentBackBufferIndex();
    swap3->Release();
    if (index < s.frames.size()) f->presented(s.frames[index].backBuffer, s.queue.load(std::memory_order_acquire));
    return hr;
}

HRESULT __stdcall FollowedPresent(IDXGISwapChain* swap, UINT sync, UINT flags) {
    return FollowPresent(swap, [&] { return g_present(swap, sync, flags); });
}

HRESULT __stdcall FollowedPresent1(IDXGISwapChain* swap, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) {
    return FollowPresent(swap, [&] { return g_present1(swap, sync, flags, parameters); });
}

// What PresentUnsynced puts under the overlay's hooks, once and for good: between frames that are to wait it hands
// each Present on as it came.
std::atomic<bool> g_unsynced{false};
bool g_putIn = false;
cr::detail12::Present_t g_synced = nullptr;
cr::detail12::Present1_t g_synced1 = nullptr;

UINT Sync(UINT asked) { return g_unsynced.load(std::memory_order_acquire) ? 0 : asked; }

HRESULT __stdcall SyncedOrNot(IDXGISwapChain* swap, UINT sync, UINT flags) { return g_synced(swap, Sync(sync), flags); }

HRESULT __stdcall SyncedOrNot1(IDXGISwapChain* swap, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) {
    return g_synced1(swap, Sync(sync), flags, parameters);
}

// Whether the overlay's hook is in to put it under.
template <class Call>
bool PutUnder(Call& original, Call& next, Call ours) {
    if (!original) return false;
    next = original;
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&original), reinterpret_cast<void*>(ours));
    return true;
}

bool PutSyncIn() {
    if (g_ownPresents9.load(std::memory_order_acquire)) {
        d3d9::PaceOwn(g_unsynced);
        return true;
    }
    if (g_choice.load(std::memory_order_acquire) == kD3D9) return AimMarkerDraws() && d3d9::PutPaceIn(g_unsynced);
    if (g_choice.load(std::memory_order_acquire) != kD3D12) return PutUnder(cr::detail::State().origPresent, g_synced, &SyncedOrNot);
    // Under FollowD3D12's too, which puts back what it found when it goes.
    const bool followed = g_follow12.load(std::memory_order_acquire) != nullptr;
    cr::detail12::OverlayState& s = cr::detail12::State();
    PutUnder(followed ? g_present1 : s.origPresent1, g_synced1, &SyncedOrNot1);
    return PutUnder(followed ? g_present : s.origPresent, g_synced, &SyncedOrNot);
}

// Whether what is drawn over the game's picture has drawn the marker with it.
bool Composed(const Mark& mark) {
    const int choice = g_choice.load(std::memory_order_acquire);
    if (choice == kD3D9) {
        const ComposeD3D9 compose = g_compose9.load(std::memory_order_acquire);
        return compose && compose(d3d9::DrawingDevice(), mark);
    }
    if (choice == kD3D11) {
        const ComposeD3D11 compose = g_compose.load(std::memory_order_acquire);
        return compose && Compose(compose, mark);
    }
    if (choice == kD3D12) {
        const ComposeD3D12 compose = g_compose12.load(std::memory_order_acquire);
        return compose && Compose(compose, mark);
    }
    return false;
}

void Draw(cr::OverlayDrawList& dc) {
    if (void (*const watch)() = g_watch.load(std::memory_order_acquire)) watch();
    const double width = dc.Width(), height = dc.Height();
    const Mark mark = MarkNow(width, height);
    if (Composed(mark) || !mark.shown) return;
    const double atX = mark.x * width, atY = mark.y * height;
    DrawAimMark(dc, static_cast<float>(atX), static_cast<float>(atY), cr::AimMarkerStyle{}, mark.opacity);
    if (!g_loggedDraw) {
        g_loggedDraw = true;
        log::Line("marker: first drawn at (%.0f, %.0f) on a %.0f x %.0f back buffer, opacity %.2f", atX, atY, width, height, mark.opacity);
    }
}

void OverlayLog(const char* message) { log::Line("marker: %s", message); }

int Version(int choice) { return choice == kD3D9 ? 9 : choice == kD3D11 ? 11 : 12; }

// The two DXGI overlays hook the same Present, so only the chosen one goes in.
// Leaked, as every hook is: tearing it down at exit would run under the loader
// lock.
void Install(int choice) {
    bool installed = false;
    if (choice == kD3D9) {
        installed = d3d9::Install(&Draw, &OverlayLog);
    } else if (choice == kD3D12) {
        cr::SetDX12OverlayLogger(&OverlayLog);
        auto* overlay = new cr::DX12Overlay();
        overlay->SetRenderCallback(&Draw);
        installed = overlay->Install();
    } else {
        cr::SetDX11OverlayLogger(&OverlayLog);
        auto* overlay = new cr::DX11Overlay();
        overlay->SetRenderCallback(&Draw);
        installed = overlay->Install();
    }
    if (!installed) log::Line("marker: the Direct3D %d overlay did not install; no marker", Version(choice));
    g_installed.store(installed, std::memory_order_release);
}

void Choose(Renderer renderer, const char* name) {
    const int choice = renderer == Renderer::D3D9    ? kD3D9
                       : renderer == Renderer::D3D11 ? kD3D11
                       : renderer == Renderer::D3D12 ? kD3D12
                                                     : kNone;
    if (choice == kNone) log::Line("marker: the game draws with %s, which has no overlay, so free look with a marker draws none", name);
    else log::Line("marker: the game draws with %s, the marker goes on the Direct3D %d overlay", name, Version(choice));
    g_choice.store(choice, std::memory_order_release);
}

// The renderer is told by the swap chain the game presents: one Present is
// watched and its device asked for. Loaded modules do not tell: Ready or Not
// under -dx11 loads d3d12.dll and D3D12Core.dll and holds a live D3D12 device,
// and presents a Direct3D 11 swap chain.
using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(__stdcall*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
PresentFn g_probePresent = nullptr;
Present1Fn g_probePresent1 = nullptr;
std::atomic<int> g_probeInside{0};
std::atomic<int> g_presented{kUnchosen};

void SeePresented(IDXGISwapChain* swap) {
    if (g_presented.load(std::memory_order_acquire) != kUnchosen) return;
    ID3D12Device* d3d12 = nullptr;
    ID3D11Device* d3d11 = nullptr;
    if (SUCCEEDED(swap->GetDevice(IID_PPV_ARGS(&d3d12)))) {
        d3d12->Release();
        g_presented.store(kD3D12, std::memory_order_release);
    } else if (SUCCEEDED(swap->GetDevice(IID_PPV_ARGS(&d3d11)))) {
        d3d11->Release();
        g_presented.store(kD3D11, std::memory_order_release);
    } else {
        g_presented.store(kNone, std::memory_order_release);
    }
}

HRESULT __stdcall ProbePresent(IDXGISwapChain* swap, UINT sync, UINT flags) {
    g_probeInside.fetch_add(1);
    SeePresented(swap);
    const HRESULT hr = g_probePresent(swap, sync, flags);
    g_probeInside.fetch_sub(1);
    return hr;
}

HRESULT __stdcall ProbePresent1(IDXGISwapChain1* swap, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* params) {
    g_probeInside.fetch_add(1);
    SeePresented(swap);
    const HRESULT hr = g_probePresent1(swap, sync, flags, params);
    g_probeInside.fetch_sub(1);
    return hr;
}

// IDXGISwapChain::Present and IDXGISwapChain1::Present1, from a throwaway
// swap chain's vtable, under Streamline's wrapper where it has one (core's
// overlays hook the same). Every swap chain in the process presents through
// them, whichever device made it.
std::pair<void*, void*> PresentTargets() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UHT_PresentProbe";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("the probe window class could not be registered");
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) throw std::runtime_error("the probe window could not be made");
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferDesc.Width = 16;
    desc.BufferDesc.Height = 16;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 1;
    desc.OutputWindow = window;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    IDXGISwapChain* swap = nullptr;
    ID3D11Device* device = nullptr;
    const HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1,
                                                     D3D11_SDK_VERSION, &desc, &swap, &device, nullptr, nullptr);
    DestroyWindow(window);
    if (FAILED(hr)) throw std::runtime_error("the probe swap chain could not be made");
    IDXGISwapChain* native = cr::detail12::NativeSwapChain(swap);
    void** vtable = *reinterpret_cast<void***>(native);
    IDXGISwapChain1* swap1 = nullptr;
    const bool hasPresent1 = SUCCEEDED(native->QueryInterface(IID_PPV_ARGS(&swap1)));
    if (hasPresent1) swap1->Release();
    const std::pair<void*, void*> targets{vtable[8], hasPresent1 ? vtable[22] : nullptr};
    swap->Release();
    device->Release();
    return targets;
}

// Off the game's threads: a probe device is not something to make inside a
// frame, and the wait for a Present is not something to do in one.
std::pair<Renderer, const char*> PresentedRenderer() {
    const auto [present, present1] = PresentTargets();
    if (MH_CreateHook(present, reinterpret_cast<void*>(&ProbePresent), reinterpret_cast<void**>(&g_probePresent)) != MH_OK ||
        MH_EnableHook(present) != MH_OK)
        throw std::runtime_error("Present could not be watched");
    if (present1 && (MH_CreateHook(present1, reinterpret_cast<void*>(&ProbePresent1), reinterpret_cast<void**>(&g_probePresent1)) != MH_OK ||
                     MH_EnableHook(present1) != MH_OK))
        throw std::runtime_error("Present1 could not be watched");
    const ULONGLONG until = GetTickCount64() + 10000;
    while (g_presented.load(std::memory_order_acquire) == kUnchosen && GetTickCount64() < until) Sleep(10);
    if (MH_DisableHook(present) != MH_OK || (present1 && MH_DisableHook(present1) != MH_OK))
        throw std::runtime_error("the Present watch could not be taken off");
    // A thread still inside the probe calls through its trampoline, which
    // MH_RemoveHook frees before the overlay hooks the same address. The count
    // misses a thread between the detour's first instruction and its increment,
    // so the drain waits a few frames first.
    Sleep(100);
    while (g_probeInside.load() != 0) Sleep(1);
    if (MH_RemoveHook(present) != MH_OK || (present1 && MH_RemoveHook(present1) != MH_OK))
        throw std::runtime_error("the Present watch could not be removed");
    switch (g_presented.load(std::memory_order_acquire)) {
        case kD3D12: return {Renderer::D3D12, "a Direct3D 12 swap chain (seen on Present)"};
        case kD3D11: return {Renderer::D3D11, "a Direct3D 11 swap chain (seen on Present)"};
        case kNone: return {Renderer::Other, "a swap chain of neither Direct3D 11 nor 12 (seen on Present)"};
    }
    throw std::runtime_error("the game presented nothing through DXGI for 10 s");
}

void Start() {
    if (g_choice.load(std::memory_order_acquire) == kUnchosen) {
        try {
            const auto [renderer, name] = PresentedRenderer();
            Choose(renderer, name);
        } catch (const std::exception& e) {
            log::Line("marker: the renderer could not be told from a Present (%s), so free look with a marker draws none", e.what());
            g_choice.store(kNone, std::memory_order_release);
        }
    }
    const int choice = g_choice.load(std::memory_order_acquire);
    if (choice != kNone) Install(choice);
    g_settled.store(true, std::memory_order_release);
}

// A marker is wanted this frame. Off this thread, the renderer is picked from
// a Present if nobody named it and the overlay installs (a window, a probe
// device, hooks); nothing is drawn until the renderer is known.
bool Wanted() {
    if (!g_installStarted.load(std::memory_order_acquire) && !g_installStarted.exchange(true, std::memory_order_acq_rel))
        std::thread(&Start).detach();
    const int choice = g_choice.load(std::memory_order_acquire);
    return choice == kD3D9 || choice == kD3D11 || choice == kD3D12;
}

void Store(bool slope, double x, double y, const marker::Lens& lens, float opacity) {
    g_slope.store(slope, std::memory_order_relaxed);
    g_x.store(x, std::memory_order_relaxed);
    g_y.store(y, std::memory_order_relaxed);
    g_tan.store(lens.tanHalf, std::memory_order_relaxed);
    g_vertical.store(lens.vertical, std::memory_order_relaxed);
    g_opacity.store(opacity, std::memory_order_relaxed);
    g_stamp.store(GetTickCount64(), std::memory_order_release);
    g_visible.store(true, std::memory_order_release);
}

void HideMarker() { g_visible.store(false, std::memory_order_release); }

bool Usable(const marker::Lens& lens) { return lens.tanHalf > 0 && std::isfinite(lens.tanHalf); }

}  // namespace

void StartAimMarker(Renderer renderer, const char* name) {
    Choose(renderer, name);
    if (renderer == Renderer::D3D9 && !g_installStarted.exchange(true, std::memory_order_acq_rel)) std::thread(&Start).detach();
}

void WatchPresents(void (*watch)()) {
    if (g_watch.exchange(watch, std::memory_order_acq_rel)) throw std::logic_error("WatchPresents was called twice");
    Wanted();
}

void ComposeD3D11Frames(ComposeD3D11 compose) {
    if (g_compose.exchange(compose, std::memory_order_acq_rel)) throw std::logic_error("ComposeD3D11Frames was called twice");
    Wanted();
}

void ComposeD3D9Frames(ComposeD3D9 compose) {
    if (g_compose9.exchange(compose, std::memory_order_acq_rel)) throw std::logic_error("ComposeD3D9Frames was called twice");
    Wanted();
}

void ComposeD3D12Frames(ComposeD3D12 compose) {
    if (g_compose12.exchange(compose, std::memory_order_acq_rel)) throw std::logic_error("ComposeD3D12Frames was called twice");
    Wanted();
}

void FollowD3D12(const Follow12* follow) {
    cr::detail12::OverlayState& s = cr::detail12::State();
    if ((g_follow12.exchange(follow, std::memory_order_acq_rel) != nullptr) == (follow != nullptr)) return;
    // Written while other threads read them, which a pointer's own size allows.
    const auto put = [](auto& at, auto to) { InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&at), reinterpret_cast<void*>(to)); };
    if (follow) {
        g_execute = s.origExecute;
        g_present = s.origPresent;
        g_present1 = s.origPresent1;
        put(s.origExecute, &FollowExecute);
        put(s.origPresent, &FollowedPresent);
        put(s.origPresent1, &FollowedPresent1);
    } else {
        put(s.origExecute, g_execute);
        put(s.origPresent, g_present);
        put(s.origPresent1, g_present1);
    }
}

void LetGoOfBackBuffers() {
    cr::detail12::OverlayState& s = cr::detail12::State();
    if (!s.initialized) return;
    cr::detail12::FlushGpu();
    // The overlay's own wait gives up after a second, which a busy graphics card can take, and what it still reads must not go.
    constexpr DWORD kLongestMs = 10000;
    if (!cr::detail12::WaitForFence(s.fenceValue, kLongestMs)) log::Line("marker: the graphics card was not done with the overlay after %lu ms", kLongestMs);
    cr::detail12::ReleaseDeviceResources();
}

void PresentUnsynced(bool on) {
    if (on && !g_putIn) g_putIn = PutSyncIn();
    if (on && !g_putIn) Wanted();
    g_unsynced.store(on && g_putIn, std::memory_order_release);
}

void OwnPresents9() {
    if (g_installStarted.exchange(true, std::memory_order_acq_rel)) throw std::logic_error("the overlay went in before OwnPresents9");
    g_ownPresents9.store(true, std::memory_order_release);
    g_choice.store(kD3D9, std::memory_order_release);
    g_settled.store(true, std::memory_order_release);
}

bool LeavesOut9(IDirect3DDevice9* device) { return d3d9::LeavesOut(device); }

std::optional<Renderer> OverlayRenderer() {
    switch (g_choice.load(std::memory_order_acquire)) {
        case kUnchosen: return std::nullopt;
        case kD3D9: return Renderer::D3D9;
        case kD3D11: return Renderer::D3D11;
        case kD3D12: return Renderer::D3D12;
        default: return Renderer::Other;
    }
}

HRESULT PresentOurOwn(IDXGISwapChain* swap) {
    // No hook is on DXGI's Present then.
    if (g_choice.load(std::memory_order_acquire) == kD3D9) return swap->Present(0, 0);
    if (g_choice.load(std::memory_order_acquire) == kD3D12) return cr::detail12::State().origPresent(swap, 0, 0);
    return cr::detail::State().origPresent(swap, 0, 0);
}

void ReadD3D9Frames(void (*read)(void* device)) { d3d9::ReadFrames(read); }

bool AimMarkerDraws() { return g_installed.load(std::memory_order_acquire); }

bool AimMarkerSettled() { return g_settled.load(std::memory_order_acquire); }

void PublishAimMarker(bool visible, float ndcX, float ndcY, float opacity) {
    if (!visible || !(opacity > 0) || !Wanted()) {
        HideMarker();
        return;
    }
    Store(false, ndcX, ndcY, {}, opacity);
}

void PublishAimMarker(float opacity, const Rot& clean, const Rot& drawn, const marker::Lens& lens) {
    if (!(opacity > 0) || !Wanted()) {
        HideMarker();
        return;
    }
    const std::optional<marker::Slope> aim = marker::AimInView(clean, drawn);
    if (!aim || !Usable(lens)) {
        HideMarker();
        return;
    }
    Store(true, aim->x, aim->y, lens, opacity);
}

void PublishAimMarker(float opacity, const Rot& clean, const Rot& drawn, const marker::Lens& lens, const Vec3& drawnEye,
                      const std::optional<Vec3>& point) {
    if (!point) {
        PublishAimMarker(opacity, clean, drawn, lens);
        return;
    }
    if (!(opacity > 0) || !Wanted()) {
        HideMarker();
        return;
    }
    const std::optional<marker::Slope> aim = marker::PointInView(drawnEye, drawn, *point);
    if (!aim) {
        // A hit at the eye or beside it, as a cast that meets the player's
        // own weapon reports, says nothing about where the shot goes.
        PublishAimMarker(opacity, clean, drawn, lens);
        return;
    }
    if (!Usable(lens)) {
        HideMarker();
        return;
    }
    if (!g_loggedPoint) {
        g_loggedPoint = true;
        const double dx = point->x - drawnEye.x, dy = point->y - drawnEye.y, dz = point->z - drawnEye.z;
        log::Line("marker: placed on what the aim hits, %.1f m from the eye", std::sqrt(dx * dx + dy * dy + dz * dz) / 100.0);
    }
    Store(true, aim->x, aim->y, lens, opacity);
}

std::optional<Vec3> CastAim(const AimCast& aim, const Vec3& cleanEye, const Rot& clean) {
    namespace cu = ::cameraunlock::unreal;
    if (!aim.cast) return std::nullopt;
    const cu::FVector f = cu::QuatRotateVec(cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll), {1, 0, 0});
    const ::cameraunlock::math::Vec3 start{static_cast<float>(cleanEye.x), static_cast<float>(cleanEye.y), static_cast<float>(cleanEye.z)};
    const ::cameraunlock::math::Vec3 dir{static_cast<float>(f.X), static_cast<float>(f.Y), static_cast<float>(f.Z)};
    const ::cameraunlock::camera::LineHit hit = aim.cast(aim.context, start, dir, static_cast<float>(kAimCastCm));
    // A hit at the cast's full length places nothing (an exported [collision]
    // call that returns a hit without shortening `range`).
    if (!hit.queried || !hit.hit || !(hit.distance < kAimCastCm * 0.999)) return std::nullopt;
    return Vec3{cleanEye.x + f.X * hit.distance, cleanEye.y + f.Y * hit.distance, cleanEye.z + f.Z * hit.distance};
}

}  // namespace uht::view
