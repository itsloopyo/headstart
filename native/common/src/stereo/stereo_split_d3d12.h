// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include "stereo_d3d12.h"

namespace uht::stereo {

// SplitD3D11 for a game on Direct3D 12: an engine that draws its scene into a picture of ours and
// then its HUD into the back buffer. Its pipelines are made for the back buffer's own format, so
// nothing can stand in for that one. Instead it starts every frame at nothing, and holds the HUD by
// itself at Present.
//
// Frame generation hands the engine pictures of its own to take for the back buffers, and copies each
// whole over the real one before Present, on another queue than the engine's. Switched off, it still
// does. It is then those that start at nothing, once they were seen to come round in turn. Switched on,
// it shows pictures between them that the engine did not draw, and the frames are flat.
//
// The picture of the eyes is kNoScene again as soon as it has been taken. So a frame that draws no scene
// into it (a loading screen, or 3D just switched off) is known by its picture and shows as what it is,
// its own back buffer, and no count of frames has to agree between the threads that draw and the one
// that presents.
//
// Direct3D 12 does not tell what state a picture is in, so the engine's barriers are watched for the
// eyes', and counted as its command lists are submitted. The watch on those and on the copies is there
// only while there is a picture to watch. MinHook must be initialised. One for the process.
class SplitD3D12 {
public:
    // `patience` is how long the game may show pictures that are not followed before Lost says so: a film may
    // be shown its own way, and a game's menu may switch frame generation on for a moment.
    explicit SplitD3D12(Clears12& shows, std::chrono::milliseconds patience = std::chrono::seconds(20));
    ~SplitD3D12();
    SplitD3D12(const SplitD3D12&) = delete;
    SplitD3D12& operator=(const SplitD3D12&) = delete;

    // Any thread: the engine is about to draw its scenes into `eyes`.
    void Watch(ID3D12Resource* eyes);
    // Any thread: the engine is told to draw no more into it. Frames on their way still count. Said again, it changes nothing.
    void Unwatch();
    // Any thread: another picture that the engine draws in the same frames, for StateOfAlso; null for none. It is known by its
    // address alone, so who names it keeps it until it names another. There may be kAlso of them, by `which`.
    static constexpr int kAlso = 3;
    void WatchAlso(ID3D12Resource* also, int which = 0);
    // The presenting thread, after Presenting: the state the engine left that one in. Nothing while it is not known.
    std::optional<D3D12_RESOURCE_STATES> StateOfAlso(int which = 0);
    // Whether a frame drawn into the last picture handed to Watch would be split.
    bool Ready() const { return ready_.load(std::memory_order_acquire); }
    // Any thread: why frames have gone by flat for longer than the patience, or null. It passes with what the
    // game does: the frames go on being watched, and Ready is true again once they are followed.
    const char* Lost() const { return lostWhy_.load(std::memory_order_acquire); }
    // The thread that draws: a frame's scene is drawn into the eyes, planned as `slot` (Plan::slot). `wipes` is
    // Pictures12::wipes.
    void Drew(int slot, bool wipes = false);

    // In Present, before the pictures are shown: this frame's pictures, or nothing for a flat one. They are good
    // until the next call. Throws std::runtime_error when MinHook or Direct3D refuses a step.
    std::optional<Pictures12> Presenting(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen);
    // The presenting thread: `shows` shows the pictures from here on, and outlives this or the next call.
    void ShownBy(Clears12& shows) { shows_ = &shows; }
    // The presenting thread, after Presenting: whether Submitted and Presented have to be called.
    bool Watches() const { return eyes_ != nullptr; }

    // For the overlay, which has the game's submissions and Presents.
    void Submitted(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists);
    void Presented(ID3D12Resource* next, ID3D12CommandQueue* queue);

private:
    static void STDMETHODCALLTYPE OnBarrier(ID3D12GraphicsCommandList* list, UINT count, const D3D12_RESOURCE_BARRIER* barriers);
    static void STDMETHODCALLTYPE OnCopy(ID3D12GraphicsCommandList* list, ID3D12Resource* to, ID3D12Resource* from);
    void Hook(ID3D12Device* device);
    void Unhook();
    void Forget();
    // A frame whose HUD was not kept apart goes by flat. Left in the eyes, its scene would be taken for that
    // of a later one drawn without any.
    void Drop(ID3D12CommandQueue* queue);
    // What the frame's HUD is in: the back buffer, or one of the engine's own that was copied over it
    // (turns_ is not empty then). Null while that is not known. `queue` is the one that presents.
    ID3D12Resource* Drawn(ID3D12CommandQueue* queue, ID3D12Resource* screen);
    // What the engine's next HUD goes into, `next` being the next back buffer. Null while it is not known.
    ID3D12Resource* Expected(ID3D12Resource* next) const;

