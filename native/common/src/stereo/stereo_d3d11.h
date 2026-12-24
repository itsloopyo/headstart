// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <string>

#include "stereo_packing.h"
#include "stereo_shader.h"

namespace uht::stereo {

// The pictures of one frame and the pass that packs them, on Direct3D 11. Every call is made on the
// thread that owns the immediate context, and leaves the context as it found it. A call Direct3D
// refuses throws std::runtime_error naming it.
class CompositorD3D11 {
public:
    enum class Layer { Left, Right, Hud, Behind };

    CompositorD3D11(ID3D11Device* device, ID3D11DeviceContext* context);

    // Copies `from`, a picture the size of the screen, into a layer. A multisampled one is resolved.
    void Take(Layer layer, ID3D11Texture2D* from);
    // The same with `part` of a picture that is not multisampled.
    void Take(Layer layer, ID3D11Texture2D* from, const D3D11_BOX& part);

    // The mouse pointer: straight BGRA already times its alpha, `width` x `height`, from the top left.
    void SetPointer(const void* bgra, int width, int height);

    // Packs the layers into `to`. Without a right eye (`constants.hud` 0 and no Take(Right)) hand the
    // same picture to both.
    void Compose(const ShaderConstants& constants, ID3D11Texture2D* to);

    // Packs the layers side by side at full width, into a picture of our own twice `constants.size` wide
    // that is good until the next call. DXGI_FORMAT_R8G8B8A8_UNORM, holding sRGB values.
    ID3D11Texture2D* Wide(const ShaderConstants& constants);

    // Puts the last Wide picture where another process can open it. The handle is the same until the
    // picture's size changes.
    HANDLE ShareWide();

#ifdef UHT_DEV_INPUT
    // Writes each layer beside `path` as raw 32-bit pixels, <path>.<layer>.<width>x<height>.
    void Dump(const std::wstring& path);
#endif

    ID3D11Device* Device() const { return device_.Get(); }
    // The left eye by itself and covering nothing, into `to`, for a HUD to be drawn over. Taken back as
    // Layer::Behind, it is what the HUD's own colour is told from.
    void DrawBehind(ID3D11Texture2D* to, bool marked);
    // The same with the HUD last taken drawn over it.
    void DrawWithHud(ID3D11Texture2D* to);
    // The HUD last taken has 2 bits for its cover.
    bool HudIsCoarse() const { return layers_[static_cast<int>(Layer::Hud)].desc.Format == DXGI_FORMAT_R10G10B10A2_TYPELESS; }

private:
    struct Picture {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        D3D11_TEXTURE2D_DESC desc{};
    };
    void Match(Picture& p, const D3D11_TEXTURE2D_DESC& from);
    void Draw(const ShaderConstants& constants, ID3D11RenderTargetView* to, UINT width, UINT height);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth_;
    Picture layers_[4];
    Picture pointer_;
    Picture wide_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> wideView_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> shared_;
    HANDLE sharedHandle_ = nullptr;
    // What is drawn before it is copied to a target that takes no view of the format wanted.
    Picture out_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> outView_;
};

// The family of formats `f` is of. Throws std::runtime_error for one that is not handled.
DXGI_FORMAT Typeless(DXGI_FORMAT f);
// The format to read `f`'s stored values through as they are, sRGB ones included.
DXGI_FORMAT RawFormat(DXGI_FORMAT f);
bool IsSrgb(DXGI_FORMAT f);

}  // namespace uht::stereo
