// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace uht::stereo {

// A picture and a depth buffer of ours, of another size than the back buffer, that a Direct3D 9 game draws its scene into
// in place of its own. The game goes on as though its back buffer were bound: what it says in pixels of that is turned into
// pixels of ours, across and down apart. Its own textures, with depth buffers of their own or its own one, are left alone.
// One the size of the back buffer that it copies all of its scene into has a twin of the scene's size, which its shaders
// read in the place of that one until the game writes something else in it or the scene ends.
//
// Everything is for the thread that draws. SetRenderTarget is hooked by the owner, which passes it on while In().
class LargerD3D9 {
public:
    using SetTargetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);

    LargerD3D9();
    ~LargerD3D9();
    LargerD3D9(const LargerD3D9&) = delete;
    LargerD3D9& operator=(const LargerD3D9&) = delete;

    // From here to End the scene goes into ours. False where it stays at the back buffer's size, which is said in the log
    // once for each reason. After that it is not tried again until LetGo.
    bool Begin(IDirect3DDevice9* device, IDirect3DSurface9* screen, UINT width, UINT height, SetTargetFn setTarget);
    // The game's own are bound again. What has been drawn is first put into the back buffer where `keep`.
    void End(bool keep);
    bool In() const { return in_; }
    // It could not be had elsewhere for a scene of this size. The game's own are bound again.
    void CannotBe(const std::string& why);

    // The scene so far, with one sample for each pixel.
    IDirect3DSurface9* Picture();

    HRESULT SetTarget(DWORD index, IDirect3DSurface9* target);

    // The surfaces and the hooks. Before the device is reset, and once no scene is to be larger any more.
    void LetGo();

private:
    struct Hooks;
    struct Twin {
        Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
        Microsoft::WRL::ComPtr<IDirect3DSurface9> surface;
        D3DFORMAT format = D3DFMT_UNKNOWN;
        // Null while it stands for none. Held, as the device holds the twin in the place of what the game has bound.
        Microsoft::WRL::ComPtr<IDirect3DBaseTexture9> theirs;
        Microsoft::WRL::ComPtr<IDirect3DSurface9> theirSurface;
    };
    bool Make(IDirect3DDevice9* device, const D3DSURFACE_DESC& screen, UINT width, UINT height, IDirect3DSurface9* depth);
    HRESULT BindOurs();
    void Refuse(const std::string& why);
    void Free();
    HRESULT Resolve();
    void CopyToTwin(IDirect3DSurface9* picture, const RECT* part, IDirect3DSurface9* to, const RECT* there);
    Twin* TwinFor(IDirect3DSurface9* to);
    Twin* TwinOf(const IDirect3DSurface9* theirs);
    // Bound where the game has the one, the other is.
    void Swap(IDirect3DBaseTexture9* from, IDirect3DBaseTexture9* to);
    void Release(Twin& twin);
    HRESULT CopyIn(IDirect3DSurface9* from, const RECT* part, const RECT* there);
    // Mid-scene: the game does what cannot be followed.
    void GiveUp(const std::string& why);
    void ToScreen();
    void ClearTheirDepth();
    RECT Ours(const RECT& theirs) const;
    D3DVIEWPORT9 Ours(const D3DVIEWPORT9& theirs) const;
    HRESULT PutViewport(const D3DVIEWPORT9& theirs);
    HRESULT PutScissor(const RECT& theirs);
    void Hook();
    void Unhook();

    IDirect3DDevice9* device_ = nullptr;
    // For their addresses: a reference would stop the game resetting its device.
    IDirect3DSurface9* screen_ = nullptr;
    IDirect3DSurface9* theirDepth_ = nullptr;
    D3DSURFACE_DESC screenDesc_{};
    D3DFORMAT depthFormat_ = D3DFMT_UNKNOWN;
    UINT width_ = 0, height_ = 0;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> color_, depth_;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> whole_;   // ours with its samples resolved, where it has more than one
    Microsoft::WRL::ComPtr<IDirect3DSurface9> window_;  // the same, the back buffer's size
    std::vector<Twin> twins_;
    bool noTwins_ = false;
    bool in_ = false;
    bool bound_ = false;  // ours is, where the game has bound its back buffer
    D3DVIEWPORT9 viewport_{};  // as the game has set them, while bound_
    RECT scissor_{};
    int unbound_ = 0;  // frames in a row that began with another picture bound
    bool refused_ = false;
    std::vector<std::string> said_;
    bool hooked_ = false;
    std::vector<void*> hooks_;
};

}  // namespace uht::stereo
