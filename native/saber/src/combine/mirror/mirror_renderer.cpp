// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "combine/mirror/mirror_renderer.h"

#include <windows.h>
#define CINTERFACE
#include <d3d9.h>
#undef CINTERFACE
#include <intrin.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "combine/camera_hook.h"
#include "combine/mirror/mirror_discovery.h"
#include "combine/mirror/mirror_math.h"
#include "combine/mirror/preserving_thunk.h"
#include "combine/mirror/truck_mirrors.h"
#include "feature_log.h"

namespace uht::saber::combine::mirror {
namespace {

namespace log = ::cameraunlock::logging;

// Found in the running image at install; see mirror_discovery.h. The HUD
// target's back buffer holds the finished, tonemapped world and nothing else
// yet.
MirrorAddresses g_at{};

// combine::CAMERA's layout, as discovery found it. The mirror pass saves and
// restores the camera from its view to the end of the last field it writes.
struct CameraLayout {
    unsigned view, projection, inverse_view, view_projection, fov, aspect, near_clip, far_clip, bytes;
};
CameraLayout g_cam{};
constexpr unsigned kMaxCameraBytes = 0x200;
// How much wider than the glass the mirror's frustum is, so the glass's edge
// pixels sample inside the frame.
constexpr float kFrustumMargin = 1.05f;
// The time constant, in seconds, of the filter on each glass's facing against
// the part the mirror is hinged to. Each mirror is a physics body on a spring
// hinge that bounces at about 3 Hz on rough ground, swinging its glass by a
// degree or more, and a mirror doubles every tilt of its glass. This passes
// about a tenth of a 3 Hz swing and still settles on a mirror knocked to a new
// angle within a second or two.
constexpr float kFacingTimeConstant = 0.5f;

// A truck has a mirror on each side.
constexpr int kMaxMirrors = 2;
constexpr float kGlassStandoff = 0.003f;
// The engine's frustum: six planes of (n, d), inside on the negative side.
// Its test returns 0 outside, 1 partly inside, 2 wholly inside.
constexpr int kFrustumPlanes = 6;
// How much of the frame's light the glass gives back.
constexpr float kGlassReflectance = 0.85f;
// The mirror and main passes are timed over this many frames with mirrors, once.
constexpr unsigned kTimedFrames = 300;

using SceneRender_t = void(__fastcall*)(void* scene, float dt);
using FrustumBounds_t = void(__fastcall*)(void* camera, float* min, float* max, float far_clip);
using FrustumTest_t = int(__fastcall*)(void* frustum, void* box);
using FrustumPlanes_t = void(__fastcall*)(float* planes, const Mat4* view_projection);
using SetRenderTarget_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD,
                                                      IDirect3DSurface9*);
using Reset_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using QueryIssue_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DQuery9*, DWORD);
using Clear_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR,
                                            float, DWORD);

SceneRender_t g_scene_render = nullptr;
FrustumBounds_t g_frustum_bounds = nullptr;
FrustumTest_t g_frustum_test = nullptr;
FrustumPlanes_t g_frustum_planes = nullptr;
SetRenderTarget_t g_set_render_target = nullptr;
Reset_t g_reset = nullptr;
QueryIssue_t g_query_issue = nullptr;
Clear_t g_clear = nullptr;

std::uintptr_t g_exe = 0;
std::uint32_t g_player_slot = 0;

// Everything below is touched on the render thread only.
enum class DeviceHooks { NotYet, Placed, Failed };
DeviceHooks g_device_hooks = DeviceHooks::NotYet;

struct Target {
    IDirect3DTexture9* texture = nullptr;
    IDirect3DSurface9* surface = nullptr;
};
Target g_targets[kMaxMirrors];
// Where the glass was in front of the scene, drawn against the scene's depth
// before the engine clears it for the passes that end the frame. By the time
// the glass itself is drawn, the depth holds none of the cab.
Target g_mask;
bool g_mask_valid = false;
// The scene's depth clears this frame: the first readies it for the scene, and
// the glass is masked before each one after that.
int g_scene_depth_clears = 0;
bool g_logged_mask = false;
bool g_logged_no_mask = false;
UINT g_target_width = 0;
UINT g_target_height = 0;

bool g_in_scene = false;
bool g_in_mirror_pass = false;
IDirect3DSurface9* g_capture_into = nullptr;
bool g_captured = false;

// What the main pass draws onto the glass this frame.
std::vector<WorldGlass> g_drawn;
Mat4 g_view_projection{};
float g_far_clip = 0.0f;

// The last frame's mirror cameras. The update decides which terrain is drawn
// before the scene render runs, from the eye's frustum alone, so its terrain
// tests also pass what these show.
struct TerrainView {
    MirrorCamera camera;
    float planes[kFrustumPlanes * 4];
};
std::vector<TerrainView> g_terrain_views;
std::vector<MirrorCamera> g_cameras;

