// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "post_fx.h"

#include <Windows.h>
#include <d3d11.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "camera.h"
#include "d3d.h"

#include "shaders/PSAmbientOcclusion.h"
#include "shaders/PSBlurH.h"
#include "shaders/PSBlurV.h"
#include "shaders/PSComposite.h"
#include "shaders/VSFullscreen.h"

// Carried over from la-noire-headtracking (src/post_fx.cpp,
// src/shaders/post.hlsl), whose passes were drawn in a running game.
namespace uht::bondi::post_fx {
namespace {

namespace log = ::cameraunlock::logging;

// Runs one post-processing chain (bloom, depth of field, FXAA) over the
// finished scene, with the chain in esi and an argument for the renderer in
// ebx: each enabled pass of the chain (0x78 bytes each, the array at +0x28 to
// +0x2C) is drawn through its own vtable. It runs once a frame, on the thread
// that draws, with the scene's colour and depth targets still bound.
constexpr std::string_view kRunChainPattern =
    "8B 0D ?? ?? ?? ?? 8B 01 8B 90 8C 00 00 00 53 FF D2 8B 4E 2C 2B 4E 28 B8 89 88 88 88 F7 E9";

// The scene's targets as the game creates them: 8-bit colour and a 24-bit depth
// buffer both made readable as textures.
constexpr DXGI_FORMAT kSceneColour = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT kSceneDepth = DXGI_FORMAT_R24G8_TYPELESS;

constexpr float kAoRadius = 0.6f;
constexpr float kAoFadeStart = 40.0f;
constexpr float kAoFadeEnd = 80.0f;

struct Params {
    float pixel[2];
    float scale[2];
    float nearPlane, farPlane;
    float aoRadius, aoStrength, aoFadeStart, aoFadeEnd;
    float sharpening, vibrance, contrast;
    float pad[3];
};
static_assert(sizeof(Params) % 16 == 0, "constant buffers are whole 16-byte registers");

template <class T>
void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// Everything the passes change on the context, read back first and put back
// after, so the game's next draw finds the state it left.
struct SavedState {
    D3D11_PRIMITIVE_TOPOLOGY topology;
    ID3D11InputLayout* layout = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11ClassInstance* vsInst[256];
    UINT vsInstCount = 256;
    ID3D11GeometryShader* gs = nullptr;
    ID3D11HullShader* hs = nullptr;
    ID3D11DomainShader* ds = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11ClassInstance* psInst[256];
    UINT psInstCount = 256;
    ID3D11Buffer* psCb = nullptr;
    ID3D11ShaderResourceView* psSrv[3] = {};
    ID3D11SamplerState* psSampler[2] = {};
    ID3D11RasterizerState* rs = nullptr;
    D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11BlendState* blend = nullptr;
    float blendFactor[4];
    UINT sampleMask;
    ID3D11DepthStencilState* depthState = nullptr;
    UINT stencilRef;

    void Save(ID3D11DeviceContext* c) {
        c->IAGetPrimitiveTopology(&topology);
        c->IAGetInputLayout(&layout);
        c->VSGetShader(&vs, vsInst, &vsInstCount);
        c->GSGetShader(&gs, nullptr, nullptr);
        c->HSGetShader(&hs, nullptr, nullptr);
        c->DSGetShader(&ds, nullptr, nullptr);
        c->PSGetShader(&ps, psInst, &psInstCount);
        c->PSGetConstantBuffers(0, 1, &psCb);
        c->PSGetShaderResources(0, 3, psSrv);
        c->PSGetSamplers(0, 2, psSampler);
        c->RSGetState(&rs);
        c->RSGetViewports(&viewportCount, viewports);
        c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &dsv);
        c->OMGetBlendState(&blend, blendFactor, &sampleMask);
        c->OMGetDepthStencilState(&depthState, &stencilRef);
    }

