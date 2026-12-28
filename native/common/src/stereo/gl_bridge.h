// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>

#include <memory>
#include <stdexcept>

namespace uht::stereo {

// A texture of the game's: a GL_TEXTURE_2D with one sample, its first row at the bottom.
struct GlPicture {
    unsigned name = 0;
    int width = 0, height = 0;
};

// What the game handed over is no picture that can be read. The next one may be.
struct NoGlPicture : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Takes the pictures of an OpenGL game to a Direct3D 11 device of our own, on the graphics card, through
// WGL_NV_DX_interop2. On the thread that has the game's context current, and that context alone. Every piece of the
// game's OpenGL state is left as it was, but that glGetError is emptied when a texture is seen for the first time or is
// refused. No error of ours is left in it.
//
// GL_EXT_memory_object_win32 does the same and is not used: it has no way to hand over the order of the two APIs' work
// that goes with Direct3D 11 without a keyed mutex, which is one extension more for a driver to lack. The interop is what
// OBS Studio takes an OpenGL game's frames with and mpv presents with, on NVIDIA, AMD and Intel (mpv's manual: newer
// Intel with the latest drivers). As there are reports of Intel drivers whose pictures stay black without an error, a
// colour is sent there and back before the first picture.
class BridgeGl {
public:
    // Throws std::runtime_error saying, for a player, what this driver or context lacks.
    BridgeGl();
    ~BridgeGl();
    BridgeGl(const BridgeGl&) = delete;
    BridgeGl& operator=(const BridgeGl&) = delete;

    // Whether the context it was made in is the one that is current, and still that one.
    bool Here() const;

    // Both eyes, of one size, side by side in one picture, and the screen. All have their first row at the top. Without
    // `eyes` they stay as they were, and so does what is seen through glass without `magnified`. Throws NoGlPicture, and
    // std::runtime_error for what is wrong for good.
    void Carry(const GlPicture* eyes, const GlPicture& screen, const GlPicture* magnified = nullptr);
    ID3D11Texture2D* Eyes() const;
    ID3D11Texture2D* Screen() const;
    ID3D11Texture2D* Magnified() const;
    ID3D11Device* Device() const;

private:
    struct Parts;
    std::unique_ptr<Parts> parts_;
};

}  // namespace uht::stereo