// Each mirror bone's glass facing, filtered, in the frame of its mount, and
// the next frame's, swapped each frame so neither allocates once grown.
using HeldFacings = std::vector<std::pair<std::uintptr_t, Vec3>>;
HeldFacings g_held_facing;
HeldFacings g_next_facing;

void SteadyFacings(std::vector<WorldGlass>& mirrors, float dt) {
    g_next_facing.clear();
    for (WorldGlass& g : mirrors) {
        Vec3 facing = Normalize(UnrotateDirection(g.plane.n, g.mount));
        const auto it = std::find_if(g_held_facing.begin(), g_held_facing.end(),
                                     [&](const auto& held) { return held.first == g.bone; });
        if (it != g_held_facing.end()) facing = SmoothDirection(it->second, facing, dt, kFacingTimeConstant);
        g_next_facing.emplace_back(g.bone, facing);
        g.plane = PlaneFromPointNormal(g.centre, Normalize(RotateDirection(facing, g.mount)));
    }
    g_held_facing.swap(g_next_facing);
}

IDirect3DVertexShader9* g_glass_vs = nullptr;
IDirect3DPixelShader9* g_glass_ps = nullptr;
IDirect3DPixelShader9* g_mask_ps = nullptr;
bool g_shaders_failed = false;
bool g_state_block_failed = false;
IDirect3DStateBlock9* g_saved_state = nullptr;

LARGE_INTEGER g_freq{};
double g_mirror_ms = 0.0;
double g_main_ms = 0.0;
unsigned g_timed = 0;

IDirect3DDevice9* Device() {
    return *reinterpret_cast<IDirect3DDevice9**>(g_exe + g_at.device_slot);
}

void ReleaseDeviceObjects() {
    for (Target* t : {&g_targets[0], &g_targets[1], &g_mask}) {
        if (t->surface) t->surface->lpVtbl->Release(t->surface);
        if (t->texture) t->texture->lpVtbl->Release(t->texture);
        *t = Target{};
    }
    g_mask_valid = false;
    g_target_width = g_target_height = 0;
    if (g_saved_state) g_saved_state->lpVtbl->Release(g_saved_state);
    g_saved_state = nullptr;
}

IDirect3DSurface9* BackBuffer(IDirect3DDevice9* dev) {
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(dev->lpVtbl->GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return nullptr;
    return bb;
}

bool EnsureTargets(IDirect3DDevice9* dev) {
    IDirect3DSurface9* bb = BackBuffer(dev);
    if (bb == nullptr) return false;
    D3DSURFACE_DESC d = {};
    bb->lpVtbl->GetDesc(bb, &d);
    bb->lpVtbl->Release(bb);
    if (g_targets[0].texture && d.Width == g_target_width && d.Height == g_target_height) return true;
    ReleaseDeviceObjects();
    for (Target& t : g_targets) {
        // The glass shows the whole frame in a few hundred pixels, so it is
        // sampled from a mip chain the device builds after each capture.
        const HRESULT hr = dev->lpVtbl->CreateTexture(
            dev, d.Width, d.Height, 0, D3DUSAGE_RENDERTARGET | D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8,
            D3DPOOL_DEFAULT, &t.texture, nullptr);
        if (FAILED(hr)) {
            log::Line("mirrors: could not create a %ux%u mirror target (0x%08lx)", d.Width, d.Height,
                      static_cast<unsigned long>(hr));
            ReleaseDeviceObjects();
            return false;
        }
        if (hr == D3DOK_NOAUTOGEN && &t == &g_targets[0]) {
            log::Line("mirrors: the device builds no mip chain for the mirror targets; the glass "
                      "samples the full-size frame and may shimmer");
        }
        t.texture->lpVtbl->GetSurfaceLevel(t.texture, 0, &t.surface);
    }
    const HRESULT hr = dev->lpVtbl->CreateTexture(dev, d.Width, d.Height, 1, D3DUSAGE_RENDERTARGET,
                                                  D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_mask.texture, nullptr);
    if (FAILED(hr)) {
        log::Line("mirrors: could not create the %ux%u glass mask (0x%08lx)", d.Width, d.Height,
                  static_cast<unsigned long>(hr));
        ReleaseDeviceObjects();
        return false;
    }
    g_mask.texture->lpVtbl->GetSurfaceLevel(g_mask.texture, 0, &g_mask.surface);
    g_target_width = d.Width;
    g_target_height = d.Height;
    log::Line("mirrors: created the %ux%u mirror targets", d.Width, d.Height);
    return true;
}

// d3dx9_43 is the game's own; the glass shaders are compiled with it.
struct XBuffer;
struct XBufferVtbl {
    void* QueryInterface;
    void* AddRef;
    ULONG(STDMETHODCALLTYPE* Release)(XBuffer*);
    void*(STDMETHODCALLTYPE* GetBufferPointer)(XBuffer*);
    DWORD(STDMETHODCALLTYPE* GetBufferSize)(XBuffer*);
};
struct XBuffer {
    const XBufferVtbl* lpVtbl;
};
using CompileShader_t = HRESULT(WINAPI*)(LPCSTR, UINT, const void*, void*, LPCSTR, LPCSTR, DWORD,
                                         XBuffer**, XBuffer**, void**);

// The glass is drawn through the eye's view and samples the mirror's frame
// where each point of it projects through the mirror's camera.
const char kGlassShader[] = R"(
row_major float4x4 view_projection : register(c0);
row_major float4x4 mirror_view_projection : register(c4);
float4 tint : register(c0);  // x the reflectance, z 1 when the glass is masked
float4 screen : register(c1);
sampler2D reflection : register(s0);
sampler2D mask : register(s1);

struct Glass {
    float4 position : POSITION;
    float4 mirror : TEXCOORD0;
};

Glass glass_vs(float3 p : POSITION) {
    Glass g;
    g.position = mul(float4(p, 1.0), view_projection);
    g.mirror = mul(float4(p, 1.0), mirror_view_projection);
    return g;
}

float4 glass_ps(float4 mirror : TEXCOORD0, float2 pixel : VPOS) : COLOR {
    if (tint.z > 0.5) clip(tex2D(mask, (pixel + 0.5) * screen.xy).r - 0.5);
    float2 uv = mirror.xy / mirror.w * float2(0.5, -0.5) + 0.5;
    return float4(tex2D(reflection, uv).rgb * tint.x, 1.0);
}

float4 mask_ps() : COLOR {
    return float4(1.0, 1.0, 1.0, 1.0);
}
)";

