// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_glow.h"

#include <intrin.h>

#include <cstring>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "memory.h"
#include "rw_glow_math.h"
#include "rw_hook.h"
#include "rw_live.h"

namespace uht::rw::glow {
namespace {

namespace log = cameraunlock::logging;

// RwRenderState: the bound texture's raster, and fog.
constexpr int kTextureRasterState = 1, kFogState = 14;
// The glow's flags for lens flares, drawn in a line across the screen from where the light is on it (0x59CED4,
// 0x59D39D): those need the light's real place on the screen, so the game draws such a glow as it is.
constexpr std::uint32_t kFlares = 0x100 | 0x40;
// A light this close to the eye has no direction to face.
constexpr double kTooNear = 1e-3;
// RwMatrix.flags: the matrix is the identity.
constexpr std::uint32_t kIdentity = 0x20000;

using DrawFn = void(__cdecl*)(std::uintptr_t camera, std::uintptr_t glow);
using SpriteFn = void(__cdecl*)(float x, float y, float width, float height, int r, int g, int b, int a, std::uintptr_t raster);
using RenderStateSetFn = int(__cdecl*)(int state, std::uintptr_t value);
using RenderStateGetFn = int(__cdecl*)(int state, std::uintptr_t* value);
using PrimitiveFn = int(__cdecl*)(int type, clip2d::Vertex* vertices, int count);

struct State {
    std::string device;
    std::uintptr_t distance = 0;
    std::size_t position = 0, flags = 0, depthScale = 0, depthShift = 0;
    std::uintptr_t spriteReturn = 0;
    bool on = false;
    V2 game{};
    // The camera the glow being drawn is on, while the game's code draws it with the stand-in.
    std::uintptr_t camera = 0;
    CameraAxes axes;
    V3 ahead;
    std::vector<clip2d::Vertex> triangles;
    bool told = false;
};
State* g = nullptr;
DrawFn g_draw = nullptr;
SpriteFn g_sprite = nullptr;

// Enough of an RwCamera for what the game's glow reads of it.
struct StandIn {
    alignas(16) std::byte bytes[profile::kGlowCameraRoom];
};

void __cdecl Draw(std::uintptr_t camera, std::uintptr_t glow) {
    if (!g->on || (*reinterpret_cast<const std::uint32_t*>(glow + g->flags) & kFlares)) return g_draw(camera, glow);
    const Affine frame = FromMatrix(*frame::Ltm(mem::U32(camera + camera::kFrame)));
    const V3 at = Load(reinterpret_cast<const float*>(glow + g->position));
    if (Length(at - frame.t) < kTooNear) return g_draw(camera, glow);
    g->axes = Axes(frame, Handedness(frame));
    g->ahead = Normalized(at - frame.t);
    StandIn stand;
    std::memcpy(stand.bytes, reinterpret_cast<const void*>(camera), sizeof(stand.bytes));
    auto* view = reinterpret_cast<Matrix*>(stand.bytes + camera::kViewMatrix);
    const std::uint32_t flags = view->flags;
    *view = LookingAt(frame.t, at);
    view->flags = flags & ~kIdentity;
    g->camera = camera;
    g_draw(reinterpret_cast<std::uintptr_t>(stand.bytes), glow);
    g->camera = 0;
}

void __cdecl Sprite(float x, float y, float width, float height, int r, int gr, int b, int a, std::uintptr_t raster) {
    // Lights the game marks so also lay patches of glow on the ground, each a sprite at a place of its own.
    if (!g->camera || reinterpret_cast<std::uintptr_t>(_ReturnAddress()) != g->spriteReturn) return g_sprite(x, y, width, height, r, gr, b, a, raster);
    const std::uintptr_t device = live::AddressOf(g->device);
    const std::uint32_t screen = mem::U32(g->camera + camera::kFrameBuffer);
    const V2 window = *reinterpret_cast<const V2*>(g->camera + CurrentLayout().cameraViewWindow);
    // The game draws the glow a little on the eye's side of its light, clear of the lamp, unless something is in the way.
    const double distance = *reinterpret_cast<const float*>(g->distance);
    const Sheet sheet = SheetAt(g->axes.eye, g->axes.eye + g->ahead * distance, width * g->game.x * distance, height * g->game.y * distance,
                                WorldYUp() ? V3{0, 1, 0} : V3{0, 0, 1});
    const Depth depth{*reinterpret_cast<const float*>(g->camera + g->depthScale), *reinterpret_cast<const float*>(g->camera + g->depthShift)};
    const std::uint32_t colour = static_cast<std::uint32_t>(a) << 24 | static_cast<std::uint32_t>(r) << 16 | static_cast<std::uint32_t>(gr) << 8 |
                                 static_cast<std::uint32_t>(b);
    Project(sheet, g->axes, window, *reinterpret_cast<const float*>(g->camera + CurrentLayout().cameraNearPlane),
            *reinterpret_cast<const std::int32_t*>(screen + raster::kWidth), *reinterpret_cast<const std::int32_t*>(screen + raster::kHeight), depth, colour,
            g->triangles);
    if (g->triangles.empty()) return;
    const auto set = reinterpret_cast<RenderStateSetFn>(mem::U32(device + device::kRenderStateSet));
    const auto get = reinterpret_cast<RenderStateGetFn>(mem::U32(device + device::kRenderStateGet));
    // The game's sprite carries no distance, so fog leaves it alone; ours carries its own.
    std::uintptr_t fog = 0;
    get(kFogState, &fog);
    set(kFogState, 0);
    set(kTextureRasterState, raster);
    reinterpret_cast<PrimitiveFn>(mem::U32(device + device::kIm2DPrimitive))(clip2d::kTriList, g->triangles.data(), static_cast<int>(g->triangles.size()));
    set(kFogState, fog);
    if (!g->told) {
        g->told = true;
        log::Line("glow: first glow drawn standing in the world, %.1f units off, %.1f by %.1f units", distance, sheet.halfWidth * 2, sheet.halfHeight * 2);
    }
}

}  // namespace

void Start(const profile::Glow& glow, const std::string& device) {
    g = new State();
    const auto at = [](const std::string& capture) { return live::Capture(capture).value(); };
    g->device = device;
    g->position = at(glow.position);
    g->flags = at(glow.flags);
    g->distance = at(glow.distance);
    g->spriteReturn = at(glow.spriteReturn);
    g->depthScale = at(glow.depthScale);
    g->depthShift = at(glow.depthShift);
    HookFunction(glow.sprite, reinterpret_cast<void*>(&Sprite), reinterpret_cast<void*&>(g_sprite));
    HookFunction(glow.draw, reinterpret_cast<void*>(&Draw), reinterpret_cast<void*&>(g_draw));
    log::Line("glow: light glows stand in the world while the view is posed or widened");
}

void Frame(bool on, const V2& game) {
    if (!g) return;
    g->on = on;
    g->game = game;
}

}  // namespace uht::rw::glow
