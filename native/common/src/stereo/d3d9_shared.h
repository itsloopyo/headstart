// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>
#include <d3d9.h>
#include <wrl/client.h>

#include <array>
#include <cstddef>
#include <vector>

namespace uht::stereo {

// Takes the pictures of a Direct3D 9Ex game to Direct3D 11 without leaving the card: they are copied into textures that
// both devices have open. Neither side can lock one, so each frame has textures of its own and is read once the card has
// finished it, and they are drawn into again once it has finished reading them. A frame comes out with the call after the
// one it went in with. The thread that draws only; what Direct3D refuses throws std::runtime_error naming it.
class SharedD3D9 {
public:
    // Throws std::runtime_error saying why where the two cannot share.
    SharedD3D9(IDirect3DDevice9* device, ID3D11Device* device11, std::size_t pictures);

    // Null for a picture that this frame has not. Each is A8R8G8B8, and a multisampled one is resolved.
    void Carry(IDirect3DSurface9* const* pictures);
    // What came out with the last call. Good until the next.
    ID3D11Texture2D* Picture(std::size_t which) const { return came_[which]; }

private:
    struct Both {
        Microsoft::WRL::ComPtr<IDirect3DSurface9> to;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> from;
        UINT width = 0, height = 0;
        bool filled = false;
    };
    struct Turn {
        std::vector<Both> pictures;
        Microsoft::WRL::ComPtr<IDirect3DQuery9> drawn;
        Microsoft::WRL::ComPtr<ID3D11Query> read;
        bool drawing = false, reading = false;
    };
    void Fit(Both& both, const D3DSURFACE_DESC& desc);

    Microsoft::WRL::ComPtr<IDirect3DDevice9> device_;
    Microsoft::WRL::ComPtr<ID3D11Device> device11_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context11_;
    // One drawn into, one read, and one that the card may still be reading.
    std::array<Turn, 3> turns_;
    std::size_t next_ = 0;
    std::vector<ID3D11Texture2D*> came_;
};

}  // namespace uht::stereo
