// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_d3d11.h"

#include <d3dcompiler.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>

namespace uht::stereo {
namespace {

using Microsoft::WRL::ComPtr;

void Check(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return;
    char code[16];
    std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
    throw std::runtime_error(std::string("3D: ") + what + " failed with " + code);
}

DXGI_FORMAT Typeless(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_TYPELESS;
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_TYPELESS;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_TYPELESS;
        default: throw std::runtime_error("3D: the game draws its picture in DXGI format " + std::to_string(f) + ", which is not handled");
    }
}

ComPtr<ID3DBlob> Compile(const char* entry, const char* target) {
    ComPtr<ID3DBlob> code, errors;
    const HRESULT hr = D3DCompile(kShader, std::strlen(kShader), nullptr, nullptr, nullptr, entry, target, 0, 0, &code, &errors);
    if (FAILED(hr) && errors) throw std::runtime_error(std::string("3D: ") + static_cast<const char*>(errors->GetBufferPointer()));
    Check(hr, "D3DCompile");
    return code;
}

// Every picture the shader reads.
constexpr UINT kViews = 5;

// Puts back everything the pass touches.
class Saved {
public:
    explicit Saved(ID3D11DeviceContext* c) : c_(c) {
        c->IAGetInputLayout(&layout_);
        c->IAGetPrimitiveTopology(&topology_);
        c->VSGetShader(&vs_, nullptr, nullptr);
        c->HSGetShader(&hs_, nullptr, nullptr);
        c->DSGetShader(&ds_, nullptr, nullptr);
        c->GSGetShader(&gs_, nullptr, nullptr);
        c->PSGetShader(&ps_, nullptr, nullptr);
        c->PSGetConstantBuffers(0, 1, &constants_);
        c->PSGetShaderResources(0, kViews, views_);
        c->PSGetSamplers(0, 1, &sampler_);
        c->RSGetState(&raster_);
        c->RSGetViewports(&viewports_, nullptr);
        c->RSGetViewports(&viewports_, viewport_);
        c->OMGetBlendState(&blend_, factor_, &mask_);
        c->OMGetDepthStencilState(&depth_, &stencil_);
        c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets_, &depthView_);
        c->GetPredication(&predicate_, &predicateValue_);
    }
    ~Saved() {
        c_->IASetInputLayout(layout_.Get());
        c_->IASetPrimitiveTopology(topology_);
        c_->VSSetShader(vs_.Get(), nullptr, 0);
        c_->HSSetShader(hs_.Get(), nullptr, 0);
        c_->DSSetShader(ds_.Get(), nullptr, 0);
        c_->GSSetShader(gs_.Get(), nullptr, 0);
        c_->PSSetShader(ps_.Get(), nullptr, 0);
        c_->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
        // The targets first: a view of a texture still bound as a target would be refused.
        c_->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets_, depthView_.Get());
        c_->PSSetShaderResources(0, kViews, views_);
        c_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
        c_->RSSetState(raster_.Get());
        c_->RSSetViewports(viewports_, viewport_);
        c_->OMSetBlendState(blend_.Get(), factor_, mask_);
        c_->OMSetDepthStencilState(depth_.Get(), stencil_);
        c_->SetPredication(predicate_.Get(), predicateValue_);
        for (ID3D11RenderTargetView* t : targets_)
            if (t) t->Release();
        for (ID3D11ShaderResourceView* v : views_)
            if (v) v->Release();
    }
    Saved(const Saved&) = delete;
    Saved& operator=(const Saved&) = delete;

private:
    ID3D11DeviceContext* c_;
    ComPtr<ID3D11InputLayout> layout_;
    D3D11_PRIMITIVE_TOPOLOGY topology_{};
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11HullShader> hs_;
    ComPtr<ID3D11DomainShader> ds_;
    ComPtr<ID3D11GeometryShader> gs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11Buffer> constants_;
    ID3D11ShaderResourceView* views_[kViews] = {};
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11RasterizerState> raster_;
    UINT viewports_ = 0;
    D3D11_VIEWPORT viewport_[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    ComPtr<ID3D11BlendState> blend_;
    FLOAT factor_[4] = {};
    UINT mask_ = 0;
    ComPtr<ID3D11DepthStencilState> depth_;
    UINT stencil_ = 0;
    ID3D11RenderTargetView* targets_[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ComPtr<ID3D11DepthStencilView> depthView_;
    ComPtr<ID3D11Predicate> predicate_;
    BOOL predicateValue_ = FALSE;
};

}  // namespace

DXGI_FORMAT RawFormat(DXGI_FORMAT f) {
    switch (Typeless(f)) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
        default: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    }
}

bool IsSrgb(DXGI_FORMAT f) { return f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; }

