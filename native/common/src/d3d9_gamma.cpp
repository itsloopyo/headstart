// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "d3d9_gamma.h"

#include <d3dcompiler.h>

#include <cstdlib>
#include <cstring>
#include <utility>

#include "stereo/d3d9_check.h"
#include "stereo/d3d9_saved.h"

namespace uht::d3d9_gamma {
namespace {

using Microsoft::WRL::ComPtr;
using stereo::d3d9::Check;

constexpr char kShader[] = R"(
sampler picture : register(s0);
sampler ramp : register(s1);
float4 main(float2 at : TEXCOORD0) : COLOR {
    float3 c = saturate(tex2D(picture, at).rgb) * (255.0 / 256.0) + 0.5 / 256.0;
    return float4(tex2D(ramp, float2(c.r, 0.5)).r, tex2D(ramp, float2(c.g, 0.5)).g, tex2D(ramp, float2(c.b, 0.5)).b, 1);
}
)";

struct Corner {
    float x, y, z, w;
    float u, v;
};

ComPtr<ID3DBlob> Compiled() {
    ComPtr<ID3DBlob> code;
    Check(D3DCompile(kShader, sizeof kShader - 1, nullptr, nullptr, nullptr, "main", "ps_2_0", 0, 0, &code, nullptr), "shader compiler");
    return code;
}

}  // namespace

bool Plain(const D3DGAMMARAMP& ramp) {
    // A plain ramp is written as i * 256 by some games and as i * 257 by others.
    for (const WORD(&channel)[256] : {std::cref(ramp.red), std::cref(ramp.green), std::cref(ramp.blue)})
        for (int i = 0; i < 256; ++i)
            if (std::abs(channel[i] - i * 257) > 256) return false;
    return true;
}

D3DGAMMARAMP Meant(const D3DGAMMARAMP& ramp) {
    for (int i = 0; i < 256; ++i)
        if (ramp.red[i] > 255 || ramp.green[i] > 255 || ramp.blue[i] > 255) return ramp;
    D3DGAMMARAMP plain;
    for (int i = 0; i < 256; ++i) plain.red[i] = plain.green[i] = plain.blue[i] = static_cast<WORD>(i * 257);
    return plain;
}

Pass::Pass(IDirect3DDevice9* device) : device_(device) {
    static const ComPtr<ID3DBlob> code = Compiled();
    Check(device->CreatePixelShader(static_cast<const DWORD*>(code->GetBufferPointer()), &shader_), "CreatePixelShader (brightness)");
    Check(device->CreateStateBlock(D3DSBT_ALL, &state_), "CreateStateBlock (brightness)");
}

void Pass::Fill(const D3DGAMMARAMP& ramp) {
    if (ramp_ && std::memcmp(&ramp, &filled_, sizeof ramp) == 0) return;
    ComPtr<IDirect3DTexture9> from;
    Check(device_->CreateTexture(256, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &from, nullptr), "CreateTexture (brightness)");
    D3DLOCKED_RECT at{};
    Check(from->LockRect(0, &at, nullptr, 0), "LockRect (brightness)");
    for (int i = 0; i < 256; ++i)
        static_cast<D3DCOLOR*>(at.pBits)[i] = D3DCOLOR_ARGB(255, ramp.red[i] >> 8, ramp.green[i] >> 8, ramp.blue[i] >> 8);
    Check(from->UnlockRect(0), "UnlockRect (brightness)");
    if (!ramp_) Check(device_->CreateTexture(256, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &ramp_, nullptr), "CreateTexture (brightness on the card)");
    Check(device_->UpdateTexture(from.Get(), ramp_.Get()), "UpdateTexture (brightness)");
    filled_ = ramp;
}

void Pass::Draw(const D3DGAMMARAMP& ramp) {
    IDirect3DDevice9* const d = device_;
    ComPtr<IDirect3DSurface9> screen, copy;
    D3DSURFACE_DESC desc, had{};
    Check(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &screen), "GetBackBuffer");
    Check(screen->GetDesc(&desc), "GetDesc (the screen)");
    if (picture_) picture_->GetLevelDesc(0, &had);
    if (had.Width != desc.Width || had.Height != desc.Height || had.Format != desc.Format) {
        picture_.Reset();
        Check(d->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format, D3DPOOL_DEFAULT, &picture_, nullptr), "CreateTexture (the picture)");
    }
    Fill(ramp);
    Check(picture_->GetSurfaceLevel(0, &copy), "GetSurfaceLevel (the picture)");
    Check(d->StretchRect(screen.Get(), nullptr, copy.Get(), nullptr, D3DTEXF_NONE), "StretchRect (the picture)");

    const stereo::d3d9::Saved saved(d, state_.Get());
    Check(d->SetRenderTarget(0, screen.Get()), "SetRenderTarget (the screen)");
    for (DWORD i = 1; i < 4; ++i) d->SetRenderTarget(i, nullptr);
    d->SetDepthStencilSurface(nullptr);
    constexpr std::pair<D3DRENDERSTATETYPE, DWORD> kStates[] = {
        {D3DRS_ZENABLE, D3DZB_FALSE},    {D3DRS_ALPHATESTENABLE, FALSE},   {D3DRS_ALPHABLENDENABLE, FALSE}, {D3DRS_CULLMODE, D3DCULL_NONE},
        {D3DRS_FILLMODE, D3DFILL_SOLID}, {D3DRS_STENCILENABLE, FALSE},     {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_CLIPPLANEENABLE, 0},
        {D3DRS_FOGENABLE, FALSE},        {D3DRS_SRGBWRITEENABLE, FALSE},   {D3DRS_COLORWRITEENABLE, 0x7},
        {D3DRS_MULTISAMPLEMASK, 0xFFFFFFFF}};
    for (const auto& [state, value] : kStates) d->SetRenderState(state, value);
    IDirect3DBaseTexture9* const textures[] = {picture_.Get(), ramp_.Get()};
    for (DWORD i = 0; i < 2; ++i) {
        d->SetTexture(i, textures[i]);
        for (const D3DSAMPLERSTATETYPE address : {D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV}) d->SetSamplerState(i, address, D3DTADDRESS_CLAMP);
        for (const D3DSAMPLERSTATETYPE filter : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER}) d->SetSamplerState(i, filter, D3DTEXF_POINT);
        d->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        d->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    d->SetVertexShader(nullptr);
    d->SetPixelShader(shader_.Get());
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    // A pixel's middle is at a whole number here.
    const float w = static_cast<float>(desc.Width), h = static_cast<float>(desc.Height);
    const Corner corners[] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {w - 0.5f, -0.5f, 0, 1, 1, 0}, {-0.5f, h - 0.5f, 0, 1, 0, 1}, {w - 0.5f, h - 0.5f, 0, 1, 1, 1}};
    Check(d->BeginScene(), "BeginScene");
    const HRESULT drawn = d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, corners, sizeof(Corner));
    d->EndScene();
    Check(drawn, "DrawPrimitiveUP");
}

}  // namespace uht::d3d9_gamma