bool Compile(CompileShader_t compile, const char* entry, const char* profile, XBuffer** code) {
    XBuffer* errors = nullptr;
    const HRESULT hr = compile(kGlassShader, sizeof kGlassShader - 1, nullptr, nullptr, entry,
                               profile, 0, code, &errors, nullptr);
    if (FAILED(hr)) {
        log::Line("mirrors: the glass shader %s did not compile (0x%08lx): %s", entry,
                  static_cast<unsigned long>(hr),
                  errors ? static_cast<const char*>(errors->lpVtbl->GetBufferPointer(errors)) : "");
    }
    if (errors) errors->lpVtbl->Release(errors);
    return SUCCEEDED(hr);
}

bool EnsureShaders(IDirect3DDevice9* dev) {
    if (g_glass_vs && g_glass_ps && g_mask_ps) return true;
    if (g_shaders_failed) return false;
    g_shaders_failed = true;
    HMODULE d3dx = GetModuleHandleW(L"d3dx9_43.dll");
    auto compile = d3dx ? reinterpret_cast<CompileShader_t>(GetProcAddress(d3dx, "D3DXCompileShader"))
                        : nullptr;
    if (compile == nullptr) {
        log::Line("mirrors: d3dx9_43.dll's D3DXCompileShader is not available");
        return false;
    }
    XBuffer* vs = nullptr;
    XBuffer* ps = nullptr;
    XBuffer* mps = nullptr;
    bool ok = Compile(compile, "glass_vs", "vs_3_0", &vs) && Compile(compile, "glass_ps", "ps_3_0", &ps)
              && Compile(compile, "mask_ps", "ps_3_0", &mps);
    if (ok) {
        ok = SUCCEEDED(dev->lpVtbl->CreateVertexShader(
                 dev, static_cast<const DWORD*>(vs->lpVtbl->GetBufferPointer(vs)), &g_glass_vs))
             && SUCCEEDED(dev->lpVtbl->CreatePixelShader(
                 dev, static_cast<const DWORD*>(ps->lpVtbl->GetBufferPointer(ps)), &g_glass_ps))
             && SUCCEEDED(dev->lpVtbl->CreatePixelShader(
                 dev, static_cast<const DWORD*>(mps->lpVtbl->GetBufferPointer(mps)), &g_mask_ps));
        if (!ok) log::Line("mirrors: the device refused the glass shaders");
    }
    if (vs) vs->lpVtbl->Release(vs);
    if (ps) ps->lpVtbl->Release(ps);
    if (mps) mps->lpVtbl->Release(mps);
    g_shaders_failed = !ok;
    if (!ok) feature::Off("mirrors", "the glass shaders could not be made; the log above says why");
    return ok;
}

Mat4 ReadMatrix(const std::uint8_t* p) {
    Mat4 m;
    std::memcpy(&m, p, sizeof m);
    return m;
}

void WriteMatrix(std::uint8_t* p, const Mat4& m) { std::memcpy(p, &m, sizeof m); }

double Ms(LARGE_INTEGER a, LARGE_INTEGER b) {
    return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(g_freq.QuadPart);
}