    Clears12* shows_;  // the presenting thread only, once it is made
    const std::chrono::milliseconds patience_;
    std::atomic<bool> ready_{false};
    std::atomic<const char*> lostWhy_{nullptr};
    std::atomic<int> slot_{0};
    std::atomic<bool> wipes_{false};
    std::atomic<unsigned> drew_{0};

    std::mutex lock_;  // guards everything down to watched_
    Microsoft::WRL::ComPtr<ID3D12Resource> coming_;
    bool wanted_ = false;  // Watch was called last, and not Unwatch
    bool unwatch_ = false;
    // What a list not yet submitted does.
    struct Recorded {
        std::optional<D3D12_RESOURCE_STATES> eyes;  // what it leaves the eyes in
        std::array<std::optional<D3D12_RESOURCE_STATES>, kAlso> also;  // and WatchAlso's
        ID3D12Resource* draws = nullptr;            // which of copied_ it makes a render target, for its address alone
        bool copies = false;                        // copies over the whole back buffer
    };
    // A picture that has been copied over the whole back buffer, and where the engine drew it since.
    struct Copied {
        ID3D12Resource* picture;  // for its address alone
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> drawnOn;
        bool copiedInto = false;  // since the same
    };
    std::unordered_map<ID3D12CommandList*, Recorded> recorded_;
    std::optional<D3D12_RESOURCE_STATES> state_;
    std::array<std::optional<D3D12_RESOURCE_STATES>, kAlso> alsoState_;
    std::array<int, kAlso> alsoUnnamed_{};  // askings of StateOfAlso in a row that found none
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> eyesOn_;  // where the eyes are drawn
    // Of the frame on its way: how the back buffer was filled, and what was copied over all of it.
    bool copiedInto_ = false, drawnInto_ = false;
    Microsoft::WRL::ComPtr<ID3D12Resource> copiedFrom_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> copiedOn_;  // where
    std::vector<Copied> copied_;
    bool neverNamed_ = false;  // no barrier has named any of this engine's eyes, for long enough to go by
    std::atomic<bool> copies_{false};               // copied_ is not empty
    std::atomic<ID3D12Resource*> screen_{nullptr};  // the back buffer of the frame on its way, for its address alone
    std::array<std::atomic<ID3D12Resource*>, kAlso> also_{};  // likewise
    std::atomic<ID3D12Resource*> watched_{nullptr};  // eyes_, for its address alone

    // The presenting thread only.
    Microsoft::WRL::ComPtr<ID3D12Resource> eyes_;
    unsigned seen_ = 0;   // drew_ at the last Present
    int idle_ = 0;        // Presents since it moved
    int leaving_ = 0;     // Presents left before the picture is let go, once Unwatch was called
    int unnamed_ = 0;     // Presents of frames drawn into eyes that no barrier has named
    bool seenWhole_ = false;  // a frame was watched from its start to its Present
    int lost_ = 0;            // Presents in a row whose picture was not followed to the back buffer
    std::chrono::steady_clock::time_point lostSince_;
    bool madeUp_ = false;     // one of those was a picture the engine did not draw
    bool overwritten_ = false;  // what the last Present's HUD was drawn into was copied into as well
    bool copiedUnder_ = false;  // the engine copies a picture into the back buffer and draws its HUD over that
    std::deque<Microsoft::WRL::ComPtr<ID3D12Resource>> turns_;  // the engine's own back buffers the last Presents showed, oldest first
    ID3D12Resource* foretold_ = nullptr;  // the next of them by their turn, for its address alone
    int agreed_ = 0;                      // Presents in a row that came as foretold
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> drawnOn_;  // where the last of them was drawn
    ID3D12Resource* cleared_ = nullptr;  // what started this frame at nothing, for its address alone
    bool hooked_ = false;
    void* barrier_ = nullptr;
    void* copy_ = nullptr;
};

}  // namespace uht::stereo
