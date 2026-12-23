// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace uht::stereo {

class CompositorD3D11;

// The HUD of an engine that draws its scene into a picture of ours and then its HUD into the back
// buffer, taken by itself. From the first time such a picture is bound in a frame, what the game
// draws into the back buffer goes into a layer of ours, 8 bits a channel, that starts the frame at
// nothing. The back buffer is no good for that: Unreal's has two bits of alpha, and every fade in
// the HUD would come out in three steps.
//
// A frame that binds no such picture (a loading screen, or 3D just switched off) goes to the back
// buffer as it always did. So the pictures themselves say which frames have depth, on the thread that
// draws them, and nothing has to be matched up between threads.
//
// The two calls it watches, OMSetRenderTargets and ClearRenderTargetView, are hooked only while there
// is a picture to watch. MinHook must be initialised. One for the process.
class SplitD3D11 {
public:
    struct Pictures {
        ID3D11Texture2D* eyes = nullptr;
        ID3D11Texture2D* hud = nullptr;
    };

    SplitD3D11();
    ~SplitD3D11();
    SplitD3D11(const SplitD3D11&) = delete;
    SplitD3D11& operator=(const SplitD3D11&) = delete;

    // Any thread: the engine is about to draw its scenes into `eyes`. A reference is held until a few
    // frames after Unwatch, so that a new texture at its address is not taken for it.
    void Watch(ID3D11Texture2D* eyes);
    // Any thread: the engine is told to draw no more into any of them. Frames on their way still count.
    void Unwatch();
    // Whether a frame drawn into the last picture handed to Watch would be split.
    bool Ready() const { return ready_.load(std::memory_order_acquire); }

    // In Present, before anything of ours is drawn: this frame's pictures, or nothing for a flat one.
    // What is drawn from here to Presented is ours and goes where it is told. Throws std::runtime_error
    // when Direct3D or MinHook refuses a step.
    std::optional<Pictures> Presenting(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen);
    void Presented();

private:
    struct Watched {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        ID3D11Resource* resource = nullptr;  // for its address alone
        bool wanted = true;
        int idle = 0;
    };
    static void STDMETHODCALLTYPE OnSetTargets(ID3D11DeviceContext* context, UINT count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView* depth);
    static void STDMETHODCALLTYPE OnClear(ID3D11DeviceContext* context, ID3D11RenderTargetView* view, const FLOAT color[4]);
    ID3D11RenderTargetView* InPlaceOf(ID3D11RenderTargetView* view);
    void PutBehind(ID3D11Texture2D* screen);
    void MatchLayer(ID3D11Device* device, ID3D11Texture2D* screen);
    bool Switch(bool on);
    void Hook(ID3D11DeviceContext* context);
    void Unhook();

    std::mutex lock_;  // guards the two below, which any thread writes and the drawing thread takes from
    std::vector<Microsoft::WRL::ComPtr<ID3D11Texture2D>> coming_;
    bool unwatch_ = false;
    std::atomic<bool> ready_{false};

    // The thread that owns the immediate context only.
    std::vector<Watched> watched_;
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11Resource* screen_ = nullptr;  // for its address alone: a reference would stop the game resizing it
    ID3D11Texture2D* drawn_ = nullptr;  // the one of watched_ this frame has bound
    bool behind_ = false;               // and the back buffer has its left eye
    bool ours_ = false;
    // Draws the left eye into a back buffer that takes no copy of it, and what went wrong with that.
    std::unique_ptr<CompositorD3D11> behindBy_;
    std::exception_ptr failed_;
    bool hooked_ = false;
    void* setTargets_ = nullptr;
    void* clear_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> layer_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> plain_, srgb_;
    D3D11_TEXTURE2D_DESC layerDesc_{};
};

}  // namespace uht::stereo
