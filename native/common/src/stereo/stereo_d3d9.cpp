// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_d3d9.h"

#include <d3dcompiler.h>

#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>

#include "d3d9_check.h"
#include "stereo_packing.h"

namespace uht::stereo {
namespace {

using Microsoft::WRL::ComPtr;
using d3d9::Check;

ComPtr<ID3DBlob> Compile(const char* entry, const char* target) {
    const D3D_SHADER_MACRO defines[] = {{"SHADER_MODEL_3", "1"}, {}};
    ComPtr<ID3DBlob> code, errors;
    const HRESULT hr = D3DCompile(kShader, std::strlen(kShader), nullptr, defines, nullptr, entry, target, 0, 0, &code, &errors);
    if (FAILED(hr) && errors) throw std::runtime_error(std::string("3D: ") + static_cast<const char*>(errors->GetBufferPointer()));
    Check(hr, "shader compiler");
    return code;
}

// The game's render targets, its depth buffer and everything a state block holds.
class Saved {
public:
    Saved(IDirect3DDevice9* device, IDirect3DStateBlock9* state) : device_(device), state_(state) {
        Check(state->Capture(), "state block Capture");
        for (DWORD i = 0; i < kTargets; ++i) device->GetRenderTarget(i, &targets_[i]);
        device->GetDepthStencilSurface(&depth_);
    }
    ~Saved() {
        for (DWORD i = 0; i < kTargets; ++i)
            if (targets_[i] || i > 0) device_->SetRenderTarget(i, targets_[i].Get());
        device_->SetDepthStencilSurface(depth_.Get());
        // After the targets: setting the first one sets the viewport and the scissor to all of it.
        state_->Apply();
        // NVIDIA's driver goes on writing without the conversion that the block has just switched on again, until the state
        // changes: the sky, the first thing Left 4 Dead 2 draws, came out dark in its next frame.
        DWORD converts = FALSE;
        if (FAILED(device_->GetRenderState(D3DRS_SRGBWRITEENABLE, &converts))) return;
        device_->SetRenderState(D3DRS_SRGBWRITEENABLE, !converts);
        device_->SetRenderState(D3DRS_SRGBWRITEENABLE, converts);
    }
    Saved(const Saved&) = delete;
    Saved& operator=(const Saved&) = delete;

private:
    static constexpr DWORD kTargets = 4;
    IDirect3DDevice9* device_;
    IDirect3DStateBlock9* state_;
    ComPtr<IDirect3DSurface9> targets_[kTargets];
    ComPtr<IDirect3DSurface9> depth_;
};

struct Corner {
    float x, y, z, w;
    float u, v;
};

}  // namespace

CompositorD3D9::CompositorD3D9(IDirect3DDevice9* device) : device_(device) {
    // Once: 3D switched on makes these anew in the middle of a game, and compiling holds up its frame.
    static const ComPtr<ID3DBlob> vs = Compile("VSMain", "vs_3_0"), ps = Compile("PSMain", "ps_3_0");
    Check(device->CreateVertexShader(static_cast<const DWORD*>(vs->GetBufferPointer()), &vs_), "CreateVertexShader");
    Check(device->CreatePixelShader(static_cast<const DWORD*>(ps->GetBufferPointer()), &ps_), "CreatePixelShader");
    Check(device->CreateStateBlock(D3DSBT_ALL, &state_), "CreateStateBlock");
}

void CompositorD3D9::Take(Layer layer, IDirect3DSurface9* from, const RECT* part) {
    D3DSURFACE_DESC desc;
    Check(from->GetDesc(&desc), "GetDesc (the game's picture)");
    if (part) desc.Width = static_cast<UINT>(part->right - part->left), desc.Height = static_cast<UINT>(part->bottom - part->top);
    Picture& p = layers_[static_cast<int>(layer)];
    if (!p.texture || p.width != desc.Width || p.height != desc.Height || p.format != desc.Format) {
        p = {};
        Check(device_->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format, D3DPOOL_DEFAULT, &p.texture, nullptr), "CreateTexture (a layer)");
        Check(p.texture->GetSurfaceLevel(0, &p.surface), "GetSurfaceLevel (a layer)");
        p.width = desc.Width, p.height = desc.Height, p.format = desc.Format;
    }
    Check(device_->StretchRect(from, part, p.surface.Get(), nullptr, D3DTEXF_NONE), "StretchRect (a layer)");
}

void CompositorD3D9::SetPointer(const void* bgra, int width, int height) {
    pointer_.Reset();
    const UINT w = static_cast<UINT>(width), h = static_cast<UINT>(height);
    // A plain device fills a texture from the CPU by way of one in system memory, and an Ex one has no managed pool.
    ComPtr<IDirect3DTexture9> filled, texture;
    Check(device_->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &filled, nullptr), "CreateTexture (the pointer)");
    D3DLOCKED_RECT at{};
    Check(filled->LockRect(0, &at, nullptr, 0), "LockRect (the pointer)");
    for (UINT y = 0; y < h; ++y)
        std::memcpy(static_cast<char*>(at.pBits) + static_cast<std::ptrdiff_t>(y) * at.Pitch, static_cast<const char*>(bgra) + static_cast<std::size_t>(y) * w * 4,
                    static_cast<std::size_t>(w) * 4);
    Check(filled->UnlockRect(0), "UnlockRect (the pointer)");
    Check(device_->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture, nullptr), "CreateTexture (the pointer on the card)");
    Check(device_->UpdateTexture(filled.Get(), texture.Get()), "UpdateTexture (the pointer)");
    pointer_ = texture;
}