// Whether any of the glass is on screen.
bool OnScreen(const WorldGlass& g, const Mat4& view_projection) {
    int outside[6] = {};
    const size_t n = g.vertices.size();
    for (const Vec3& p : g.vertices) {
        const float x = p.x * view_projection.m[0][0] + p.y * view_projection.m[1][0]
                        + p.z * view_projection.m[2][0] + view_projection.m[3][0];
        const float y = p.x * view_projection.m[0][1] + p.y * view_projection.m[1][1]
                        + p.z * view_projection.m[2][1] + view_projection.m[3][1];
        const float w = p.x * view_projection.m[0][3] + p.y * view_projection.m[1][3]
                        + p.z * view_projection.m[2][3] + view_projection.m[3][3];
        outside[0] += x < -w;
        outside[1] += x > w;
        outside[2] += y < -w;
        outside[3] += y > w;
        outside[4] += w <= 0.0f;
    }
    for (int i = 0; i < 5; ++i) {
        if (static_cast<size_t>(outside[i]) == n) return false;
    }
    return true;
}

float ReadFloat(const std::uint8_t* p) {
    float f;
    std::memcpy(&f, p, sizeof f);
    return f;
}

void WriteFloat(std::uint8_t* p, float f) { std::memcpy(p, &f, sizeof f); }

Mat4 Projection(const MirrorCamera& c, float far_clip) {
    return PerspectiveLH(c.tan_half_y, c.aspect, c.near_clip, far_clip);
}

// Turns the engine's camera, or a copy of it, into the mirror's. The engine
// caches the view's inverse and view * projection beside them and rebuilds each
// only when it is marked stale, which not every reader checks, so both are
// written whole.
void WriteMirrorCamera(std::uint8_t* camera, const MirrorCamera& c) {
    const Mat4 proj = Projection(c, ReadFloat(camera + g_cam.far_clip));
    WriteMatrix(camera + g_cam.view, c.view);
    WriteMatrix(camera + g_cam.projection, proj);
    WriteMatrix(camera + g_cam.inverse_view, Inverse(c.view));
    WriteMatrix(camera + g_cam.view_projection, Multiply(c.view, proj));
    WriteFloat(camera + g_cam.fov, 2.0f * std::atan(c.tan_half_y));
    WriteFloat(camera + g_cam.aspect, c.aspect);
    WriteFloat(camera + g_cam.near_clip, c.near_clip);
}

// The world drawn again through the mirror's camera, captured into `into` once
// it is tonemapped.
void RenderMirrorPass(void* scene, std::uint8_t* camera, const MirrorCamera& mirror,
                      const Target& into) {
    std::uint8_t saved[kMaxCameraBytes];
    std::memcpy(saved, camera, g_cam.bytes);
    WriteMirrorCamera(camera, mirror);

    g_in_scene = true;
    g_in_mirror_pass = true;
    g_capture_into = into.surface;
    g_captured = false;
    g_scene_render(scene, 0.0f);
    g_in_mirror_pass = false;
    g_in_scene = false;
    g_capture_into = nullptr;

    std::memcpy(camera, saved, g_cam.bytes);
    if (!g_captured) {
        static bool logged = false;
        if (!logged) log::Line("mirrors: the mirror pass never reached the HUD target");
        logged = true;
        return;
    }
    into.texture->lpVtbl->GenerateMipSubLevels(into.texture);
}

bool EnsureStateBlock(IDirect3DDevice9* dev) {
    if (g_saved_state) return true;
    if (g_state_block_failed) return false;
    if (FAILED(dev->lpVtbl->CreateStateBlock(dev, D3DSBT_ALL, &g_saved_state))) {
        g_state_block_failed = true;
        g_saved_state = nullptr;
        feature::Off("mirrors", "the device made no state block to put its state back after the glass");
        return false;
    }
    return true;
}

// The glass's vertex shader and every state its draws depend on, the depth test
// on or off.
void SetGlassStates(IDirect3DDevice9* dev, bool depth_test) {
    dev->lpVtbl->SetVertexShader(dev, g_glass_vs);
    dev->lpVtbl->SetFVF(dev, D3DFVF_XYZ);
    dev->lpVtbl->SetVertexShaderConstantF(dev, 0, &g_view_projection.m[0][0], 4);
    dev->lpVtbl->SetRenderState(dev, D3DRS_ZENABLE, depth_test ? D3DZB_TRUE : D3DZB_FALSE);
    dev->lpVtbl->SetRenderState(dev, D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    dev->lpVtbl->SetRenderState(dev, D3DRS_ZWRITEENABLE, FALSE);
    dev->lpVtbl->SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE);
    dev->lpVtbl->SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE);
    dev->lpVtbl->SetRenderState(dev, D3DRS_STENCILENABLE, FALSE);
    dev->lpVtbl->SetRenderState(dev, D3DRS_SCISSORTESTENABLE, FALSE);
    dev->lpVtbl->SetRenderState(dev, D3DRS_CLIPPLANEENABLE, 0);
    dev->lpVtbl->SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    dev->lpVtbl->SetRenderState(dev, D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->lpVtbl->SetRenderState(dev, D3DRS_COLORWRITEENABLE, 0xF);
    dev->lpVtbl->SetRenderState(dev, D3DRS_SRGBWRITEENABLE, FALSE);
    const D3DVIEWPORT9 vp = {0, 0, g_target_width, g_target_height, 0.0f, 1.0f};
    dev->lpVtbl->SetViewport(dev, &vp);
}

