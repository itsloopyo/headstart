// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_crosshair.h"

#include <Windows.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/rendering/aim_marker.h>

#include "live.h"
#include "stereo/d3d9_check.h"

namespace uht::gamebryo::view::crosshair {
namespace {

namespace log = cameraunlock::logging;

using TileSetFloatFn = void(__thiscall*)(void*, std::uint32_t, float, bool);

IDirect3DStateBlock9* g_stateBlock = nullptr;
IDirect3DDevice9* g_stateBlockDevice = nullptr;
IDirect3DSurface9* g_backBuffer = nullptr;
IDirect3DDevice9* g_backBufferDevice = nullptr;
D3DSURFACE_DESC g_backBufferDesc{};
bool g_loggedMarker = false;

struct Vertex {
    float x, y, z, rhw;
    DWORD color;
};

// Kept between frames so the marker's vertices are not allocated each one.
std::vector<Vertex> g_marker;

void SetDrawState(IDirect3DDevice9* device) {
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    device->SetTexture(0, nullptr);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_CLIPPING, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    // Colour and alpha from the vertices, whatever stage 0 the game left: the
    // marker blends by its alpha (as cameraunlock-core dx9_overlay.h draws).
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    device->SetPixelShader(nullptr);
    device->SetVertexShader(nullptr);
}

// Four arms, two each side of `x`, `y`, pointing in at it.
void DrawBrackets(IDirect3DDevice9* device, float x, float y) {
    const auto arm = [](Vertex* out, float baseX, float baseY, float tipX, float tipY, float thick, DWORD c) {
        out[0] = {baseX, baseY, 0.0f, 1.0f, c};
        out[1] = {baseX + thick, baseY, 0.0f, 1.0f, c};
        out[2] = {tipX, tipY, 0.0f, 1.0f, c};
        out[3] = {baseX + thick, baseY, 0.0f, 1.0f, c};
        out[4] = {tipX + thick, tipY, 0.0f, 1.0f, c};
        out[5] = {tipX, tipY, 0.0f, 1.0f, c};
    };
    constexpr DWORD kColor = 0xFFD4A017;
    constexpr float kGap = 4.0f, kLength = 8.0f, kThick = 4.0f;
    const float lx = x - kGap - kLength, rx = x + kGap + kLength;
    Vertex v[24];
    arm(&v[0], lx, y - kLength, x - kGap, y, kThick, kColor);
    arm(&v[6], lx, y + kLength, x - kGap, y, kThick, kColor);
    arm(&v[12], rx, y - kLength, x + kGap, y, -kThick, kColor);
    arm(&v[18], rx, y + kLength, x + kGap, y, -kThick, kColor);
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 8, v, sizeof(Vertex));
}

void DrawMarker(IDirect3DDevice9* device, const D3DVIEWPORT9& vp, float x, float y, float opacity, bool layer) {
    namespace rendering = cameraunlock::rendering;
    rendering::OverlayDrawList list(static_cast<float>(vp.Width), static_cast<float>(vp.Height));
    rendering::DrawAimMark(list, x, y, rendering::AimMarkerStyle{}, opacity);
    // Pixel centres are half a pixel in, as dx9_overlay.h AppendDrawList lays them.
    g_marker.clear();
    for (const rendering::OverlayVertex& m : list.TriVerts())
        g_marker.push_back({m.x - 0.5f, m.y - 0.5f, 0.0f, 1.0f, D3dColorOfOverlay(m.color)});
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    // A layer's alpha says how much of the scene it covers.
    device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, layer);
    device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
    device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
    if (!g_marker.empty())
        device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(g_marker.size() / 3), g_marker.data(), sizeof(Vertex));
    if (!g_loggedMarker) {
        g_loggedMarker = true;
        log::Line("reticle: the free look aim marker is drawn at %.0f %.0f of %lu by %lu", x, y,
                  static_cast<unsigned long>(vp.Width), static_cast<unsigned long>(vp.Height));
    }
}

