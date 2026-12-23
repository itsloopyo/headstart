// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11on12.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <deque>
#include <mutex>
#include <optional>

#include "stereo_presenter.h"

namespace uht::stereo {

// One frame's pictures on Direct3D 12, as its engine drew them.
struct Pictures12 {
    // The left eye's picture on its left half and the right eye's on its right. Null for a frame with no depth.
    ID3D12Resource* eyes = nullptr;
    // What the eyes are in when the frame reaches Present, and are left in.
    D3D12_RESOURCE_STATES eyesState = D3D12_RESOURCE_STATE_COMMON;
    // The eyes' first row is their bottom one (Unity's render textures).
    bool eyesUpsideDown = false;
    // The HUD drawn over nothing. Null where that is the back buffer itself, as it is at Present.
    ID3D12Resource* hud = nullptr;
    D3D12_RESOURCE_STATES hudState = D3D12_RESOURCE_STATE_COMMON;
    int slot = 0;  // Plan::slot
    // The engine draws every frame into these same eyes, and they are made kNoScene once they are taken.
    // They are render targets then.
    bool clearEyes = false;
    // The engine wipes the back buffer by itself before its HUD, or some of it, in this frame or in one that
    // follows at once.
    bool wipes = false;
    // The queue the engine draws these on, where that is not the one the swap chain presents on.
    ID3D12CommandQueue* drawnOn = nullptr;
};

// PresenterD3D11 for a game on Direct3D 12. The frame is planned with that one as ever (Begin, AimAt);
// what is drawn comes in here and is packed by it on Direct3D 11, which runs on the game's own device
// and queue (D3D11On12). What the game owns is only ever copied from and to by command lists of ours:
// Direct3D 11 would hold on to a back buffer, and the game could not resize its swap chain.
class PresenterD3D12 {
public:
    // `presenter` must outlive it, and is handed no pictures by anyone else. Never destroy one as the
    // process ends, as a static would be: Direct3D 11 then waits for a thread that is gone.
    explicit PresenterD3D12(PresenterD3D11& presenter) : presenter_(presenter) {}
    ~PresenterD3D12();
    PresenterD3D12(const PresenterD3D12&) = delete;
    PresenterD3D12& operator=(const PresenterD3D12&) = delete;

    // The thread that draws the frames, once for each and in their order, whichever thread presents them:
    // each Present shows the oldest of these. A caller that knows a frame to have no depth hands that over
    // too, or the Present of it takes the next one's pictures. References are held until they are shown.
    void Drew(const Pictures12& frame);

    // In Present, on the queue the swap chain presents on, with `screen` the back buffer about to be shown,
    // in the PRESENT state. Packs the frame into it and answers whether it drew the marker, as
    // PresenterD3D11::Present does. What Direct3D refuses is that one's Failure().
    bool Present(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark);
    // The same for a caller that knows this Present's pictures itself (SplitD3D12), nothing for a flat frame.
    bool Present(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark,
                 const std::optional<Pictures12>& frame);
    // After a Present, on its thread: makes `next`, the back buffer the game draws into now, cover nothing,
    // on `drawnOn` where the game draws on another queue than the swap chain's. Its colours are the last
    // frame's left eye, for a HUD that blurs what is behind it, or black where the frame had no scene or the
    // engine wipes them; Present takes them out of the HUD again. `next` is in the PRESENT state. Answers
    // whether it did, which it does not while 3D shows nothing.
    bool Clear(ID3D12Resource* next, ID3D12CommandQueue* drawnOn = nullptr);
    // The presenting thread: the engine's scene in `eyes` is not to be shown. They are in `state` and are left in
    // it, and are cleared as Pictures12::clearEyes does on the queue they are drawn on.
    void ClearEyes(ID3D12Resource* eyes, D3D12_RESOURCE_STATES state, ID3D12CommandQueue* drawnOn);
    // Any thread: whether what it is recording is ours. A list cannot be told by its address, which another
    // layer over Direct3D (Streamline, the debug layer) may have wrapped.
    static bool Records();
    // The presenting thread: PresenterD3D11::LetGo, and everything held of Direct3D 12.
    void Release();

private:
    template <class T>
    using Com = Microsoft::WRL::ComPtr<T>;
    struct Queued {
        Com<ID3D12Resource> eyes, hud;
        Pictures12 frame;
    };
    // A texture of ours that both sides see, in the COMMON state between them.
    struct Shared {
        Com<ID3D12Resource> texture;
        Com<ID3D11Texture2D> wrapped;
        D3D12_RESOURCE_DESC desc{};
    };
    // One submission's allocator, and what the GPU still reads until it is done.
    struct Submission {
        Com<ID3D12CommandAllocator> allocator;
        Com<ID3D12Resource> eyes, hud;
        UINT64 done = 0;
    };

    std::optional<Queued> Next();
    bool Show(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark, const std::optional<Pictures12>& frame);
    void Use(ID3D12Device* device, ID3D12CommandQueue* queue);
    static bool Fits(const Shared& s, ID3D12Resource* other);
    void Match(Shared& s, ID3D12Resource* from);
    Submission& Open();
    void Copy(ID3D12Resource* from, D3D12_RESOURCE_STATES fromState, ID3D12Resource* to, D3D12_RESOURCE_STATES toState);
    void Fill(ID3D12Resource* r, D3D12_RESOURCE_STATES state, const float (&colour)[4]);
    void Submit(Submission& s, ID3D12CommandQueue* on);
    // What `on` is handed from here on waits for all that the queue used last was handed.
    HRESULT Follow(ID3D12CommandQueue* on);
    bool Reached(UINT64 value);

    PresenterD3D11& presenter_;
    std::mutex lock_;  // guards the three below
    std::deque<Queued> queued_;
    // How many frames were on their way past the one shown last, and whether the game has stopped presenting since.
    std::size_t ahead_ = 0;
    bool stopped_ = false;

    // The presenting thread only.
    Com<ID3D12Device> device_;
    Com<ID3D12CommandQueue> queue_;
    Com<ID3D11Device> d3d11_;
    Com<ID3D11DeviceContext> context_;
    Com<ID3D11On12Device> on12_;
    Com<ID3D12GraphicsCommandList> list_;
    Com<ID3D12DescriptorHeap> targets_;  // one, written anew for each clear
    Com<ID3D12Fence> fence_;
    HANDLE passed_ = nullptr;
    UINT64 signalled_ = 0;
    Com<ID3D12CommandQueue> last_;  // the queue that comes to signalled_
    bool stuck_ = false;  // the GPU was waited for in vain
    // Four to a frame at most, so three frames may be on their way.
    static constexpr int kSubmissions = 12;
    Submission submissions_[kSubmissions];
    int next_ = 0;
    Shared eyes_, hud_, screen_;
    Shared behind_;             // what Clear puts in the back buffer, of a caller that clears it
    bool behindDrawn_ = false;  // by the Present before
    ID3D12Resource* overBehind_ = nullptr;  // what the game draws into now, where it started as that; for its address alone
};

// A picture of both eyes for the game's own renderer to copy into, `width` being that of the two together.
// It is in the COMMON state whenever a command list begins or ends, and any queue may use it.
// Throws std::runtime_error when Direct3D refuses it.
Microsoft::WRL::ComPtr<ID3D12Resource> MakeEyes(ID3D12Device* device, UINT width, UINT height, DXGI_FORMAT format);

}  // namespace uht::stereo