void CompositorD3D9::Compose(const ShaderConstants& k, IDirect3DSurface9* to, const std::optional<SIZE>& part) {
    D3DSURFACE_DESC desc;
    Check(to->GetDesc(&desc), "GetDesc (the screen)");
    if (part) desc.Width = static_cast<UINT>(part->cx), desc.Height = static_cast<UINT>(part->cy);
    Draw(k, to, desc.Width, desc.Height, false);
}

void CompositorD3D9::Draw(const ShaderConstants& k, IDirect3DSurface9* to, UINT width, UINT height, bool redLast) {
    const Saved saved(device_.Get(), state_.Get());
    IDirect3DDevice9* const d = device_.Get();
    Check(d->SetRenderTarget(0, to), "SetRenderTarget (the screen)");
    const D3DVIEWPORT9 part{0, 0, width, height, 0, 1};
    Check(d->SetViewport(&part), "SetViewport (the screen)");
    for (DWORD i = 1; i < 4; ++i) d->SetRenderTarget(i, nullptr);
    d->SetDepthStencilSurface(nullptr);
    constexpr std::pair<D3DRENDERSTATETYPE, DWORD> kStates[] = {
        {D3DRS_ZENABLE, D3DZB_FALSE},          {D3DRS_ZWRITEENABLE, FALSE},      {D3DRS_ALPHATESTENABLE, FALSE},
        {D3DRS_ALPHABLENDENABLE, FALSE},       {D3DRS_CULLMODE, D3DCULL_NONE},   {D3DRS_FILLMODE, D3DFILL_SOLID},
        {D3DRS_STENCILENABLE, FALSE},          {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_CLIPPLANEENABLE, 0},
        {D3DRS_SRGBWRITEENABLE, FALSE},        {D3DRS_COLORWRITEENABLE, 0xF},    {D3DRS_MULTISAMPLEMASK, 0xFFFFFFFF},
        {D3DRS_MULTISAMPLEANTIALIAS, FALSE}};
    for (const auto& [state, value] : kStates) d->SetRenderState(state, value);
    IDirect3DBaseTexture9* const pictures[] = {layers_[0].texture.Get(), layers_[1].texture.Get(), layers_[2].texture.Get(), pointer_.Get()};
    for (DWORD i = 0; i < std::size(pictures); ++i) {
        d->SetTexture(i, pictures[i]);
        d->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        d->SetSamplerState(i, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(i, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        d->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    // Shader model 3's constants are all numbers with a point.
    const float constants[7][4] = {
        {static_cast<float>(k.packing), static_cast<float>(k.swapEyes), static_cast<float>(k.hud), static_cast<float>(k.hudAlphaSquared)},
        {static_cast<float>(k.linearBlend), static_cast<float>(k.encode), k.sceneShift[0], k.sceneShift[1]},
        {k.hudShift[0], k.hudShift[1], k.aimShift[0], k.aimShift[1]},
        {k.aim[0], k.aim[1], k.aimReach[0], k.aimReach[1]},
        {k.pointer[0], k.pointer[1], k.pointer[2], k.pointer[3]},
        {k.mark[0], k.mark[1], k.size[0], k.size[1]},
        {k.markOpacity, static_cast<float>(k.eyesUpsideDown), static_cast<float>(k.hudCoarse), static_cast<float>(redLast)}};
    d->SetPixelShaderConstantF(0, &constants[0][0], 7);
    d->SetFVF(D3DFVF_XYZW | D3DFVF_TEX1);
    d->SetVertexShader(vs_.Get());
    d->SetPixelShader(ps_.Get());
    // A pixel's middle is at a whole number here, and half a pixel further on in the picture it reads.
    const float x = -1.0f / static_cast<float>(width), y = 1.0f / static_cast<float>(height);
    const Corner corners[] = {{-1 + x, 1 + y, 0, 1, 0, 0}, {3 + x, 1 + y, 0, 1, 2, 0}, {-1 + x, -3 + y, 0, 1, 0, 2}};
    // The overlay's Present comes after the game's last scene.
    Check(d->BeginScene(), "BeginScene");
    const HRESULT drawn = d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, corners, sizeof(Corner));
    d->EndScene();
    Check(drawn, "DrawPrimitiveUP");
}

IDirect3DSurface9* CompositorD3D9::Wide(const ShaderConstants& constants) {
    const UINT width = static_cast<UINT>(constants.size[0]) * 2, height = static_cast<UINT>(constants.size[1]);
    D3DSURFACE_DESC desc{};
    if (wide_) wide_->GetDesc(&desc);
    if (desc.Width != width || desc.Height != height) {
        wide_.Reset();
        Check(device_->CreateRenderTarget(width, height, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &wide_, nullptr), "CreateRenderTarget (the full width picture)");
    }
    ShaderConstants k = constants;
    k.packing = static_cast<int>(Packing::FullSideBySide);
    Draw(k, wide_.Get(), width, height, true);
    return wide_.Get();
}

}  // namespace uht::stereo
