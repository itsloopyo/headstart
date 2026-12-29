// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "two_pictures12.h"

#include <d3dcompiler.h>

#include <stdexcept>
#include <string>

#include "stereo/d3d12_bridge.h"
#include "stereo/stereo_shader.h"

namespace uht::re {
namespace {

constexpr DWORD kGpuWaitMs = 3000;
constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr UINT kLevels = sizeof(ScreenLevels) / sizeof(float), kBars = sizeof(Bars) / sizeof(float);

constexpr char kShared[] = R"(
Texture2D first : register(t0);
Texture2D second : register(t1);
cbuffer Levels : register(b0) { float gamma; float low; float high; float barTop; float bars; };
float4 Vertex(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0, 1); }
float3 Encode(float3 c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055; }
float3 Decode(float3 c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
float3 OnScreen(float3 c) { return pow(Encode(saturate(c)), gamma) * (high - low) + low; }
float4 Pixel(float4 at : SV_Position) : SV_Target {
)";

void Move(ID3D12GraphicsCommandList* list, ID3D12Resource* what, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {what, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    if (from != to) list->ResourceBarrier(1, &b);
}

}  // namespace

TwoPictures12::~TwoPictures12() {
    // The GPU may still read them, and waiting for it as the process ends would wait for a thread that is gone.
    if (fence_ && fence_->GetCompletedValue() < signalled_) {
        for (Submission& s : submissions_) {
            s.allocator.Detach();
            s.reads.Detach();
            for (auto& h : s.holds) h.Detach();
        }
        list_.Detach();
        targets_.Detach();
        drawn_.Detach();
        pipeline_.Detach();
        root_.Detach();
    }
    if (passed_) CloseHandle(passed_);
}

void TwoPictures12::Check(HRESULT hr, const char* step) const {
    if (FAILED(hr)) throw std::runtime_error(std::string("3D on Direct3D 12: ") + step + " for " + what_ + " failed");
}

Microsoft::WRL::ComPtr<ID3DBlob> TwoPictures12::Compile(const char* entry, const char* target) const {
    const std::string code = std::string(kShared) + pixel_ + "\n}\n";
    Com<ID3DBlob> made, said;
    if (FAILED(D3DCompile(code.data(), code.size(), nullptr, nullptr, nullptr, entry, target, 0, 0, &made, &said)))
        throw std::runtime_error(std::string("3D on Direct3D 12: the shader for ") + what_ + " does not compile: " +
                                 (said ? static_cast<const char*>(said->GetBufferPointer()) : "no reason given"));
    return made;
}

D3D12_CPU_DESCRIPTOR_HANDLE TwoPictures12::Target(UINT which) const {
    D3D12_CPU_DESCRIPTOR_HANDLE at = targets_->GetCPUDescriptorHandleForHeapStart();
    at.ptr += static_cast<SIZE_T>(which) * device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    return at;
}

void TwoPictures12::Make(ID3D12Device* device, UINT width, UINT height) {
    if (device_.Get() != device) {
        for (Submission& s : submissions_) s = {};
        root_.Reset(), pipeline_.Reset(), list_.Reset(), targets_.Reset(), fence_.Reset(), drawn_.Reset();
        signalled_ = 0;
        device_ = device;
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 2;
        D3D12_ROOT_PARAMETER parameters[2]{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable = {1, &range};
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[1].Constants = {0, 0, kLevels + kBars};
        for (D3D12_ROOT_PARAMETER& p : parameters) p.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters = 2;
        signature.pParameters = parameters;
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
        const D3D12_DESCRIPTOR_HEAP_DESC targets = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 3, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        Check(device->CreateDescriptorHeap(&targets, IID_PPV_ARGS(&targets_)), "a descriptor heap");
        Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "a fence");
        if (!passed_ && !(passed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr))) throw std::runtime_error("3D on Direct3D 12: Windows made no event");
    }
    if (drawn_) {
        const D3D12_RESOURCE_DESC has = drawn_->GetDesc();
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
    drawn_.Reset();
    Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kState, nullptr, IID_PPV_ARGS(&drawn_)), "a texture");
    device->CreateRenderTargetView(drawn_.Get(), nullptr, Target(0));
}