void DrawGlassTriangles(IDirect3DDevice9* dev) {
    for (size_t i = 0; i < g_drawn.size(); ++i) {
        const WorldGlass& g = g_drawn[i];
        const Mat4 mirror_vp = Multiply(g_cameras[i].view, Projection(g_cameras[i], g_far_clip));
        dev->lpVtbl->SetVertexShaderConstantF(dev, 4, &mirror_vp.m[0][0], 4);
        dev->lpVtbl->SetTexture(dev, 0, reinterpret_cast<IDirect3DBaseTexture9*>(g_targets[i].texture));
        dev->lpVtbl->DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, static_cast<UINT>(g.vertices.size() / 3),
                                     g.vertices.data(), sizeof(Vec3));
    }
}

// Whether the depth bound now is the scene's: the engine's INTZ depth texture,
// the size of the frame.
bool SceneDepthBound(IDirect3DDevice9* dev) {
    IDirect3DSurface9* ds = nullptr;
    if (FAILED(dev->lpVtbl->GetDepthStencilSurface(dev, &ds)) || ds == nullptr) return false;
    D3DSURFACE_DESC d = {};
    ds->lpVtbl->GetDesc(ds, &d);
    ds->lpVtbl->Release(ds);
    return d.Format == static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z')) && d.Width == g_target_width
           && d.Height == g_target_height;
}

