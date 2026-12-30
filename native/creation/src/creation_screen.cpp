// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_screen.h"

#include <d3dcompiler.h>
#include <dxgi1_5.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "stereo/d3d11_state.h"

namespace uht::creation {

namespace {

namespace log = cameraunlock::logging;

constexpr int kGetBuffer = 9, kGetDesc = 12, kResizeBuffers = 13;
constexpr std::size_t kMostMethods = 41;
using Microsoft::WRL::ComPtr;

template <class As>
bool Is(IUnknown* swap) {
    ComPtr<As> as;
    return SUCCEEDED(swap->QueryInterface(IID_PPV_ARGS(&as)));
}

// How many methods the swap chain has, by the newest of its interfaces.
std::size_t MethodsOf(IUnknown* swap) {
    if (Is<IDXGISwapChain4>(swap)) return kMostMethods;
    if (Is<IDXGISwapChain3>(swap)) return 40;
    if (Is<IDXGISwapChain2>(swap)) return 36;
    return Is<IDXGISwapChain1>(swap) ? 29 : 18;
}

using GetBufferFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, REFIID, void**);
using GetDescFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, DXGI_SWAP_CHAIN_DESC*);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

void* const* g_own = nullptr;
std::array<UINT, 2> g_size{};
HRESULT g_resized = S_OK;
ComPtr<ID3D11Texture2D>* g_standIn = nullptr;

HRESULT STDMETHODCALLTYPE GetDesc(IDXGISwapChain* swap, DXGI_SWAP_CHAIN_DESC* desc) {
    const HRESULT hr = reinterpret_cast<GetDescFn>(g_own[kGetDesc])(swap, desc);
    RECT client;
    if (SUCCEEDED(hr) && GetClientRect(desc->OutputWindow, &client))
        desc->BufferDesc.Width = static_cast<UINT>(client.right), desc->BufferDesc.Height = static_cast<UINT>(client.bottom);
    return hr;
}

HRESULT STDMETHODCALLTYPE GetBuffer(IDXGISwapChain* swap, UINT index, REFIID as, void** out) {
    if (*g_standIn && index == 0) return (*g_standIn)->QueryInterface(as, out);
    return reinterpret_cast<GetBufferFn>(g_own[kGetBuffer])(swap, index, as, out);
}

// In place of a back buffer that cannot have another size, a picture of that size. None where the window's own has it.
HRESULT StandIn(IDXGISwapChain* swap, UINT width, UINT height) {
    ComPtr<ID3D11Texture2D> windows;
    ComPtr<ID3D11Device> device;
    HRESULT hr = reinterpret_cast<GetBufferFn>(g_own[kGetBuffer])(swap, 0, IID_PPV_ARGS(&windows));
    if (FAILED(hr)) return hr;
    D3D11_TEXTURE2D_DESC desc;
    windows->GetDesc(&desc);
    if (desc.SampleDesc.Count > 1) return DXGI_ERROR_INVALID_CALL;  // ToWindow reads one sample
    if (desc.Width == width && desc.Height == height) {
        g_standIn->Reset();
        return S_OK;
    }
    desc.Width = width, desc.Height = height;
    desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = 0;
    windows->GetDevice(&device);
    ComPtr<ID3D11Texture2D> made;
    if (SUCCEEDED(hr = device->CreateTexture2D(&desc, nullptr, &made))) *g_standIn = made;
    return hr;
}

HRESULT STDMETHODCALLTYPE ResizeBuffers(IDXGISwapChain* swap, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
    if (width == 0 && height == 0) width = g_size[0], height = g_size[1];
    g_resized = reinterpret_cast<ResizeBuffersFn>(g_own[kResizeBuffers])(swap, count, width, height, format, flags);
    if (SUCCEEDED(g_resized)) {
        g_standIn->Reset();
    } else if (g_resized == DXGI_ERROR_INVALID_CALL) {
        // Somebody still has the old back buffer. In Fallout 4 one view of it is never given back.
        DXGI_SWAP_CHAIN_DESC desc{};
        if (width == 0 && SUCCEEDED(GetDesc(swap, &desc))) width = desc.BufferDesc.Width, height = desc.BufferDesc.Height;
        g_resized = StandIn(swap, width, height);
    }
    return g_resized;
}