    void Restore(ID3D11DeviceContext* c) {
        c->IASetPrimitiveTopology(topology);
        c->IASetInputLayout(layout);
        c->VSSetShader(vs, vsInst, vsInstCount);
        c->GSSetShader(gs, nullptr, 0);
        c->HSSetShader(hs, nullptr, 0);
        c->DSSetShader(ds, nullptr, 0);
        c->PSSetShader(ps, psInst, psInstCount);
        c->PSSetConstantBuffers(0, 1, &psCb);
        c->PSSetShaderResources(0, 3, psSrv);
        c->PSSetSamplers(0, 2, psSampler);
        c->RSSetState(rs);
        c->RSSetViewports(viewportCount, viewports);
        c->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, dsv);
        c->OMSetBlendState(blend, blendFactor, sampleMask);
        c->OMSetDepthStencilState(depthState, stencilRef);
        Release(layout);
        Release(vs);
        for (UINT i = 0; i < vsInstCount; ++i) Release(vsInst[i]);
        Release(gs);
        Release(hs);
        Release(ds);
        Release(ps);
        for (UINT i = 0; i < psInstCount; ++i) Release(psInst[i]);
        Release(psCb);
        for (auto*& s : psSrv) Release(s);
        for (auto*& s : psSampler) Release(s);
        Release(rs);
        for (auto*& r : rtv) Release(r);
        Release(dsv);
        Release(blend);
        Release(depthState);
    }
};

// What the passes draw with: made once from the game's device, the
// size-dependent part again whenever the scene's size changes.
struct Resources {
    ID3D11Device* device = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* psAo = nullptr;
    ID3D11PixelShader* psBlurH = nullptr;
    ID3D11PixelShader* psBlurV = nullptr;
    ID3D11PixelShader* psComposite = nullptr;
    ID3D11Buffer* params = nullptr;
    ID3D11SamplerState* point = nullptr;
    ID3D11SamplerState* linear = nullptr;
    ID3D11RasterizerState* rs = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11DepthStencilState* noDepth = nullptr;

    ID3D11Texture2D* sceneTexture = nullptr;  // the game's, not ours: identity only
    ID3D11Texture2D* depthTexture = nullptr;  // the game's, not ours: identity only
    UINT width = 0, height = 0;
    ID3D11ShaderResourceView* depthSrv = nullptr;
    ID3D11Texture2D* copy = nullptr;
    ID3D11ShaderResourceView* copySrv = nullptr;
    ID3D11Texture2D* ao[2] = {};
    ID3D11RenderTargetView* aoRtv[2] = {};
    ID3D11ShaderResourceView* aoSrv[2] = {};

    void ReleaseSized() {
        Release(depthSrv);
        Release(copy);
        Release(copySrv);
        for (int i = 0; i < 2; ++i) {
            Release(ao[i]);
            Release(aoRtv[i]);
            Release(aoSrv[i]);
        }
        sceneTexture = depthTexture = nullptr;
        width = height = 0;
    }
};

void* g_origRunChain = nullptr;
profile::Post g_post;
Resources g_res;
bool g_failed = false;
bool g_loggedRunning = false;

void Fail(const char* what, HRESULT hr) {
    log::Line("post: %s failed (hr 0x%08lx); the picture stays the game's own", what, hr);
    g_failed = true;
}

bool CreateFixed(ID3D11Device* d) {
    HRESULT hr;
    if (FAILED(hr = d->CreateVertexShader(kVSFullscreen, sizeof kVSFullscreen, nullptr, &g_res.vs)) ||
        FAILED(hr = d->CreatePixelShader(kPSAmbientOcclusion, sizeof kPSAmbientOcclusion, nullptr, &g_res.psAo)) ||
        FAILED(hr = d->CreatePixelShader(kPSBlurH, sizeof kPSBlurH, nullptr, &g_res.psBlurH)) ||
        FAILED(hr = d->CreatePixelShader(kPSBlurV, sizeof kPSBlurV, nullptr, &g_res.psBlurV)) ||
        FAILED(hr = d->CreatePixelShader(kPSComposite, sizeof kPSComposite, nullptr, &g_res.psComposite))) {
        Fail("creating the shaders", hr);
        return false;
    }
    D3D11_BUFFER_DESC cb = {sizeof(Params), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE};
    if (FAILED(hr = d->CreateBuffer(&cb, nullptr, &g_res.params))) {
        Fail("creating the constant buffer", hr);
        return false;
    }
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(hr = d->CreateSamplerState(&sd, &g_res.point))) {
        Fail("creating the point sampler", hr);
        return false;
    }
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    if (FAILED(hr = d->CreateSamplerState(&sd, &g_res.linear))) {
        Fail("creating the linear sampler", hr);
        return false;
    }
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (FAILED(hr = d->CreateRasterizerState(&rd, &g_res.rs))) {
        Fail("creating the rasterizer state", hr);
        return false;
    }
    D3D11_BLEND_DESC bd = {};
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(hr = d->CreateBlendState(&bd, &g_res.blend))) {
        Fail("creating the blend state", hr);
        return false;
    }
    D3D11_DEPTH_STENCIL_DESC dd = {};
    if (FAILED(hr = d->CreateDepthStencilState(&dd, &g_res.noDepth))) {
        Fail("creating the depth state", hr);
        return false;
    }
    return true;
}

