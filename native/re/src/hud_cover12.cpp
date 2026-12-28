// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud_cover12.h"

#include <d3dcompiler.h>

#include <stdexcept>
#include <string>
#include <utility>

#include "stereo/d3d12_bridge.h"

namespace uht::re {
namespace {

constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

constexpr char kShader[] = R"(
Texture2D onBlack : register(t0);
Texture2D onWhite : register(t1);
float4 Vertex(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0, 1); }
float4 Pixel(float4 at : SV_Position) : SV_Target {
    // What glows adds to the white, so the difference is taken before either is cut off at 1.
    float3 c = max(onBlack.Load(int3(at.xy, 0)).rgb, 0), white = saturate(onWhite.Load(int3(at.xy, 0)).rgb - c);
    c = saturate(c);
    // The engine's texture has the least of its bits in blue.
    return float4(c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055, 1 - (white.r + white.g) / 2);
}
)";

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("3D on Direct3D 12: ") + what + " for the HUD failed");
}

Microsoft::WRL::ComPtr<ID3DBlob> Compile(const char* entry, const char* target) {
    Microsoft::WRL::ComPtr<ID3DBlob> code, said;
    if (FAILED(D3DCompile(kShader, sizeof kShader - 1, nullptr, nullptr, nullptr, entry, target, 0, 0, &code, &said)))
        throw std::runtime_error(std::string("3D on Direct3D 12: the HUD's shader does not compile: ") +
                                 (said ? static_cast<const char*>(said->GetBufferPointer()) : "no reason given"));
    return code;
}

void Move(ID3D12GraphicsCommandList* list, ID3D12Resource* what, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {what, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    if (from != to) list->ResourceBarrier(1, &b);
}

}  // namespace

HudCover12::~HudCover12() {
    // The GPU may still read them, and waiting for it as the process ends would wait for a thread that is gone.
    if (fence_ && fence_->GetCompletedValue() < signalled_) {
        for (Submission& s : submissions_) {
            s.allocator.Detach();
            s.reads.Detach();
            for (auto& h : s.holds) h.Detach();
        }
        list_.Detach();
        targets_.Detach();
        hud_.Detach();
        pipeline_.Detach();
        root_.Detach();
    }
}

void HudCover12::Make(ID3D12Device* device, UINT width, UINT height) {
    if (device_.Get() != device) {
        for (Submission& s : submissions_) s = {};
        root_.Reset(), pipeline_.Reset(), list_.Reset(), targets_.Reset(), fence_.Reset(), hud_.Reset();
        signalled_ = 0;
        device_ = device;
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 2;
        D3D12_ROOT_PARAMETER parameter{};
        parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameter.DescriptorTable = {1, &range};
        parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters = 1;
        signature.pParameters = &parameter;
        // The game has d3d12.dll loaded: linked to, it would load with every game.
        const auto serialize = reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(GetProcAddress(GetModuleHandleW(L"d3d12.dll"), "D3D12SerializeRootSignature"));
        if (!serialize) throw std::runtime_error("3D on Direct3D 12: d3d12.dll serializes no root signature");
        Com<ID3DBlob> bytes;
        Check(serialize(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &bytes, nullptr), "a root signature");
        Check(device->CreateRootSignature(0, bytes->GetBufferPointer(), bytes->GetBufferSize(), IID_PPV_ARGS(&root_)), "a root signature");
        const Com<ID3DBlob> vertex = Compile("Vertex", "vs_5_0"), pixel = Compile("Pixel", "ps_5_0");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature = root_.Get();
        p.VS = {vertex->GetBufferPointer(), vertex->GetBufferSize()};
        p.PS = {pixel->GetBufferPointer(), pixel->GetBufferSize()};
        p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        p.SampleMask = UINT_MAX;
        p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.NumRenderTargets = 1;
        p.RTVFormats[0] = kFormat;
        p.SampleDesc.Count = 1;
        Check(device->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&pipeline_)), "a pipeline");
        for (Submission& s : submissions_) {
            Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator)), "a command allocator");
            const D3D12_DESCRIPTOR_HEAP_DESC reads = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
            Check(device->CreateDescriptorHeap(&reads, IID_PPV_ARGS(&s.reads)), "a descriptor heap");
        }
        Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, submissions_[0].allocator.Get(), nullptr, IID_PPV_ARGS(&list_)), "a command list");
        Check(list_->Close(), "a command list");
        const D3D12_DESCRIPTOR_HEAP_DESC targets = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        Check(device->CreateDescriptorHeap(&targets, IID_PPV_ARGS(&targets_)), "a descriptor heap");
        Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "a fence");
    }
    if (hud_) {
        const D3D12_RESOURCE_DESC has = hud_->GetDesc();
        if (has.Width == width && has.Height == height) return;
    }
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = kFormat;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    hud_.Reset();
    Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kState, nullptr, IID_PPV_ARGS(&hud_)), "a texture");
    device->CreateRenderTargetView(hud_.Get(), nullptr, targets_->GetCPUDescriptorHandleForHeapStart());
}