// After fallout-new-vegas-headtracking src/d3d9_crosshair.cpp DrawAimCrosshair.
void DrawReticle(IDirect3DDevice9* device, const D3DVIEWPORT9& vp, const AimPoint& aim, bool hip, float markerOpacity, bool layer) {
    float nx = 0, ny = 0;
    if (!aim.valid || !AimOnScreen(aim.inCamera, aim.tanX, aim.tanY, nx, ny)) return;
    const float x = vp.X + vp.Width / 2.0f + nx * (vp.Width / 2.0f);
    const float y = vp.Y + vp.Height / 2.0f + ny * (vp.Height / 2.0f);

    if (g_stateBlockDevice != device) {
        if (g_stateBlock) g_stateBlock->Release();
        g_stateBlock = nullptr;
        if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_stateBlock))) return;
        g_stateBlockDevice = device;
    }
    if (FAILED(g_stateBlock->Capture())) return;
    device->SetViewport(&vp);
    SetDrawState(device);
    if (hip) DrawBrackets(device, x, y);
    if (markerOpacity > 0.0f) DrawMarker(device, vp, x, y, markerOpacity, layer);
    g_stateBlock->Apply();
}

}  // namespace

bool SetTileVisible(bool visible, bool restoring) {
    auto* hud = *reinterpret_cast<std::uint8_t**>(live::A().hudMainMenu);
    if (!live::Object(hud, live::L().hudCrosshair + 4, live::B().hudVtable, "HUDMainMenu", restoring)) return false;
    void* tile = *reinterpret_cast<void**>(hud + live::L().hudCrosshair);
    if (!live::Object(tile, 4, live::B().tileVtables, "reticle tile", restoring)) return false;
    reinterpret_cast<TileSetFloatFn>(live::A().tileSetFloatValue)(tile, live::L().tileVisible, visible ? 1.0f : 0.0f, true);
    return true;
}

namespace {

std::uint8_t* ScopeFlag() {
    if (!live::L().hudScope) return nullptr;
    auto* hud = *reinterpret_cast<std::uint8_t**>(live::A().hudMainMenu);
    return live::Object(hud, live::L().hudScope + 1, live::B().hudVtable, "HUDMainMenu") ? hud + live::L().hudScope : nullptr;
}

}  // namespace

std::uint8_t* ScopeUp() {
    std::uint8_t* const flag = ScopeFlag();
    return flag && *flag ? flag : nullptr;
}

void PutScopeUp() {
    if (std::uint8_t* const flag = ScopeFlag()) *flag = 1;
}

bool GameShowsCrosshair() {
    const auto& l = live::L();
    if (!l.hudShownFlags) return !live::Aiming();
    auto* hud = *reinterpret_cast<std::uint8_t**>(live::A().hudMainMenu);
    const std::size_t extent = (l.hudShownFlags > l.hudFlagMask ? l.hudShownFlags : l.hudFlagMask) + 4;
    if (!live::Object(hud, extent, live::B().hudVtable, "HUDMainMenu")) return false;
    const auto flags = *reinterpret_cast<const std::uint32_t*>(hud + l.hudShownFlags);
    const auto mask = *reinterpret_cast<const std::uint32_t*>(hud + l.hudFlagMask);
    return (flags & mask & l.hudCrosshairFlag) != 0;
}

