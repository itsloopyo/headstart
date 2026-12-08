// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "remaster_post.h"

#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include <MinHook.h>

#include <d3dcompiler.h>

#include "d3d_check.h"

namespace uht::obscure::remaster::post {
namespace {

namespace log = ::cameraunlock::logging;

// IDirect3DDevice9's vtable slots.
constexpr std::size_t kSetDepthStencilSurfaceSlot = 39;
constexpr std::size_t kClearSlot = 43;
constexpr std::size_t kSetTransformSlot = 44;
constexpr std::size_t kDrawIndexedPrimitiveSlot = 82;

// A depth format a shader can read, where the driver has it (Start asks).
constexpr D3DFORMAT kIntz = static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z'));

// ps_2_0 so it pairs with pre-transformed vertices and no vertex shader. The
// distance comes from the depth and the projection the level was drawn with:
// z_buffer = _33 + _43 / z_view.
constexpr const char* kHazeHlsl = R"(
sampler2D scene : register(s0);
sampler2D depth : register(s1);
float4 proj : register(c0);
float4 haze : register(c1);
float4 colour : register(c2);
float4 debug : register(c3);
float4 main(float2 uv : TEXCOORD0) : COLOR {
    float3 c = tex2D(scene, uv).rgb;
    float z = tex2D(depth, uv).r;
    float dist = proj.y / (z - proj.x);
    float f = (1 - exp(-max(dist - haze.x, 0) * haze.y)) * haze.z;
    float4 hazed = float4(lerp(c, colour.rgb, f), 1);
    float4 shown = float4(frac(dist / 100), saturate(dist / 2000), z >= 0.99999 ? 1 : 0, 1);
    return lerp(hazed, shown, debug.x);
}
)";


template <class T>
void Drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

struct State {
    IDirect3DDevice9* device = nullptr;
    Atmosphere atmosphere;
    IDirect3DPixelShader9* haze = nullptr;
    UINT width = 0, height = 0;
    D3DFORMAT format = D3DFMT_UNKNOWN;
    IDirect3DTexture9* depth = nullptr;
    IDirect3DSurface9* depthSurface = nullptr;
    IDirect3DTexture9* scene = nullptr;
    IDirect3DSurface9* sceneSurface = nullptr;
    // The game's state around the haze's draw, made once and captured into each frame.
    IDirect3DStateBlock9* saved = nullptr;
    // The game's depth buffer while ours is bound (from the level's start to
    // the frame's Present), and whether the haze is drawn this frame.
    IDirect3DSurface9* gameDepth = nullptr;
    bool hazed = false;
    // The render target the level is drawn into (compared, not held).
    IDirect3DSurface9* levelTarget = nullptr;
    // _33 and _43 of the last perspective projection set before the level's
    // first draw: the game camera's from SetCamera, or the posed camera's
    // view.cpp pushes after it, whose near plane is closer in first person.
    // A frame that sets none keeps the last level's.
    float levelProj[2] = {};
    bool haveLevelProj = false;
    // The projection last written to the log.
    float loggedProj[2] = {};
    int perspectives = 0;
    // The level's indexed draws so far this frame.
    int levelDraws = 0;
    // The part of the target this split pass draws in; none hazes all of it.
    std::optional<Rect> area;
    bool clearLogged = false;
    bool rebindLogged = false;
};

State* g = nullptr;
std::mutex g_tune;

using SetDepthFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9* device, IDirect3DSurface9* surface);
using SetTransformFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9* device, D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m);
SetDepthFn g_setDepth = nullptr;
SetTransformFn g_setTransform = nullptr;

// The game binds its depth buffer again inside the level (after a pass into
// a target of its own); ours stays in its place until the haze is drawn.
HRESULT STDMETHODCALLTYPE SetDepth(IDirect3DDevice9* device, IDirect3DSurface9* surface) {
    if (device == g->device && g->gameDepth && surface == g->gameDepth) {
        if (!g->rebindLogged) log::Line("remaster: the game binds its depth buffer again inside the level; the haze's is kept");
        g->rebindLogged = true;
        surface = g->depthSurface;
    }
    return g_setDepth(device, surface);
}

HRESULT STDMETHODCALLTYPE SetTransform(IDirect3DDevice9* device, D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m) {
    if (device == g->device && state == D3DTS_PROJECTION && m && m->_34 == 1.0f && m->_44 == 0.0f && g->gameDepth && !g->hazed) {
        ++g->perspectives;
        if (g->levelDraws == 0) {
            g->levelProj[0] = m->_33;
            g->levelProj[1] = m->_43;
            g->haveLevelProj = true;
        }
    }
    return g_setTransform(device, state, m);
}

using DrawIndexedFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using ClearFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
DrawIndexedFn g_drawIndexed = nullptr;
ClearFn g_clear = nullptr;

HRESULT STDMETHODCALLTYPE DrawIndexed(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT base, UINT minIndex, UINT n, UINT start, UINT count) {
    if (d == g->device && g->gameDepth && !g->hazed) ++g->levelDraws;
    return g_drawIndexed(d, t, base, minIndex, n, start, count);
}

// Whether the level's render target and our depth are the ones bound now,
// not a pass of the game's own into another target.
bool LevelTargetsBound() {
    IDirect3DSurface9* ds = nullptr;
    IDirect3DSurface9* rt = nullptr;
    Check(g->device->GetDepthStencilSurface(&ds), "GetDepthStencilSurface");
    const HRESULT hr = g->device->GetRenderTarget(0, &rt);
    ds->Release();
    Check(hr, "GetRenderTarget");
    rt->Release();
    return ds == g->depthSurface && rt == g->levelTarget;
}

void PutBackDepth() {
    if (!g->gameDepth) return;
    Check(g_setDepth(g->device, g->gameDepth), "SetDepthStencilSurface (the game's)");
    g->gameDepth->Release();
    g->gameDepth = nullptr;
}

// The game clears depth after the level's draws, before it draws more over
// them, which with ours bound wipes the level's distances. The haze goes on
// there, and the clear and everything after go to the game's own depth.
HRESULT STDMETHODCALLTYPE Clear(IDirect3DDevice9* d, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR colour, float z,
                                DWORD stencil) {
    if (d == g->device && g->gameDepth && !g->hazed && (flags & D3DCLEAR_ZBUFFER) && g->levelDraws > 0 && LevelTargetsBound()) {
        if (!g->clearLogged) log::Line("remaster: the game clears depth after %d of the level's draws; the haze goes on there", g->levelDraws);
        g->clearLogged = true;
        OnRenderThread("Clear", [] { LevelDone(); });
    }
    return g_clear(d, count, rects, flags, colour, z, stencil);
}

D3DSURFACE_DESC Desc(IDirect3DSurface9* s, const char* what) {
    D3DSURFACE_DESC d{};
    Check(s->GetDesc(&d), what);
    return d;
}

// Our depth and the scene copy follow the level's render target, so the
// shader reads both at one coordinate.
void Fit(const D3DSURFACE_DESC& target, const D3DSURFACE_DESC& gameDepth) {
    if (target.MultiSampleType != D3DMULTISAMPLE_NONE || gameDepth.MultiSampleType != D3DMULTISAMPLE_NONE)
        throw std::runtime_error("the level is drawn multisampled, and an INTZ depth can't be, so [remaster] atmosphere has to be off");
    if (g->depth && target.Width == g->width && target.Height == g->height && target.Format == g->format) return;
    Drop(g->depthSurface);
    Drop(g->depth);
    Drop(g->sceneSurface);
    Drop(g->scene);
    Check(g->device->CreateTexture(target.Width, target.Height, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g->depth, nullptr),
          "CreateTexture (INTZ depth)");
    Check(g->depth->GetSurfaceLevel(0, &g->depthSurface), "GetSurfaceLevel (depth)");
    Check(g->device->CreateTexture(target.Width, target.Height, 1, D3DUSAGE_RENDERTARGET, target.Format, D3DPOOL_DEFAULT, &g->scene,
                                   nullptr),
          "CreateTexture (scene copy)");
    Check(g->scene->GetSurfaceLevel(0, &g->sceneSurface), "GetSurfaceLevel (scene copy)");
    g->width = target.Width;
    g->height = target.Height;
    g->format = target.Format;
    log::Line("remaster: depth and scene copy at %u x %u", target.Width, target.Height);
}

struct Vertex {
    float x, y, z, rhw, u, v;
};

