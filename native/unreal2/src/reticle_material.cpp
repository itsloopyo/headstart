// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// [reticle] material: the material the HUD draws the crosshair with on the
// Canvas (POSTAL 2's pawn.Weapon.ReticleTexture). Every tile Engine.dll's
// UCanvas::DrawTile draws with it is shifted by the aim's offset from the
// centre of the canvas. The pose and the HUD's drawing both run on the game's
// thread.

#include <exception>
#include <optional>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "reticle_kinds.h"
#include "session.h"

namespace uht::ue2::reticle::material {
namespace {

namespace log = cameraunlock::logging;

struct FPlane {
    float x = 0, y = 0, z = 0, w = 0;
};
using CanvasTile = void(__fastcall*)(std::uintptr_t, void*, std::uintptr_t, float, float, float, float, float, float, float, float, float, FPlane,
                                     FPlane);

struct State {
    void* canvasTile = nullptr;
    std::string why;
    // This frame's crosshair material and views, for OnCanvasTile.
    bool live = false;
    std::uintptr_t material = 0;
    PosedView view;
    bool moveLogged = false;
};
State g;

// A tile drawn with the crosshair's material is moved by where the clean aim
// lands in the drawn view, measured from the canvas's centre.
void __fastcall OnCanvasTile(std::uintptr_t canvas, void* edx, std::uintptr_t material, float x, float y, float xl, float yl, float u, float v,
                             float ul, float vl, float z, FPlane color, FPlane fog) {
    if (!session::Failed() && g.live && material == g.material) {
        try {
            float w, h;
            CanvasSize(canvas, w, h);
            if (w > 0 && h > 0) {
                if (const std::optional<ScreenPoint> at = AimOnScreen(g.view, AimReach(), w / h)) {
                    const float dx = static_cast<float>((at->x - 0.5) * w), dy = static_cast<float>((at->y - 0.5) * h);
                    x += dx;
                    y += dy;
                    if (!g.moveLogged) {
                        g.moveLogged = true;
                        log::Line("reticle: first crosshair tile (%s) moved by %.1f, %.1f on a %.0f by %.0f canvas",
                                  session::Refl().Name(material).c_str(), dx, dy, w, h);
                    }
                }
            }
        } catch (const std::exception& e) {
            session::Fail("reticle", e.what());
        }
    }
    reinterpret_cast<CanvasTile>(g.canvasTile)(canvas, edx, material, x, y, xl, yl, u, v, ul, vl, z, color, fog);
}

}  // namespace

void Install(std::uintptr_t canvasDrawTile) {
    cameraunlock::hooks::InstallHookOrThrow(canvasDrawTile, &OnCanvasTile, &g.canvasTile, "UCanvas::DrawTile");
    log::Line("reticle: tiles drawn with %s are moved onto the clean aim in UCanvas::DrawTile at 0x%x",
              session::GameProfile().reticle->material->text.c_str(), static_cast<unsigned>(canvasDrawTile));
}

void Rest() { g.live = false; }

void Keep(const PosedView& view) {
    const Path& path = *session::GameProfile().reticle->material;
    std::string why;
    const std::uintptr_t material = session::ReadObject(path, "[reticle]", why);
    if (why != g.why) {
        g.why = why;
        log::Line("reticle: %s", why.empty() ? "the crosshair material is back" : ("no crosshair material: " + why).c_str());
    }
    g.live = material != 0;
    g.material = material;
    g.view = view;
}

}  // namespace uht::ue2::reticle::material
