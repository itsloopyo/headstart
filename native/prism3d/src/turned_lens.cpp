// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "turned_lens.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <stdexcept>
#include <string>

#include "stereo/d3d11_state.h"

namespace uht::prism3d {
namespace {

using Microsoft::WRL::ComPtr;
using stereo::d3d11::Check;

struct Constants {
    Tangents shown, drawn;
    float across[4], up[4], back[4];  // the lens's axes
    float corner[2], size[2];
};

constexpr char kShader[] = R"hlsl(
cbuffer Constants : register(b0) {
    float4 shown, drawn;
    float4 across, up, back;
    float2 corner, size;
};
Texture2D<float4> eye : register(t0);
SamplerState smooth : register(s0);

float4 VSMain(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); }

float4 PSMain(float4 position : SV_Position) : SV_Target {
    float2 at = (position.xy - corner) / size;
    float3 ray = lerp(shown.x, shown.y, at.x) * across.xyz + lerp(shown.z, shown.w, at.y) * up.xyz - back.xyz;
    float2 seen = ray.xy / -ray.z;
    return eye.SampleLevel(smooth, (seen - drawn.xz) / (drawn.yw - drawn.xz), 0);
}
)hlsl";

ComPtr<ID3DBlob> Compile(const char* entry, const char* target) {
    ComPtr<ID3DBlob> code, errors;
    const HRESULT hr = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, entry, target, 0, 0, &code, &errors);
    if (FAILED(hr) && errors) throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));
    Check(hr, "D3DCompile");
    return code;
}

}  // namespace

LensPass::LensPass(ID3D11Device* device) : device_(device) {
    const ComPtr<ID3DBlob> vs = Compile("VSMain", "vs_4_0"), ps = Compile("PSMain", "ps_4_0");
    Check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vs_), "CreateVertexShader");
    Check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ps_), "CreatePixelShader");
    const CD3D11_BUFFER_DESC constants(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
    Check(device->CreateBuffer(&constants, nullptr, &constants_), "CreateBuffer");
    const CD3D11_SAMPLER_DESC sampler{CD3D11_DEFAULT{}};
    Check(device->CreateSamplerState(&sampler, &sampler_), "CreateSamplerState");
    CD3D11_RASTERIZER_DESC raster{CD3D11_DEFAULT{}};
    raster.CullMode = D3D11_CULL_NONE;
    Check(device->CreateRasterizerState(&raster, &raster_), "CreateRasterizerState");
    CD3D11_DEPTH_STENCIL_DESC depth{CD3D11_DEFAULT{}};
    depth.DepthEnable = FALSE;
    Check(device->CreateDepthStencilState(&depth, &depth_), "CreateDepthStencilState");
}

void LensPass::Draw(ID3D11DeviceContext* c, ID3D11Texture2D* eye, const TurnedLens& lens, ID3D11Texture2D* to, const D3D11_VIEWPORT& part) {
    // Blended in linear light, as the picture is seen.
    const CD3D11_SHADER_RESOURCE_VIEW_DESC read(D3D11_SRV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    const CD3D11_RENDER_TARGET_VIEW_DESC write(D3D11_RTV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    ComPtr<ID3D11ShaderResourceView> from;
    ComPtr<ID3D11RenderTargetView> target;
    Check(device_->CreateShaderResourceView(eye, &read, &from), "CreateShaderResourceView (an eye)");
    Check(device_->CreateRenderTargetView(to, &write, &target), "CreateRenderTargetView (both eyes)");

    Constants k{lens.shown, lens.drawn, {}, {}, {}, {part.TopLeftX, part.TopLeftY}, {part.Width, part.Height}};
    std::ranges::copy(vr::Turned(lens.turn, {1, 0, 0}), k.across);
    std::ranges::copy(vr::Turned(lens.turn, {0, 1, 0}), k.up);
    std::ranges::copy(vr::Turned(lens.turn, {0, 0, 1}), k.back);

    const stereo::d3d11::Saved saved(c);
    c->UpdateSubresource(constants_.Get(), 0, nullptr, &k, 0, 0);
    c->SetPredication(nullptr, FALSE);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs_.Get(), nullptr, 0);
    c->HSSetShader(nullptr, nullptr, 0);
    c->DSSetShader(nullptr, nullptr, 0);
    c->GSSetShader(nullptr, nullptr, 0);
    c->PSSetShader(ps_.Get(), nullptr, 0);
    c->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    // The eye may still be a target of the game's, and then no shader reads it.
    c->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    c->PSSetShaderResources(0, 1, from.GetAddressOf());
    c->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    c->RSSetState(raster_.Get());
    c->RSSetViewports(1, &part);
    c->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    c->OMSetDepthStencilState(depth_.Get(), 0);
    c->Draw(3, 0);
}

}  // namespace uht::prism3d
