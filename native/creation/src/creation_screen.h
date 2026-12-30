// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

#include <wrl/client.h>

#include "creation_code.h"

namespace uht::creation {

// The size the game draws at while a headset is on. The engine makes its back buffer as large as its window, and every
// picture it draws into after its back buffer, whenever the window has changed. It is told here that it has, and that its
// back buffer is to be another size. The window and the desktop stay as they are: Windows fits the picture to the window.
// The thread that draws only.
class Screen {
public:
    using FrameFn = std::uintptr_t (*)(void* renderer, int window);
    using ResizeFn = void (*)(void* renderer, int window);

    Screen(const code::ScreenSize& found, const std::optional<code::LightTiles>& tiles, std::uintptr_t base)
        : found_(found), tiles_(tiles), base_(base), resize_(reinterpret_cast<ResizeFn>(base + found.resize)), size_(reinterpret_cast<std::uint32_t*>(base + found.size)) {}

    // Once a frame: the size asked for, 0 for the window's own. A headset's first size and the way back are so from the next
    // frame on. Another in between has to be asked for a while, as the engine makes every picture it draws into anew.
    void Want(UINT width, UINT height);
    // What the engine does first in a frame that it draws, with `original` its own.
    std::uintptr_t FrameStarts(void* renderer, int window, FrameFn original);
    // Whether `buffer` is what the renderer draws on now, and still of this size. `buffer` is only compared.
    bool Has(void* renderer, const ID3D11Texture2D* buffer, UINT width, UINT height) const;
    // What the game draws on where its window's own picture cannot have the size: ToWindow then brings it there, once a frame.
    ID3D11Texture2D* StandIn() const { return standIn_.Get(); }
    void ToWindow(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* windows);
    // The size the game draws at, and its window's as that last changed. Nothing until it has.
    const std::array<UINT, 2>& Drawn() const { return drawn_; }
    const std::array<UINT, 2>& Window() const { return window_; }
    // Whether the game draws at another size than its window's, or is about to. Any thread.
    bool Changed() const { return changed_; }

private:
    using Size = std::array<UINT, 2>;
    // Around a call of the engine's: its swap chain says that it is as large as the window, and takes our size for the window's.
    class AsWindow;
    // Has the engine make its pictures anew. It does not let go of the views that compute shaders write into the old ones by,
    // each of which would keep its picture for good, nor of a picture that only those draw into, so that is done here.
    void Resize(void* renderer, int window);
    // The engine leaves the buffers of its tiled lighting as large as they were.
    void LightAll(const Size& size);

    const code::ScreenSize found_;
    const std::optional<code::LightTiles> tiles_;
    const std::uintptr_t base_;
    const ResizeFn resize_;
    std::uint32_t* const size_;
    Size want_{}, have_{}, next_{};
    Size drawn_{}, window_{};
    int asked_ = 0;  // for next_, in frames in a row
    int waits_ = 0;  // frames until the window's size is asked for again
    Size refused_{};  // Direct3D would not have a back buffer of this one
    std::atomic<bool> changed_{false};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> standIn_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> smooth_;
    bool saidLeft_ = false, saidStuck_ = false, saidStandIn_ = false;
};

}  // namespace uht::creation
