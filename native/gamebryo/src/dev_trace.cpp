// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_trace.h"

#include <Windows.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>

#include "live.h"

namespace uht::gamebryo::dev {
namespace {

FILE* g_out = nullptr;
int g_draws = 0;
bool g_first = false;

void Say(const char* format, ...) {
    va_list args;
    va_start(args, format);
    std::vfprintf(g_out, format, args);
    va_end(args);
}

void Camera() {
    std::uint8_t* const camera = live::Camera();
    if (!camera) return Say(" no camera\n");
    float at[3], lens[4];
    std::memcpy(at, camera + live::L().cameraPosition, sizeof at);
    std::memcpy(lens, camera + live::L().cameraFrustum, sizeof lens);
    Say(" camera %.2f %.2f %.2f lens %.3f %.3f\n", at[0], at[1], at[2], lens[0], lens[1]);
}

void Surface(IDirect3DDevice9* device, const char* what, IDirect3DSurface9* s) {
    if (!s) return Say("%s none", what);
    D3DSURFACE_DESC d{};
    s->GetDesc(&d);
    IDirect3DSurface9* back = nullptr;
    device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back);
    Say("%s %p %ux%u f%d ms%d%s", what, static_cast<void*>(s), d.Width, d.Height, static_cast<int>(d.Format), static_cast<int>(d.MultiSampleType),
        s == back ? " BACK" : "");
    if (back) back->Release();
}

void Drawn(IDirect3DDevice9* device) {
    ++g_draws;
    if (!std::exchange(g_first, false)) return;
    float c[16];
    device->GetVertexShaderConstantF(0, c, 4);
    Say("    first draw: c0 %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f\n", c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
}

template <std::size_t Slot, class F>
struct Hook;
template <std::size_t Slot, class... A>
struct Hook<Slot, HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, A...)> {
    using Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, A...);
    static inline Fn game = nullptr;
    static void Put(IDirect3DDevice9* device, Fn ours) {
        void** const slot = *reinterpret_cast<void***>(device) + Slot;
        DWORD was;
        VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &was);
        if (!game) game = reinterpret_cast<Fn>(*slot);
        *slot = reinterpret_cast<void*>(ours);
        VirtualProtect(slot, sizeof(void*), was, &was);
    }
    static void Take(IDirect3DDevice9* device) { Put(device, game); }
};

using Stretch = Hook<34, HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE)>;
using Target = Hook<37, HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*)>;
using DepthOf = Hook<39, HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*)>;
using Clear = Hook<43, HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD)>;
using Transform = Hook<44, HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*)>;
using Draw = Hook<81, HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT)>;
using DrawIndexed = Hook<82, HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT)>;
using DrawUp = Hook<83, HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT)>;

void Segment() {
    if (g_draws) Say("    %d draws\n", std::exchange(g_draws, 0));
}

HRESULT STDMETHODCALLTYPE OnStretch(IDirect3DDevice9* d, IDirect3DSurface9* a, const RECT* r, IDirect3DSurface9* b, const RECT* s, D3DTEXTUREFILTERTYPE f) {
    Segment();
    Surface(d, "copy", a), Surface(d, " to", b), Camera();
    return Stretch::game(d, a, r, b, s, f);
}
HRESULT STDMETHODCALLTYPE OnTarget(IDirect3DDevice9* d, DWORD i, IDirect3DSurface9* s) {
    if (i == 0) Segment(), Surface(d, "target", s), Camera(), g_first = true;
    return Target::game(d, i, s);
}
HRESULT STDMETHODCALLTYPE OnDepth(IDirect3DDevice9* d, IDirect3DSurface9* s) {
    Segment(), Surface(d, "  depth", s), Say("\n");
    return DepthOf::game(d, s);
}
HRESULT STDMETHODCALLTYPE OnClear(IDirect3DDevice9* d, DWORD n, const D3DRECT* r, DWORD flags, D3DCOLOR c, float z, DWORD st) {
    Segment(), Say("  clear flags %lu colour %08lx\n", flags, c);
    return Clear::game(d, n, r, flags, c, z, st);
}
HRESULT STDMETHODCALLTYPE OnTransform(IDirect3DDevice9* d, D3DTRANSFORMSTATETYPE t, const D3DMATRIX* m) {
    if (t == D3DTS_VIEW) Segment(), Say("  view %.4f %.4f %.4f %.4f\n", m->_11, m->_41, m->_42, m->_43), g_first = true;
    if (t == D3DTS_PROJECTION) Segment(), Say("  projection %.4f %.4f %.4f %.4f\n", m->_11, m->_22, m->_31, m->_32);
    return Transform::game(d, t, m);
}
HRESULT STDMETHODCALLTYPE OnDraw(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT a, UINT b) { return Drawn(d), Draw::game(d, t, a, b); }
HRESULT STDMETHODCALLTYPE OnDrawIndexed(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT a, UINT b, UINT c, UINT e, UINT f) {
    return Drawn(d), DrawIndexed::game(d, t, a, b, c, e, f);
}
HRESULT STDMETHODCALLTYPE OnDrawUp(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT a, const void* b, UINT c) { return Drawn(d), DrawUp::game(d, t, a, b, c); }

}  // namespace

void TraceFrameIfAsked(IDirect3DDevice9* device, const std::wstring& folder) {
    if (g_out) {
        Segment();
        Stretch::Take(device), Target::Take(device), DepthOf::Take(device), Clear::Take(device), Transform::Take(device);
        Draw::Take(device), DrawIndexed::Take(device), DrawUp::Take(device);
        std::fclose(std::exchange(g_out, nullptr));
        return;
    }
    const std::wstring request = folder + L"\\CameraUnlockTrace.request";
    if (GetFileAttributesW(request.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    DeleteFileW(request.c_str());
    if (_wfopen_s(&g_out, (folder + L"\\CameraUnlockTrace.txt").c_str(), L"w") != 0) return;
    Stretch::Put(device, &OnStretch), Target::Put(device, &OnTarget), DepthOf::Put(device, &OnDepth), Clear::Put(device, &OnClear);
    Transform::Put(device, &OnTransform), Draw::Put(device, &OnDraw), DrawIndexed::Put(device, &OnDrawIndexed), DrawUp::Put(device, &OnDrawUp);
}

}  // namespace uht::gamebryo::dev
