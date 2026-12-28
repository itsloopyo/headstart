// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>
#include <wrl/client.h>

#include <optional>

#include "stereo_shader.h"

namespace uht::stereo {

// CompositorD3D11 for a game on Direct3D 9: the pictures of one frame and the pass that packs them. Every call is
// made on the thread that draws, and leaves the device as it found it. A call Direct3D refuses throws
// std::runtime_error naming it. All of it is to be gone before the game resets its device, which fails otherwise.
class CompositorD3D9 {
public:
    enum class Layer { Left, Right, Hud };

    explicit CompositorD3D9(IDirect3DDevice9* device);

    // Copies `from`, a picture the size of the screen, into a layer, or the `part` of it that is. A multisampled one
    // is resolved.
    void Take(Layer layer, IDirect3DSurface9* from, const RECT* part = nullptr);

    // The mouse pointer: straight BGRA already times its alpha, `width` x `height`, from the top left.
    void SetPointer(const void* bgra, int width, int height);

    // Packs the layers into `to`, or into the `part` at its top left. `constants` has no eyesMarked, hudOver or hudWiped, which only Unreal 4's route sets.
    void Compose(const ShaderConstants& constants, IDirect3DSurface9* to, const std::optional<SIZE>& part = {});

    // Packs the layers side by side at full width, into a picture of our own twice `constants.size` wide that is
    // good until the next call. Its red and blue have changed places, so that its bytes are in the order that
    // HeadStart's app takes. Not every device draws into a D3DFMT_A8B8G8R8.
    IDirect3DSurface9* Wide(const ShaderConstants& constants);

    IDirect3DDevice9* Device() const { return device_.Get(); }

private:
    void Draw(const ShaderConstants& constants, IDirect3DSurface9* to, UINT width, UINT height, bool redLast);

    struct Picture {
        Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
        Microsoft::WRL::ComPtr<IDirect3DSurface9> surface;
        UINT width = 0, height = 0;
        D3DFORMAT format = D3DFMT_UNKNOWN;
    };

    Microsoft::WRL::ComPtr<IDirect3DDevice9> device_;
    Microsoft::WRL::ComPtr<IDirect3DVertexShader9> vs_;
    Microsoft::WRL::ComPtr<IDirect3DPixelShader9> ps_;
    Microsoft::WRL::ComPtr<IDirect3DStateBlock9> state_;
    Picture layers_[3];
    Microsoft::WRL::ComPtr<IDirect3DTexture9> pointer_;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> wide_;
};

}  // namespace uht::stereo
