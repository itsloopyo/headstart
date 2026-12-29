// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>

#include <d3d12.h>
#include <wrl/client.h>

namespace uht::re {

// What an engine does to its finished picture on its way to the screen, encoded as a screen's is: this power, and then this
// range. The player's brightness options. Resident Evil 7 at 0.865 has 40 become 52 and 75 become 89 (run x19).
struct ScreenLevels {
    float gamma = 1, low = 0, high = 1;
    bool operator==(const ScreenLevels&) const = default;
};

// Where the engine's picture stands in one with bars over and under it: how far down, and how much more of it there is, in rows.
struct Bars {
    float top = 0, both = 0;
    bool operator==(const Bars&) const = default;
};

// Draws one 8 bit picture from two of the engine's, encoded as a screen's is. The presenting thread only.
class TwoPictures12 {
public:
    struct Picture {
        ID3D12Resource* texture = nullptr;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_RENDER_TARGET;  // as it is found, and is left in
    };
    // What the answer is in.
    static constexpr D3D12_RESOURCE_STATES kState = D3D12_RESOURCE_STATE_RENDER_TARGET;

    // `pixel` is the body of the pixel shader. It reads `first` and `second` at `at`, and has the bars as barTop,
    // Encode, Decode and OnScreen, which is Encode and then the levels. `what` names the picture where Direct3D refuses a step.
    TwoPictures12(const char* pixel, const char* what) : pixel_(pixel), what_(what) {}
    ~TwoPictures12();
    // Good until the next call. With `clear`, both are left stereo::kEyesCleared. Throws std::runtime_error when Direct3D
    // refuses a step.
    ID3D12Resource* Draw(ID3D12Device* device, ID3D12CommandQueue* queue, const Picture& first, const Picture& second, UINT width, UINT height, const ScreenLevels& levels,
                         bool clear, const Bars& bars = {});
    // Nothing at all, of that size.
    ID3D12Resource* Nothing(ID3D12Device* device, ID3D12CommandQueue* queue, UINT width, UINT height);

private:
    template <class T>
    using Com = Microsoft::WRL::ComPtr<T>;
    static constexpr int kOnTheirWay = 4;
    // What a submission uses, until the GPU is done with it.
    struct Submission {
        Com<ID3D12CommandAllocator> allocator;
        Com<ID3D12DescriptorHeap> reads;
        Com<ID3D12Resource> holds[3];
        UINT64 done = 0;
    };

    void Check(HRESULT hr, const char* step) const;
    Com<ID3D10Blob> Compile(const char* entry, const char* target) const;
    D3D12_CPU_DESCRIPTOR_HANDLE Target(UINT which) const;
    void Make(ID3D12Device* device, UINT width, UINT height);
    Submission& Begin();
    void End(Submission& s, ID3D12CommandQueue* queue);

    const char *pixel_, *what_;
    Com<ID3D12Device> device_;
    Com<ID3D12RootSignature> root_;
    Com<ID3D12PipelineState> pipeline_;
    Com<ID3D12GraphicsCommandList> list_;
    Com<ID3D12DescriptorHeap> targets_;  // the answer's, and the two's
    Com<ID3D12Fence> fence_;
    HANDLE passed_ = nullptr;
    Com<ID3D12Resource> drawn_;
    Submission submissions_[kOnTheirWay];
    int next_ = 0;
    UINT64 signalled_ = 0;
};

}  // namespace uht::re