constexpr char kShader[] = R"(
Texture2D picture : register(t0);
SamplerState smooth : register(s0);
void Corner(uint i : SV_VertexID, out float2 at : TEXCOORD, out float4 to : SV_Position) {
    at = float2(i & 1, i >> 1) * 2;
    to = float4(at.x * 2 - 1, 1 - at.y * 2, 0, 1);
}
float4 Colour(float2 at : TEXCOORD) : SV_Target { return picture.Sample(smooth, at); }
)";

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("the window's picture: ") + what + " failed (" + std::to_string(static_cast<unsigned long>(hr)) + ")");
}

}  // namespace

class Screen::AsWindow {
public:
    AsWindow(void* swap, const Size& size, ComPtr<ID3D11Texture2D>& standIn) : swap_(static_cast<void***>(swap)), own_(*swap_) {
        std::copy_n(own_, MethodsOf(static_cast<IUnknown*>(swap)), methods_.begin());
        methods_[kGetBuffer] = reinterpret_cast<void*>(&GetBuffer);
        methods_[kGetDesc] = reinterpret_cast<void*>(&GetDesc);
        methods_[kResizeBuffers] = reinterpret_cast<void*>(&ResizeBuffers);
        g_own = own_, g_size = size, g_standIn = std::addressof(standIn);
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
    ComPtr<ID3D11Texture2D> now;
    D3D11_TEXTURE2D_DESC desc{};
    if (standIn_) now = standIn_;
    else if (!swap || FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&now)))) return false;
    now->GetDesc(&desc);
    return now.Get() == buffer && desc.Width == width && desc.Height == height;
}

void Screen::ToWindow(ID3D11Device* device, ID3D11DeviceContext* c, ID3D11Texture2D* windows) {
    if (!vs_) {
        ComPtr<ID3DBlob> vs, ps;
        Check(D3DCompile(kShader, std::strlen(kShader), nullptr, nullptr, nullptr, "Corner", "vs_5_0", 0, 0, &vs, nullptr), "D3DCompile");
        Check(D3DCompile(kShader, std::strlen(kShader), nullptr, nullptr, nullptr, "Colour", "ps_5_0", 0, 0, &ps, nullptr), "D3DCompile");
        const CD3D11_SAMPLER_DESC smooth(D3D11_DEFAULT);
        Check(device->CreateSamplerState(&smooth, &smooth_), "CreateSamplerState");
        Check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ps_), "CreatePixelShader");
        Check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vs_), "CreateVertexShader");
    }
    ComPtr<ID3D11ShaderResourceView> from;
    ComPtr<ID3D11RenderTargetView> to;
    Check(device->CreateShaderResourceView(standIn_.Get(), nullptr, &from), "CreateShaderResourceView");
    Check(device->CreateRenderTargetView(windows, nullptr, &to), "CreateRenderTargetView");
    D3D11_TEXTURE2D_DESC desc;
    windows->GetDesc(&desc);
    const stereo::d3d11::Saved saved(c);
    c->SetPredication(nullptr, FALSE);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs_.Get(), nullptr, 0);
    c->HSSetShader(nullptr, nullptr, 0);
    c->DSSetShader(nullptr, nullptr, 0);
    c->GSSetShader(nullptr, nullptr, 0);
    c->PSSetShader(ps_.Get(), nullptr, 0);
    c->RSSetState(nullptr);
    c->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    c->OMSetDepthStencilState(nullptr, 0);
    // The game may still have the picture as its target, and then no shader reads it.
    c->OMSetRenderTargets(1, to.GetAddressOf(), nullptr);
    c->PSSetShaderResources(0, 1, from.GetAddressOf());
    c->PSSetSamplers(0, 1, smooth_.GetAddressOf());
    const CD3D11_VIEWPORT all(0.0f, 0.0f, static_cast<float>(desc.Width), static_cast<float>(desc.Height));
    c->RSSetViewports(1, &all);
    c->Draw(3, 0);
    ID3D11ShaderResourceView* const none = nullptr;
    c->PSSetShaderResources(0, 1, &none);
}

