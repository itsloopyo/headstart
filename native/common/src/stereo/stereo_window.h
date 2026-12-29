// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <memory>
#include <vector>

// A window of our own for the full width picture, which is twice as wide as the game's.
namespace uht::stereo {

struct Screen {
    RECT area{};
    bool game = false;  // the game's window is on it
};

// Which screen gets a picture `aspect` wide for its height: the game's when it has that shape, else
// the first other that has, which is where 3D glasses that plug in as a monitor are, else the game's.
const Screen& ScreenFor(const std::vector<Screen>& screens, double aspect);

// The largest rectangle of `aspect` in the middle of `area`.
RECT Fitted(const RECT& area, double aspect);

// The game's own window: the largest this process shows. Null while there is none.
HWND GameWindow();

// Whether a window of this process has the keyboard.
bool GameInFront();

// Covers one screen in black with the picture in the middle, over every other window, and takes
// neither the mouse nor the keyboard from the game. It is there only while the game is in front.
class OutputWindow {
public:
    // Shows a swap chain of ours without any hook on Present taking it for the game's.
    using PresentFn = HRESULT (*)(IDXGISwapChain* swap);
    // Whether the game is in front.
    using FrontFn = bool (*)();
    // How the picture's swap chain hands it to Windows. A copied one can stay black while Windows hardly composes
    // the desktop (a PC left alone), though Present succeeds; Resident Evil 3's always did then. A flipped one
    // showed all the same, and takes no sRGB format.
    enum class Chain { Copied, Flipped };

    // `behind` puts it under every other window, for a test that runs while someone is at the machine.
    // Throws std::runtime_error naming what Windows or Direct3D refused.
    OutputWindow(HWND game, UINT width, UINT height, PresentFn present, FrontFn front, bool behind, Chain chain = Chain::Copied);
    ~OutputWindow();
    OutputWindow(const OutputWindow&) = delete;
    OutputWindow& operator=(const OutputWindow&) = delete;

    bool Is(UINT width, UINT height) const { return width == width_ && height == height_; }
    HWND Window() const;
    void Show(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* picture);

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
    UINT width_, height_;
    PresentFn present_;
    Chain chain_;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swap_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
};

// An OutputWindow for as long as there is a picture for it, over the game's window once that is there.
class WideWindow {
public:
    explicit WideWindow(OutputWindow::PresentFn present, OutputWindow::Chain chain = OutputWindow::Chain::Copied) : present_(present), chain_(chain) {}
    void Show(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* picture, UINT width, UINT height);
    void Close() { window_.reset(); }

private:
    const OutputWindow::PresentFn present_;
    const OutputWindow::Chain chain_;
    std::unique_ptr<OutputWindow> window_;
    ULONGLONG lookAgain_ = 0;
    bool saidFullScreen_ = false;
};

}  // namespace uht::stereo
