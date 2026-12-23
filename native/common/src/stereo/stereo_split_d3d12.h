// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <atomic>
#include <mutex>
#include <optional>
#include <unordered_map>

#include "stereo_d3d12.h"

namespace uht::stereo {

// SplitD3D11 for a game on Direct3D 12: an engine that draws its scene into a picture of ours and
// then its HUD into the back buffer. Its pipelines are made for the back buffer's own format, so
// nothing can stand in for that one. Instead it starts every frame at nothing, and holds the HUD by
// itself at Present.
//
// The picture of the eyes is black again as soon as it has been taken. So a frame that draws no scene
// into it (a loading screen, or 3D just switched off) shows as what it is, its own back buffer over
// black, and no count of frames has to agree between the threads that draw and the one that presents.
//
// Direct3D 12 does not tell what state a picture is in, so the engine's barriers are watched for the
// eyes', and counted as its command lists are submitted. The watch is there only while there is a
// picture to watch. MinHook must be initialised. One for the process.
class SplitD3D12 {
public:
    explicit SplitD3D12(PresenterD3D12& presenter);
    ~SplitD3D12();
    SplitD3D12(const SplitD3D12&) = delete;
    SplitD3D12& operator=(const SplitD3D12&) = delete;

    // Any thread: the engine is about to draw its scenes into `eyes`.
    void Watch(ID3D12Resource* eyes);
    // Any thread: the engine is told to draw no more into it. Frames on their way still count.
    void Unwatch();
    // Whether a frame drawn into the last picture handed to Watch would be split.
    bool Ready() const { return ready_.load(std::memory_order_acquire); }
    // The thread that draws: a frame's scene is drawn into the eyes, planned as `slot` (Plan::slot).
    void Drew(int slot);

    // In Present, before PresenterD3D12's: this frame's pictures, or nothing for a flat one.
    // Throws std::runtime_error when MinHook or Direct3D refuses a step.
    std::optional<Pictures12> Presenting(ID3D12Device* device);
    // The presenting thread, after that: whether Submitted and Presented have to be called.
    bool Watches() const { return eyes_ != nullptr; }

    // For the overlay, which has the game's submissions and Presents.
    void Submitted(UINT count, ID3D12CommandList* const* lists);
    void Presented(ID3D12Resource* next);

private:
    static void STDMETHODCALLTYPE OnBarrier(ID3D12GraphicsCommandList* list, UINT count, const D3D12_RESOURCE_BARRIER* barriers);
    void Hook(ID3D12Device* device);
    void Unhook();

    PresenterD3D12& presenter_;
    std::atomic<bool> ready_{false};
    std::atomic<int> slot_{0};
    std::atomic<unsigned> drew_{0};

    std::mutex lock_;  // guards the five below
    Microsoft::WRL::ComPtr<ID3D12Resource> coming_;
    bool unwatch_ = false;
    std::unordered_map<ID3D12CommandList*, D3D12_RESOURCE_STATES> recorded_;  // what each list not yet submitted leaves the eyes in
    std::optional<D3D12_RESOURCE_STATES> state_;
    std::atomic<ID3D12Resource*> watched_{nullptr};  // eyes_, for its address alone

    // The presenting thread only.
    Microsoft::WRL::ComPtr<ID3D12Resource> eyes_;
    unsigned seen_ = 0;   // drew_ at the last Present
    int idle_ = 0;        // Presents since it moved
    int leaving_ = 0;     // Presents left before the picture is let go, once Unwatch was called
    int unnamed_ = 0;     // Presents of frames drawn into eyes that no barrier has named
    bool hooked_ = false;
    void* barrier_ = nullptr;
};

}  // namespace uht::stereo