void Screen::Want(UINT width, UINT height) {
    constexpr int kSteadyFrames = 60;
    const Size size = refused_ != Size{} && Size{width, height} == refused_ ? want_ : Size{width, height};
    if (size == want_ || size != std::exchange(next_, size)) asked_ = 0;
    if (size != want_ && (want_ == Size{} || size == Size{} || ++asked_ >= kSteadyFrames)) want_ = size;
}

void Screen::Resize(void* renderer, int window) {
    // A target's entry: its picture and a copy of it, then the views to draw into it, to read it, to read the copy and for
    // compute shaders to write into it.
    constexpr std::size_t kMembers = 6, kDraw = 2, kRead = 3, kWrite = 5;
    using Entry = std::array<IUnknown*, kMembers>;
    const auto at = reinterpret_cast<std::uintptr_t>(renderer);
    const auto* const first = reinterpret_cast<const Entry*>(at + found_.targetsAt - kRead * sizeof(void*));
    IUnknown* const* const kept = reinterpret_cast<IUnknown* const*>(at + found_.keptAt);
    // The engine lets go of an entry only where there is a view to draw into it, and never of the view to write; of the depth
    // buffers only up to the first gap, and never of a cube map. Whatever else is gone afterwards may still be somebody's.
    std::vector<ComPtr<IUnknown>> lost;
    {
        // DXGI refuses the new size while anybody holds the window's own picture or a view of it.
        ComPtr<ID3D11Texture2D> windows;
        (*reinterpret_cast<IDXGISwapChain**>(at + found_.swapAt))->GetBuffer(0, IID_PPV_ARGS(&windows));
        const auto isWindows = [&](IUnknown* member) {
            ComPtr<ID3D11View> view;
            ComPtr<ID3D11Resource> of;
            if (!member || !windows) return false;
            if (SUCCEEDED(member->QueryInterface(IID_PPV_ARGS(&view)))) view->GetResource(&of);
            return member == windows.Get() || of.Get() == windows.Get();
        };
        // Views before the pictures they hold.
        for (const std::size_t member : {kWrite, std::size_t{4}, kRead, std::size_t{1}, std::size_t{0}})
            for (std::size_t i = 0; i < found_.targets; ++i)
                if ((member == kWrite || !first[i][kDraw]) && first[i][member] && !isWindows(first[i][member])) lost.emplace_back(first[i][member]);
        for (const bool views : {true, false})
            for (std::uint32_t i = 0; i < found_.kept; ++i)
                if (ComPtr<ID3D11View> view; kept[i] && SUCCEEDED(kept[i]->QueryInterface(IID_PPV_ARGS(&view))) == views) lost.emplace_back(kept[i]);
    }
    // Where somebody else has one too, the engine may let go of its own and leave theirs.
    std::vector<bool> enginesAlone;
    for (const auto& was : lost) {
        was->AddRef();
        enginesAlone.push_back(was->Release() == 2);
    }
    resize_(renderer, window);
    int left = 0;
    for (std::size_t i = 0; i < lost.size(); ++i) {
        IUnknown* const old = lost[i].Detach();
        const auto has = [old](const Entry& now) { return std::find(now.begin(), now.end(), old) != now.end(); };
        const bool gone = std::none_of(first, first + found_.targets, has) && std::find(kept, kept + found_.kept, old) == kept + found_.kept;
        // One more than ours, which nobody has the address of any longer.
        if (old->Release() == 1 && gone && enginesAlone[i]) old->Release(), ++left;
    }
    if (left && !std::exchange(saidLeft_, true)) log::Line("vr: the engine kept %d of the pictures and views it made anew, and they were let go of for it", left);
}