// Draws the glass into the mask, depth tested against the scene's depth, which
// is bound.
void DrawMask(IDirect3DDevice9* dev) {
    if (!EnsureShaders(dev) || !EnsureStateBlock(dev)) return;
    constexpr DWORD kTargets = 4;
    IDirect3DSurface9* bound[kTargets] = {};
    for (DWORD i = 0; i < kTargets; ++i) {
        if (FAILED(dev->lpVtbl->GetRenderTarget(dev, i, &bound[i]))) bound[i] = nullptr;
    }
    g_saved_state->lpVtbl->Capture(g_saved_state);
    g_set_render_target(dev, 0, g_mask.surface);
    for (DWORD i = 1; i < kTargets; ++i) {
        if (bound[i]) g_set_render_target(dev, i, nullptr);
    }
    g_clear(dev, 0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    SetGlassStates(dev, true);
    dev->lpVtbl->SetPixelShader(dev, g_mask_ps);
    DrawGlassTriangles(dev);
    for (DWORD i = 0; i < kTargets; ++i) {
        if (i == 0 || bound[i]) g_set_render_target(dev, i, bound[i]);
        if (bound[i]) bound[i]->lpVtbl->Release(bound[i]);
    }
    g_saved_state->lpVtbl->Apply(g_saved_state);
    g_mask_valid = true;
}

void DrawGlass(IDirect3DDevice9* dev) {
    if (g_drawn.empty() || !EnsureShaders(dev) || !EnsureStateBlock(dev)) return;
    const bool masked = g_mask_valid;
    if (masked && !g_logged_mask) {
        log::Line("mirrors: the glass is masked by the scene's depth from before the engine clears it");
        g_logged_mask = true;
    } else if (!g_mask_valid && !g_logged_no_mask) {
        log::Line("mirrors: the scene's depth was cleared %d time(s) this frame, so the glass is not "
                  "masked by it",
                  g_scene_depth_clears);
        g_logged_no_mask = true;
    }
    g_saved_state->lpVtbl->Capture(g_saved_state);
    SetGlassStates(dev, true);
    dev->lpVtbl->SetPixelShader(dev, g_glass_ps);
    const float constants[8] = {kGlassReflectance, 0.0f, masked ? 1.0f : 0.0f, 0.0f,
                                1.0f / static_cast<float>(g_target_width),
                                1.0f / static_cast<float>(g_target_height), 0.0f, 0.0f};
    dev->lpVtbl->SetPixelShaderConstantF(dev, 0, constants, 2);
    // The frame is squeezed onto the glass by different amounts across and
    // down, so it is filtered anisotropically.
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_ANISOTROPIC);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MAXANISOTROPY, 8);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MIPMAPLODBIAS, 0);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MAXMIPLEVEL, 0);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->lpVtbl->SetTexture(dev, 1, reinterpret_cast<IDirect3DBaseTexture9*>(g_mask.texture));
    dev->lpVtbl->SetSamplerState(dev, 1, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->lpVtbl->SetSamplerState(dev, 1, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->lpVtbl->SetSamplerState(dev, 1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->lpVtbl->SetSamplerState(dev, 1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->lpVtbl->SetSamplerState(dev, 1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->lpVtbl->SetSamplerState(dev, 1, D3DSAMP_SRGBTEXTURE, FALSE);
    DrawGlassTriangles(dev);
    g_saved_state->lpVtbl->Apply(g_saved_state);
}

bool HookDevice(IDirect3DDevice9* dev);

void __fastcall SceneRenderDetour(void* scene, float dt) {
    std::uint8_t* camera = MainCamera();
    IDirect3DDevice9* dev = Device();
    if (g_device_hooks == DeviceHooks::NotYet && dev != nullptr) {
        g_device_hooks = HookDevice(dev) ? DeviceHooks::Placed : DeviceHooks::Failed;
    }
    const bool on = g_device_hooks == DeviceHooks::Placed && !g_shaders_failed && !g_state_block_failed
                    && camera != nullptr && dev != nullptr && EnsureTargets(dev);

    g_drawn.clear();
    g_cameras.clear();
    g_terrain_views.clear();
    LARGE_INTEGER t0, t1, t2;
    QueryPerformanceCounter(&t0);
    if (on) {
        const Mat4 view = ReadMatrix(camera + g_cam.view);
        const Mat4 proj = ReadMatrix(camera + g_cam.projection);
        g_view_projection = Multiply(view, proj);
        g_far_clip = ReadFloat(camera + g_cam.far_clip);
        const Vec3 eye = ViewEye(view);
        std::vector<WorldGlass> mirrors = PlayerMirrors(g_exe + g_player_slot);
        SteadyFacings(mirrors, dt);
        for (WorldGlass& g : mirrors) {
            if (g_drawn.size() == kMaxMirrors) break;

            if (SignedDistance(g.plane, eye) <= 0.0f || !OnScreen(g, g_view_projection)) continue;
            // Drawn just proud of the mirror's own face, which is in the depth
            // buffer at the same depth.
            for (Vec3& v : g.vertices) v = Add(v, Scale(g.plane.n, kGlassStandoff));
            g_drawn.push_back(std::move(g));
        }
        const HiddenBones hidden = HideMirrorBones(g_drawn);
        for (size_t i = 0; i < g_drawn.size(); ++i) {
            const WorldGlass& g = g_drawn[i];
            const MirrorCamera mirror = MakeMirrorCamera(eye, g.plane, g.vertices.data(),
                                                         static_cast<int>(g.vertices.size()),
                                                         kFrustumMargin);
            g_cameras.push_back(mirror);
            RenderMirrorPass(scene, camera, mirror, g_targets[i]);
            TerrainView t;
            t.camera = mirror;
            const Mat4 vp = Multiply(mirror.view, Projection(mirror, g_far_clip));
            g_frustum_planes(t.planes, &vp);
            g_terrain_views.push_back(t);
        }
        RestoreMirrorBones(hidden);
    }
    QueryPerformanceCounter(&t1);
    g_mask_valid = false;
    g_scene_depth_clears = 0;
    g_in_scene = true;
    g_scene_render(scene, dt);
    g_in_scene = false;
    QueryPerformanceCounter(&t2);

    if (!g_drawn.empty() && g_timed < kTimedFrames) {
        g_mirror_ms += Ms(t0, t1);
        g_main_ms += Ms(t1, t2);
        if (++g_timed == kTimedFrames) {
            log::Line("mirrors: the first %u frames with mirrors: mirror passes %.2f ms, main scene "
                      "%.2f ms (CPU, per frame)",
                      kTimedFrames, g_mirror_ms / g_timed, g_main_ms / g_timed);
        }
    }
}

HRESULT STDMETHODCALLTYPE SetRenderTargetDetour(IDirect3DDevice9* dev, DWORD index,
                                                IDirect3DSurface9* surface) {
    const bool hud = index == 0 && g_in_scene
                     && reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == g_exe + g_at.hud_target_return;
    if (hud && g_in_mirror_pass) {
        IDirect3DSurface9* bb = BackBuffer(dev);
        if (bb) {
            dev->lpVtbl->StretchRect(dev, bb, nullptr, g_capture_into, nullptr, D3DTEXF_NONE);
            bb->lpVtbl->Release(bb);
            g_captured = true;
        }
    }
    const HRESULT hr = g_set_render_target(dev, index, surface);
    if (hud && !g_in_mirror_pass && SUCCEEDED(hr)) DrawGlass(dev);
    return hr;
}

// The engine's GPU queries are answered frames later, to whichever pass asks
// next. Issued again from the mirror pass, the answer the eye's frame reads
// (how much of the sun shows, for the lens flare) is sometimes the mirror's,
// and the top of the frame flickers. The mirror pass reads the eye's answers.
HRESULT STDMETHODCALLTYPE QueryIssueDetour(IDirect3DQuery9* query, DWORD flags) {
    if (g_in_mirror_pass) return D3D_OK;
    return g_query_issue(query, flags);
}

HRESULT STDMETHODCALLTYPE ClearDetour(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags,
                                      D3DCOLOR color, float z, DWORD stencil) {
    if (g_in_scene && !g_in_mirror_pass && (flags & D3DCLEAR_ZBUFFER) != 0 && !g_drawn.empty()
        && SceneDepthBound(dev) && ++g_scene_depth_clears > 1) {
        DrawMask(dev);
    }
    return g_clear(dev, count, rects, flags, color, z, stencil);
}

HRESULT STDMETHODCALLTYPE ResetDetour(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    ReleaseDeviceObjects();
    return g_reset(dev, pp);
}

// The terrain walker only visits grid cells inside the world box around the
// eye's view volume, so the box is grown to take in each mirror's.
void FrustumBoundsDetour(void* camera, float* min, float* max, float far_clip) {
    g_frustum_bounds(camera, min, max, far_clip);
    if (g_in_scene) return;
    for (const TerrainView& t : g_terrain_views) {
        alignas(16) std::uint8_t mirror_camera[kMaxCameraBytes];
        std::memcpy(mirror_camera, camera, g_cam.bytes);
        WriteMirrorCamera(mirror_camera, t.camera);
        float mmin[3], mmax[3];
        g_frustum_bounds(mirror_camera, mmin, mmax, far_clip);
        for (int i = 0; i < 3; ++i) {
            if (mmin[i] < min[i]) min[i] = mmin[i];
            if (mmax[i] > max[i]) max[i] = mmax[i];
        }
    }
}

// A terrain cell is drawn when the eye's frustum or any mirror's takes it in.
int FrustumTestDetour(void* frustum, void* box, std::uintptr_t caller) {
    int r = g_frustum_test(frustum, box);
    if (r == 2 || g_in_scene || caller != g_exe + g_at.terrain_test_return) return r;
    for (TerrainView& t : g_terrain_views) {
        const int in_mirror = g_frustum_test(t.planes, box);
        if (in_mirror > r) r = in_mirror;
    }
    return r;
}

bool Hook(void* target, void* detour, void** original, const char* what) {
    auto& hooks = cameraunlock::hooks::HookManager::Instance();
    const auto created = hooks.CreateHook(target, detour, original);
    if (created != cameraunlock::hooks::HookStatus::Ok) {
        log::Line("mirrors: could not hook %s: %s", what,
                  cameraunlock::hooks::HookStatusToString(created));
        return false;
    }
    const auto enabled = hooks.EnableHook(target);
    if (enabled != cameraunlock::hooks::HookStatus::Ok) {
        log::Line("mirrors: could not enable the %s hook: %s", what,
                  cameraunlock::hooks::HookStatusToString(enabled));
        hooks.RemoveHook(target);
        return false;
    }
    return true;
}

// The device methods are hooked through the game's own device, on the first
// scene render, when it is certain to exist. Its table points into d3d9.dll, so
// the detours see every call the game makes.
bool HookDevice(IDirect3DDevice9* dev) {
    const IDirect3DDevice9Vtbl* m = dev->lpVtbl;
    bool ok = Hook(reinterpret_cast<void*>(m->SetRenderTarget),
                   reinterpret_cast<void*>(&SetRenderTargetDetour),
                   reinterpret_cast<void**>(&g_set_render_target), "SetRenderTarget");
    ok = ok && Hook(reinterpret_cast<void*>(m->Reset), reinterpret_cast<void*>(&ResetDetour),
                    reinterpret_cast<void**>(&g_reset), "Reset");
    ok = ok && Hook(reinterpret_cast<void*>(m->Clear), reinterpret_cast<void*>(&ClearDetour),
                    reinterpret_cast<void**>(&g_clear), "Clear");
    IDirect3DQuery9* query = nullptr;
    if (ok && FAILED(m->CreateQuery(dev, D3DQUERYTYPE_OCCLUSION, &query))) {
        log::Line("mirrors: the device made no occlusion query to find IDirect3DQuery9::Issue by");
        ok = false;
    }
    if (ok) {
        ok = Hook(reinterpret_cast<void*>(query->lpVtbl->Issue),
                  reinterpret_cast<void*>(&QueryIssueDetour),
                  reinterpret_cast<void**>(&g_query_issue), "IDirect3DQuery9::Issue");
        query->lpVtbl->Release(query);
    }
    if (!ok) {
        feature::Off("mirrors", "the Direct3D 9 device hooks the mirrors need could not be placed");
        return false;
    }
    log::Line("mirrors: device hooks placed");
    return true;
}

// The game's image as mapped, or an empty view when any page of it cannot be
// read.
ImageView MappedImage(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const std::size_t size = nt->OptionalHeader.SizeOfImage;
    for (std::uintptr_t at = base; at < base + size;) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<const void*>(at), &mbi, sizeof mbi) == 0
            || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
            log::Line("mirrors: the game's image is not readable at +0x%llx",
                      static_cast<unsigned long long>(at - base));
            return {};
        }
        at = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return {reinterpret_cast<const std::uint8_t*>(base), size, base};
}

bool Discover() {
    const ImageView image = MappedImage(g_exe);
    if (image.data == nullptr) return false;
    HMODULE d3dx = GetModuleHandleW(L"d3dx9_43.dll");
    if (d3dx == nullptr) {
        log::Line("mirrors: d3dx9_43.dll is not loaded");
        return false;
    }
    const D3dxImports imports = {
        reinterpret_cast<std::uintptr_t>(GetProcAddress(d3dx, "D3DXPlaneNormalize")),
        reinterpret_cast<std::uintptr_t>(GetProcAddress(d3dx, "D3DXMatrixInverse")),
        reinterpret_cast<std::uintptr_t>(GetProcAddress(d3dx, "D3DXVec3Transform")),
    };
    const CameraFields fields = {g_cam.fov, g_cam.aspect, g_cam.near_clip, g_cam.far_clip};
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    std::string reason;
    if (!DiscoverMirrorAddresses(image, imports, fields, g_at, reason)) {
        log::Line("mirrors: the mirror renderer's addresses were not found: %s", reason.c_str());
        return false;
    }
    QueryPerformanceCounter(&t1);
    log::Line("mirrors: found in %.1f ms: scene render +0x%X, device slot +0x%X, HUD target return "
              "+0x%X, frustum planes +0x%X, test +0x%X, bounds +0x%X, terrain test return +0x%X",
              Ms(t0, t1), g_at.scene_render, g_at.device_slot, g_at.hud_target_return,
              g_at.frustum_planes, g_at.frustum_test, g_at.frustum_bounds, g_at.terrain_test_return);
    return true;
}

}  // namespace

bool InstallMirrorRenderer(const Discovery& found) {
    g_exe = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    QueryPerformanceFrequency(&g_freq);
    if (!found.truckError.empty()) {
        log::Line("mirrors: the truck's layout was not found: %s", found.truckError.c_str());
        return false;
    }
    SetTruckLayout(found.truck, g_exe);
    log::Line("mirrors: truck layout: model bones +0x%x, bone records of 0x%x with the world matrix at +0x%x; "
              "mesh palette size +0x%x, inverse binds +0x%x, palette +0x%x",
              found.truck.modelBones, found.truck.boneStride, found.truck.boneWorld, found.truck.meshPaletteSize,
              found.truck.meshInverseBinds, found.truck.meshPalette);

    const unsigned last = (std::max)({found.verticalFov, found.aspect, found.nearClip, found.farClip});
    g_cam = {0, found.projection, found.inverseView, found.inverseView + 0x40, found.verticalFov, found.aspect,
             found.nearClip, found.farClip, last + 4};
    if (g_cam.bytes > kMaxCameraBytes) {
        log::Line("mirrors: the camera's frustum field at +0x%x is past the 0x%x bytes the mirror pass keeps", last,
                  kMaxCameraBytes);
        return false;
    }
    g_player_slot = found.driveLogicSlot;
    if (!Discover()) return false;
    g_frustum_planes = reinterpret_cast<FrustumPlanes_t>(g_exe + g_at.frustum_planes);

    // The scene render goes in last: it draws the mirrors, which need the
    // frustum detours, so a failure leaves no hook that draws half of them.
    void* bounds = MakePreservingThunk(reinterpret_cast<void*>(&FrustumBoundsDetour), false);
    void* test = MakePreservingThunk(reinterpret_cast<void*>(&FrustumTestDetour), true);
    if (bounds == nullptr || test == nullptr) {
        log::Line("mirrors: no executable memory for the frustum detours' thunks");
        return false;
    }
    void* const boundsAt = reinterpret_cast<void*>(g_exe + g_at.frustum_bounds);
    void* const testAt = reinterpret_cast<void*>(g_exe + g_at.frustum_test);
    auto& hooks = cameraunlock::hooks::HookManager::Instance();
    if (!Hook(boundsAt, bounds, reinterpret_cast<void**>(&g_frustum_bounds), "the frustum bounds")) return false;
    if (!Hook(testAt, test, reinterpret_cast<void**>(&g_frustum_test), "the frustum test")) {
        hooks.RemoveHook(boundsAt);
        return false;
    }
    // Logged before the scene render hook goes in, so an off line from the render thread comes after it.
    feature::On("mirrors");
    if (!Hook(reinterpret_cast<void*>(g_exe + g_at.scene_render), reinterpret_cast<void*>(&SceneRenderDetour),
              reinterpret_cast<void**>(&g_scene_render), "the scene render")) {
        hooks.RemoveHook(testAt);
        hooks.RemoveHook(boundsAt);
        return false;
    }
    log::Line("mirrors: scene render hooks placed");
    return true;
}

}  // namespace uht::saber::combine::mirror
