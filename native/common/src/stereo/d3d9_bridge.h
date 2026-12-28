// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>
#include <d3d9.h>
#include <wrl/client.h>

#include <array>
#include <memory>
#include <string>

#include "d3d9_shared.h"

namespace uht::stereo {

// Takes the pictures of a Direct3D 9 game to a Direct3D 11 device of our own, for a window of ours and for another
// process. They go by way of system memory, or, where that is asked for, as SharedD3D9 has them. A frame's pictures come
// out with the call after the one they went in with, so that the card is waited for only where it is a whole frame
// behind. The thread that draws only; a call Direct3D refuses throws std::runtime_error naming it. To be gone before the
// game resets its device.
class BridgeD3D9 {
public:
    // What one frame has at the most: its screen or both eyes in one, or the screen, each eye, what is
    // seen through a glass and the reticle.
    static constexpr std::size_t kPictures = 5;

    // Whether red and blue have changed places in the pictures it gets (CompositorD3D9::Wide), and are to come out right.
    enum class Order { Theirs, RedLast };

    // Shared goes by way of memory after all where the device is not an Ex one or Direct3D refuses, and logs which it is.
    enum class Way { Memory, Shared };

    BridgeD3D9(IDirect3DDevice9* device, D3D_DRIVER_TYPE on, Order order, Way way = Way::Memory);

    // Sends a frame's pictures on their way, null for one it has none of, and brings the last frame's out. Each is
    // A8R8G8B8, and a multisampled one is resolved.
    void Carry(const std::array<IDirect3DSurface9*, kPictures>& pictures);

    // What came out with the last call, or null where that frame had none. Good until the next call.
    ID3D11Texture2D* Picture(std::size_t which) const { return shared_ ? shared_->Picture(which) : came_[which] ? out_[which].texture.Get() : nullptr; }
    // Where another process can open one that went by way of memory. The same until its size changes.
    HANDLE Handle(std::size_t which) const { return out_[which].handle; }
    bool Shares() const { return shared_ != nullptr; }

    IDirect3DDevice9* Device() const { return device_.Get(); }
    ID3D11Device* Device11() const { return device11_.Get(); }
    ID3D11DeviceContext* Context11() const { return context11_.Get(); }

private:
    struct Sent {
        Microsoft::WRL::ComPtr<IDirect3DSurface9> memory;
        D3DSURFACE_DESC desc{};
        bool filled = false;
    };
    struct Out {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        HANDLE handle = nullptr;
        UINT width = 0, height = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    };

    void Send(IDirect3DSurface9* picture, Sent& to, Microsoft::WRL::ComPtr<IDirect3DSurface9>& resolved);
    bool Bring(Sent& from, Out& to);
    void ByMemory(const std::string& why);

    const Order order_;
    Microsoft::WRL::ComPtr<IDirect3DDevice9> device_;
    Microsoft::WRL::ComPtr<ID3D11Device> device11_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context11_;
    std::array<std::array<Sent, kPictures>, 2> sent_;
    std::array<Microsoft::WRL::ComPtr<IDirect3DSurface9>, kPictures> resolved_;
    std::array<Out, kPictures> out_;
    std::array<bool, kPictures> came_{};
    std::size_t next_ = 0;  // of sent_
    std::unique_ptr<SharedD3D9> shared_;
    bool said_ = false;
};

}  // namespace uht::stereo