void DrawHaze(IDirect3DSurface9* target) {
    IDirect3DDevice9* d = g->device;
    const Rect area = g->area.value_or(Rect{0, 0, g->width, g->height});
    const RECT copied{static_cast<LONG>(area.x), static_cast<LONG>(area.y), static_cast<LONG>(area.x + area.width),
                      static_cast<LONG>(area.y + area.height)};
    Check(d->StretchRect(target, &copied, g->sceneSurface, &copied, D3DTEXF_NONE), "StretchRect (scene copy)");

    if (g->saved) Check(g->saved->Capture(), "the saved state block's Capture");
    else Check(d->CreateStateBlock(D3DSBT_ALL, &g->saved), "CreateStateBlock");
    const D3DVIEWPORT9 full{0, 0, g->width, g->height, 0.0f, 1.0f};
    Check(d->SetViewport(&full), "SetViewport");
    d->SetRenderState(D3DRS_ZENABLE, FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_WRAP0, 0);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    for (DWORD s = 0; s < 2; ++s) {
        d->SetSamplerState(s, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        d->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        d->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        d->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        d->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    d->SetTexture(0, g->scene);
    d->SetTexture(1, g->depth);
    d->SetVertexShader(nullptr);
    d->SetPixelShader(g->haze);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    Atmosphere a;
    {
        std::lock_guard<std::mutex> lock(g_tune);
        a = g->atmosphere;
    }
    const float constants[16] = {g->levelProj[0], g->levelProj[1], 0, 0, a.startCm, a.densityPerMetre / 100.0f, a.strength, 0,
                                 a.r, a.g, a.b, 1, a.showDistance ? 1.0f : 0.0f, 0, 0, 0};
    Check(d->SetPixelShaderConstantF(0, constants, 4), "SetPixelShaderConstantF");
    Vertex quad[4];
    const auto corners = HazeQuad(area, g->width, g->height);
    for (std::size_t i = 0; i < corners.size(); ++i) quad[i] = {corners[i].x, corners[i].y, 0, 1, corners[i].u, corners[i].v};
    Check(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex)), "DrawPrimitiveUP (haze)");
    Check(g->saved->Apply(), "the saved state block's Apply");
}

}  // namespace

void HookFromRenderThread(void* target, void* detour, void** original, const char* what) {
    if (const MH_STATUS s = MH_CreateHook(target, detour, original); s != MH_OK)
        throw std::runtime_error(std::string("no detour on ") + what + ": " + MH_StatusToString(s));
    if (const MH_STATUS s = MH_EnableHook(target); s != MH_OK)
        throw std::runtime_error(std::string(what) + " was not enabled: " + MH_StatusToString(s));
}

void Start(IDirect3DDevice9* device, const Atmosphere& atmosphere) {
    IDirect3D9* d3d = nullptr;
    Check(device->GetDirect3D(&d3d), "GetDirect3D");
    D3DDEVICE_CREATION_PARAMETERS created{};
    Check(device->GetCreationParameters(&created), "GetCreationParameters");
    D3DDISPLAYMODE mode{};
    Check(device->GetDisplayMode(0, &mode), "GetDisplayMode");
    const HRESULT intz = d3d->CheckDeviceFormat(created.AdapterOrdinal, created.DeviceType, mode.Format, D3DUSAGE_DEPTHSTENCIL,
                                                D3DRTYPE_TEXTURE, kIntz);
    d3d->Release();
    if (FAILED(intz)) throw std::runtime_error("this graphics card has no INTZ depth textures, so [remaster] atmosphere has to be off");

    // Delay-loaded: a missing DLL would otherwise end the game with no word.
    if (!LoadLibraryW(L"d3dcompiler_47.dll"))
        throw std::runtime_error("d3dcompiler_47.dll is not on this system, so [remaster] atmosphere has to be off");
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = D3DCompile(kHazeHlsl, std::strlen(kHazeHlsl), "haze", nullptr, nullptr, "main", "ps_2_0", 0, 0, &code, &errors);
    if (FAILED(hr)) {
        const std::string why = errors ? static_cast<const char*>(errors->GetBufferPointer()) : std::to_string(hr);
        if (errors) errors->Release();
        throw std::runtime_error("the haze shader did not compile: " + why);
    }
    g = new State();
    g->device = device;
    g->atmosphere = atmosphere;
    const HRESULT made = device->CreatePixelShader(static_cast<const DWORD*>(code->GetBufferPointer()), &g->haze);
    code->Release();
    Check(made, "CreatePixelShader (haze)");
    void** vtable = *reinterpret_cast<void***>(device);
    HookFromRenderThread(vtable[kSetDepthStencilSurfaceSlot], reinterpret_cast<void*>(&SetDepth), reinterpret_cast<void**>(&g_setDepth),
                         "IDirect3DDevice9::SetDepthStencilSurface");
    HookFromRenderThread(vtable[kSetTransformSlot], reinterpret_cast<void*>(&SetTransform), reinterpret_cast<void**>(&g_setTransform),
                         "IDirect3DDevice9::SetTransform");
    HookFromRenderThread(vtable[kDrawIndexedPrimitiveSlot], reinterpret_cast<void*>(&DrawIndexed), reinterpret_cast<void**>(&g_drawIndexed),
                         "IDirect3DDevice9::DrawIndexedPrimitive");
    HookFromRenderThread(vtable[kClearSlot], reinterpret_cast<void*>(&Clear), reinterpret_cast<void**>(&g_clear), "IDirect3DDevice9::Clear");
    log::Line("remaster: atmosphere on, haze from %.0f cm at %.3f per metre", atmosphere.startCm, atmosphere.densityPerMetre);
}