CompositorD3D11::CompositorD3D11(ID3D11Device* device, ID3D11DeviceContext* context) : device_(device), context_(context) {
    // Once: 3D switched on makes these anew in the middle of a game, and compiling holds up its frame.
    static const ComPtr<ID3DBlob> vs = Compile("VSMain", "vs_4_0"), ps = Compile("PSMain", "ps_4_0");
    Check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vs_), "CreateVertexShader");
    Check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ps_), "CreatePixelShader");
    const CD3D11_BUFFER_DESC constants(sizeof(ShaderConstants), D3D11_BIND_CONSTANT_BUFFER);
    Check(device->CreateBuffer(&constants, nullptr, &constants_), "CreateBuffer (constants)");
    CD3D11_SAMPLER_DESC sampler{CD3D11_DEFAULT{}};
    Check(device->CreateSamplerState(&sampler, &sampler_), "CreateSamplerState");
    const CD3D11_BLEND_DESC blend{CD3D11_DEFAULT{}};
    Check(device->CreateBlendState(&blend, &blend_), "CreateBlendState");
    CD3D11_RASTERIZER_DESC raster{CD3D11_DEFAULT{}};
    raster.CullMode = D3D11_CULL_NONE;
    Check(device->CreateRasterizerState(&raster, &raster_), "CreateRasterizerState");
    CD3D11_DEPTH_STENCIL_DESC depth{CD3D11_DEFAULT{}};
    depth.DepthEnable = FALSE;
    Check(device->CreateDepthStencilState(&depth, &depth_), "CreateDepthStencilState");
}

// A texture the shader can read, of `from`'s size and family of formats.
void CompositorD3D11::Match(Picture& p, const D3D11_TEXTURE2D_DESC& from) {
    const DXGI_FORMAT format = Typeless(from.Format);
    if (p.texture && p.desc.Width == from.Width && p.desc.Height == from.Height && p.desc.Format == format) return;
    p = {};
    const CD3D11_TEXTURE2D_DESC desc(format, from.Width, from.Height, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
    Check(device_->CreateTexture2D(&desc, nullptr, &p.texture), "CreateTexture2D (a layer)");
    const CD3D11_SHADER_RESOURCE_VIEW_DESC view(D3D11_SRV_DIMENSION_TEXTURE2D, RawFormat(format));
    Check(device_->CreateShaderResourceView(p.texture.Get(), &view, &p.view), "CreateShaderResourceView (a layer)");
    p.desc = desc;
}

void CompositorD3D11::Take(Layer layer, ID3D11Texture2D* from) {
    D3D11_TEXTURE2D_DESC desc;
    from->GetDesc(&desc);
    Picture& p = layers_[static_cast<int>(layer)];
    Match(p, desc);
    if (desc.SampleDesc.Count > 1) {
        // In the game's own type, so that an sRGB picture's edges are mixed in linear light as the game's are.
        const DXGI_FORMAT as = desc.Format == p.desc.Format ? RawFormat(desc.Format) : desc.Format;
        context_->ResolveSubresource(p.texture.Get(), 0, from, 0, as);
    } else context_->CopySubresourceRegion(p.texture.Get(), 0, 0, 0, 0, from, 0, nullptr);
}

void CompositorD3D11::Take(Layer layer, ID3D11Texture2D* from, const D3D11_BOX& part) {
    D3D11_TEXTURE2D_DESC desc;
    from->GetDesc(&desc);
    desc.Width = part.right - part.left;
    desc.Height = part.bottom - part.top;
    Picture& p = layers_[static_cast<int>(layer)];
    Match(p, desc);
    context_->CopySubresourceRegion(p.texture.Get(), 0, 0, 0, 0, from, 0, &part);
}

void CompositorD3D11::SetPointer(const void* bgra, int width, int height) {
    pointer_ = {};
    const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_B8G8R8A8_UNORM, static_cast<UINT>(width), static_cast<UINT>(height), 1, 1,
                                     D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
    const D3D11_SUBRESOURCE_DATA data{bgra, static_cast<UINT>(width) * 4, 0};
    Check(device_->CreateTexture2D(&desc, &data, &pointer_.texture), "CreateTexture2D (the pointer)");
    Check(device_->CreateShaderResourceView(pointer_.texture.Get(), nullptr, &pointer_.view), "CreateShaderResourceView (the pointer)");
    pointer_.desc = desc;
}

void CompositorD3D11::Compose(const ShaderConstants& constants, ID3D11Texture2D* to) {
    D3D11_TEXTURE2D_DESC desc;
    to->GetDesc(&desc);
    if (desc.SampleDesc.Count > 1) {
        // Nothing copies into a multisampled swap chain, so it is drawn into as it is.
        ComPtr<ID3D11RenderTargetView> view;
        Check(device_->CreateRenderTargetView(to, nullptr, &view), "CreateRenderTargetView (the multisampled screen)");
        ShaderConstants c = constants;
        c.encode = IsSrgb(desc.Format);
        Draw(c, view.Get(), desc.Width, desc.Height);
        return;
    }
    if (!out_.texture || out_.desc.Width != desc.Width || out_.desc.Height != desc.Height || out_.desc.Format != Typeless(desc.Format)) {
        Match(out_, desc);
        const CD3D11_RENDER_TARGET_VIEW_DESC view(D3D11_RTV_DIMENSION_TEXTURE2D, RawFormat(desc.Format));
        Check(device_->CreateRenderTargetView(out_.texture.Get(), &view, outView_.ReleaseAndGetAddressOf()), "CreateRenderTargetView (the packed picture)");
    }
    Draw(constants, outView_.Get(), desc.Width, desc.Height);
    context_->CopySubresourceRegion(to, 0, 0, 0, 0, out_.texture.Get(), 0, nullptr);
}

void CompositorD3D11::DrawBehind(ID3D11Texture2D* to, bool marked) {
    ShaderConstants k;
    k.packing = kBehind;
    k.eyesMarked = marked;
    Compose(k, to);
}

void CompositorD3D11::DrawWithHud(ID3D11Texture2D* to) {
    ShaderConstants k;
    k.packing = kBehind;
    k.hud = 1;
    Compose(k, to);
}

ID3D11Texture2D* CompositorD3D11::Wide(const ShaderConstants& constants) {
    const UINT width = static_cast<UINT>(constants.size[0]) * 2, height = static_cast<UINT>(constants.size[1]);
    if (!wide_.texture || wide_.desc.Width != width || wide_.desc.Height != height) {
        wide_ = {};
        shared_.Reset();
        const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, width, height, 1, 1, D3D11_BIND_RENDER_TARGET);
        Check(device_->CreateTexture2D(&desc, nullptr, &wide_.texture), "CreateTexture2D (the full width picture)");
        Check(device_->CreateRenderTargetView(wide_.texture.Get(), nullptr, wideView_.ReleaseAndGetAddressOf()), "CreateRenderTargetView (the full width picture)");
        wide_.desc = desc;
    }
    ShaderConstants c = constants;
    c.packing = static_cast<int>(Packing::FullSideBySide);
    Draw(c, wideView_.Get(), width, height);
    return wide_.texture.Get();
}

