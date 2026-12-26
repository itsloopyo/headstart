// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_quad_d3d9.h"

#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>

#include "stereo_split_d3d9.h"

namespace uht::stereo {
namespace {

// IDirect3DDevice9::DrawIndexedPrimitiveUP's place in the device's method table.
constexpr std::size_t kDrawSlot = 84;
constexpr UINT kCorners = 4, kMostStride = 128;
constexpr const char* kName = "IDirect3DDevice9::DrawIndexedPrimitiveUP";

using DrawFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
DrawFn g_draw = nullptr;

struct Corner {
    float x, y, z, w;
};

Corner CornerAt(const void* vertices, UINT stride, UINT i) {
    Corner c;
    std::memcpy(&c, static_cast<const char*>(vertices) + std::size_t{i} * stride, sizeof c);
    return c;
}

// An engine works each corner out by itself, and two on one side may differ in their last digit.
bool Level(float a, float b) { return std::abs(a - b) < 1e-6f; }

// Direct3D 9 has the middle of a pixel on whole numbers, so a rectangle over whole pixels starts half a one before.
float Left(DWORD size) { return -1 - 1.0f / static_cast<float>(size); }

struct Register {
    explicit Register(DWORD token) : type(token >> 28 & 7 | token >> 8 & 0x18), number(token & 0x7FF) {}
    DWORD type, number;
    bool operator==(const Register&) const = default;
};

bool BoundLooksByPosition(IDirect3DDevice9* device) {
    Microsoft::WRL::ComPtr<IDirect3DVertexShader9> shader;
    UINT size = 0;
    if (FAILED(device->GetVertexShader(&shader)) || !shader || FAILED(shader->GetFunction(nullptr, &size))) return false;
    std::vector<DWORD> code(size / sizeof(DWORD));
    return SUCCEEDED(shader->GetFunction(code.data(), &size)) && LooksByPosition(code);
}

HRESULT STDMETHODCALLTYPE Draw(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT first, UINT count, UINT primitives, const void* indices, D3DFORMAT format,
                               const void* vertices, UINT stride) noexcept {
    const auto asIs = [&] { return g_draw(device, type, first, count, primitives, indices, format, vertices, stride); };
    if (first || count != kCorners || primitives != 2 || stride < sizeof(Corner) || stride > kMostStride) return asIs();
    D3DVIEWPORT9 viewport;
    if (FAILED(device->GetViewport(&viewport))) return asIs();
    const std::optional<D3DVIEWPORT9> view = ViewOfQuad(vertices, stride, viewport);
    if (!view || !BoundLooksByPosition(device)) return asIs();

    std::array<char, kCorners * kMostStride> own;
    std::memcpy(own.data(), vertices, std::size_t{kCorners} * stride);
    const Corner a = CornerAt(vertices, stride, 0), b = CornerAt(vertices, stride, 1), c = CornerAt(vertices, stride, 2);
    const float left = std::min({a.x, b.x, c.x}), top = std::max({a.y, b.y, c.y});
    for (UINT i = 0; i < kCorners; ++i) {
        Corner at = CornerAt(vertices, stride, i);
        at.x = Left(view->Width) + (Level(at.x, left) ? 0.0f : 2.0f);
        at.y = -Left(view->Height) - (Level(at.y, top) ? 0.0f : 2.0f);
        std::memcpy(own.data() + std::size_t{i} * stride, &at, sizeof at);
    }
    if (FAILED(SetViewportAsIs(device, *view))) return asIs();
    const HRESULT drawn = g_draw(device, type, first, count, primitives, indices, format, own.data(), stride);
    SetViewportAsIs(device, viewport);
    return drawn;
}

}  // namespace

bool LooksByPosition(std::span<const DWORD> code) {
    constexpr DWORD kInput = 1, kConst = 2, kRasterOut = 4, kOutput = 6;
    constexpr DWORD kAsIs = 0xE4, kX = 0x00, kY = 0x55, kAll = 0xF;
    if (code.empty() || code[0] >> 16 != 0xFFFE) return false;
    std::optional<Register> given, handedOn;
    if (D3DSHADER_VERSION_MAJOR(code[0]) < 3) handedOn = Register(kRasterOut << 28);
    bool straight = false;
    std::array<std::optional<DWORD>, 2> row;
    for (std::size_t i = 1; i < code.size() && code[i] != D3DSIO_END;) {
        const DWORD op = code[i] & D3DSI_OPCODE_MASK;
        const std::size_t length = op == D3DSIO_COMMENT ? (code[i] & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT : (code[i] & D3DSI_INSTLENGTH_MASK) >> D3DSI_INSTLENGTH_SHIFT;
        const DWORD* const p = &code[i] + 1;
        i += 1 + length;
        if (i > code.size()) return false;
        if (op == D3DSIO_DCL && length == 2 && (p[0] & (D3DSP_DCL_USAGE_MASK | D3DSP_DCL_USAGEINDEX_MASK)) == D3DDECLUSAGE_POSITION) {
            const Register r(p[1]);
            if (r.type == kInput) given = r;
            if (r.type == kOutput) handedOn = r;
        }
        if (!given) continue;
        const auto swizzle = [&](DWORD token) { return token >> D3DVS_SWIZZLE_SHIFT & 0xFF; };
        if (op == D3DSIO_MOV && length == 2 && handedOn && Register(p[0]) == *handedOn && (p[0] >> 16 & 0xF) == kAll && Register(p[1]) == *given && swizzle(p[1]) == kAsIs)
            straight = true;
        if ((op != D3DSIO_MUL || length != 3) && (op != D3DSIO_MAD || length != 4)) continue;
        for (const auto& [constant, share] : {std::pair{p[1], p[2]}, std::pair{p[2], p[1]}}) {
            if (Register(constant).type != kConst || !(Register(share) == *given)) continue;
            if (swizzle(share) == kX) row[0] = Register(constant).number;
            if (swizzle(share) == kY) row[1] = Register(constant).number;
        }
    }
    return straight && row[0] && row[1] && *row[1] == *row[0] + 1;
}

std::optional<D3DVIEWPORT9> ViewOfQuad(const void* vertices, UINT stride, const D3DVIEWPORT9& viewport) {
    std::array<Corner, kCorners> c;
    for (UINT i = 0; i < kCorners; ++i) c[i] = CornerAt(vertices, stride, i);
    const auto [left, right] = std::ranges::minmax(c, {}, &Corner::x);
    const auto [bottom, top] = std::ranges::minmax(c, {}, &Corner::y);
    int seen = 0;
    for (const Corner& at : c) {
        if (at.z != 0 || at.w != 1 || (!Level(at.x, left.x) && !Level(at.x, right.x)) || (!Level(at.y, top.y) && !Level(at.y, bottom.y))) return std::nullopt;
        seen |= 1 << ((Level(at.x, right.x) ? 1 : 0) + (Level(at.y, bottom.y) ? 2 : 0));
    }
    if (seen != 0xF) return std::nullopt;
    const auto pixel = [](float share, DWORD size) -> std::optional<long> {
        const float at = (share + 1) / 2 * static_cast<float>(size) + 0.5f, whole = std::round(at);
        if (!(std::abs(at - whole) < 0.05f) || whole < 0 || whole > static_cast<float>(size)) return std::nullopt;
        return static_cast<long>(whole);
    };
    const auto x0 = pixel(left.x, viewport.Width), x1 = pixel(right.x, viewport.Width), y0 = pixel(-top.y, viewport.Height), y1 = pixel(-bottom.y, viewport.Height);
    if (!x0 || !x1 || !y0 || !y1 || *x0 >= *x1 || *y0 >= *y1) return std::nullopt;
    const D3DVIEWPORT9 view{viewport.X + *x0, viewport.Y + *y0, static_cast<DWORD>(*x1 - *x0), static_cast<DWORD>(*y1 - *y0), viewport.MinZ, viewport.MaxZ};
    if (view.Width == viewport.Width && view.Height == viewport.Height) return std::nullopt;
    return view;
}

void DrawQuadsByTheirViews(IDirect3DDevice9* device) {
    if (g_draw) return;
    void* const target = (*reinterpret_cast<void***>(device))[kDrawSlot];
    cameraunlock::hooks::InitializeHooksOrThrow();
    cameraunlock::hooks::CreateHookOrThrow(target, reinterpret_cast<void*>(&Draw), &g_draw, kName);
    cameraunlock::hooks::EnableHookOrThrow(target, kName);
}

}  // namespace uht::stereo