void Screen::LightAll(const Size& size) {
    if (!tiles_) return;
    using MakeFn = void* (*)(void* renderer, std::uint32_t bytes, std::uint32_t count, bool shaderWrites, bool, const void* data, bool, bool);
    using ReleaseFn = void (*)(void* renderer, void* buffer);
    constexpr std::uint32_t kTile = code::LightTiles::kTile;
    void* const renderer = reinterpret_cast<void*>(base_ + tiles_->renderer);
    const std::uint32_t count = ((size[0] + kTile - 1) / kTile) * ((size[1] + kTile - 1) / kTile);
    for (const code::LightTiles::Buffer& buffer : tiles_->buffers) {
        void*& at = *reinterpret_cast<void**>(base_ + buffer.at);
        // There are none where the player has tiled lighting off.
        if (!at) continue;
        void* const old = std::exchange(at, reinterpret_cast<MakeFn>(base_ + tiles_->make)(renderer, buffer.bytes, count, true, false, nullptr, false, false));
        reinterpret_cast<ReleaseFn>(base_ + tiles_->release)(renderer, old);
    }
}

std::uintptr_t Screen::FrameStarts(void* renderer, int window, FrameFn original) {
    const auto at = reinterpret_cast<std::uintptr_t>(renderer);
    void* const swap = *reinterpret_cast<void**>(at + found_.swapAt);
    if (window != 0 || !swap || (want_ == Size{} && have_ == Size{} && !standIn_)) return original(renderer, window);

    constexpr int kFramesToWait = 120;
    if (want_ != have_ && (waits_ == 0 || --waits_ == 0)) {
        auto* const drawnAt = reinterpret_cast<std::uint32_t*>(at + found_.windowAt);
        const std::array<std::uint32_t, 2> was{drawnAt[0], drawnAt[1]};
        changed_ = true;
        g_resized = S_OK;
        // No window is of this size, so the engine finds that it has changed.
        drawnAt[0] = drawnAt[1] = 0;
        {
            const AsWindow as(swap, want_, standIn_);
            Resize(renderer, window);
        }
        drawnAt[0] = was[0], drawnAt[1] = was[1];
        DXGI_SWAP_CHAIN_DESC desc{};
        static_cast<IDXGISwapChain*>(swap)->GetDesc(&desc);
        Size now{desc.BufferDesc.Width, desc.BufferDesc.Height};
        if (standIn_) {
            D3D11_TEXTURE2D_DESC drawnOn;
            standIn_->GetDesc(&drawnOn);
            now = {drawnOn.Width, drawnOn.Height};
            if (!std::exchange(saidStandIn_, true)) log::Line("vr: the window's own picture is still held, so the game draws on one of ours that is copied to it");
        }
        RECT client{};
        GetClientRect(desc.OutputWindow, &client);
        const Size windows{static_cast<UINT>(client.right), static_cast<UINT>(client.bottom)};
        LightAll(now);
        drawn_ = now, window_ = windows;
        if (want_ != Size{} && now != want_) {
            refused_ = std::exchange(want_, have_);
            log::Line("vr: the game could not be made to draw at %u x %u and goes on at %u x %u (0x%08lX)", refused_[0], refused_[1], now[0], now[1],
                      static_cast<unsigned long>(g_resized));
        } else if (want_ == Size{} && now == have_ && now != windows) {
            // It has to come back to its window's at some time, or it would be left at the headset's for good.
            waits_ = kFramesToWait;
            if (!std::exchange(saidStuck_, true)) log::Line("vr: the game could not be made to draw at its window's size again and is asked now and then");
        } else {
            have_ = want_;
            log::Line("vr: the game draws at %u x %u from here", now[0], now[1]);
        }
    }
    if (have_ == Size{} && !standIn_) {
        changed_ = false;
        return original(renderer, window);
    }
    // A picture of the window's own size can stand in too, where the window has changed. The engine's next resize ends that.
    const std::uintptr_t result = [&] {
        const AsWindow as(swap, have_, standIn_);
        return original(renderer, window);
    }();
    // The engine has just taken the window's for what it draws at.
    if (have_ != Size{}) size_[0] = have_[0], size_[1] = have_[1];
    changed_ = have_ != Size{} || standIn_;
    return result;
}

}  // namespace uht::creation
