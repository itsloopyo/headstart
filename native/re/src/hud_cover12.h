// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d12.h>
#include <wrl/client.h>

namespace uht::re {

// The HUD with how much it covers, for an engine that draws it into a texture with no alpha. The same HUD drawn once over
// black and once over white tells both: what black leaves is its colour times its cover, and what of the white is
// missing beyond that is the cover. The presenting thread only.
class HudCover12 {
public:
    struct Picture {
        ID3D12Resource* texture = nullptr;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COPY_DEST;  // as it is found, and is left in
    };
    // What the answer is in.
    static constexpr D3D12_RESOURCE_STATES kState = D3D12_RESOURCE_STATE_RENDER_TARGET;

    ~HudCover12();
    // The two, of one size and in linear light: what is answered is encoded as a screen's picture is, and has the HUD's
    // colour times its cover (HudLayer::linear). Good until the next call. Throws std::runtime_error when Direct3D
    // refuses a step.
    ID3D12Resource* Take(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& onBlack, const Picture& onWhite);
    // A HUD with nothing in it.
    ID3D12Resource* Nothing(ID3D12Device* device, ID3D12CommandQueue* queue, UINT width, UINT height);

private:
    template <class T>
    using Com = Microsoft::WRL::ComPtr<T>;
    static constexpr int kOnTheirWay = 4;
    struct Submission {
        Com<ID3D12CommandAllocator> allocator;
        Com<ID3D12DescriptorHeap> reads;
        Com<ID3D12Resource> holds[3];
        UINT64 done = 0;
    };

    void Make(ID3D12Device* device, UINT width, UINT height);
    Submission& Begin();
    void End(Submission& s, ID3D12CommandQueue* queue);

    Com<ID3D12Device> device_;
    Com<ID3D12RootSignature> root_;
    Com<ID3D12PipelineState> pipeline_;
    Com<ID3D12GraphicsCommandList> list_;
    Com<ID3D12DescriptorHeap> targets_;
    Com<ID3D12Fence> fence_;
    Com<ID3D12Resource> hud_;
    Submission submissions_[kOnTheirWay];
    int next_ = 0;
    UINT64 signalled_ = 0;
};

}  // namespace uht::re
