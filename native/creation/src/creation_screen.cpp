// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_screen.h"

#include <dxgi1_5.h>
#include <wrl/client.h>

#include <algorithm>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

namespace uht::creation {

namespace {

namespace log = cameraunlock::logging;

constexpr int kGetDesc = 12, kResizeBuffers = 13;
constexpr std::size_t kMostMethods = 41;

template <class As>
bool Is(IUnknown* swap) {
    Microsoft::WRL::ComPtr<As> as;
    return SUCCEEDED(swap->QueryInterface(IID_PPV_ARGS(&as)));
}

// How many methods the swap chain has, by the newest of its interfaces.
std::size_t MethodsOf(IUnknown* swap) {
    if (Is<IDXGISwapChain4>(swap)) return kMostMethods;
    if (Is<IDXGISwapChain3>(swap)) return 40;
    if (Is<IDXGISwapChain2>(swap)) return 36;
    return Is<IDXGISwapChain1>(swap) ? 29 : 18;
}

using GetDescFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, DXGI_SWAP_CHAIN_DESC*);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

void* const* g_own = nullptr;
std::array<UINT, 2> g_size{};

HRESULT STDMETHODCALLTYPE GetDesc(IDXGISwapChain* swap, DXGI_SWAP_CHAIN_DESC* desc) {
    const HRESULT hr = reinterpret_cast<GetDescFn>(g_own[kGetDesc])(swap, desc);
    RECT client;
    if (SUCCEEDED(hr) && GetClientRect(desc->OutputWindow, &client))
        desc->BufferDesc.Width = static_cast<UINT>(client.right), desc->BufferDesc.Height = static_cast<UINT>(client.bottom);
    return hr;
}

HRESULT STDMETHODCALLTYPE ResizeBuffers(IDXGISwapChain* swap, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
    if (width == 0 && height == 0) width = g_size[0], height = g_size[1];
    return reinterpret_cast<ResizeBuffersFn>(g_own[kResizeBuffers])(swap, count, width, height, format, flags);
}

}  // namespace

class Screen::AsWindow {
public:
    AsWindow(void* swap, const Size& size) : swap_(static_cast<void***>(swap)), own_(*swap_) {
        std::copy_n(own_, MethodsOf(static_cast<IUnknown*>(swap)), methods_.begin());
        methods_[kGetDesc] = reinterpret_cast<void*>(&GetDesc);
        methods_[kResizeBuffers] = reinterpret_cast<void*>(&ResizeBuffers);
        g_own = own_, g_size = size;
        *swap_ = methods_.data();
    }
    ~AsWindow() { *swap_ = own_; }
    AsWindow(const AsWindow&) = delete;
    AsWindow& operator=(const AsWindow&) = delete;

private:
    void*** const swap_;
    void** const own_;
    std::array<void*, kMostMethods> methods_{};
};

bool Screen::Has(void* renderer, const ID3D11Texture2D* buffer, UINT width, UINT height) const {
    auto* const swap = *reinterpret_cast<IDXGISwapChain**>(reinterpret_cast<std::uintptr_t>(renderer) + found_.swapAt);
    Microsoft::WRL::ComPtr<ID3D11Texture2D> now;
    D3D11_TEXTURE2D_DESC desc{};
    if (!swap || FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&now)))) return false;
    now->GetDesc(&desc);
    return now.Get() == buffer && desc.Width == width && desc.Height == height;
}

void Screen::Want(UINT width, UINT height) {
    constexpr int kSteadyFrames = 60;
    const Size size = Size{width, height} == refused_ ? Size{} : Size{width, height};
    if (size == want_ || size != std::exchange(next_, size)) asked_ = 0;
    if (size != want_ && (want_ == Size{} || size == Size{} || ++asked_ >= kSteadyFrames)) want_ = size;
}

void Screen::Resize(void* renderer, int window) {
    // A target's entry: its picture and a copy of it, then the views of them, of which the view to read is the second.
    constexpr std::size_t kMembers = 6, kPictures = 2, kRead = 3;
    using Entry = std::array<IUnknown*, kMembers>;
    const auto* const first = reinterpret_cast<const Entry*>(reinterpret_cast<std::uintptr_t>(renderer) + found_.targetsAt - kRead * sizeof(void*));
    std::vector<std::array<Microsoft::WRL::ComPtr<IUnknown>, kMembers>> before(found_.targets);
    for (std::size_t i = 0; i < before.size(); ++i) std::copy(first[i].begin(), first[i].end(), before[i].begin());
    resize_(renderer, window);
    int left = 0;
    const auto letGo = [&](std::size_t entry, std::size_t member) {
        IUnknown* const old = before[entry][member].Detach();
        if (!old) return;
        const bool gone = std::find(first[entry].begin(), first[entry].end(), old) == first[entry].end();
        // One more than ours, which nobody has the address of any longer.
        if (old->Release() == 1 && gone) old->Release(), ++left;
    };
    for (std::size_t i = 0; i < before.size(); ++i) {
        for (std::size_t m = kPictures; m < kMembers; ++m) letGo(i, m);
        for (std::size_t m = 0; m < kPictures; ++m) letGo(i, m);
    }
    if (left && !std::exchange(saidLeft_, true)) log::Line("vr: the engine kept %d of the pictures and views it made anew, and they were let go of for it", left);
}

std::uintptr_t Screen::FrameStarts(void* renderer, int window, FrameFn original) {
    const auto at = reinterpret_cast<std::uintptr_t>(renderer);
    void* const swap = *reinterpret_cast<void**>(at + found_.swapAt);
    if (window != 0 || !swap || (want_ == Size{} && have_ == Size{})) return original(renderer, window);

    if (want_ != have_) {
        auto* const drawnAt = reinterpret_cast<std::uint32_t*>(at + found_.windowAt);
        const std::array<std::uint32_t, 2> was{drawnAt[0], drawnAt[1]};
        changed_ = true;
        // No window is of this size, so the engine finds that it has changed.
        drawnAt[0] = drawnAt[1] = 0;
        {
            const AsWindow as(swap, want_);
            Resize(renderer, window);
        }
        drawnAt[0] = was[0], drawnAt[1] = was[1];
        have_ = want_;
        DXGI_SWAP_CHAIN_DESC now{};
        static_cast<IDXGISwapChain*>(swap)->GetDesc(&now);
        if (want_ != Size{} && want_ != Size{now.BufferDesc.Width, now.BufferDesc.Height}) {
            refused_ = want_;
            want_ = have_ = {};
            log::Line("vr: the game could not be made to draw at %u x %u and goes on at %u x %u", refused_[0], refused_[1], now.BufferDesc.Width,
                      now.BufferDesc.Height);
        } else {
            log::Line("vr: the game draws at %u x %u from here", now.BufferDesc.Width, now.BufferDesc.Height);
        }
    }
    if (have_ == Size{}) {
        changed_ = false;
        return original(renderer, window);
    }
    const std::uintptr_t result = [&] {
        const AsWindow as(swap, have_);
        return original(renderer, window);
    }();
    // The engine has just taken the window's for what it draws at.
    if (found_.size) size_[0] = have_[0], size_[1] = have_[1];
    return result;
}

}  // namespace uht::creation