namespace {

// Puts `target` where the back buffer is bound for as long as it lives. It is a layer without a depth buffer, and the
// back buffer's own may be smaller or of other samples.
class Bound {
public:
    Bound(IDirect3DDevice9* device, IDirect3DSurface9* target) : device_(device) {
        if (!target) return;
        device_->GetDepthStencilSurface(&depth_);
        stereo::d3d9::Check(device_->GetViewport(&viewport_), "GetViewport (the HUD)");
        stereo::d3d9::Check(device_->GetScissorRect(&scissor_), "GetScissorRect (the HUD)");
        stereo::d3d9::Check(device_->GetRenderTarget(0, &before_), "GetRenderTarget (the HUD)");
        device_->SetDepthStencilSurface(nullptr);
        device_->SetRenderTarget(0, target);
    }
    ~Bound() {
        if (!before_) return;
        device_->SetRenderTarget(0, before_.Get());
        device_->SetDepthStencilSurface(depth_.Get());
        device_->SetViewport(&viewport_);
        device_->SetScissorRect(&scissor_);
    }
    Bound(const Bound&) = delete;
    Bound& operator=(const Bound&) = delete;

private:
    IDirect3DDevice9* device_;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> before_, depth_;
    D3DVIEWPORT9 viewport_{};
    RECT scissor_{};
};

}  // namespace

bool Draw(IDirect3DDevice9* device, const AimPoint& aim, bool hip, float markerOpacity, IDirect3DSurface9* layer) {
    if (g_backBufferDevice != device) {
        if (g_backBuffer) g_backBuffer->Release();
        g_backBuffer = nullptr;
        if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &g_backBuffer))) return false;
        if (FAILED(g_backBuffer->GetDesc(&g_backBufferDesc))) {
            g_backBuffer->Release();
            g_backBuffer = nullptr;
            return false;
        }
        g_backBufferDevice = device;
    }
    IDirect3DSurface9* target = nullptr;
    if (FAILED(device->GetRenderTarget(0, &target)) || !target) return false;
    const bool onBackBuffer = target == g_backBuffer;
    target->Release();
    if (!onBackBuffer) return false;
    // Laid out over the back buffer, not the viewport left set at Present,
    // which is whatever the game drew last.
    const Bound bound(device, layer);
    const D3DVIEWPORT9 vp{0, 0, g_backBufferDesc.Width, g_backBufferDesc.Height, 0.0f, 1.0f};
    const HRESULT begin = device->BeginScene();
    if (FAILED(begin)) {
        if (begin != D3DERR_DEVICELOST) live::Reject("BeginScene failed for the reticle");
        return false;
    }
    DrawReticle(device, vp, aim, hip, markerOpacity, layer != nullptr);
    if (FAILED(device->EndScene())) live::Reject("EndScene failed after the reticle");
    return true;
}

void Inside() {
    // The game shows it again by itself, after a menu for one.
    if (GameShowsCrosshair()) g->tileHidden = SetTileVisible(false);
}

// The game's crosshair tile is hidden while the pose is on and the reticle
// drawn in its place where the game would show one; the free look aim marker
// is drawn where it would not. A frame the reticle could not be drawn into
// gives the tile back to the game until one can.
void Show(IDirect3DDevice9* device, IDirect3DSurface9* hud) {
    const bool posed = g->hasRotation && !g->untracked;
    const bool shown = GameShowsCrosshair();
    if (posed) {
        if (!shown) {
            if (g->tileHidden) SetTileVisible(false);
            g->tileHidden = false;
            if (g->markerOpacity > 0.0f) Draw(device, g->aim, false, g->markerOpacity, hud);
        } else {
            g->reticleDrawn = Draw(device, g->aim, true, g->markerOpacity, hud);
            if (g->reticleDrawn != g->tileHidden) SetTileVisible(!g->reticleDrawn);
            g->tileHidden = g->reticleDrawn;
        }
    } else if (g->tileHidden) {
        SetTileVisible(shown);
        g->tileHidden = false;
    }
}

void ReleaseDeviceObjects() {
    if (g_stateBlock) g_stateBlock->Release();
    g_stateBlock = nullptr;
    g_stateBlockDevice = nullptr;
    if (g_backBuffer) g_backBuffer->Release();
    g_backBuffer = nullptr;
    g_backBufferDevice = nullptr;
}

}  // namespace uht::gamebryo::view::crosshair