bool CreateSized(ID3D11Texture2D* scene, ID3D11Texture2D* depth) {
    g_res.ReleaseSized();
    D3D11_TEXTURE2D_DESC sceneDesc, depthDesc;
    scene->GetDesc(&sceneDesc);
    depth->GetDesc(&depthDesc);
    if (sceneDesc.Format != kSceneColour || depthDesc.Format != kSceneDepth || sceneDesc.SampleDesc.Count != 1 ||
        depthDesc.Width != sceneDesc.Width || depthDesc.Height != sceneDesc.Height ||
        !(depthDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE)) {
        log::Line("post: the scene targets are not the expected shape (colour format %u, %u samples, %ux%u; depth "
             "format %u, %ux%u, bind 0x%x); the picture stays the game's own",
             sceneDesc.Format, sceneDesc.SampleDesc.Count, sceneDesc.Width, sceneDesc.Height, depthDesc.Format,
             depthDesc.Width, depthDesc.Height, depthDesc.BindFlags);
        g_failed = true;
        return false;
    }
    ID3D11Device* d = g_res.device;
    HRESULT hr;
    D3D11_SHADER_RESOURCE_VIEW_DESC dsrv = {};
    dsrv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    dsrv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    dsrv.Texture2D.MipLevels = 1;
    if (FAILED(hr = d->CreateShaderResourceView(depth, &dsrv, &g_res.depthSrv))) {
        Fail("reading the depth buffer", hr);
        return false;
    }
    D3D11_TEXTURE2D_DESC cd = sceneDesc;
    cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    cd.MipLevels = 1;
    cd.MiscFlags = 0;
    cd.CPUAccessFlags = 0;
    cd.Usage = D3D11_USAGE_DEFAULT;
    if (FAILED(hr = d->CreateTexture2D(&cd, nullptr, &g_res.copy)) ||
        FAILED(hr = d->CreateShaderResourceView(g_res.copy, nullptr, &g_res.copySrv))) {
        Fail("creating the scene copy", hr);
        return false;
    }
    D3D11_TEXTURE2D_DESC ad = cd;
    ad.Format = DXGI_FORMAT_R8_UNORM;
    ad.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    for (int i = 0; i < 2; ++i) {
        if (FAILED(hr = d->CreateTexture2D(&ad, nullptr, &g_res.ao[i])) ||
            FAILED(hr = d->CreateRenderTargetView(g_res.ao[i], nullptr, &g_res.aoRtv[i])) ||
            FAILED(hr = d->CreateShaderResourceView(g_res.ao[i], nullptr, &g_res.aoSrv[i]))) {
            Fail("creating the occlusion targets", hr);
            return false;
        }
    }
    g_res.sceneTexture = scene;
    g_res.depthTexture = depth;
    g_res.width = sceneDesc.Width;
    g_res.height = sceneDesc.Height;
    log::Line("post: drawing over the scene at %ux%u", g_res.width, g_res.height);
    return true;
}

ID3D11Texture2D* TextureOf(ID3D11View* view) {
    ID3D11Resource* res = nullptr;
    view->GetResource(&res);
    ID3D11Texture2D* tex = nullptr;
    res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
    res->Release();
    if (tex) tex->Release();  // the view keeps it alive for as long as it is bound
    return tex;
}

void Pass(ID3D11DeviceContext* c, ID3D11RenderTargetView* target, ID3D11PixelShader* ps,
          ID3D11ShaderResourceView* const* srvs) {
    ID3D11ShaderResourceView* none[3] = {};
    c->PSSetShaderResources(0, 3, none);
    c->OMSetRenderTargets(1, &target, nullptr);
    c->PSSetShaderResources(0, 3, srvs);
    c->PSSetShader(ps, nullptr, 0);
    c->Draw(3, 0);
}