HudCover12::Submission& HudCover12::Begin() {
    Submission& s = submissions_[next_];
    next_ = (next_ + 1) % kOnTheirWay;
    // With no event, Direct3D blocks the thread itself.
    if (fence_->GetCompletedValue() < s.done) Check(fence_->SetEventOnCompletion(s.done, nullptr), "waiting");
    Check(s.allocator->Reset(), "a command allocator");
    Check(list_->Reset(s.allocator.Get(), nullptr), "a command list");
    return s;
}

void HudCover12::End(Submission& s, ID3D12CommandQueue* queue) {
    Check(list_->Close(), "a command list");
    s.holds[2] = hud_;
    ID3D12CommandList* const lists[] = {list_.Get()};
    queue->ExecuteCommandLists(1, lists);
    Check(queue->Signal(fence_.Get(), ++signalled_), "a signal");
    s.done = signalled_;
}

ID3D12Resource* HudCover12::Take(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& onBlack, const Picture& onWhite) {
    const D3D12_RESOURCE_DESC desc = onBlack.texture->GetDesc(), second = onWhite.texture->GetDesc();
    if (desc.Width != second.Width || desc.Height != second.Height) throw std::runtime_error("3D on Direct3D 12: the HUD's two pictures are not alike");
    Make(device, static_cast<UINT>(desc.Width), desc.Height);
    const stereo::Bridge12::Recording recording;
    Submission& s = Begin();
    const Picture* const both[2] = {&onBlack, &onWhite};
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (UINT i = 0; i < 2; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE at = s.reads->GetCPUDescriptorHandleForHeapStart();
        at.ptr += static_cast<SIZE_T>(i) * step;
        device->CreateShaderResourceView(both[i]->texture, nullptr, at);
        s.holds[i] = both[i]->texture;
        Move(list_.Get(), both[i]->texture, both[i]->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    const D3D12_VIEWPORT view = {0, 0, static_cast<float>(desc.Width), static_cast<float>(desc.Height), 0, 1};
    const D3D12_RECT all = {0, 0, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height)};
    const D3D12_CPU_DESCRIPTOR_HANDLE target = targets_->GetCPUDescriptorHandleForHeapStart();
    ID3D12DescriptorHeap* const heaps[] = {s.reads.Get()};
    list_->SetPipelineState(pipeline_.Get());
    list_->SetGraphicsRootSignature(root_.Get());
    list_->SetDescriptorHeaps(1, heaps);
    list_->SetGraphicsRootDescriptorTable(0, s.reads->GetGPUDescriptorHandleForHeapStart());
    list_->RSSetViewports(1, &view);
    list_->RSSetScissorRects(1, &all);
    list_->OMSetRenderTargets(1, &target, FALSE, nullptr);
    list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list_->DrawInstanced(3, 1, 0, 0);
    for (const Picture* p : both) Move(list_.Get(), p->texture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, p->state);
    End(s, queue);
    return hud_.Get();
}

ID3D12Resource* HudCover12::Nothing(ID3D12Device* device, ID3D12CommandQueue* queue, UINT width, UINT height) {
    Make(device, width, height);
    const stereo::Bridge12::Recording recording;
    Submission& s = Begin();
    constexpr float kNothing[4] = {};
    list_->ClearRenderTargetView(targets_->GetCPUDescriptorHandleForHeapStart(), kNothing, 0, nullptr);
    End(s, queue);
    return hud_.Get();
}

}  // namespace uht::re