HANDLE CompositorD3D11::ShareWide() {
    if (!shared_) {
        CD3D11_TEXTURE2D_DESC desc = CD3D11_TEXTURE2D_DESC(wide_.desc);
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        Check(device_->CreateTexture2D(&desc, nullptr, &shared_), "CreateTexture2D (the shared picture)");
        ComPtr<IDXGIResource> resource;
        Check(shared_.As(&resource), "the shared picture's IDXGIResource");
        Check(resource->GetSharedHandle(&sharedHandle_), "GetSharedHandle");
    }
    // Drawn elsewhere and copied whole, so whoever reads it never sees half a frame drawn.
    context_->CopyResource(shared_.Get(), wide_.texture.Get());
    context_->Flush();
    return sharedHandle_;
}

#ifdef UHT_DEV_INPUT
void CompositorD3D11::Dump(const std::wstring& path) {
    constexpr const wchar_t* kNames[] = {L"left", L"right", L"hud", L"behind"};
    for (std::size_t n = 0; n < std::size(kNames); ++n) {
        if (!layers_[n].texture) continue;
        D3D11_TEXTURE2D_DESC desc = layers_[n].desc;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> copy;
        Check(device_->CreateTexture2D(&desc, nullptr, &copy), "CreateTexture2D (a dump)");
        context_->CopyResource(copy.Get(), layers_[n].texture.Get());
        D3D11_MAPPED_SUBRESOURCE at{};
        Check(context_->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &at), "Map (a dump)");
        std::ofstream file(path + L"." + kNames[n] + L"." + std::to_wstring(desc.Width) + L"x" + std::to_wstring(desc.Height), std::ios::binary);
        for (UINT y = 0; y < desc.Height; ++y) file.write(static_cast<const char*>(at.pData) + static_cast<std::size_t>(y) * at.RowPitch, static_cast<std::streamsize>(desc.Width) * 4);
        context_->Unmap(copy.Get(), 0);
    }
}
#endif

void CompositorD3D11::Draw(const ShaderConstants& constants, ID3D11RenderTargetView* to, UINT width, UINT height) {
    const Saved saved(context_.Get());
    ID3D11DeviceContext* c = context_.Get();
    c->UpdateSubresource(constants_.Get(), 0, nullptr, &constants, 0, 0);
    c->SetPredication(nullptr, FALSE);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs_.Get(), nullptr, 0);
    c->HSSetShader(nullptr, nullptr, 0);
    c->DSSetShader(nullptr, nullptr, 0);
    c->GSSetShader(nullptr, nullptr, 0);
    c->PSSetShader(ps_.Get(), nullptr, 0);
    c->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    c->OMSetRenderTargets(1, &to, nullptr);
    ID3D11ShaderResourceView* views[kViews] = {layers_[0].view.Get(), layers_[1].view.Get(), layers_[2].view.Get(), pointer_.view.Get(), layers_[3].view.Get()};
    c->PSSetShaderResources(0, kViews, views);
    c->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    c->RSSetState(raster_.Get());
    const CD3D11_VIEWPORT viewport(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
    c->RSSetViewports(1, &viewport);
    c->OMSetBlendState(blend_.Get(), nullptr, 0xFFFFFFFF);
    c->OMSetDepthStencilState(depth_.Get(), 0);
    c->Draw(3, 0);
}

}  // namespace uht::stereo