void Draw(ID3D11DeviceContext* c, ID3D11RenderTargetView* sceneRtv, const camera::Projection& proj) {
    const profile::Post& cfg = g_post;
    D3D11_MAPPED_SUBRESOURCE m;
    HRESULT hr = c->Map(g_res.params, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
    if (FAILED(hr)) {
        Fail("updating the constant buffer", hr);
        return;
    }
    Params p = {};
    p.pixel[0] = 1.0f / g_res.width;
    p.pixel[1] = 1.0f / g_res.height;
    p.scale[0] = proj.scaleX;
    p.scale[1] = proj.scaleY;
    p.nearPlane = proj.nearPlane;
    p.farPlane = proj.farPlane;
    p.aoRadius = kAoRadius;
    p.aoStrength = static_cast<float>(cfg.ambientOcclusion);
    p.aoFadeStart = kAoFadeStart;
    p.aoFadeEnd = kAoFadeEnd;
    p.sharpening = static_cast<float>(cfg.sharpening);
    p.vibrance = static_cast<float>(cfg.vibrance);
    p.contrast = static_cast<float>(cfg.contrast);
    std::memcpy(m.pData, &p, sizeof p);
    c->Unmap(g_res.params, 0);

    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->IASetInputLayout(nullptr);
    c->VSSetShader(g_res.vs, nullptr, 0);
    c->GSSetShader(nullptr, nullptr, 0);
    c->HSSetShader(nullptr, nullptr, 0);
    c->DSSetShader(nullptr, nullptr, 0);
    c->PSSetConstantBuffers(0, 1, &g_res.params);
    ID3D11SamplerState* samplers[2] = {g_res.point, g_res.linear};
    c->PSSetSamplers(0, 2, samplers);
    c->RSSetState(g_res.rs);
    D3D11_VIEWPORT vp = {0, 0, float(g_res.width), float(g_res.height), 0, 1};
    c->RSSetViewports(1, &vp);
    float factor[4] = {};
    c->OMSetBlendState(g_res.blend, factor, 0xFFFFFFFF);
    c->OMSetDepthStencilState(g_res.noDepth, 0);

    if (cfg.ambientOcclusion > 0) {
        ID3D11ShaderResourceView* ao[3] = {g_res.depthSrv, nullptr, nullptr};
        Pass(c, g_res.aoRtv[0], g_res.psAo, ao);
        ID3D11ShaderResourceView* h[3] = {g_res.depthSrv, nullptr, g_res.aoSrv[0]};
        Pass(c, g_res.aoRtv[1], g_res.psBlurH, h);
        ID3D11ShaderResourceView* v[3] = {g_res.depthSrv, nullptr, g_res.aoSrv[1]};
        Pass(c, g_res.aoRtv[0], g_res.psBlurV, v);
    }
    c->CopyResource(g_res.copy, g_res.sceneTexture);
    ID3D11ShaderResourceView* comp[3] = {g_res.depthSrv, g_res.copySrv, g_res.aoSrv[0]};
    Pass(c, sceneRtv, g_res.psComposite, comp);
}


void __cdecl BeforeChain() {
    if (g_failed) return;
    ID3D11DeviceContext* c = d3d::GameContext();
    if (!c) return;
    camera::Projection proj;
    if (!camera::DrawnProjection(proj)) return;

    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    c->OMGetRenderTargets(1, &rtv, &dsv);
    if (rtv && dsv) {
        if (!g_res.device) {
            c->GetDevice(&g_res.device);
            CreateFixed(g_res.device);
        }
        ID3D11Texture2D* scene = TextureOf(rtv);
        ID3D11Texture2D* depth = TextureOf(dsv);
        if (!g_failed && scene && depth && (scene != g_res.sceneTexture || depth != g_res.depthTexture))
            CreateSized(scene, depth);
        if (!g_failed && scene == g_res.sceneTexture) {
            SavedState saved;
            saved.Save(c);
            Draw(c, rtv, proj);
            saved.Restore(c);
            if (!g_loggedRunning) {
                g_loggedRunning = true;
                log::Line("post: first frame drawn (near %.3f, far %.1f, scale %.4f x %.4f)", proj.nearPlane,
                     proj.farPlane, proj.scaleX, proj.scaleY);
            }
        }
    }
    if (rtv) rtv->Release();
    if (dsv) dsv->Release();
}

__declspec(naked) void HookRunChain() {
    __asm {
        pushad
        call BeforeChain
        popad
        jmp dword ptr [g_origRunChain]
    }
}

}  // namespace

void Start(const scan::Image& image, const profile::Post& post) {
    g_post = post;
    std::uint8_t* run = scan::Unique(image, "the post-processing chain runner", kRunChainPattern);
    cameraunlock::hooks::InstallHookOrThrow(run, reinterpret_cast<void*>(&HookRunChain), &g_origRunChain, "the chain runner");
    log::Line("post: hooked the chain runner +%zx: ambient occlusion %.2f, sharpening %.2f, vibrance %.2f, contrast %.2f",
              static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(run) - image.base), post.ambientOcclusion, post.sharpening, post.vibrance,
              post.contrast);
}

}  // namespace uht::bondi::post_fx
