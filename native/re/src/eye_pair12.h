// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d12.h>
#include <wrl/client.h>

namespace uht::re {

// Two pictures of one size, each drawn by the engine as a whole texture, put side by side into the one that is shown.
// The presenting thread only.
class EyePair12 {
public:
    struct Picture {
        ID3D12Resource* texture = nullptr;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_RENDER_TARGET;  // as it is found, and is left in
    };
    // What Join's picture is in.
    static constexpr D3D12_RESOURCE_STATES kState = D3D12_RESOURCE_STATE_RENDER_TARGET;

    ~EyePair12();
    // Copies both on `queue` and leaves them stereo::kNoScene, as a frame that is not drawn into them has to be found.
    // Good until the next call. Throws std::runtime_error when Direct3D refuses a step.
    ID3D12Resource* Join(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& left, const Picture& right);

private:
    void Make(ID3D12Device* device, const D3D12_RESOURCE_DESC& one);
    void Wait(UINT64 value);

    static constexpr int kOnTheirWay = 4;
    template <class T>
    using Com = Microsoft::WRL::ComPtr<T>;
    Com<ID3D12Device> device_;
    Com<ID3D12Resource> both_;
    Com<ID3D12GraphicsCommandList> list_;
    Com<ID3D12DescriptorHeap> targets_;
    Com<ID3D12Fence> fence_;
    // What a submission uses, until the GPU is done with it.
    struct Submission {
        Com<ID3D12CommandAllocator> allocator;
        Com<ID3D12Resource> holds[3];
        UINT64 done = 0;
    } submissions_[kOnTheirWay];
    int next_ = 0;
    UINT64 signalled_ = 0;
};

}  // namespace uht::re
