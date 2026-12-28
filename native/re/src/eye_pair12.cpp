// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eye_pair12.h"

#include <stdexcept>
#include <string>
#include <vector>

#include "stereo/d3d12_bridge.h"
#include "stereo/stereo_shader.h"

namespace uht::re {
namespace {

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("3D on Direct3D 12: ") + what + " for the two eyes failed");
}

D3D12_RESOURCE_BARRIER To(ID3D12Resource* what, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {what, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    return b;
}

void Barriers(ID3D12GraphicsCommandList* list, std::initializer_list<D3D12_RESOURCE_BARRIER> all) {
    std::vector<D3D12_RESOURCE_BARRIER> real;
    for (const D3D12_RESOURCE_BARRIER& b : all)
        if (b.Transition.StateBefore != b.Transition.StateAfter) real.push_back(b);
    if (!real.empty()) list->ResourceBarrier(static_cast<UINT>(real.size()), real.data());
}

}  // namespace

EyePair12::~EyePair12() {
    // The GPU may still read them, and waiting for it as the process ends would wait for a thread that is gone.
    if (fence_ && fence_->GetCompletedValue() < signalled_) {
        for (Submission& s : submissions_) {
            s.allocator.Detach();
            for (auto& h : s.holds) h.Detach();
        }
        list_.Detach();
        targets_.Detach();
        both_.Detach();
    }
}

void EyePair12::Wait(UINT64 value) {
    if (fence_->GetCompletedValue() >= value) return;
    // No event: Direct3D blocks the thread itself.
    Check(fence_->SetEventOnCompletion(value, nullptr), "waiting");
}

void EyePair12::Make(ID3D12Device* device, const D3D12_RESOURCE_DESC& one) {
    if (device_.Get() != device) {
        for (Submission& s : submissions_) s = {};
        both_.Reset(), list_.Reset(), targets_.Reset(), fence_.Reset();
        signalled_ = 0;
        device_ = device;
        for (Submission& s : submissions_)
            Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator)), "a command allocator");
        Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, submissions_[0].allocator.Get(), nullptr, IID_PPV_ARGS(&list_)), "a command list");
        Check(list_->Close(), "a command list");
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heap.NumDescriptors = 2;
        Check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&targets_)), "a descriptor heap");
        Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "a fence");
    }
    if (both_) {
        const D3D12_RESOURCE_DESC has = both_->GetDesc();
        if (has.Width == one.Width * 2 && has.Height == one.Height && has.Format == one.Format) return;
    }
    D3D12_RESOURCE_DESC desc = one;
    desc.Alignment = 0;
    desc.Width *= 2;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    both_.Reset();
    Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kState, nullptr, IID_PPV_ARGS(&both_)), "a texture");
}

ID3D12Resource* EyePair12::Join(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& left, const Picture& right) {
    const D3D12_RESOURCE_DESC one = left.texture->GetDesc(), other = right.texture->GetDesc();
    if (one.Width != other.Width || one.Height != other.Height || one.Format != other.Format)
        throw std::runtime_error("3D on Direct3D 12: the engine's pictures for the two eyes are not alike");
    Make(device, one);
    Submission& s = submissions_[next_];
    next_ = (next_ + 1) % kOnTheirWay;
    Wait(s.done);
    const stereo::Bridge12::Recording recording;
    Check(s.allocator->Reset(), "a command allocator");
    Check(list_->Reset(s.allocator.Get(), nullptr), "a command list");
    const Picture* const eyes[2] = {&left, &right};
    Barriers(list_.Get(), {To(both_.Get(), kState, D3D12_RESOURCE_STATE_COPY_DEST), To(left.texture, left.state, D3D12_RESOURCE_STATE_COPY_SOURCE),
                           To(right.texture, right.state, D3D12_RESOURCE_STATE_COPY_SOURCE)});
    for (UINT i = 0; i < 2; ++i) {
        D3D12_TEXTURE_COPY_LOCATION from{}, to{};
        from.pResource = eyes[i]->texture;
        to.pResource = both_.Get();
        list_->CopyTextureRegion(&to, i * static_cast<UINT>(one.Width), 0, 0, &from, nullptr);
    }
    Barriers(list_.Get(), {To(both_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kState), To(left.texture, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                           To(right.texture, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)});
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (UINT i = 0; i < 2; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE at = targets_->GetCPUDescriptorHandleForHeapStart();
        at.ptr += static_cast<SIZE_T>(i) * step;
        device->CreateRenderTargetView(eyes[i]->texture, nullptr, at);
        list_->ClearRenderTargetView(at, stereo::kEyesCleared, 0, nullptr);
    }
    Barriers(list_.Get(), {To(left.texture, D3D12_RESOURCE_STATE_RENDER_TARGET, left.state), To(right.texture, D3D12_RESOURCE_STATE_RENDER_TARGET, right.state)});
    Check(list_->Close(), "a command list");
    s.holds[0] = left.texture;
    s.holds[1] = right.texture;
    s.holds[2] = both_;
    ID3D12CommandList* const lists[] = {list_.Get()};
    queue->ExecuteCommandLists(1, lists);
    Check(queue->Signal(fence_.Get(), ++signalled_), "a signal");
    s.done = signalled_;
    return both_.Get();
}

}  // namespace uht::re