TwoPictures12::Submission& TwoPictures12::Begin() {
    Submission& s = submissions_[next_];
    next_ = (next_ + 1) % kOnTheirWay;
    // The event may have been set for an earlier value.
    const ULONGLONG until = GetTickCount64() + kGpuWaitMs;
    while (fence_->GetCompletedValue() < s.done) {
        const ULONGLONG now = GetTickCount64();
        if (now >= until) throw std::runtime_error(std::string("3D on Direct3D 12: the graphics card did not finish ") + what_ + " in 3 seconds");
        Check(fence_->SetEventOnCompletion(s.done, passed_), "waiting");
        WaitForSingleObject(passed_, static_cast<DWORD>(until - now));
    }
    Check(s.allocator->Reset(), "a command allocator");
    Check(list_->Reset(s.allocator.Get(), nullptr), "a command list");
    return s;
}

void TwoPictures12::End(Submission& s, ID3D12CommandQueue* queue) {
    Check(list_->Close(), "a command list");
    s.holds[2] = drawn_;
    ID3D12CommandList* const lists[] = {list_.Get()};
    queue->ExecuteCommandLists(1, lists);
    Check(queue->Signal(fence_.Get(), ++signalled_), "a signal");
    s.done = signalled_;
}

ID3D12Resource* TwoPictures12::Draw(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& first, const Picture& second, UINT width, UINT height,
                                    const ScreenLevels& levels, bool clear, const Bars& bars) {
    const D3D12_RESOURCE_DESC one = first.texture->GetDesc(), other = second.texture->GetDesc();
    if (one.Width != other.Width || one.Height != other.Height || one.Format != other.Format)
        throw std::runtime_error(std::string("3D on Direct3D 12: the engine's two pictures for ") + what_ + " are not alike");
    Make(device, width, height);
    const stereo::Bridge12::Recording recording;
    Submission& s = Begin();
    const Picture* const both[2] = {&first, &second};
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (UINT i = 0; i < 2; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE at = s.reads->GetCPUDescriptorHandleForHeapStart();
        at.ptr += static_cast<SIZE_T>(i) * step;
        device->CreateShaderResourceView(both[i]->texture, nullptr, at);
        s.holds[i] = both[i]->texture;
        Move(list_.Get(), both[i]->texture, both[i]->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    const D3D12_VIEWPORT view = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    const D3D12_RECT all = {0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    const D3D12_CPU_DESCRIPTOR_HANDLE target = Target(0);
    ID3D12DescriptorHeap* const heaps[] = {s.reads.Get()};
    list_->SetPipelineState(pipeline_.Get());
    list_->SetGraphicsRootSignature(root_.Get());
    list_->SetDescriptorHeaps(1, heaps);
    list_->SetGraphicsRootDescriptorTable(0, s.reads->GetGPUDescriptorHandleForHeapStart());
    list_->SetGraphicsRoot32BitConstants(1, kLevels, &levels, 0);
    list_->SetGraphicsRoot32BitConstants(1, kBars, &bars, kLevels);
    list_->RSSetViewports(1, &view);
    list_->RSSetScissorRects(1, &all);
    list_->OMSetRenderTargets(1, &target, FALSE, nullptr);
    list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list_->DrawInstanced(3, 1, 0, 0);
    for (UINT i = 0; i < 2; ++i) {
        ID3D12Resource* const texture = both[i]->texture;
        if (clear) {
            Move(list_.Get(), texture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kState);
            device->CreateRenderTargetView(texture, nullptr, Target(1 + i));
            list_->ClearRenderTargetView(Target(1 + i), stereo::kEyesCleared, 0, nullptr);
        }
        Move(list_.Get(), texture, clear ? kState : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, both[i]->state);
    }
    End(s, queue);
    return drawn_.Get();
}

ID3D12Resource* TwoPictures12::Nothing(ID3D12Device* device, ID3D12CommandQueue* queue, UINT width, UINT height) {
    Make(device, width, height);
    const stereo::Bridge12::Recording recording;
    Submission& s = Begin();
    constexpr float kNothing[4] = {};
    list_->ClearRenderTargetView(Target(0), kNothing, 0, nullptr);
    End(s, queue);
    return drawn_.Get();
}

}  // namespace uht::re
