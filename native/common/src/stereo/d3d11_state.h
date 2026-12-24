// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdio>
#include <stdexcept>
#include <string>

// What a pass of ours on the game's own Direct3D 11 context needs.
namespace uht::stereo::d3d11 {

using Microsoft::WRL::ComPtr;

inline void Check(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return;
    char code[16];
    std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
    throw std::runtime_error(std::string("3D: ") + what + " failed with " + code);
}

// How many pictures a shader of ours may read.
inline constexpr UINT kViews = 5;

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

}  // namespace uht::stereo::d3d11
