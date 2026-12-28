// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_aim_depth.h"

#include <d3dcompiler.h>

#include <cstring>
#include <stdexcept>
#include <string>

namespace uht::creation {

namespace {

using Microsoft::WRL::ComPtr;

// Each step is a thirtieth further than the last, and what the aim has gone more than a tenth behind is only in front of
// it: a hand, or the player's own back.
constexpr char kShader[] = R"(
Texture2D<float> depth : register(t0);
RWTexture2D<float> answer : register(u0);
cbuffer Ask : register(b0) { float4 from, way, edges, range; };
[numthreads(1, 1, 1)]
void Main() {
    float width, height;
    depth.GetDimensions(width, height);
    float along = range.w;
    for (float t = range.z; t < range.w; t *= 1.03) {
        const float3 p = from.xyz + way.xyz * t;
        if (p.z <= range.x) continue;
        const float2 at = float2(p.x / p.z - edges.x, edges.z - p.y / p.z) / float2(edges.y - edges.x, edges.z - edges.w);
        if (any(at < 0) || any(at >= 1)) continue;
        const float seen = range.x * range.y / (range.y - depth.Load(int3(at * float2(width, height), 0)) * (range.y - range.x));
        if (p.z >= seen && p.z < seen * 1.1) {
            along = t * seen / p.z;
            break;
        }
    }
    answer[uint2(0, 0)] = along;
}
)";

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("aim depth: ") + what + " failed (" + std::to_string(static_cast<unsigned long>(hr)) + ")");
}

// What the engine has bound for compute shaders where this binds its own.
class Kept {
public:
    explicit Kept(ID3D11DeviceContext* context) : context_(context) {
        context->CSGetShader(&shader_, nullptr, nullptr);
        context->CSGetShaderResources(0, 1, &read_);
        context->CSGetUnorderedAccessViews(0, 1, &write_);
        context->CSGetConstantBuffers(0, 1, &constants_);
    }
    ~Kept() {
        const UINT counter = static_cast<UINT>(-1);
        context_->CSSetUnorderedAccessViews(0, 1, write_.GetAddressOf(), &counter);
        context_->CSSetShaderResources(0, 1, read_.GetAddressOf());
        context_->CSSetConstantBuffers(0, 1, constants_.GetAddressOf());
        context_->CSSetShader(shader_.Get(), nullptr, 0);
    }
    Kept(const Kept&) = delete;
    Kept& operator=(const Kept&) = delete;

private:
    ID3D11DeviceContext* const context_;
    ComPtr<ID3D11ComputeShader> shader_;
    ComPtr<ID3D11ShaderResourceView> read_;
    ComPtr<ID3D11UnorderedAccessView> write_;
    ComPtr<ID3D11Buffer> constants_;
};

}  // namespace

void AimDepth::Make(ID3D11Device* device) {
    ComPtr<ID3DBlob> code, errors;
    Check(D3DCompile(kShader, std::strlen(kShader), nullptr, nullptr, nullptr, "Main", "cs_5_0", 0, 0, &code, &errors), "D3DCompile");
    Check(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader_), "CreateComputeShader");
    const CD3D11_BUFFER_DESC constants(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
    Check(device->CreateBuffer(&constants, nullptr, &constants_), "CreateBuffer");
    CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R32_FLOAT, 1, 1, 1, 1, D3D11_BIND_UNORDERED_ACCESS);
    Check(device->CreateTexture2D(&desc, nullptr, &answer_), "CreateTexture2D");
    Check(device->CreateUnorderedAccessView(answer_.Get(), nullptr, &write_), "CreateUnorderedAccessView");
    desc.BindFlags = 0, desc.Usage = D3D11_USAGE_STAGING, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (auto& w : waiting_) Check(device->CreateTexture2D(&desc, nullptr, &w), "CreateTexture2D (to read back)");
}

void AimDepth::Look(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11ShaderResourceView* depth, const Ask& ask) {
    if (!shader_) Make(device);
    // The oldest first, so that the newest answer is the one that stays.
    for (int k = 0; k < kWaiting; ++k) {
        const int i = (next_ + k) % kWaiting;
        D3D11_MAPPED_SUBRESOURCE at;
        if (!asked_[i] || FAILED(context->Map(waiting_[i].Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &at))) continue;
        along_ = *static_cast<const float*>(at.pData);
        context->Unmap(waiting_[i].Get(), 0);
        asked_[i] = false;
    }
    if (asked_[next_]) return;
    const Constants c{{ask.from[0], ask.from[1], ask.from[2], 0}, {ask.way[0], ask.way[1], ask.way[2], 0}, ask.edges, {ask.zNear, ask.zFar, ask.nearest, ask.farthest}};
    context->UpdateSubresource(constants_.Get(), 0, nullptr, &c, 0, 0);
    // A depth buffer that is still bound to be drawn with cannot be read.
    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets{};
    ComPtr<ID3D11DepthStencilView> bound;
    context->OMGetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), &bound);
    context->OMSetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), nullptr);
    {
        const Kept kept(context);
        const UINT counter = static_cast<UINT>(-1);
        context->CSSetShader(shader_.Get(), nullptr, 0);
        context->CSSetShaderResources(0, 1, &depth);
        context->CSSetUnorderedAccessViews(0, 1, write_.GetAddressOf(), &counter);
        context->CSSetConstantBuffers(0, 1, constants_.GetAddressOf());
        context->Dispatch(1, 1, 1);
    }
    context->OMSetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), bound.Get());
    for (ID3D11RenderTargetView* const t : targets)
        if (t) t->Release();
    context->CopyResource(waiting_[next_].Get(), answer_.Get());
    asked_[next_] = true;
    next_ = (next_ + 1) % kWaiting;
}

void AimDepth::LetGo() { *this = {}; }

}  // namespace uht::creation
