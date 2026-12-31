// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <vector>

// Pictures, and Windows' software renderer (WARP) to draw them on and read them back from.
namespace uht::test {

using Microsoft::WRL::ComPtr;

struct Px {
    int r = 0, g = 0, b = 0, a = 255;
};
inline bool Same(Px a, Px b, int slack = 1) {
    return std::abs(a.r - b.r) <= slack && std::abs(a.g - b.g) <= slack && std::abs(a.b - b.b) <= slack;
}

struct Image {
    int w, h;
    std::vector<std::array<std::uint8_t, 4>> px;
    static constexpr std::size_t RowOffset(int y, int width) { return static_cast<std::size_t>(y) * width; }
    Image(int width, int height, Px fill = {}) : w(width), h(height), px(RowOffset(height, width), Bytes(fill)) {}
    static std::array<std::uint8_t, 4> Bytes(Px p) {
        return {static_cast<std::uint8_t>(p.r), static_cast<std::uint8_t>(p.g), static_cast<std::uint8_t>(p.b), static_cast<std::uint8_t>(p.a)};
    }
    void Set(int x, int y, Px p) { px[RowOffset(y, w) + x] = Bytes(p); }
    void Fill(int x0, int y0, int x1, int y1, Px p) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) Set(x, y, p);
    }
    Px At(int x, int y) const {
        const auto& p = px[RowOffset(y, w) + x];
        return {p[0], p[1], p[2], p[3]};
    }
};

static_assert(Image::RowOffset(32768, 65536) == 2147483648ULL);

struct Gpu {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11InfoQueue> said;
    explicit Gpu(bool debug = true) {
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        const auto make = [&](UINT flags) {
            return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context));
        };
        // The debug layer is an optional part of Windows.
        if (!(debug && make(D3D11_CREATE_DEVICE_DEBUG)) && !make(0)) throw std::runtime_error("no WARP device");
        device.As(&said);
    }
    // What the debug layer found wrong so far: calls a graphics card's driver is free to drop.
    UINT64 Complaints() {
        UINT64 bad = 0;
        for (UINT64 n = 0; said && n < said->GetNumStoredMessages(); ++n) {
            SIZE_T size = 0;
            said->GetMessage(n, nullptr, &size);
            std::vector<char> room(size);
            auto* const message = reinterpret_cast<D3D11_MESSAGE*>(room.data());
            if (FAILED(said->GetMessage(n, message, &size)) || message->Severity > D3D11_MESSAGE_SEVERITY_ERROR) continue;
            std::printf("%s\n", message->pDescription);
            ++bad;
        }
        return bad;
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
        desc.MiscFlags = 0;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> copy;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &copy))) throw std::runtime_error("CreateTexture2D (staging)");
        context->CopyResource(copy.Get(), t);
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m))) throw std::runtime_error("Map");
        Image i(static_cast<int>(desc.Width), static_cast<int>(desc.Height));
        for (int y = 0; y < i.h; ++y)
            std::memcpy(&i.px[Image::RowOffset(y, i.w)], static_cast<const char*>(m.pData) + y * m.RowPitch, static_cast<std::size_t>(i.w) * 4);
        context->Unmap(copy.Get(), 0);
        return i;
    }
};

}  // namespace uht::test