void LevelStarts() {
    if (g->gameDepth || g->hazed) return;
    IDirect3DSurface9* target = nullptr;
    Check(g->device->GetRenderTarget(0, &target), "GetRenderTarget");
    const D3DSURFACE_DESC targetDesc = Desc(target, "GetDesc (render target)");
    g->levelTarget = target;
    target->Release();
    Check(g->device->GetDepthStencilSurface(&g->gameDepth), "GetDepthStencilSurface");
    Fit(targetDesc, Desc(g->gameDepth, "GetDesc (the game's depth)"));
    Check(g_setDepth(g->device, g->depthSurface), "SetDepthStencilSurface (ours)");
    g->perspectives = 0;
    g->levelDraws = 0;
    // Clear only reaches the viewport, and the haze reads the whole texture.
    D3DVIEWPORT9 viewport{};
    Check(g->device->GetViewport(&viewport), "GetViewport");
    const D3DVIEWPORT9 full{0, 0, g->width, g->height, 0.0f, 1.0f};
    Check(g->device->SetViewport(&full), "SetViewport (full)");
    Check(g->device->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 0), "Clear (our depth)");
    Check(g->device->SetViewport(&viewport), "SetViewport (the game's)");
}

void BeforeReset() {
    PutBackDepth();
    Drop(g->depthSurface);
    Drop(g->depth);
    Drop(g->sceneSurface);
    Drop(g->scene);
    Drop(g->saved);
    log::Line("remaster: the haze's depth, scene copy and state block were released before the game's device Reset");
}

void FrameShown() {
    PutBackDepth();
    g->hazed = false;
    g->area.reset();
}

void LevelDone() {
    if (!g->gameDepth || g->hazed) return;
    g->hazed = true;
    // Our depth is not read while it is still the bound depth buffer.
    PutBackDepth();
    if (g->levelDraws == 0) return;
    if (!g->haveLevelProj) throw std::runtime_error("the level was drawn with no perspective projection set, so the haze has no distances");
    if (g->levelProj[0] != g->loggedProj[0] || g->levelProj[1] != g->loggedProj[1])
        log::Line("remaster: the haze reads distances through _33 %.6f and _43 %.3f (%d perspective projections in the level)",
                  g->levelProj[0], g->levelProj[1], g->perspectives);
    g->loggedProj[0] = g->levelProj[0];
    g->loggedProj[1] = g->levelProj[1];
    IDirect3DSurface9* target = nullptr;
    Check(g->device->GetRenderTarget(0, &target), "GetRenderTarget");
    DrawHaze(target);
    target->Release();
}

void Pass(const Rect& area) {
    const PassStart start = BeforePass(g->gameDepth != nullptr, g->levelDraws > 0, g->hazed);
    if (start.finishLast) LevelDone();
    g->area = area;
    if (!start.again) return;
    Check(g->device->GetDepthStencilSurface(&g->gameDepth), "GetDepthStencilSurface");
    Check(g_setDepth(g->device, g->depthSurface), "SetDepthStencilSurface (ours)");
    g->hazed = false;
    g->perspectives = 0;
    g->levelDraws = 0;
    // Only this pass's part: the passes before keep their depths.
    const D3DRECT part{static_cast<LONG>(area.x), static_cast<LONG>(area.y), static_cast<LONG>(area.x + area.width),
                       static_cast<LONG>(area.y + area.height)};
    Check(g->device->Clear(1, &part, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 0), "Clear (our depth, this pass)");
}

#ifdef UHT_DEV_INPUT
void Tune(const Atmosphere& atmosphere) {
    std::lock_guard<std::mutex> lock(g_tune);
    g->atmosphere = atmosphere;
}
#endif

}  // namespace uht::obscure::remaster::post
