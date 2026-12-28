// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>
#include <wrl/client.h>

#include <optional>
#include <vector>

#include "stereo_larger_d3d9.h"
#include "stereo_split_d3d9.h"

namespace uht::stereo {

// The pictures of an engine on Direct3D 9 that draws its whole frame into its back buffer once for each eye: the left one's
// scene, the right one's scene and then the HUD. The two scenes are copied out as they are done, and from there to Present
// what the game draws into its back buffer goes into a layer of ours that starts at nothing. The back buffer keeps the
// right eye's scene, which a HUD that blurs what is behind it reads.
//
// Everything is for the thread that draws. MinHook must be initialised. One for the process. A step Direct3D refuses throws
// std::runtime_error.
class TurnsD3D9 {
public:
    struct Pictures {
        IDirect3DSurface9* eyes = nullptr;  // the left eye's on the left half, each as large as it was drawn
        IDirect3DSurface9* hud = nullptr;
        IDirect3DSurface9* magnified = nullptr;  // what is seen through a scope, square, or null
        IDirect3DSurface9* reticle = nullptr;    // the middle of what came between ReticleBegins and ReticleDone, square, or null
    };
    // How much of the back buffer's height the reticle's picture is.
    static constexpr double kReticlePart = 0.25;

    TurnsD3D9();
    ~TurnsD3D9();
    TurnsD3D9(const TurnsD3D9&) = delete;
    TurnsD3D9& operator=(const TurnsD3D9&) = delete;

    // Before and after the scene that is seen through a scope, which fills the back buffer however square it is meant to be.
    // Ahead of the left eye's, and of its LeftBegins. `size` is how wide and high its picture is made.
    void MagnifiedBegins(IDirect3DDevice9* device);
    void MagnifiedDone(IDirect3DDevice9* device, UINT size);
    // Before the left eye's scene, for a frame whose scenes are to be drawn `width` x `height` and not the back buffer's
    // size. Where that cannot be, they have the back buffer's.
    void LeftBegins(IDirect3DDevice9* device, UINT width, UINT height);
    // No scene is to be of another size any more.
    void ScreenSized() { larger_.LetGo(); }
    // The back buffer has all of the left eye's scene.
    void LeftDone(IDirect3DDevice9* device);
    // It has all of the right one's, and what comes now is the HUD.
    void RightDone(IDirect3DDevice9* device);
    // Round what of the HUD is the game's reticle, drawn at the middle of the screen. It goes into a picture of its own and not
    // into the HUD's. More than once in a frame, and nothing outside the HUD.
    void ReticleBegins(IDirect3DDevice9* device);
    void ReticleDone(IDirect3DDevice9* device);
    // In Present: the frame's pictures, or nothing for a frame without both steps, and the back buffer is bound again where
    // the game has bound it. They are good until the next LeftDone.
    std::optional<Pictures> Presenting(IDirect3DDevice9* device);
    // After Presenting: the `seen` part of the left eye's picture, in the back buffer's pixels, over all of the back buffer.
    void ShowLeft(const RECT& seen);
    // Before the device is reset, which fails while a surface is held, and once nothing is drawn for two eyes any more.
    void LetGo();

private:
    static HRESULT STDMETHODCALLTYPE OnSetTarget(IDirect3DDevice9* device, DWORD index, IDirect3DSurface9* target);
    static HRESULT STDMETHODCALLTYPE OnSetState(IDirect3DDevice9* device, D3DRENDERSTATETYPE state, DWORD value);
    bool Afresh(IDirect3DDevice9* device);
    void Match(IDirect3DDevice9* device);
    IDirect3DSurface9* Resolved();
    void MakeMagnified(UINT size);
    void MakeEyes(UINT width, UINT height);
    void CopyTo(int eye);
    void Blend(const Blend9& blend);
    void Lay();
    IDirect3DSurface9* Onto() const { return onReticle_ ? reticle_.Get() : layer_.Get(); }
    IDirect3DSurface9* Reticle();
    void Lift();
    void Hook();
    void Unhook();

    IDirect3DDevice9* device_ = nullptr;
    IDirect3DSurface9* screen_ = nullptr;  // for its address: a reference would stop the game resetting its device
    D3DSURFACE_DESC desc_{};
    LargerD3D9 larger_;
    UINT eyeWidth_ = 0, eyeHeight_ = 0;  // of one eye in eyes_
    bool begun_ = false;                 // LeftBegins has made the eyes ready for this frame
    Microsoft::WRL::ComPtr<IDirect3DSurface9> eyes_, whole_, layer_, hud_, magnified_;
    std::vector<Microsoft::WRL::ComPtr<IDirect3DSurface9>> smaller_;  // from the screen's size down to its
    UINT magnifiedSize_ = 0;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> reticle_, middle_;  // the screen's size, and the square out of it
    Microsoft::WRL::ComPtr<IDirect3DSurface9> depth_;             // the game's own, while onReticle_
    bool onReticle_ = false;     // the reticle's picture is bound in place of the layer
    bool reticleDrawn_ = false;  // since RightDone
    bool magnifiedDone_ = false;  // since the last Presenting
    int taken_ = 0;     // how many of the frame's scenes have come
    bool hudOn_ = false;  // from RightDone to Presenting
    bool laid_ = false;   // the layer is bound where the game has bound its back buffer
    Blend9 theirs_;       // as the game has set it, while laid_
    bool hooked_ = false;
    std::vector<void*> hooks_;
};

}  // namespace uht::stereo
